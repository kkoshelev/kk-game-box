#include "stream_runner.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <random>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

constexpr const char* kQtHostsCachePath = "/storage/.cache/kk-game-box/mlqt_hosts.json";

size_t CurlWriteString(void* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* out = static_cast<std::string*>(userdata);
  size_t total = size * nmemb;
  if (out->size() + total > 4 * 1024 * 1024) return 0;
  out->append(static_cast<char*>(ptr), total);
  return total;
}

std::string ReadWholeFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return "";
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string TrimWhitespace(std::string s) {
  auto is_ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string ExtractXmlTag(const std::string& xml, const std::string& tag) {
  std::string open = "<" + tag + ">";
  std::string close = "</" + tag + ">";
  auto p1 = xml.find(open);
  if (p1 == std::string::npos) return "";
  p1 += open.size();
  auto p2 = xml.find(close, p1);
  if (p2 == std::string::npos) return "";
  return xml.substr(p1, p2 - p1);
}

// Encodes binary/PEM bytes into Qt QSettings INI @ByteArray(...) literal format.
std::string QtIniByteArray(const std::string& data) {
  std::string out = "\"@ByteArray(";
  out.reserve(data.size() + 64);
  for (unsigned char b : data) {
    if (b == '\n') out += "\\n";
    else if (b == '\r') out += "\\r";
    else if (b == '\\') out += "\\\\";
    else if (b == '"') out += "\\\"";
    else if (b >= 0x20 && b <= 0x7e) out.push_back(static_cast<char>(b));
    else {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "\\x%02x", static_cast<unsigned int>(b));
      out += buf;
    }
  }
  out += ")\"";
  return out;
}

std::string DecodeQtIniByteArray(std::string raw) {
  raw = TrimWhitespace(raw);
  if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
    raw = raw.substr(1, raw.size() - 2);
  }
  const std::string kPrefix = "@ByteArray(";
  if (raw.rfind(kPrefix, 0) == 0 && !raw.empty() && raw.back() == ')') {
    raw = raw.substr(kPrefix.size(), raw.size() - kPrefix.size() - 1);
  }
  std::string out;
  out.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\\' && i + 1 < raw.size()) {
      char n = raw[i + 1];
      if (n == 'n') { out.push_back('\n'); ++i; continue; }
      if (n == 'r') { out.push_back('\r'); ++i; continue; }
      if (n == 't') { out.push_back('\t'); ++i; continue; }
      if (n == '\\') { out.push_back('\\'); ++i; continue; }
      if (n == '"') { out.push_back('"'); ++i; continue; }
      if (n == 'x' && i + 3 < raw.size()) {
        auto hex_val = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
          if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
          return -1;
        };
        int h1 = hex_val(raw[i + 2]);
        int h2 = hex_val(raw[i + 3]);
        if (h1 >= 0 && h2 >= 0) {
          out.push_back(static_cast<char>((h1 << 4) | h2));
          i += 3;
          continue;
        }
      }
    }
    out.push_back(raw[i]);
  }
  return out;
}

bool ExtractCertsFromQtConf(const std::string& conf_path, const std::string& key_dir) {
  std::string txt = ReadWholeFile(conf_path);
  if (txt.empty()) return false;
  std::string cert_raw, key_raw, uid_raw;
  std::istringstream iss(txt);
  std::string line;
  bool in_general = false;
  while (std::getline(iss, line)) {
    std::string t = TrimWhitespace(line);
    if (t.empty()) continue;
    if (t.front() == '[' && t.back() == ']') {
      in_general = (t == "[General]");
      continue;
    }
    if (!in_general) continue;
    if (t.rfind("certificate=", 0) == 0) cert_raw = t.substr(12);
    else if (t.rfind("key=", 0) == 0) key_raw = t.substr(4);
    else if (t.rfind("uniqueid=", 0) == 0) uid_raw = t.substr(9);
  }
  std::string cert = DecodeQtIniByteArray(cert_raw);
  std::string key = DecodeQtIniByteArray(key_raw);
  std::string uid = TrimWhitespace(uid_raw);
  if (uid.size() >= 2 && uid.front() == '"' && uid.back() == '"') {
    uid = uid.substr(1, uid.size() - 2);
  }
  if (cert.find("BEGIN CERTIFICATE") == std::string::npos ||
      key.find("PRIVATE KEY") == std::string::npos ||
      uid.empty()) {
    return false;
  }

  std::error_code ec;
  fs::create_directories(key_dir, ec);
  chmod(key_dir.c_str(), 0700);

  auto write_atomic = [](const std::string& path, const std::string& data, mode_t mode) -> bool {
    std::string tmp = path + ".tmp";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      if (!f) return false;
      f.write(data.data(), static_cast<std::streamsize>(data.size()));
      if (!f) return false;
    }
    chmod(tmp.c_str(), mode);
    std::error_code rec;
    fs::rename(tmp, path, rec);
    if (rec) return false;
    chmod(path.c_str(), mode);
    return true;
  };

  return write_atomic(key_dir + "/client.pem", cert, 0644) &&
         write_atomic(key_dir + "/key.pem", key, 0600) &&
         write_atomic(key_dir + "/uniqueid.dat", uid + "\n", 0644);
}

std::string GenerateFourDigitPin() {
  static thread_local std::mt19937 rng{std::random_device{}()};
  std::uniform_int_distribution<int> dist(0, 9999);
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%04d", dist(rng));
  return std::string(buf);
}

std::string ExtractFourDigitPinFromOutput(const std::string& out) {
  // Look for "PIN" followed shortly by 4 consecutive digits (e.g. "PIN on the target PC: 4829")
  std::string low = out;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  size_t pos = low.find("pin");
  while (pos != std::string::npos) {
    size_t scan_end = std::min(out.size(), pos + 80);
    for (size_t i = pos; i + 4 <= scan_end; ++i) {
      if (std::isdigit(static_cast<unsigned char>(out[i])) &&
          std::isdigit(static_cast<unsigned char>(out[i + 1])) &&
          std::isdigit(static_cast<unsigned char>(out[i + 2])) &&
          std::isdigit(static_cast<unsigned char>(out[i + 3]))) {
        bool left_ok = (i == 0 || !std::isdigit(static_cast<unsigned char>(out[i - 1])));
        bool right_ok = (i + 4 == out.size() || !std::isdigit(static_cast<unsigned char>(out[i + 4])));
        if (left_ok && right_ok) {
          return out.substr(i, 4);
        }
      }
    }
    pos = low.find("pin", pos + 3);
  }
  return "";
}

std::string MapCodecToQtFlag(const std::string& codec) {
  std::string low = codec;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (low == "h264" || low == "h.264" || low == "avc") return "H.264";
  if (low == "hevc" || low == "h265" || low == "h.265") return "HEVC";
  if (low == "av1") return "AV1";
  return "auto";
}

bool IsMoonlightQtBinary(const std::string& bin_path) {
  struct CacheEntry {
    uintmax_t size = 0;
    long long mtime = 0;
    bool is_qt = false;
  };
  static std::map<std::string, CacheEntry> cache;

  std::error_code ec;
  auto fsize = fs::file_size(bin_path, ec);
  if (ec) return false;
  auto ftime = fs::last_write_time(bin_path, ec);
  long long mtime = ec ? 0 : static_cast<long long>(ftime.time_since_epoch().count());

  auto it = cache.find(bin_path);
  if (it != cache.end() && it->second.size == fsize && it->second.mtime == mtime) {
    return it->second.is_qt;
  }

  // Probe `<bin> --version` safely via fork/pipe/execvp (zero shell).
  // moonlight-qt prints "Moonlight <ver>" on stdout and exits 0;
  // moonlight-embedded rejects --version and exits non-zero.
  bool is_qt = false;
  int pfd[2];
  if (pipe(pfd) == 0) {
    pid_t pid = fork();
    if (pid == 0) {
      close(pfd[0]);
      dup2(pfd[1], STDOUT_FILENO);
      int devnull = open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
        dup2(devnull, STDERR_FILENO);
        close(devnull);
      }
      close(pfd[1]);
      setenv("QT_QPA_PLATFORM", "offscreen", 1);
      char* argv[] = {const_cast<char*>(bin_path.c_str()),
                      const_cast<char*>("--version"), nullptr};
      execvp(argv[0], argv);
      _exit(127);
    } else if (pid > 0) {
      close(pfd[1]);
      std::string out;
      char buf[256];
      ssize_t n;
      while ((n = read(pfd[0], buf, sizeof(buf))) > 0) {
        out.append(buf, static_cast<size_t>(n));
        if (out.size() > 1024) break;
      }
      close(pfd[0]);
      int st = 0;
      waitpid(pid, &st, 0);
      if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && out.find("Moonlight ") != std::string::npos) {
        is_qt = true;
      }
    } else {
      close(pfd[0]);
      close(pfd[1]);
    }
  }

  cache[bin_path] = {fsize, mtime, is_qt};
  return is_qt;
}

struct QtHostIdentity {
  std::string hostname;
  std::string uuid;
  std::string srvcert_pem;
};

bool FetchAndCacheQtHostIdentity(const ServerConfig& srv, QtHostIdentity* out) {
  const std::string cache_dir = "/storage/.cache/kk-game-box";
  const std::string cache_key =
      srv.host + ":" + std::to_string(srv.http_port) + ":" + std::to_string(srv.https_port);

  json root = json::object();
  try {
    std::string raw = ReadWholeFile(kQtHostsCachePath);
    if (!raw.empty()) {
      auto parsed = json::parse(raw);
      if (parsed.is_object()) root = parsed;
    }
  } catch (...) {
  }

  if (root.contains(cache_key) && root[cache_key].is_object()) {
    const auto& entry = root[cache_key];
    std::string hn = entry.value("hostname", "");
    std::string uu = entry.value("uuid", "");
    std::string pem = entry.value("srvcert", "");
    if (!hn.empty() && !uu.empty() && !pem.empty()) {
      out->hostname = hn;
      out->uuid = uu;
      out->srvcert_pem = pem;
      return true;
    }
  }

  // 1. Plain HTTP /serverinfo -> hostname & uuid
  std::string xml;
  CURL* curl = curl_easy_init();
  if (!curl) return false;
  struct curl_slist* hdrs = curl_slist_append(nullptr, "Connection: close");
  std::string http_url =
      "http://" + srv.host + ":" + std::to_string(srv.http_port) + "/serverinfo";
  curl_easy_setopt(curl, CURLOPT_URL, http_url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &xml);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  CURLcode rc1 = curl_easy_perform(curl);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  if (rc1 != CURLE_OK) return false;

  std::string hostname = ExtractXmlTag(xml, "hostname");
  std::string uuid = ExtractXmlTag(xml, "uniqueid");
  if (hostname.empty() || uuid.empty()) return false;

  // 2. HTTPS peer certificate capture via CURLOPT_CERTINFO (public server TLS cert only)
  std::string srvcert_pem;
  curl = curl_easy_init();
  if (!curl) return false;
  hdrs = curl_slist_append(nullptr, "Connection: close");
  std::string https_url =
      "https://" + srv.host + ":" + std::to_string(srv.https_port) + "/serverinfo";
  std::string discard;
  curl_easy_setopt(curl, CURLOPT_URL, https_url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &discard);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
  curl_easy_setopt(curl, CURLOPT_CERTINFO, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_perform(curl);

  struct curl_certinfo* ci = nullptr;
  if (curl_easy_getinfo(curl, CURLINFO_CERTINFO, &ci) == CURLE_OK && ci && ci->num_of_certs > 0) {
    for (struct curl_slist* s = ci->certinfo[0]; s != nullptr; s = s->next) {
      if (s->data && std::strncmp(s->data, "Cert:", 5) == 0) {
        srvcert_pem = s->data + 5;
        break;
      }
    }
  }
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);

  if (srvcert_pem.empty()) return false;

  out->hostname = hostname;
  out->uuid = uuid;
  out->srvcert_pem = srvcert_pem;

  try {
    fs::create_directories(cache_dir);
    root[cache_key] = {
        {"hostname", hostname},
        {"uuid", uuid},
        {"srvcert", srvcert_pem},
    };
    std::ofstream cf(kQtHostsCachePath, std::ios::trunc);
    if (cf) cf << root.dump(2);
  } catch (...) {
  }
  return true;
}

bool PrepareMoonlightQtEnv(const StreamLaunchParams& params, std::string* out_error) {
  const std::string key_dir = params.key_dir.empty() ? "/storage/.cache/moonlight" : params.key_dir;
  std::string cert_pem = ReadWholeFile(key_dir + "/client.pem");
  std::string key_pem = ReadWholeFile(key_dir + "/key.pem");
  std::string uid = TrimWhitespace(ReadWholeFile(key_dir + "/uniqueid.dat"));
  if (cert_pem.empty() || key_pem.empty() || uid.empty()) {
    if (out_error) *out_error = "Missing Moonlight pairing certs in " + key_dir;
    return false;
  }

  QtHostIdentity host_id;
  if (!FetchAndCacheQtHostIdentity(params.server, &host_id)) {
    if (out_error) {
      *out_error = "Could not query server TLS identity at " + params.server.host + ":" +
                   std::to_string(params.server.https_port);
    }
    return false;
  }

  std::error_code ec;
  const std::string cfg_dir = "/run/kk-game-box/mlqt-xdg/Moonlight Game Streaming Project";
  const std::string cache_dir =
      "/run/kk-game-box/mlqt-cache/Moonlight Game Streaming Project/Moonlight";
  const std::string home_dir = "/run/kk-game-box/mlqt-home";
  fs::create_directories(cfg_dir, ec);
  fs::create_directories(cache_dir, ec);
  fs::create_directories(home_dir, ec);

  const std::string conf_path = cfg_dir + "/Moonlight.conf";
  {
    std::ofstream cf(conf_path, std::ios::trunc);
    if (!cf) {
      if (out_error) *out_error = "Failed to write " + conf_path;
      return false;
    }
    cf << "[General]\n"
       << "certificate=" << QtIniByteArray(cert_pem) << "\n"
       << "key=" << QtIniByteArray(key_pem) << "\n"
       << "uniqueid=" << uid << "\n"
       << "defaultver=2\n"
       << "gamepadmouse=false\n"
       << "confwarnings=false\n"
       << "mdns=false\n"
       << "richpresence=false\n"
       << "detectnetblocking=false\n\n"
       << "[hosts]\n"
       << "1\\hostname=" << host_id.hostname << "\n"
       << "1\\manualaddress=" << params.server.host << "\n"
       << "1\\manualport=" << params.server.http_port << "\n"
       << "1\\srvcert=" << QtIniByteArray(host_id.srvcert_pem) << "\n"
       << "1\\uuid=" << host_id.uuid << "\n"
       << "size=1\n";
  }
  chmod(conf_path.c_str(), 0600);

  // Stage OS gamecontrollerdb.txt read-only into moonlight-qt's cache dir so
  // MappingManager uses OS positional mappings instead of its embedded DB
  // (which swaps A/B on RetroGame Joypad) and MappingFetcher cannot overwrite it.
  std::string mapping_src = params.mapping_path;
  if (mapping_src.empty() || !fs::exists(mapping_src, ec)) {
    for (const char* fallback : {"/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt",
                                 "/usr/config/SDL-GameControllerDB/gamecontrollerdb.txt"}) {
      if (fs::exists(fallback, ec)) {
        mapping_src = fallback;
        break;
      }
    }
  }
  if (!mapping_src.empty() && fs::exists(mapping_src, ec)) {
    const std::string dst = cache_dir + "/gamecontrollerdb.txt";
    chmod(dst.c_str(), 0644);
    fs::remove(dst, ec);
    fs::copy_file(mapping_src, dst, fs::copy_options::overwrite_existing, ec);
    if (!ec) chmod(dst.c_str(), 0444);
  }
  return true;
}

void SpawnDetached(const std::vector<std::string>& args) {
  pid_t pid = fork();
  if (pid != 0) {
    if (pid > 0) {
      int st = 0;
      waitpid(pid, &st, 0);
    }
    return;
  }
  // Double-fork so child is reparented to init (no zombies)
  pid_t pid2 = fork();
  if (pid2 != 0) _exit(0);

  int devnull = open("/dev/null", O_RDWR);
  if (devnull >= 0) {
    dup2(devnull, STDIN_FILENO);
    dup2(devnull, STDOUT_FILENO);
    dup2(devnull, STDERR_FILENO);
    close(devnull);
  }
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  execvp(argv[0], argv.data());
  _exit(127);
}

std::string RunQuickCapture(const char* cmd) {
  std::array<char, 256> buf{};
  std::string out;
  FILE* p = popen(cmd, "r");
  if (!p) return out;
  while (fgets(buf.data(), static_cast<int>(buf.size()), p) != nullptr) out += buf.data();
  pclose(p);
  return out;
}

}  // namespace

StreamRunner::~StreamRunner() {
  StopActive();
}

bool StreamRunner::Start(const StreamLaunchParams& params, std::string* out_error) {
  StopActive();
  if (!fs::exists(params.moonlight_bin)) {
    if (out_error) *out_error = "moonlight binary not found: " + params.moonlight_bin;
    return false;
  }

  const bool enable_sops = params.sops || (params.width == 640 && params.height == 480);
  const bool use_qt = IsMoonlightQtBinary(params.moonlight_bin);

  std::vector<std::string> args;
  if (use_qt) {
    if (!PrepareMoonlightQtEnv(params, out_error)) {
      return false;
    }
    args.push_back(params.moonlight_bin);
    args.push_back("stream");
    args.push_back("--resolution");
    args.push_back(std::to_string(params.width) + "x" + std::to_string(params.height));
    args.push_back("--fps");
    args.push_back(std::to_string(params.fps));
    args.push_back("--bitrate");
    args.push_back(std::to_string(params.bitrate_kbps));
    args.push_back("--video-codec");
    args.push_back(MapCodecToQtFlag(params.codec));
    args.push_back("--video-decoder");
    args.push_back("auto");
    args.push_back("--display-mode");
    args.push_back("fullscreen");
    args.push_back("--no-background-gamepad");
    args.push_back(params.quit_app_after ? "--quit-after" : "--no-quit-after");
    args.push_back(enable_sops ? "--game-optimization" : "--no-game-optimization");
    args.push_back(params.show_stats_hud ? "--performance-overlay" : "--no-performance-overlay");
    args.push_back(params.server.host + ":" + std::to_string(params.server.http_port));
    args.push_back(params.game.title);
  } else {
    // Write isolated runtime moonlight.conf so /storage/.config/moonlight/moonlight.conf's
    // `quitappafter = true` NEVER kills the remote game on disconnect, Apply & Resume, or Sleep!
    std::string run_conf = "/run/kk-game-box/moonlight-run.conf";
    try {
      fs::create_directories("/run/kk-game-box");
      std::ofstream cf(run_conf, std::ios::trunc);
      if (cf) {
        cf << "width = " << params.width << "\n"
           << "height = " << params.height << "\n"
           << "fps = " << params.fps << "\n"
           << "bitrate = " << params.bitrate_kbps << "\n"
           << "codec = " << (params.codec.empty() ? "h264" : params.codec) << "\n"
           << "sops = " << (enable_sops ? "true" : "false") << "\n"
           << "quitappafter = " << (params.quit_app_after ? "true" : "false") << "\n"
           << "platform = sdl\n"
           << "remote = auto\n";
        if (!params.key_dir.empty()) cf << "keydir = " << params.key_dir << "\n";
        if (!params.mapping_path.empty() && fs::exists(params.mapping_path)) {
          cf << "mapping = " << params.mapping_path << "\n";
        }
      }
    } catch (...) {
      run_conf.clear();
    }

    args.push_back(params.moonlight_bin);
    args.push_back("stream");
    if (!run_conf.empty()) {
      args.push_back("-config");
      args.push_back(run_conf);
    }
    args.push_back("-width");
    args.push_back(std::to_string(params.width));
    args.push_back("-height");
    args.push_back(std::to_string(params.height));
    args.push_back("-fps");
    args.push_back(std::to_string(params.fps));
    args.push_back("-bitrate");
    args.push_back(std::to_string(params.bitrate_kbps));
    if (!params.codec.empty()) {
      args.push_back("-codec");
      args.push_back(params.codec);
    }
    if (!enable_sops) {
      args.push_back("-nosops");
    }
    if (!params.key_dir.empty()) {
      args.push_back("-keydir");
      args.push_back(params.key_dir);
    }
    if (!params.mapping_path.empty() && fs::exists(params.mapping_path)) {
      args.push_back("-mapping");
      args.push_back(params.mapping_path);
    }
    if (params.quit_app_after) {
      args.push_back("-quitappafter");
    }
    args.push_back("-nomouseemulation");
    args.push_back("-app");
    args.push_back(params.game.title);
    args.push_back("-port");
    args.push_back(std::to_string(params.server.http_port));
    args.push_back(params.server.host);
  }

  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    if (out_error) *out_error = "Failed to fork moonlight process";
    return false;
  }
  if (pid == 0) {
    std::error_code ec;
    if (use_qt) {
      setenv("XDG_CONFIG_HOME", "/run/kk-game-box/mlqt-xdg", 1);
      setenv("XDG_CACHE_HOME", "/run/kk-game-box/mlqt-cache", 1);
      setenv("HOME", "/run/kk-game-box/mlqt-home", 1);
      setenv("QT_QPA_PLATFORM", "offscreen", 1);
      if (!params.mapping_path.empty() && fs::exists(params.mapping_path, ec)) {
        setenv("SDL_GAMECONTROLLERCONFIG_FILE", params.mapping_path.c_str(), 1);
      }
    } else {
      // Isolate HOME/XDG_CONFIG_HOME from /storage/.config/moonlight/moonlight.conf
      // because moonlight-embedded's parser ignores `quitappafter = false` once any
      // default config sets `quitappafter = true`! (keydir & mapping are passed explicitly)
      fs::create_directories("/run/kk-game-box/empty-xdg", ec);
      setenv("XDG_CONFIG_HOME", "/run/kk-game-box/empty-xdg", 1);
      setenv("HOME", "/run/kk-game-box/empty-xdg", 1);
    }

    int logfd = open("/tmp/moonlight-stream.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (logfd >= 0) {
      dup2(logfd, STDOUT_FILENO);
      dup2(logfd, STDERR_FILENO);
      close(logfd);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }

  active_pid_ = pid;
  last_params_ = params;
  return true;
}

bool StreamRunner::PollRunning(int* out_exit_code) {
  if (active_pid_ <= 0) return false;
  int status = 0;
  pid_t r = waitpid(active_pid_, &status, WNOHANG);
  if (r == 0) return true;
  active_pid_ = -1;
  int code = -1;
  if (WIFEXITED(status)) code = WEXITSTATUS(status);
  else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
  if (out_exit_code) *out_exit_code = code;

  // Self-heal cached moonlight-qt host TLS certs if the server regenerated its cert.
  if (code != 0) {
    std::string log = ReadWholeFile("/tmp/moonlight-stream.log");
    if (log.find("has not been paired") != std::string::npos ||
        log.find("SSL") != std::string::npos ||
        log.find("certificate") != std::string::npos) {
      std::error_code ec;
      fs::remove(kQtHostsCachePath, ec);
    }
  }
  return false;
}

void StreamRunner::StopActive() {
  if (active_pid_ <= 0) return;
  kill(active_pid_, SIGTERM);
  for (int i = 0; i < 50; ++i) {
    int st = 0;
    if (waitpid(active_pid_, &st, WNOHANG) == active_pid_) {
      active_pid_ = -1;
      return;
    }
    usleep(50000);
  }
  kill(active_pid_, SIGKILL);
  int st = 0;
  waitpid(active_pid_, &st, 0);
  active_pid_ = -1;
}

bool StreamRunner::HasLocalClientCerts(const std::string& key_dir) {
  std::string kd = key_dir.empty() ? "/storage/.cache/moonlight" : key_dir;
  std::error_code ec;
  return fs::exists(kd + "/client.pem", ec) && fs::exists(kd + "/key.pem", ec) &&
         fs::exists(kd + "/uniqueid.dat", ec);
}

bool StreamRunner::PairWithServer(
    const ServerConfig& server,
    const std::string& key_dir,
    const std::string& moonlight_bin,
    const std::function<bool(const std::string& pin, std::string* out_err)>& on_pin_ready,
    std::string* out_error) {
  if (moonlight_bin.empty() || !fs::exists(moonlight_bin)) {
    if (out_error) *out_error = "moonlight binary not found: " + moonlight_bin;
    return false;
  }
  if (server.host.empty()) {
    if (out_error) *out_error = "Missing server host for pairing";
    return false;
  }

  const std::string kd = key_dir.empty() ? "/storage/.cache/moonlight" : key_dir;
  std::error_code ec;
  fs::create_directories(kd, ec);
  chmod(kd.c_str(), 0700);

  const bool use_qt = IsMoonlightQtBinary(moonlight_bin);
  const std::string desired_pin = GenerateFourDigitPin();
  const std::string pair_xdg = "/run/kk-game-box/mlqt-pair-xdg";
  const std::string pair_cache = "/run/kk-game-box/mlqt-pair-cache";
  const std::string pair_home = "/run/kk-game-box/mlqt-pair-home";
  const std::string qt_conf_dir = pair_xdg + "/Moonlight Game Streaming Project";
  const std::string qt_conf_path = qt_conf_dir + "/Moonlight.conf";

  std::vector<std::string> args;
  if (use_qt) {
    fs::remove_all(pair_xdg, ec);
    fs::create_directories(qt_conf_dir, ec);
    fs::create_directories(pair_cache, ec);
    fs::create_directories(pair_home, ec);

    // If handheld already has a TLS identity in key_dir, pre-seed it so all hosts share one cert!
    if (HasLocalClientCerts(kd)) {
      std::string cert_pem = ReadWholeFile(kd + "/client.pem");
      std::string key_pem = ReadWholeFile(kd + "/key.pem");
      std::string uid = TrimWhitespace(ReadWholeFile(kd + "/uniqueid.dat"));
      if (!cert_pem.empty() && !key_pem.empty() && !uid.empty()) {
        std::ofstream cf(qt_conf_path, std::ios::trunc);
        if (cf) {
          cf << "[General]\n"
             << "certificate=" << QtIniByteArray(cert_pem) << "\n"
             << "key=" << QtIniByteArray(key_pem) << "\n"
             << "uniqueid=" << uid << "\n"
             << "defaultver=2\n";
        }
        chmod(qt_conf_path.c_str(), 0600);
      }
    }

    args.push_back(moonlight_bin);
    args.push_back("pair");
    args.push_back("--pin");
    args.push_back(desired_pin);
    args.push_back(server.host + ":" + std::to_string(server.http_port));
  } else {
    args.push_back(moonlight_bin);
    args.push_back("pair");
    args.push_back("-keydir");
    args.push_back(kd);
    args.push_back("-port");
    args.push_back(std::to_string(server.http_port));
    args.push_back(server.host);
  }

  int pfd[2];
  if (pipe(pfd) != 0) {
    if (out_error) *out_error = "Failed to create pairing pipe";
    return false;
  }

  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    close(pfd[0]);
    close(pfd[1]);
    if (out_error) *out_error = "Failed to fork moonlight pair";
    return false;
  }
  if (pid == 0) {
    close(pfd[0]);
    dup2(pfd[1], STDOUT_FILENO);
    dup2(pfd[1], STDERR_FILENO);
    close(pfd[1]);
    if (use_qt) {
      setenv("XDG_CONFIG_HOME", pair_xdg.c_str(), 1);
      setenv("XDG_CACHE_HOME", pair_cache.c_str(), 1);
      setenv("HOME", pair_home.c_str(), 1);
      setenv("QT_QPA_PLATFORM", "offscreen", 1);
    } else {
      fs::create_directories("/run/kk-game-box/empty-xdg", ec);
      setenv("XDG_CONFIG_HOME", "/run/kk-game-box/empty-xdg", 1);
      setenv("HOME", "/run/kk-game-box/empty-xdg", 1);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }

  close(pfd[1]);
  int flags = fcntl(pfd[0], F_GETFL, 0);
  if (flags >= 0) fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

  std::string output;
  bool pin_submitted = false;
  bool pin_ok = false;
  std::string pin_err;
  bool child_exited = false;
  int child_status = 0;

  auto start_tp = std::chrono::steady_clock::now();
  auto deadline = start_tp + std::chrono::seconds(28);
  bool had_existing_certs = HasLocalClientCerts(kd);

  while (!child_exited) {
    struct pollfd p {
      pfd[0], POLLIN, 0
    };
    int pr = poll(&p, 1, 200);
    if (pr > 0 && (p.revents & (POLLIN | POLLHUP))) {
      char buf[512];
      ssize_t n;
      while ((n = read(pfd[0], buf, sizeof(buf))) > 0) {
        output.append(buf, static_cast<size_t>(n));
        if (output.size() > 32768) output.erase(0, output.size() - 16384);
      }
    }

    pid_t wr = waitpid(pid, &child_status, WNOHANG);
    if (wr == pid) {
      child_exited = true;
    }

    auto now_tp = std::chrono::steady_clock::now();
    if (!pin_submitted && !child_exited) {
      std::string pin_to_send;
      std::string low = output;
      std::transform(low.begin(), low.end(), low.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      bool prompt_seen = (low.find("enter") != std::string::npos && low.find("pin") != std::string::npos) ||
                         (low.find("please enter") != std::string::npos);

      if (use_qt) {
        // Wait until moonlight-qt announces the PIN prompt (or fallback after cert generation settles)
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - start_tp).count();
        int fallback_ms = had_existing_certs ? 1800 : 4800;
        if (prompt_seen || elapsed_ms >= fallback_ms) {
          pin_to_send = desired_pin;
        }
      } else {
        pin_to_send = ExtractFourDigitPinFromOutput(output);
      }

      if (!pin_to_send.empty()) {
        pin_submitted = true;
        // Brief settle so host registers stage-1 pairing before receiving POST /api/pin
        usleep(250000);
        if (on_pin_ready) {
          pin_ok = on_pin_ready(pin_to_send, &pin_err);
        }
        if (!pin_ok) {
          // Stop waiting early if server rejected the PIN submission
          kill(pid, SIGTERM);
        }
      }
    }

    if (!child_exited && now_tp >= deadline) {
      kill(pid, SIGTERM);
      usleep(200000);
      if (waitpid(pid, &child_status, WNOHANG) != pid) {
        kill(pid, SIGKILL);
        waitpid(pid, &child_status, 0);
      }
      child_exited = true;
      if (out_error) *out_error = "Moonlight pairing timed out";
      close(pfd[0]);
      return false;
    }
  }

  // Drain any trailing output
  {
    char buf[512];
    ssize_t n;
    while ((n = read(pfd[0], buf, sizeof(buf))) > 0) {
      output.append(buf, static_cast<size_t>(n));
    }
  }
  close(pfd[0]);

  int exit_code = (WIFEXITED(child_status)) ? WEXITSTATUS(child_status) : -1;
  bool already_paired = (output.find("already paired") != std::string::npos ||
                         output.find("Already paired") != std::string::npos);

  if (exit_code == 0 || already_paired) {
    if (use_qt && !HasLocalClientCerts(kd)) {
      if (!ExtractCertsFromQtConf(qt_conf_path, kd)) {
        if (out_error) *out_error = "Paired, but failed to persist client certificates";
        return false;
      }
    }
    // Clear cached host certs so next launch fetches fresh TLS cert for this host
    fs::remove(kQtHostsCachePath, ec);
    return true;
  }

  if (out_error) {
    if (!pin_err.empty()) {
      *out_error = pin_err;
    } else if (!output.empty()) {
      std::string tail = TrimWhitespace(output);
      if (tail.size() > 180) tail = tail.substr(tail.size() - 180);
      *out_error = "Pairing failed: " + tail;
    } else {
      *out_error = "Moonlight pair exited with code " + std::to_string(exit_code);
    }
  }
  return false;
}

void StreamRunner::ShowLaunchOsdToast(bool has_f_button, const std::string& app_title) {
  std::string body = has_f_button
                         ? "Press [F] for Game Menu"
                         : "Hold SELECT + START for Game Menu";
  // Ensure sleek dark-glass + gold mako theme (replaces ROCKNIX's giant 30pt monospace box)
  if (fs::exists("/usr/bin/mako-notify")) {
    try {
      fs::create_directories("/storage/.config/mako");
      const std::string cfg_path = "/storage/.config/mako/config";
      const std::string desired =
          "# KK Game Box sleek dark-glass OSD theme\n"
          "max-visible=1\n"
          "layer=overlay\n"
          "format=<b>%s</b>\n"
          "font=Sans Bold 18\n"
          "text-color=#F8FAFC\n"
          "text-alignment=center\n"
          "background-color=#111722F0\n"
          "border-color=#F5A623\n"
          "border-size=2\n"
          "border-radius=14\n"
          "padding=14,22\n"
          "margin=24\n"
          "ignore-timeout=1\n"
          "default-timeout=4000\n"
          "anchor=bottom-center\n"
          "width=520\n";
      std::string existing;
      {
        std::ifstream in(cfg_path);
        if (in) {
          std::ostringstream ss;
          ss << in.rdbuf();
          existing = ss.str();
        }
      }
      if (existing != desired) {
        std::ofstream out(cfg_path, std::ios::trunc);
        if (out) out << desired;
        if (fs::exists("/usr/bin/makoctl")) {
          SpawnDetached({"/usr/bin/makoctl", "reload"});
          usleep(120000);
        }
      }
    } catch (...) {
    }

    if (!std::getenv("DBUS_SESSION_BUS_ADDRESS")) {
      setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/var/run/0-runtime-dir/bus", 0);
    }
    SpawnDetached({"/usr/bin/mako-notify", body});
  } else if (fs::exists("/usr/bin/notify-send")) {
    SpawnDetached({"/usr/bin/notify-send", "-t", "4000",
                   app_title.empty() ? "KK Game Box" : app_title, body});
  }
}

int StreamRunner::ReadBrightnessPct() {
  const char* base = "/sys/class/backlight";
  if (fs::exists(base)) {
    try {
      for (const auto& entry : fs::directory_iterator(base)) {
        std::ifstream fcur(entry.path() / "brightness");
        std::ifstream fmax(entry.path() / "max_brightness");
        int cur = 0, mx = 0;
        if (fcur >> cur && fmax >> mx && mx > 0) {
          return std::clamp(cur * 100 / mx, 5, 100);
        }
      }
    } catch (...) {
    }
  }
  return 75;
}

void StreamRunner::SetBrightnessPct(int pct) {
  pct = std::clamp(pct, 10, 100);
  if (fs::exists("/usr/bin/brightness")) {
    SpawnDetached({"/usr/bin/brightness", "set", std::to_string(pct)});
    return;
  }
  const char* base = "/sys/class/backlight";
  if (fs::exists(base)) {
    try {
      for (const auto& entry : fs::directory_iterator(base)) {
        std::ifstream fmax(entry.path() / "max_brightness");
        int mx = 0;
        if (fmax >> mx && mx > 0) {
          std::ofstream fcur(entry.path() / "brightness");
          if (fcur) fcur << (mx * pct / 100);
          return;
        }
      }
    } catch (...) {
    }
  }
}

int StreamRunner::ReadVolumePct() {
  std::string out = RunQuickCapture("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null");
  // Format: "Volume: 0.72"
  auto pos = out.find(':');
  if (pos != std::string::npos) {
    try {
      float v = std::stof(out.substr(pos + 1));
      return std::clamp(static_cast<int>(v * 100.0f + 0.5f), 0, 100);
    } catch (...) {
    }
  }
  return 70;
}

void StreamRunner::SetVolumePct(int pct) {
  pct = std::clamp(pct, 0, 100);
  if (fs::exists("/usr/bin/volume")) {
    SpawnDetached({"/usr/bin/volume", std::to_string(pct)});
  } else if (fs::exists("/usr/bin/wpctl")) {
    SpawnDetached({"/usr/bin/wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@",
                   std::to_string(pct) + "%"});
  } else if (fs::exists("/usr/bin/amixer")) {
    SpawnDetached({"/usr/bin/amixer", "-q", "sset", "Master", std::to_string(pct) + "%"});
  }
}

void StreamRunner::TriggerSystemSleep() {
  SpawnDetached({"/usr/bin/systemctl", "suspend"});
}

void StreamRunner::TriggerSystemReboot() {
  SpawnDetached({"/usr/bin/systemctl", "reboot"});
}

void StreamRunner::TriggerSystemPowerOff() {
  SpawnDetached({"/usr/bin/systemctl", "poweroff"});
}

}  // namespace kk
