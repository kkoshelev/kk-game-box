#include "sync_client.h"
#include "config.h"
#include "stream_runner.h"
#include "wifi_manager.h"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <curl/curl.h>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

constexpr int64_t kLocalTelemetryIntervalSecs = 15;
constexpr int64_t kStreamingPollIntervalSecs = 60;

size_t CurlWriteToString(void* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* s = static_cast<std::string*>(userdata);
  size_t total = size * nmemb;
  if (s->size() + total > 16 * 1024 * 1024) return 0;  // 16 MB safety cap
  s->append(static_cast<char*>(ptr), total);
  return total;
}

size_t CurlCaptureEtag(char* buffer, size_t size, size_t nitems, void* userdata) {
  auto* out_etag = static_cast<std::string*>(userdata);
  size_t total = size * nitems;
  if (!out_etag) return total;
  std::string line(buffer, total);
  std::string low = line;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (low.rfind("etag:", 0) == 0) {
    std::string val = line.substr(5);
    while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
    while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ')) {
      val.pop_back();
    }
    if (!val.empty()) *out_etag = val;
  }
  return total;
}

std::string TrimTrailingSlash(std::string s) {
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

std::string NormalizeBaseUrl(std::string url) {
  while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) url.erase(url.begin());
  while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back()))) url.pop_back();
  if (url.empty()) return "";
  if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
    url = "https://" + url;
  }
  return TrimTrailingSlash(url);
}

std::string UrlEncodeSegment(const std::string& s) {
  static const char* kHex = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 2);
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

// Parses Google AIP-193 error envelope: {"error":{"code":401,"status":"UNAUTHENTICATED","message":"..."}}
void ParseAipError(long http_code, const std::string& body,
                   std::string* out_status, std::string* out_message) {
  std::string status;
  std::string msg;
  try {
    auto j = json::parse(body);
    if (j.contains("error") && j["error"].is_object()) {
      status = j["error"].value("status", "");
      msg = j["error"].value("message", "");
    } else if (j.contains("error") && j["error"].is_string()) {
      msg = j["error"].get<std::string>();
    } else if (j.contains("message") && j["message"].is_string()) {
      msg = j["message"].get<std::string>();
    }
  } catch (...) {
  }
  if (status.empty()) {
    if (http_code == 400) status = "INVALID_ARGUMENT";
    else if (http_code == 401) status = "UNAUTHENTICATED";
    else if (http_code == 403) status = "PERMISSION_DENIED";
    else if (http_code == 404 || http_code == 410) status = "NOT_FOUND";
    else if (http_code == 409) status = "FAILED_PRECONDITION";
    else if (http_code == 429) status = "RESOURCE_EXHAUSTED";
    else if (http_code == 502 || http_code == 503) status = "UNAVAILABLE";
    else if (http_code >= 500) status = "INTERNAL";
  }
  if (out_status) *out_status = status;
  if (out_message) *out_message = msg;
}

std::string RandomUuid() {
  static thread_local std::mt19937_64 rng{std::random_device{}()};
  std::uniform_int_distribution<uint64_t> dist;
  uint64_t a = dist(rng);
  uint64_t b = dist(rng);
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                static_cast<uint32_t>(a >> 32),
                static_cast<uint16_t>((a >> 16) & 0xFFFF),
                static_cast<uint16_t>((a & 0x0FFF) | 0x4000),
                static_cast<uint16_t>(((b >> 48) & 0x3FFF) | 0x8000),
                static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL));
  return std::string(buf);
}

std::string XmlUnescape(std::string s) {
  auto replace_all = [&](const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
      s.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  replace_all("&amp;", "&");
  replace_all("&lt;", "<");
  replace_all("&gt;", ">");
  replace_all("&quot;", "\"");
  replace_all("&apos;", "'");
  replace_all("&#39;", "'");
  return s;
}

std::string ExtractXmlTag(const std::string& xml, const std::string& tag, size_t start = 0) {
  std::string open = "<" + tag + ">";
  std::string close = "</" + tag + ">";
  auto p1 = xml.find(open, start);
  if (p1 == std::string::npos) return "";
  p1 += open.size();
  auto p2 = xml.find(close, p1);
  if (p2 == std::string::npos) return "";
  return XmlUnescape(xml.substr(p1, p2 - p1));
}

bool IsInternalApp(const std::string& title) {
  std::string low = title;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return low == "desktop" || low == "remote input" || low == "remote monitor" ||
         low.find("virtual display") != std::string::npos;
}

bool SendWolMagicPacket(const std::string& mac_str) {
  unsigned int b[6] = {};
  if (std::sscanf(mac_str.c_str(), "%x:%x:%x:%x:%x:%x",
                  &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6 &&
      std::sscanf(mac_str.c_str(), "%x-%x-%x-%x-%x-%x",
                  &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
    return false;
  }
  uint8_t pkt[102];
  for (int i = 0; i < 6; ++i) pkt[i] = 0xFF;
  for (int i = 0; i < 16; ++i) {
    for (int j = 0; j < 6; ++j) pkt[6 + i * 6 + j] = static_cast<uint8_t>(b[j] & 0xFF);
  }
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return false;
  int yes = 1;
  setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(9);
  addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  ssize_t sent = sendto(fd, pkt, sizeof(pkt), 0, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  close(fd);
  return sent == static_cast<ssize_t>(sizeof(pkt));
}

uint64_t Fnv1a64(const std::string& s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

ServerRuntimeState ParseStreamingServerJson(const json& sj) {
  ServerRuntimeState st;
  st.id = sj.value("serverId", sj.value("id", ""));
  st.state = sj.value("state", "OFFLINE");
  std::string up = st.state;
  std::transform(up.begin(), up.end(), up.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  st.state = up;

  st.running = (up == "READY" || up == "BUSY" || up == "PAUSED" || up == "BOOTING");
  st.ready = (up == "READY" || up == "BUSY" || up == "PAUSED");
  st.reachable = st.ready;
  st.wake_elapsed_secs = sj.value("wakeElapsedSecs", 0);
  st.active_sessions = sj.value("activeSessions", 0);
  st.paused_app = sj.value("pausedApp", false) || (up == "PAUSED");
  st.busy = (up == "BUSY") || (st.active_sessions > 0);
  st.paused_secs = sj.value("pausedSecs", 0);
  st.pause_timeout_secs = sj.value("pauseTimeoutSecs", 300);

  if (sj.contains("runningApp") && sj["runningApp"].is_object()) {
    const auto& ra = sj["runningApp"];
    st.current_game_id = ra.value("appId", "");
    st.active_app_name = ra.value("title", "");
  }
  if (sj.contains("capabilities") && sj["capabilities"].is_object()) {
    const auto& cap = sj["capabilities"];
    st.can_wake = cap.value("canWake", true);
    st.can_close_app = cap.value("canCloseApp", false);
  }
  return st;
}

}  // namespace

SyncClient::SyncClient(const AppConfig& cfg, bool demo_mode, const std::string& demo_covers_dir)
    : cfg_(cfg),
      demo_mode_(demo_mode),
      streaming_tab_mode_(static_cast<int>(cfg.streaming_tab_mode)) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  unique_id_ = LoadUniqueId(cfg);

  if (demo_mode_) {
    PopulateDemoSnapshot();
    if (!demo_covers_dir.empty()) {
      std::lock_guard<std::mutex> lk(snap_mu_);
      const std::vector<std::pair<std::string, std::string>> map = {
          {"Neon Drift", "neon_drift.png"},
          {"Starfall Odyssey", "starfall.png"},
          {"Iron Crown", "iron_crown.png"},
          {"Crimson Horizon", "crimson_horizon.png"},
      };
      for (auto& g : snapshot_.games) {
        for (const auto& kv : map) {
          if (g.title == kv.first) {
            std::string p = demo_covers_dir + "/" + kv.second;
            if (fs::exists(p)) g.cover_path = p;
          }
        }
      }
    }
  } else {
    LoadCachedCatalog();
  }
}

SyncClient::~SyncClient() {
  Stop();
  curl_global_cleanup();
}

AppConfig SyncClient::CopyConfig() const {
  std::lock_guard<std::mutex> lk(cfg_mu_);
  return cfg_;
}

void SyncClient::UpdateConfig(const AppConfig& cfg) {
  {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    cfg_ = cfg;
    unique_id_ = LoadUniqueId(cfg);
  }
  streaming_tab_mode_.store(static_cast<int>(cfg.streaming_tab_mode));
  token_revoked_latch_.store(false);
  streaming_forbidden_latch_.store(!cfg.scope_streaming);

  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    streaming_apps_etag_.clear();
    applist_backoff_.clear();
    autopair_backoff_until_.clear();
    last_streaming_sync_epoch_ = 0;
  }

  {
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.host.token_revoked = false;
    snapshot_.host.auth_failed = false;
    snapshot_.host.streaming_forbidden = !cfg.scope_streaming;
    if (cfg.servers.empty() || !cfg.scope_streaming) {
      snapshot_.servers.clear();
      snapshot_.games.clear();
    }
    ++snapshot_.sync_seq;
  }

  if (!demo_mode_ && !cfg.servers.empty() && cfg.scope_streaming) {
    LoadCachedCatalog();
    if (streaming_tab_active_.load()) {
      TriggerRefresh(/*include_apps=*/true);
    }
  }
}

std::string SyncClient::LoadUniqueId(const AppConfig& cfg) const {
  std::ifstream f(cfg.moonlight_cert_dir + "/uniqueid.dat");
  if (!f) return "0123456789ABCDEF";
  std::string s;
  std::getline(f, s);
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
  return s.empty() ? "0123456789ABCDEF" : s;
}

std::string SyncClient::CertFingerprint(const AppConfig& cfg) const {
  std::ifstream f(cfg.moonlight_cert_dir + "/client.pem", std::ios::binary);
  if (!f) return "";
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string pem = ss.str();
  if (pem.empty()) return "";
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(Fnv1a64(pem)));
  return std::string(buf);
}

bool SyncClient::IsServerRecordedPaired(const AppConfig& cfg, const std::string& server_id) const {
  std::string fp = CertFingerprint(cfg);
  if (fp.empty()) return false;
  std::ifstream f(cfg.cache_dir + "/paired_servers.json");
  if (!f) return false;
  try {
    json j;
    f >> j;
    if (!j.is_object() || !j.contains(server_id) || !j[server_id].is_object()) return false;
    return j[server_id].value("certFp", "") == fp;
  } catch (...) {
    return false;
  }
}

void SyncClient::RecordServerPaired(const AppConfig& cfg, const std::string& server_id) const {
  std::string fp = CertFingerprint(cfg);
  if (fp.empty()) return;
  try {
    fs::create_directories(cfg.cache_dir);
    std::string path = cfg.cache_dir + "/paired_servers.json";
    json j = json::object();
    {
      std::ifstream in(path);
      if (in) {
        try {
          json parsed;
          in >> parsed;
          if (parsed.is_object()) j = std::move(parsed);
        } catch (...) {
        }
      }
    }
    j[server_id] = {
        {"certFp", fp},
        {"pairedAt", static_cast<int64_t>(std::time(nullptr))},
    };
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return;
      out << j.dump(2) << "\n";
    }
    fs::rename(tmp, path);
  } catch (...) {
  }
}

void SyncClient::InvalidateServerPairing(const std::string& server_id) {
  AppConfig cfg = CopyConfig();
  try {
    std::string path = cfg.cache_dir + "/paired_servers.json";
    json j = json::object();
    {
      std::ifstream in(path);
      if (in) {
        try {
          in >> j;
        } catch (...) {
        }
      }
    }
    if (j.is_object() && j.contains(server_id)) {
      j.erase(server_id);
      std::string tmp = path + ".tmp";
      {
        std::ofstream out(tmp, std::ios::trunc);
        if (out) out << j.dump(2) << "\n";
      }
      fs::rename(tmp, path);
    }
  } catch (...) {
  }
  std::lock_guard<std::mutex> lk(wake_mu_);
  autopair_backoff_until_.erase(server_id);
}

void SyncClient::Start() {
  if (demo_mode_ || running_.exchange(true)) return;
  worker_ = std::thread(&SyncClient::WorkerLoop, this);
}

void SyncClient::Stop() {
  if (!running_.exchange(false)) return;
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    refresh_requested_ = true;
  }
  wake_cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void SyncClient::SetPaused(bool paused) {
  if (demo_mode_) return;
  bool prev = paused_.exchange(paused);
  if (prev != paused) {
    std::fprintf(stderr, "[sync] background polling %s\n", paused ? "paused" : "resumed");
    std::fflush(stderr);
  }
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
  }
  wake_cv_.notify_all();
}

void SyncClient::SetStreamingTabMode(StreamingTabMode mode) {
  int prev = streaming_tab_mode_.exchange(static_cast<int>(mode));
  if (demo_mode_) return;
  if (prev != static_cast<int>(mode) && mode != StreamingTabMode::AlwaysHide &&
      streaming_tab_active_.load()) {
    TriggerRefresh(/*include_apps=*/true);
  }
}

void SyncClient::SetStreamingTabActive(bool active) {
  bool prev = streaming_tab_active_.exchange(active);
  if (demo_mode_ || prev == active) return;
  if (active) {
    int64_t now_epoch = static_cast<int64_t>(std::time(nullptr));
    bool due = false;
    int64_t age = -1;
    {
      std::lock_guard<std::mutex> lk(wake_mu_);
      if (last_streaming_sync_epoch_ == 0) {
        due = true;
      } else {
        age = now_epoch - last_streaming_sync_epoch_;
        due = (age >= kStreamingPollIntervalSecs);
      }
      if (due) tab_sync_requested_ = true;
    }
    std::fprintf(stderr, "[sync] streaming tab active (last_sync_age=%lds -> %s)\n",
                 static_cast<long>(age), due ? "sync" : "cached");
    std::fflush(stderr);
    if (due) wake_cv_.notify_all();
  } else {
    std::fprintf(stderr, "[sync] streaming tab inactive (server polling gated off)\n");
    std::fflush(stderr);
  }
}

void SyncClient::TriggerRefresh(bool include_apps) {
  if (demo_mode_) return;
  // Explicit user refresh clears revocation latch so a newly re-enabled token can recover
  token_revoked_latch_.store(false);
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    refresh_requested_ = true;
    if (include_apps) {
      refresh_apps_requested_ = true;
      autopair_backoff_until_.clear();
    }
  }
  wake_cv_.notify_all();
}

SystemSnapshot SyncClient::GetSnapshot() const {
  std::lock_guard<std::mutex> lk(snap_mu_);
  return snapshot_;
}

void SyncClient::PopulateDemoSnapshot() {
  std::lock_guard<std::mutex> lk(snap_mu_);
  snapshot_.host.state = "online";
  snapshot_.host.host_up = true;
  snapshot_.host.api_ok = true;
  snapshot_.host.device_tag = "handheld-demo";

  snapshot_.wifi.connected = true;
  snapshot_.wifi.ssid = "HomeWiFi-5G";
  snapshot_.wifi.signal_pct = 86;
  snapshot_.wifi.ip_addr = "192.168.1.42";
  snapshot_.wifi.saved_count = 3;

  snapshot_.wifi_networks = {
      {"HomeWiFi-5G", 88, true, true, true, true},
      {"CoffeeShop_Guest", 68, true, false, true, true},
      {"Phone Hotspot", 72, true, false, false, true},
      {"NeighborNet", 44, true, false, false, true},
  };

  snapshot_.battery.present = true;
  snapshot_.battery.capacity_pct = 84;
  snapshot_.battery.charging = false;

  snapshot_.local_rom_count = 148;

  ServerRuntimeState s1;
  s1.id = "pc1";
  s1.state = "READY";
  s1.running = true;
  s1.ready = true;
  s1.reachable = true;
  s1.busy = false;
  s1.active_sessions = 0;

  ServerRuntimeState s2;
  s2.id = "pc2";
  s2.state = "BUSY";
  s2.running = true;
  s2.ready = true;
  s2.reachable = true;
  s2.busy = true;
  s2.active_sessions = 1;
  s2.active_app_name = "Crimson Horizon";

  snapshot_.servers = {s1, s2};

  snapshot_.games = {
      {"pc1", "PC 1", "101", "Neon Drift", "", "", 0x22D3EE, true, false},
      {"pc1", "PC 1", "102", "Starfall Odyssey", "", "", 0x22D3EE, true, false},
      {"pc2", "PC 2", "201", "Iron Crown", "", "", 0x34D399, true, false},
      {"pc2", "PC 2", "202", "Crimson Horizon", "", "", 0x34D399, true, false},
      {"pc1", "PC 1", "103", "Aether Quest", "", "", 0x22D3EE, false, false},
      {"pc2", "PC 2", "203", "Shadow Keep", "", "", 0x34D399, true, false},
  };
}

void SyncClient::LoadCachedCatalog() {
  AppConfig cfg = CopyConfig();
  std::string path = cfg.cache_dir + "/catalog.json";
  std::ifstream f(path);
  if (!f) return;
  try {
    json j;
    f >> j;
    std::vector<GameEntry> loaded;
    if (j.contains("games") && j["games"].is_array()) {
      for (const auto& g : j["games"]) {
        GameEntry e;
        std::string def_id = cfg.servers.empty() ? "pc1" : cfg.servers[0].id;
        std::string def_lbl = cfg.servers.empty() ? "PC 1" : cfg.servers[0].label;
        e.server_id = g.value("server_id", def_id);
        e.server_label = g.value("server_label", def_lbl);
        e.app_id = g.value("app_id", "");
        e.title = g.value("title", "");
        e.cover_path = g.value("cover_path", "");
        e.cover_uri = g.value("cover_uri", "");
        e.accent_rgb = g.value("accent_rgb", 0x22D3EEu);
        e.is_hdr_supported = g.value("is_hdr_supported", false);
        e.cached_from_server = g.value("cached_from_server", false);
        if (!e.title.empty() && !e.app_id.empty()) {
          if (!e.cover_path.empty() && !fs::exists(e.cover_path)) e.cover_path.clear();
          loaded.push_back(std::move(e));
        }
      }
    }
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.games = std::move(loaded);
  } catch (...) {
  }
}

void SyncClient::SaveCachedCatalog(const std::vector<GameEntry>& games) const {
  AppConfig cfg = CopyConfig();
  try {
    fs::create_directories(cfg.cache_dir);
    json j;
    j["updated_at"] = static_cast<int64_t>(std::time(nullptr));
    json arr = json::array();
    for (const auto& g : games) {
      arr.push_back({
          {"server_id", g.server_id},
          {"server_label", g.server_label},
          {"app_id", g.app_id},
          {"title", g.title},
          {"cover_path", g.cover_path},
          {"cover_uri", g.cover_uri},
          {"accent_rgb", g.accent_rgb},
          {"is_hdr_supported", g.is_hdr_supported},
          {"cached_from_server", g.cached_from_server},
      });
    }
    j["games"] = arr;
    std::string path = cfg.cache_dir + "/catalog.json";
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return;
      out << j.dump(2) << "\n";
    }
    fs::rename(tmp, path);
  } catch (...) {
  }
}

bool SyncClient::HttpGet(const std::string& url,
                         std::string* out_body,
                         long* out_http_code,
                         const std::string& bearer_token,
                         bool use_client_cert,
                         int timeout_secs,
                         const std::string& if_none_match,
                         std::string* out_etag) const {
  CURL* curl = curl_easy_init();
  if (!curl) return false;

  out_body->clear();
  if (out_http_code) *out_http_code = 0;

  std::string captured_etag;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, out_body);
  if (out_etag) {
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, CurlCaptureEtag);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &captured_etag);
  }
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip");
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_secs);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, std::min(4, timeout_secs));
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  struct curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, "Connection: close");
  if (!bearer_token.empty()) {
    std::string auth = "Authorization: Bearer " + bearer_token;
    headers = curl_slist_append(headers, auth.c_str());
  }
  if (!if_none_match.empty()) {
    std::string inm = "If-None-Match: " + if_none_match;
    headers = curl_slist_append(headers, inm.c_str());
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

  if (use_client_cert) {
    AppConfig cfg = CopyConfig();
    std::string cert_path = cfg.moonlight_cert_dir + "/client.pem";
    std::string key_path = cfg.moonlight_cert_dir + "/key.pem";
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    if (fs::exists(cert_path) && fs::exists(key_path)) {
      curl_easy_setopt(curl, CURLOPT_SSLCERT, cert_path.c_str());
      curl_easy_setopt(curl, CURLOPT_SSLKEY, key_path.c_str());
    }
  }

  CURLcode res = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  if (out_http_code) *out_http_code = code;
  if (out_etag && !captured_etag.empty()) *out_etag = captured_etag;

  if (headers) curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return (res == CURLE_OK && ((code >= 200 && code < 300) || code == 304));
}

bool SyncClient::HttpPostRaw(const std::string& url,
                             std::string* out_body,
                             long* out_http_code,
                             const std::string& bearer_token,
                             int timeout_secs,
                             const std::string& json_body) {
  CURL* curl = curl_easy_init();
  if (!curl) return false;

  out_body->clear();
  if (out_http_code) *out_http_code = 0;

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_body.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(json_body.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, out_body);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_secs);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, std::min(5, timeout_secs));
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  struct curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, "Connection: close");
  headers = curl_slist_append(headers, "Accept: application/json");
  if (!json_body.empty()) {
    headers = curl_slist_append(headers, "Content-Type: application/json");
  }
  if (!bearer_token.empty()) {
    std::string auth = "Authorization: Bearer " + bearer_token;
    headers = curl_slist_append(headers, auth.c_str());
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

  CURLcode res = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  if (out_http_code) *out_http_code = code;

  if (headers) curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return (res == CURLE_OK && code >= 200 && code < 300);
}

bool SyncClient::HttpPost(const std::string& url,
                          std::string* out_body,
                          long* out_http_code,
                          const std::string& bearer_token,
                          int timeout_secs,
                          const std::string& json_body) const {
  return HttpPostRaw(url, out_body, out_http_code, bearer_token, timeout_secs, json_body);
}

HostWakeState SyncClient::PollWakeStatusSync(std::vector<ServerRuntimeState>* out_servers,
                                             bool fresh) {
  HostWakeState hs;
  if (demo_mode_) {
    std::lock_guard<std::mutex> lk(snap_mu_);
    if (out_servers) *out_servers = snapshot_.servers;
    return snapshot_.host;
  }

  AppConfig cfg = CopyConfig();
  if (cfg.wake_api_base.empty()) {
    // Direct Mode (no Companion API): probe each configured server directly via HTTP /serverinfo
    bool any_up = false;
    bool any_wol = false;
    if (out_servers) out_servers->clear();
    for (const auto& sc : cfg.servers) {
      ServerRuntimeState st;
      st.id = sc.id;
      if (!sc.mac.empty()) any_wol = true;
      if (FetchServerInfo(cfg, sc, &st)) {
        st.running = true;
        st.state = st.busy ? "BUSY" : "READY";
        any_up = true;
      } else {
        st.state = "OFFLINE";
      }
      if (out_servers) out_servers->push_back(std::move(st));
    }
    hs.api_ok = false;
    hs.host_up = any_up;
    hs.state = any_up ? "online" : (any_wol ? "offline" : "unknown");
    return hs;
  }

  if (cfg.wake_token.empty()) {
    hs.token_missing = true;
    hs.auth_failed = true;
    hs.aip_error_status = "UNAUTHENTICATED";
    hs.last_error = "No access token configured";
    return hs;
  }

  std::string body;
  long code = 0;
  std::string base = TrimTrailingSlash(cfg.wake_api_base);
  std::string url = base + "/api/streaming/servers" + (fresh ? "?fresh=true" : "");
  if (!HttpGet(url, &body, &code, cfg.wake_token, false, 6)) {
    hs.http_code = code;
    ParseAipError(code, body, &hs.aip_error_status, &hs.aip_error_message);
    if (code == 401 || hs.aip_error_status == "UNAUTHENTICATED") {
      hs.auth_failed = true;
      hs.token_revoked = true;
      token_revoked_latch_.store(true);
    } else if (code == 403 || hs.aip_error_status == "PERMISSION_DENIED") {
      hs.streaming_forbidden = true;
      streaming_forbidden_latch_.store(true);
      TriggerPolicySync();
    }
    hs.last_error = !hs.aip_error_message.empty()
                        ? hs.aip_error_message
                        : (code ? ("HTTP " + std::to_string(code)) : "Streaming API unreachable");
    return hs;
  }

  hs.http_code = code;
  token_revoked_latch_.store(false);
  streaming_forbidden_latch_.store(false);

  try {
    json j = json::parse(body);
    hs.api_ok = true;
    hs.device_tag = cfg.enrolled_device_name;

    std::vector<ServerRuntimeState> parsed;
    if (j.contains("servers") && j["servers"].is_array()) {
      for (const auto& sj : j["servers"]) {
        ServerRuntimeState st = ParseStreamingServerJson(sj);
        if (!st.id.empty()) parsed.push_back(std::move(st));
      }
    }

    bool any_ready = false;
    bool any_waking = false;
    bool any_shutting_down = false;
    bool any_offline = false;
    int max_wake_elapsed = 0;
    int max_pause_limit = 300;
    for (const auto& st : parsed) {
      if (st.ready) any_ready = true;
      if (st.state == "WAKING" || st.state == "BOOTING") any_waking = true;
      if (st.state == "SHUTTING_DOWN") any_shutting_down = true;
      if (st.state == "OFFLINE") any_offline = true;
      if (st.wake_elapsed_secs > max_wake_elapsed) max_wake_elapsed = st.wake_elapsed_secs;
      if (st.pause_timeout_secs > 0) max_pause_limit = st.pause_timeout_secs;
    }

    hs.waking_elapsed_secs = max_wake_elapsed;
    hs.pause_limit_secs = max_pause_limit;
    if (any_ready) {
      hs.state = "online";
      hs.host_up = true;
    } else if (any_waking) {
      hs.state = "waking";
      hs.host_up = false;
      hs.pending_wake = true;
    } else if (any_shutting_down) {
      hs.state = "shutting_down";
      hs.host_up = false;
    } else if (any_offline) {
      hs.state = "offline";
      hs.host_up = false;
    } else {
      hs.state = "unknown";
      hs.host_up = false;
    }

    if (out_servers) *out_servers = std::move(parsed);
  } catch (...) {
    hs.last_error = "Invalid streaming servers JSON";
  }
  return hs;
}

bool SyncClient::SendWakeRequest(std::string* out_message, const std::string& server_id) {
  AppConfig cfg = CopyConfig();
  if (demo_mode_) {
    if (out_message) {
      *out_message = "Wake packet sent (~" + std::to_string(cfg.wake_eta_secs) + "s boot time)";
    }
    return true;
  }
  if (cfg.wake_api_base.empty()) {
    // Direct Mode: send native LAN UDP Wake-on-LAN magic packet(s)
    bool any_sent = false;
    for (const auto& s : cfg.servers) {
      if (!server_id.empty() && s.id != server_id) continue;
      if (!s.mac.empty() && SendWolMagicPacket(s.mac)) any_sent = true;
    }
    if (any_sent) {
      if (out_message) *out_message = "Sent LAN Wake-on-LAN to " + cfg.host_label + "...";
      return true;
    }
    if (out_message) *out_message = "No MAC address or Companion API configured for wake";
    return false;
  }
  if (cfg.wake_token.empty()) {
    if (out_message) *out_message = "Console isn't authorized (missing access token)";
    return false;
  }

  std::string target_id = server_id;
  if (target_id.empty() && !cfg.servers.empty()) target_id = cfg.servers[0].id;
  if (target_id.empty()) {
    if (out_message) *out_message = "No streaming server configured to wake";
    return false;
  }

  std::string body;
  long code = 0;
  std::string url = TrimTrailingSlash(cfg.wake_api_base) + "/api/streaming/servers/" +
                    UrlEncodeSegment(target_id) + ":wake";
  if (!HttpPost(url, &body, &code, cfg.wake_token, 8)) {
    std::string aip_status, aip_msg;
    ParseAipError(code, body, &aip_status, &aip_msg);
    if (code == 401 || aip_status == "UNAUTHENTICATED") {
      token_revoked_latch_.store(true);
    } else if (code == 403 || aip_status == "PERMISSION_DENIED") {
      streaming_forbidden_latch_.store(true);
    }
    if (out_message) {
      if (!aip_msg.empty()) {
        *out_message = aip_msg;
      } else if (code == 401) {
        *out_message = "Console access was revoked — re-enroll in Settings";
      } else if (code == 403) {
        *out_message = "PC Streaming is not permitted for this console";
      } else if (code > 0) {
        *out_message = cfg.host_label + " wake service unavailable";
      } else {
        *out_message = "Cannot reach " + cfg.host_label + " right now";
      }
    }
    return false;
  }

  try {
    json j = json::parse(body);
    std::string disp = j.value("displayName", cfg.host_label);
    std::string st = j.value("state", "WAKING");
    if (out_message) {
      if (st == "READY" || st == "BUSY" || st == "PAUSED") {
        *out_message = disp + " is already awake";
      } else {
        *out_message = "Waking " + disp + " (~" + std::to_string(cfg.wake_eta_secs) + "s)...";
      }
    }
    return true;
  } catch (...) {
    if (out_message) *out_message = "Waking " + cfg.host_label + "...";
    return true;
  }
}

bool SyncClient::CancelServerApp(const std::string& server_id) {
  if (demo_mode_) return true;
  AppConfig cfg = CopyConfig();

  // Unified AIP endpoint: POST /api/streaming/servers/{server}:closeApp (empty body).
  if (!cfg.wake_api_base.empty() && !cfg.wake_token.empty()) {
    std::string body;
    long code = 0;
    std::string url = TrimTrailingSlash(cfg.wake_api_base) + "/api/streaming/servers/" +
                      UrlEncodeSegment(server_id) + ":closeApp";
    if (HttpPost(url, &body, &code, cfg.wake_token, 12, "")) {
      return true;
    }
    // 409 FAILED_PRECONDITION means server is offline / already idle; 403 means disallowed.
    if (code == 409) return true;
    if (code == 401 || code == 403) return false;
  }

  // Fallback to direct Moonlight HTTPS /cancel (Direct Mode / stock Sunshine)
  for (const auto& s : cfg.servers) {
    if (s.id != server_id) continue;
    std::string body;
    long code = 0;
    std::string url = "https://" + s.host + ":" + std::to_string(s.https_port) +
                      "/cancel?uniqueid=" + unique_id_ + "&uuid=" + RandomUuid();
    return HttpGet(url, &body, &code, "", true, 5);
  }
  return false;
}

bool SyncClient::SubmitPairPin(const std::string& server_id, const std::string& pin,
                               std::string* out_error) const {
  if (demo_mode_) return true;
  AppConfig cfg = CopyConfig();
  if (cfg.wake_api_base.empty() || cfg.wake_token.empty()) {
    if (out_error) *out_error = "No server token configured for auto-pairing";
    return false;
  }

  std::string url = TrimTrailingSlash(cfg.wake_api_base) + "/api/streaming/servers/" +
                    UrlEncodeSegment(server_id) + ":pairClient";
  json req = {{"pin", pin}};
  std::string body;
  long code = 0;
  if (!HttpPost(url, &body, &code, cfg.wake_token, 12, req.dump())) {
    std::string status, msg;
    ParseAipError(code, body, &status, &msg);
    if (out_error) {
      *out_error = !msg.empty() ? msg : ("Auto-pair failed (HTTP " + std::to_string(code) + ")");
    }
    return false;
  }
  return true;
}

bool SyncClient::CheckServerPairedMtls(const AppConfig& cfg, const ServerConfig& srv) const {
  if (!StreamRunner::HasLocalClientCerts(cfg.moonlight_cert_dir)) return false;
  std::string uid = LoadUniqueId(cfg);
  std::string body;
  long code = 0;
  std::string url = "https://" + srv.host + ":" + std::to_string(srv.https_port) +
                    "/serverinfo?uniqueid=" + uid + "&uuid=" + RandomUuid();
  if (!HttpGet(url, &body, &code, "", true, 5)) {
    return false;
  }
  if (body.find("<PairStatus>1</PairStatus>") != std::string::npos) {
    return true;
  }
  // Fallback: some hosts require checking /applist status_code="200"
  if (body.find("<root") != std::string::npos && body.find("status_code=\"200\"") != std::string::npos &&
      body.find("<PairStatus>0</PairStatus>") == std::string::npos) {
    return true;
  }
  return false;
}

bool SyncClient::EnsureServerPaired(const std::string& server_id, std::string* out_error) {
  if (demo_mode_) return true;
  AppConfig cfg = CopyConfig();
  if (cfg.wake_api_base.empty() || cfg.wake_token.empty() || !cfg.scope_streaming) {
    return StreamRunner::HasLocalClientCerts(cfg.moonlight_cert_dir);
  }

  const ServerConfig* target = nullptr;
  for (const auto& s : cfg.servers) {
    if (s.id == server_id) {
      target = &s;
      break;
    }
  }
  if (!target) {
    if (out_error) *out_error = "Unknown server: " + server_id;
    return false;
  }

  // Fast path: already confirmed paired for current cert fingerprint
  if (IsServerRecordedPaired(cfg, server_id)) return true;

  // Probe live mTLS /serverinfo first in case certs were pre-provisioned on SD
  if (CheckServerPairedMtls(cfg, *target)) {
    RecordServerPaired(cfg, server_id);
    return true;
  }

  // Zero-touch auto-pair: generate/reuse local TLS key, pair with PIN, submit via :pairClient!
  std::fprintf(stderr, "[sync] auto-pairing local Moonlight client with %s (%s:%d)...\n",
               target->id.c_str(), target->host.c_str(), target->http_port);
  std::fflush(stderr);

  std::string err;
  bool ok = StreamRunner::PairWithServer(
      *target, cfg.moonlight_cert_dir, cfg.moonlight_bin,
      [this, server_id](const std::string& pin, std::string* pin_err) {
        return SubmitPairPin(server_id, pin, pin_err);
      },
      &err);

  if (ok) {
    {
      std::lock_guard<std::mutex> lk(cfg_mu_);
      unique_id_ = LoadUniqueId(cfg_);
    }
    RecordServerPaired(cfg, server_id);
    {
      std::lock_guard<std::mutex> lk(snap_mu_);
      snapshot_.cert_missing = false;
      snapshot_.pairing_failed = false;
      ++snapshot_.sync_seq;
    }
    std::fprintf(stderr, "[sync] auto-paired %s cleanly!\n", target->id.c_str());
    std::fflush(stderr);
    return true;
  }

  std::fprintf(stderr, "[sync] auto-pair failed for %s: %s\n", target->id.c_str(), err.c_str());
  std::fflush(stderr);
  if (out_error) *out_error = err;
  return false;
}

bool SyncClient::QueryServerInfoSync(const std::string& server_id,
                                     ServerRuntimeState* out_state) const {
  if (!out_state) return false;
  AppConfig cfg = CopyConfig();
  for (const auto& s : cfg.servers) {
    if (s.id != server_id) continue;
    out_state->id = s.id;
    return FetchServerInfo(cfg, s, out_state);
  }
  return false;
}

bool SyncClient::CancelAndWaitClear(const std::string& server_id, int timeout_ms) {
  if (demo_mode_) return true;
  AppConfig cfg = CopyConfig();
  CancelServerApp(server_id);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    if (!cfg.wake_api_base.empty()) {
      std::vector<ServerRuntimeState> srvs;
      HostWakeState hs = PollWakeStatusSync(&srvs, /*fresh=*/true);
      if (hs.api_ok) {
        for (const auto& s : srvs) {
          if (s.id == server_id && !s.busy && !s.paused_app) {
            return true;
          }
        }
      }
    } else {
      ServerRuntimeState st;
      if (QueryServerInfoSync(server_id, &st) && !st.busy && st.current_game_id.empty()) {
        return true;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  return false;
}

EnrollmentStartResult SyncClient::StartEnrollment(const std::string& server_url,
                                                  const std::string& model,
                                                  int hardware_tier,
                                                  const std::string& app_version) {
  EnrollmentStartResult res;
  std::string base = NormalizeBaseUrl(server_url);
  if (base.empty()) {
    res.error_status = "INVALID_ARGUMENT";
    res.error_message = "Please enter a valid server URL.";
    return res;
  }

  json req = {
      {"model", model.empty() ? "Unknown Handheld" : model},
      {"hardwareTier", std::clamp(hardware_tier, 1, 3)},
      {"appVersion", app_version},
  };
  std::string body;
  long code = 0;
  if (!HttpPostRaw(base + "/api/enrollments", &body, &code, "", 10, req.dump())) {
    res.http_code = code;
    ParseAipError(code, body, &res.error_status, &res.error_message);
    if (res.error_message.empty()) {
      res.error_message = code ? ("Server returned HTTP " + std::to_string(code))
                               : "Could not reach server — check URL and Wi-Fi";
    }
    return res;
  }

  res.http_code = code;
  try {
    json j = json::parse(body);
    res.device_code = j.value("deviceCode", "");
    res.user_code = j.value("userCode", "");
    res.verification_uri = j.value("verificationUri", "");
    res.verification_uri_complete = j.value("verificationUriComplete", "");
    res.expires_in = j.value("expiresIn", 600);
    res.interval = std::max(2, j.value("interval", 5));
    res.ok = !res.device_code.empty() && !res.user_code.empty();
    if (!res.ok) {
      res.error_status = "INTERNAL";
      res.error_message = "Incomplete enrollment response from server.";
    }
  } catch (...) {
    res.error_status = "INTERNAL";
    res.error_message = "Invalid JSON response from server.";
  }
  return res;
}

EnrollmentPollResult SyncClient::PollEnrollment(const std::string& server_url,
                                                const std::string& device_code) {
  EnrollmentPollResult res;
  std::string base = NormalizeBaseUrl(server_url);
  if (base.empty() || device_code.empty()) {
    res.status = "error";
    res.error_status = "INVALID_ARGUMENT";
    res.error_message = "Missing server URL or device code.";
    return res;
  }

  json req = {{"deviceCode", device_code}};
  std::string body;
  long code = 0;
  if (!HttpPostRaw(base + "/api/enrollments:poll", &body, &code, "", 10, req.dump())) {
    res.http_code = code;
    ParseAipError(code, body, &res.error_status, &res.error_message);
    if (code == 410) {
      res.status = "expired";
    } else if (code == 429) {
      res.status = "slow_down";
    } else {
      res.status = "error";
    }
    if (res.error_message.empty()) {
      res.error_message = code ? ("HTTP " + std::to_string(code)) : "Network error while polling";
    }
    return res;
  }

  res.http_code = code;
  try {
    json j = json::parse(body);
    res.status = j.value("status", "pending");
    res.ok = true;
    if (res.status == "approved" && j.contains("provisioning") && j["provisioning"].is_object()) {
      EnrollmentProvisioning prov;
      if (ParseProvisioningJson(j["provisioning"].dump(), base, &prov)) {
        res.has_provisioning = !prov.device_token.empty();
        res.provisioning = std::move(prov);
      }
    }
  } catch (...) {
    res.ok = false;
    res.status = "error";
    res.error_message = "Invalid poll response JSON.";
  }
  return res;
}

bool SyncClient::LeaveServer(std::string* out_error) const {
  if (demo_mode_) return true;
  AppConfig cfg = CopyConfig();
  std::string base = TrimTrailingSlash(EffectiveServerUrl(cfg));
  std::string tok = EffectiveRetroToken(cfg);
  if (base.empty() || tok.empty()) return true;

  std::string body;
  long code = 0;
  if (HttpPost(base + "/api/devices/me:leave", &body, &code, tok, 10, "")) {
    return true;
  }
  // If token was already revoked (401), local leave should still succeed cleanly.
  if (code == 401) return true;
  std::string status, msg;
  ParseAipError(code, body, &status, &msg);
  if (out_error) {
    *out_error = !msg.empty() ? msg : (code ? ("HTTP " + std::to_string(code)) : "Server unreachable");
  }
  return false;
}

namespace {

std::string DetectImageExt(const std::string& bytes) {
  if (bytes.size() >= 8 &&
      static_cast<unsigned char>(bytes[0]) == 0x89 && bytes[1] == 'P' &&
      bytes[2] == 'N' && bytes[3] == 'G') {
    return ".png";
  }
  if (bytes.size() >= 3 &&
      static_cast<unsigned char>(bytes[0]) == 0xFF &&
      static_cast<unsigned char>(bytes[1]) == 0xD8 &&
      static_cast<unsigned char>(bytes[2]) == 0xFF) {
    return ".jpg";
  }
  if (bytes.size() >= 12 &&
      bytes.compare(0, 4, "RIFF") == 0 && bytes.compare(8, 4, "WEBP") == 0) {
    return ".webp";
  }
  return "";
}

std::string FetchServerBrandIcon(const AppConfig& cfg, const std::string& base_url,
                                 const std::string& icon_url, const std::string& bearer_token) {
  if (icon_url.empty() || cfg.cache_dir.empty()) return "";
  std::string full_url = icon_url;
  bool same_origin = false;
  if (icon_url.rfind("http://", 0) == 0 || icon_url.rfind("https://", 0) == 0) {
    same_origin = (!base_url.empty() && icon_url.rfind(base_url, 0) == 0);
  } else {
    if (base_url.empty()) return "";
    full_url = base_url + (icon_url.front() == '/' ? icon_url : ("/" + icon_url));
    same_origin = true;
  }

  std::string brand_dir = cfg.cache_dir + "/brand";
  std::string meta_path = brand_dir + "/icon.meta";
  std::string prev_url, prev_etag, prev_file;
  {
    std::ifstream in(meta_path);
    if (in) {
      std::getline(in, prev_url);
      std::getline(in, prev_etag);
      std::getline(in, prev_file);
    }
  }
  std::error_code ec;
  bool have_cached = (!prev_file.empty() && fs::exists(prev_file, ec) && fs::is_regular_file(prev_file, ec));

  CURL* curl = curl_easy_init();
  if (!curl) return have_cached ? prev_file : cfg.brand_icon_path;

  std::string body;
  std::string resp_etag;
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Connection: close");
  if (same_origin && !bearer_token.empty()) {
    hdrs = curl_slist_append(hdrs, ("Authorization: Bearer " + bearer_token).c_str());
  }
  if (have_cached && prev_url == full_url && !prev_etag.empty()) {
    hdrs = curl_slist_append(hdrs, ("If-None-Match: " + prev_etag).c_str());
  }

  curl_easy_setopt(curl, CURLOPT_URL, full_url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, CurlCaptureEtag);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp_etag);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);

  CURLcode rc = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);

  if (rc == CURLE_OK && code == 304 && have_cached) {
    return prev_file;
  }
  if (rc != CURLE_OK || code != 200 || body.empty() || body.size() > 2 * 1024 * 1024) {
    return (have_cached && prev_url == full_url) ? prev_file : cfg.brand_icon_path;
  }

  std::string ext = DetectImageExt(body);
  if (ext.empty()) {
    return (have_cached && prev_url == full_url) ? prev_file : cfg.brand_icon_path;
  }

  fs::create_directories(brand_dir, ec);
  char hex[32];
  std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(Fnv1a64(body)));
  std::string dest = brand_dir + "/icon-" + std::string(hex) + ext;
  if (!fs::exists(dest, ec)) {
    std::string tmp = dest + ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return have_cached ? prev_file : cfg.brand_icon_path;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    out.close();
    if (!out) {
      fs::remove(tmp, ec);
      return have_cached ? prev_file : cfg.brand_icon_path;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
      fs::remove(tmp, ec);
      return have_cached ? prev_file : cfg.brand_icon_path;
    }
  }

  // Clean up previous versioned icon files so cache_dir/brand stays tiny
  for (const auto& ent : fs::directory_iterator(brand_dir, ec)) {
    if (!ent.is_regular_file()) continue;
    std::string fname = ent.path().filename().string();
    if (fname.rfind("icon-", 0) == 0 && ent.path().string() != dest) {
      fs::remove(ent.path(), ec);
    }
  }

  std::ofstream meta(meta_path + ".tmp", std::ios::trunc);
  if (meta) {
    meta << full_url << "\n" << resp_etag << "\n" << dest << "\n";
    meta.close();
    fs::rename(meta_path + ".tmp", meta_path, ec);
  }
  return dest;
}

}  // namespace

DeviceSelfPolicy SyncClient::FetchDeviceSelfSync() const {
  DeviceSelfPolicy pol;
  if (demo_mode_) return pol;
  AppConfig cfg = CopyConfig();
  std::string base = TrimTrailingSlash(EffectiveServerUrl(cfg));
  std::string tok = EffectiveRetroToken(cfg);
  if (base.empty() || tok.empty()) return pol;

  std::string body;
  long code = 0;
  if (!HttpGet(base + "/api/devices/me", &body, &code, tok, false, 8)) {
    if (code == 401) {
      pol.revoked = true;
    }
    return pol;
  }

  EnrollmentProvisioning prov;
  if (!ParseProvisioningJson(body, base, &prov)) {
    return pol;
  }
  pol.valid = true;
  pol.device_name = prov.device_name;
  pol.server_url = prov.server_url.empty() ? base : prov.server_url;
  pol.app_title = prov.app_title;
  pol.host_label = prov.host_label;
  pol.icon_url = prov.icon_url;
  if (!pol.icon_url.empty()) {
    pol.brand_icon_path = FetchServerBrandIcon(cfg, pol.server_url, pol.icon_url, tok);
  }
  pol.scope_retro = prov.scope_retro;
  pol.scope_streaming = prov.scope_streaming;
  pol.tier_override = prov.tier_override;
  pol.retro_store_enabled = prov.retro_store_enabled;
  pol.retro_api_base = prov.retro_api_base;
  pol.wake_api_base = prov.wake_api_base;
  pol.servers = std::move(prov.servers);
  return pol;
}

void SyncClient::TriggerPolicySync() {
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    policy_sync_requested_ = true;
  }
  wake_cv_.notify_one();
}

bool SyncClient::TakePendingDevicePolicy(DeviceSelfPolicy* out_policy) {
  std::lock_guard<std::mutex> lk(policy_mu_);
  if (!has_pending_policy_) return false;
  if (out_policy) *out_policy = pending_policy_;
  has_pending_policy_ = false;
  return true;
}

bool SyncClient::FetchServerInfo(const AppConfig& cfg, const ServerConfig& srv,
                                 ServerRuntimeState* state) const {
  std::string body;
  long code = 0;
  // Plain HTTP /serverinfo confirms direct reachability without mTLS load on :47984.
  // In Companion API mode, Vibepollo intentionally reports <currentgame>0</currentgame>
  // on /serverinfo for multi-client support, so never overwrite Companion API busy/appName!
  std::string uid = LoadUniqueId(cfg);
  std::string url = "http://" + srv.host + ":" + std::to_string(srv.http_port) +
                    "/serverinfo?uniqueid=" + uid + "&uuid=" + RandomUuid();
  if (!HttpGet(url, &body, &code, "", false, 4)) {
    return false;
  }
  if (body.find("<root") == std::string::npos) return false;
  state->reachable = true;
  state->ready = true;
  std::string cur = ExtractXmlTag(body, "currentgame");
  if (!cur.empty() && cur != "0") {
    state->current_game_id = cur;
    state->busy = true;
  } else if (cfg.wake_api_base.empty()) {
    // In Direct Mode (stock Sunshine), <currentgame>0</currentgame> is authoritative
    state->current_game_id.clear();
    state->busy = false;
    state->paused_app = false;
    state->active_app_name.clear();
  }
  return true;
}

SyncClient::FetchAppsStatus SyncClient::FetchUnifiedServerApps(const AppConfig& cfg,
                                                               std::vector<GameEntry>* out_games,
                                                               bool fresh) {
  if (cfg.wake_api_base.empty() || cfg.wake_token.empty()) {
    return FetchAppsStatus::NetworkFailed;
  }

  std::string etag;
  if (!fresh) {
    std::lock_guard<std::mutex> lk(wake_mu_);
    etag = streaming_apps_etag_;
  }

  std::string url = TrimTrailingSlash(cfg.wake_api_base) + "/api/streaming/servers/-/apps" +
                    (fresh ? "?fresh=true" : "");
  std::string body;
  long code = 0;
  std::string new_etag;
  if (!HttpGet(url, &body, &code, cfg.wake_token, false, 10, etag, &new_etag)) {
    if (code == 401) {
      token_revoked_latch_.store(true);
      return FetchAppsStatus::AuthOrPairingFailed;
    }
    if (code == 403) {
      streaming_forbidden_latch_.store(true);
      return FetchAppsStatus::AuthOrPairingFailed;
    }
    return FetchAppsStatus::NetworkFailed;
  }

  if (code == 304) {
    return FetchAppsStatus::NotModified;
  }

  try {
    json j = json::parse(body);
    if (!j.contains("apps") || !j["apps"].is_array()) {
      return FetchAppsStatus::NetworkFailed;
    }

    std::unordered_map<std::string, const ServerConfig*> srv_map;
    for (const auto& s : cfg.servers) srv_map[s.id] = &s;

    out_games->clear();
    for (const auto& aj : j["apps"]) {
      std::string sid = aj.value("serverId", "");
      std::string aid = aj.value("appId", "");
      std::string title = aj.value("title", "");
      if (sid.empty() || aid.empty() || title.empty() || IsInternalApp(title)) continue;

      const ServerConfig* sc = nullptr;
      auto it = srv_map.find(sid);
      if (it != srv_map.end()) sc = it->second;

      GameEntry g;
      g.server_id = sid;
      g.server_label = sc ? sc->label : aj.value("serverDisplayName", sid);
      g.app_id = aid;
      g.title = title;
      g.cover_uri = aj.value("coverUri", "");
      g.accent_rgb = sc ? sc->accent_rgb : 0x22D3EEu;
      g.is_hdr_supported = aj.value("hdrSupported", false);
      g.cached_from_server = aj.value("cached", false);
      out_games->push_back(std::move(g));
    }

    if (!new_etag.empty()) {
      std::lock_guard<std::mutex> lk(wake_mu_);
      streaming_apps_etag_ = new_etag;
    }
    return out_games->empty() ? FetchAppsStatus::EmptyList : FetchAppsStatus::Ok;
  } catch (...) {
    return FetchAppsStatus::NetworkFailed;
  }
}

SyncClient::FetchAppsStatus SyncClient::FetchServerApps(const AppConfig& cfg,
                                                        const ServerConfig& srv,
                                                        std::vector<GameEntry>* out_games) const {
  std::string cert_path = cfg.moonlight_cert_dir + "/client.pem";
  std::string key_path = cfg.moonlight_cert_dir + "/key.pem";
  if (!fs::exists(cert_path) || !fs::exists(key_path)) {
    return FetchAppsStatus::AuthOrPairingFailed;
  }

  std::string body;
  long code = 0;
  std::string uid = LoadUniqueId(cfg);
  std::string url = "https://" + srv.host + ":" + std::to_string(srv.https_port) +
                    "/applist?uniqueid=" + uid + "&uuid=" + RandomUuid();
  if (!HttpGet(url, &body, &code, "", true, 10)) {
    if (code == 401 || code == 403) return FetchAppsStatus::AuthOrPairingFailed;
    if (code == 0 || code >= 400) return FetchAppsStatus::AuthOrPairingFailed;
    return FetchAppsStatus::NetworkFailed;
  }

  if (body.find("status_code=\"401\"") != std::string::npos ||
      body.find("status_code=\"403\"") != std::string::npos ||
      body.find("Not paired") != std::string::npos ||
      body.find("not paired") != std::string::npos) {
    return FetchAppsStatus::AuthOrPairingFailed;
  }
  if (body.find("<root") == std::string::npos) {
    return FetchAppsStatus::NetworkFailed;
  }
  if (body.find("<App>") == std::string::npos) {
    return FetchAppsStatus::EmptyList;
  }

  size_t pos = 0;
  while (true) {
    auto a1 = body.find("<App>", pos);
    if (a1 == std::string::npos) break;
    auto a2 = body.find("</App>", a1);
    if (a2 == std::string::npos) break;

    std::string block = body.substr(a1, a2 - a1);
    pos = a2 + 6;

    std::string id = ExtractXmlTag(block, "ID");
    std::string title = ExtractXmlTag(block, "AppTitle");
    std::string hdr = ExtractXmlTag(block, "IsHdrSupported");

    if (id.empty() || title.empty() || IsInternalApp(title)) continue;

    GameEntry g;
    g.server_id = srv.id;
    g.server_label = srv.label;
    g.app_id = id;
    g.title = title;
    g.accent_rgb = srv.accent_rgb;
    g.is_hdr_supported = (hdr == "1");
    out_games->push_back(std::move(g));
  }
  return out_games->empty() ? FetchAppsStatus::EmptyList : FetchAppsStatus::Ok;
}

void SyncClient::EnsureCoverArt(const AppConfig& cfg, GameEntry* game,
                                const ServerConfig* srv) const {
  try {
    std::string cover_dir = cfg.cache_dir + "/covers";
    fs::create_directories(cover_dir);
    std::string dest = cover_dir + "/" + game->server_id + "_" + game->app_id + ".png";
    if (fs::exists(dest) && fs::file_size(dest) > 256) {
      game->cover_path = dest;
      return;
    }

    std::string body;
    long code = 0;
    bool ok = false;

    // 1. Prefer server-cached cover endpoint when available (works even while VMs are OFFLINE!)
    if (!cfg.wake_api_base.empty() && !cfg.wake_token.empty()) {
      std::string rel = !game->cover_uri.empty()
                            ? game->cover_uri
                            : ("/api/streaming/servers/" + UrlEncodeSegment(game->server_id) +
                               "/apps/" + UrlEncodeSegment(game->app_id) + "/cover");
      std::string url = (rel.rfind("http://", 0) == 0 || rel.rfind("https://", 0) == 0)
                            ? rel
                            : (TrimTrailingSlash(cfg.wake_api_base) + rel);
      ok = HttpGet(url, &body, &code, cfg.wake_token, false, 10) && body.size() > 256;
    }

    // 2. Fallback to direct Moonlight HTTPS /appasset (Direct Mode or uncached host)
    if (!ok && srv && StreamRunner::HasLocalClientCerts(cfg.moonlight_cert_dir)) {
      std::string uid = LoadUniqueId(cfg);
      std::string url = "https://" + srv->host + ":" + std::to_string(srv->https_port) +
                        "/appasset?uniqueid=" + uid + "&uuid=" + RandomUuid() +
                        "&appid=" + game->app_id + "&AssetType=2&AssetIdx=0";
      ok = HttpGet(url, &body, &code, "", true, 12) && body.size() > 256;
    }

    if (ok) {
      std::string tmp = dest + ".tmp";
      {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
      }
      fs::rename(tmp, dest);
      game->cover_path = dest;
    }
  } catch (...) {
  }
}

void SyncClient::PerformLocalSync() {
  WifiStatus wifi = QueryWifiStatus();
  auto wifi_nets = WifiManager::Scan(false);
  BatteryStatus batt = QueryBatteryStatus();
  int roms = CountLocalRetroRoms();

  if (!prev_wifi_connected_ && wifi.connected) {
    wifi_reconnect_pending_ = true;
  }
  prev_wifi_connected_ = wifi.connected;

  std::lock_guard<std::mutex> lk(snap_mu_);
  snapshot_.wifi = wifi;
  if (!wifi_nets.empty()) snapshot_.wifi_networks = std::move(wifi_nets);
  snapshot_.battery = batt;
  snapshot_.local_rom_count = roms;
  snapshot_.syncing = false;
  ++snapshot_.sync_seq;
}

void SyncClient::PerformFullSync(bool fetch_apps, bool fresh_status) {
  WifiStatus wifi = QueryWifiStatus();
  auto wifi_nets = WifiManager::Scan(false);
  BatteryStatus batt = QueryBatteryStatus();
  int roms = CountLocalRetroRoms();

  AppConfig cfg = CopyConfig();
  auto tab_mode = static_cast<StreamingTabMode>(streaming_tab_mode_.load());
  bool wifi_just_connected = (!prev_wifi_connected_ && wifi.connected) ||
                             (wifi_reconnect_pending_ && wifi.connected);
  prev_wifi_connected_ = wifi.connected;
  if (wifi.connected) wifi_reconnect_pending_ = false;

  // Skip all server probes when offline, AlwaysHide, streaming disabled by scope,
  // no servers configured, or token already known revoked (until user re-enrolls or refreshes).
  bool should_sync_streaming =
      (tab_mode != StreamingTabMode::AlwaysHide) && cfg.scope_streaming &&
      !streaming_forbidden_latch_.load() && !token_revoked_latch_.load() &&
      !cfg.servers.empty() && wifi.connected;

  if (!should_sync_streaming) {
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.wifi = wifi;
    if (!wifi_nets.empty()) snapshot_.wifi_networks = std::move(wifi_nets);
    snapshot_.battery = batt;
    snapshot_.local_rom_count = roms;
    snapshot_.host.streaming_forbidden = !cfg.scope_streaming || streaming_forbidden_latch_.load();
    snapshot_.host.token_revoked = token_revoked_latch_.load();
    snapshot_.syncing = false;
    ++snapshot_.sync_seq;
    return;
  }

  if (wifi_just_connected) {
    fetch_apps = true;
    fresh_status = true;
  }

  std::vector<ServerRuntimeState> prev_servers;
  {
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.wifi = wifi;
    if (!wifi_nets.empty()) snapshot_.wifi_networks = wifi_nets;
    snapshot_.battery = batt;
    snapshot_.local_rom_count = roms;
    snapshot_.syncing = true;
    ++snapshot_.sync_seq;
    prev_servers = snapshot_.servers;
  }

  std::vector<ServerRuntimeState> api_servers;
  HostWakeState host = PollWakeStatusSync(&api_servers, fresh_status);

  // Merge runtime state per configured server.
  std::vector<ServerRuntimeState> merged_servers;
  const bool direct_mode = cfg.wake_api_base.empty();
  for (const auto& sc : cfg.servers) {
    ServerRuntimeState st;
    st.id = sc.id;
    if (direct_mode || host.api_ok) {
      for (const auto& as : api_servers) {
        if (as.id == sc.id) {
          st = as;
          break;
        }
      }
    } else {
      for (const auto& ps : prev_servers) {
        if (ps.id == sc.id) {
          st = ps;
          break;
        }
      }
    }
    if (!direct_mode && (!host.api_ok || host.state == "online" || st.ready)) {
      FetchServerInfo(cfg, sc, &st);
    }
    merged_servers.push_back(st);
  }

  std::vector<GameEntry> existing_games;
  {
    std::lock_guard<std::mutex> lk(snap_mu_);
    existing_games = snapshot_.games;
  }

  int64_t now_epoch = static_cast<int64_t>(std::time(nullptr));

  // Zero-touch auto-pairing for any reachable server that isn't paired locally yet!
  if (!direct_mode && host.api_ok && cfg.scope_streaming && !cfg.wake_token.empty()) {
    for (size_t i = 0; i < cfg.servers.size() && !paused_.load() && running_.load(); ++i) {
      const auto& sc = cfg.servers[i];
      auto& st = merged_servers[i];
      st.paired_locally = IsServerRecordedPaired(cfg, sc.id);
      if (st.reachable && !st.paired_locally) {
        int64_t backoff_until = 0;
        {
          std::lock_guard<std::mutex> lk(wake_mu_);
          auto it = autopair_backoff_until_.find(sc.id);
          if (it != autopair_backoff_until_.end()) backoff_until = it->second;
        }
        if (now_epoch >= backoff_until) {
          std::string pair_err;
          if (EnsureServerPaired(sc.id, &pair_err)) {
            st.paired_locally = true;
          } else {
            std::lock_guard<std::mutex> lk(wake_mu_);
            autopair_backoff_until_[sc.id] = now_epoch + 120;
          }
        }
      }
    }
  }

  std::vector<GameEntry> fresh_games;
  bool any_server_updated = false;
  bool any_pairing_failed = false;
  bool any_applist_empty = false;
  int apps_queried = 0;
  bool unified_apps_used = false;

  // 1. Companion API mode: fetch server-cached apps & covers via GET /api/streaming/servers/-/apps
  //    (with ETag/304) — works even when all streaming VMs are OFFLINE!
  if (!direct_mode && host.api_ok && !paused_.load() && running_.load()) {
    ++apps_queried;
    std::vector<GameEntry> unified;
    FetchAppsStatus ust = FetchUnifiedServerApps(cfg, &unified, /*fresh=*/fetch_apps);
    if (ust == FetchAppsStatus::NotModified) {
      unified_apps_used = true;
      fresh_games = existing_games;
      // Fill any missing cover files on disk for cached entries
      std::unordered_map<std::string, const ServerConfig*> srv_map;
      for (const auto& s : cfg.servers) srv_map[s.id] = &s;
      bool covers_updated = false;
      for (auto& g : fresh_games) {
        if (paused_.load() || !running_.load()) break;
        if (g.cover_path.empty() || !fs::exists(g.cover_path)) {
          auto it = srv_map.find(g.server_id);
          EnsureCoverArt(cfg, &g, it != srv_map.end() ? it->second : nullptr);
          if (!g.cover_path.empty()) covers_updated = true;
        }
      }
      if (covers_updated) any_server_updated = true;
    } else if (ust == FetchAppsStatus::Ok) {
      unified_apps_used = true;
      any_server_updated = true;
      std::unordered_map<std::string, const ServerConfig*> srv_map;
      for (const auto& s : cfg.servers) srv_map[s.id] = &s;
      for (auto& g : unified) {
        if (paused_.load() || !running_.load()) break;
        auto it = srv_map.find(g.server_id);
        EnsureCoverArt(cfg, &g, it != srv_map.end() ? it->second : nullptr);
        fresh_games.push_back(std::move(g));
      }
    } else if (ust == FetchAppsStatus::EmptyList) {
      unified_apps_used = true;
      any_applist_empty = true;
    }
  }

  // 2. Direct Mode (or fallback if unified server apps endpoint unavailable): direct NVHTTPS /applist
  if (!unified_apps_used) {
    for (size_t i = 0; i < cfg.servers.size(); ++i) {
      const auto& sc = cfg.servers[i];
      const auto& st = merged_servers[i];
      auto& backoff = applist_backoff_[sc.id];

      bool due_for_server =
          st.reachable && !paused_.load() && running_.load() &&
          (fetch_apps || backoff.next_applist_epoch == 0 || now_epoch >= backoff.next_applist_epoch);

      if (due_for_server) {
        ++apps_queried;
        std::vector<GameEntry> srv_games;
        FetchAppsStatus fst = FetchServerApps(cfg, sc, &srv_games);
        if (fst == FetchAppsStatus::Ok && !srv_games.empty()) {
          backoff.applist_failures = 0;
          backoff.next_applist_epoch = now_epoch + 300;
          any_server_updated = true;
          for (auto& g : srv_games) {
            if (paused_.load() || !running_.load()) break;
            EnsureCoverArt(cfg, &g, &sc);
            fresh_games.push_back(std::move(g));
          }
        } else {
          if (fst == FetchAppsStatus::AuthOrPairingFailed) any_pairing_failed = true;
          if (fst == FetchAppsStatus::EmptyList) any_applist_empty = true;
          ++backoff.applist_failures;
          int64_t delay_secs = (backoff.applist_failures <= 1)
                                   ? 60
                                   : (backoff.applist_failures == 2 ? 120 : 300);
          backoff.next_applist_epoch = now_epoch + delay_secs;
          std::fprintf(stderr,
                       "[sync] applist failed for %s (status=%d failures=%d), backing off %lds\n",
                       sc.id.c_str(), static_cast<int>(fst), backoff.applist_failures,
                       static_cast<long>(delay_secs));
          std::fflush(stderr);
          for (const auto& old : existing_games) {
            if (old.server_id == sc.id) fresh_games.push_back(old);
          }
        }
      } else {
        for (const auto& old : existing_games) {
          if (old.server_id == sc.id) fresh_games.push_back(old);
        }
      }
    }
  }

  bool cert_missing = (!fs::exists(cfg.moonlight_cert_dir + "/client.pem") ||
                       !fs::exists(cfg.moonlight_cert_dir + "/key.pem"));
  // If any server is reachable and still missing pairing after auto-pair attempt, surface NotPaired
  if (!direct_mode && host.api_ok) {
    bool any_reachable_unpaired = false;
    for (const auto& st : merged_servers) {
      if (st.reachable && !st.paired_locally) any_reachable_unpaired = true;
    }
    if (any_reachable_unpaired) any_pairing_failed = true;
  }

  if (any_server_updated) {
    std::sort(fresh_games.begin(), fresh_games.end(), [](const GameEntry& a, const GameEntry& b) {
      std::string ta = a.title, tb = b.title;
      std::transform(ta.begin(), ta.end(), ta.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      std::transform(tb.begin(), tb.end(), tb.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (ta != tb) return ta < tb;
      return a.server_label < b.server_label;
    });
    SaveCachedCatalog(fresh_games);
  }

  std::fprintf(stderr,
               "[sync] wifi=%d host=%s api_ok=%d auth_fail=%d forb=%d games=%zu nets=%zu unified=%d\n",
               wifi.connected ? 1 : 0, host.state.c_str(), host.api_ok ? 1 : 0,
               host.auth_failed ? 1 : 0, host.streaming_forbidden ? 1 : 0,
               fresh_games.size(), wifi_nets.size(), unified_apps_used ? 1 : 0);
  std::fflush(stderr);

  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    last_streaming_sync_epoch_ = now_epoch;
  }

  {
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.wifi = wifi;
    if (!wifi_nets.empty()) snapshot_.wifi_networks = std::move(wifi_nets);
    snapshot_.battery = batt;
    snapshot_.local_rom_count = roms;
    snapshot_.host = host;
    snapshot_.servers = std::move(merged_servers);
    snapshot_.cert_missing = cert_missing;
    if (any_server_updated) {
      snapshot_.games = std::move(fresh_games);
      snapshot_.pairing_failed = any_pairing_failed;
      snapshot_.applist_empty = false;
    } else if (apps_queried > 0) {
      snapshot_.pairing_failed = any_pairing_failed;
      snapshot_.applist_empty = any_applist_empty;
    }
    snapshot_.syncing = false;
    snapshot_.last_sync_epoch = now_epoch;
    ++snapshot_.sync_seq;
  }
}

void SyncClient::WorkerLoop() {
  {
    std::unique_lock<std::mutex> lk(wake_mu_);
    wake_cv_.wait(lk, [&] { return !paused_.load() || !running_.load(); });
    if (!running_.load()) return;
  }

  // On boot, always populate local telemetry (Wi-Fi/battery/ROM count) with zero network traffic;
  // only hit streaming servers if we actually booted onto the Streaming tab.
  if (streaming_tab_active_.load()) {
    PerformFullSync(/*fetch_apps=*/true, /*fresh_status=*/true);
  } else {
    PerformLocalSync();
  }

  // Trigger an immediate policy sync right after boot once Wi-Fi is up.
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    policy_sync_requested_ = true;
  }

  while (running_.load()) {
    bool fetch_apps = false;
    bool explicit_refresh = false;
    bool tab_wake = false;
    bool policy_explicit = false;
    int64_t last_stream_epoch = 0;
    int64_t last_policy_epoch = 0;
    {
      std::unique_lock<std::mutex> lk(wake_mu_);
      while (running_.load() && paused_.load()) {
        wake_cv_.wait(lk, [&] { return !paused_.load() || !running_.load(); });
      }
      if (!running_.load()) break;

      if (!refresh_requested_ && !tab_sync_requested_ && !policy_sync_requested_) {
        wake_cv_.wait_for(lk, std::chrono::seconds(kLocalTelemetryIntervalSecs), [&] {
          return refresh_requested_ || tab_sync_requested_ || policy_sync_requested_ ||
                 paused_.load() || !running_.load();
        });
        if (!running_.load()) break;
        if (paused_.load()) continue;
      }

      explicit_refresh = refresh_requested_;
      refresh_requested_ = false;
      fetch_apps = refresh_apps_requested_;
      refresh_apps_requested_ = false;
      tab_wake = tab_sync_requested_;
      tab_sync_requested_ = false;
      policy_explicit = policy_sync_requested_;
      policy_sync_requested_ = false;
      last_stream_epoch = last_streaming_sync_epoch_;
      last_policy_epoch = last_policy_sync_epoch_;
    }

    if (paused_.load() || !running_.load()) continue;

    bool on_streaming = streaming_tab_active_.load();
    int64_t now_epoch = static_cast<int64_t>(std::time(nullptr));
    bool never_synced = (last_stream_epoch == 0);
    bool streaming_due =
        on_streaming && (never_synced || (now_epoch - last_stream_epoch) >= kStreamingPollIntervalSecs);

    if (explicit_refresh && on_streaming) {
      PerformFullSync(fetch_apps, /*fresh_status=*/true);
    } else if (tab_wake && streaming_due) {
      PerformFullSync(/*fetch_apps=*/never_synced, /*fresh_status=*/true);
    } else if (streaming_due) {
      PerformFullSync(/*fetch_apps=*/false, /*fresh_status=*/false);
    } else {
      PerformLocalSync();
    }

    // Live device policy sync (GET /api/devices/me) on boot, Wi-Fi reconnect, 403 reaction, or every 60s
    bool wifi_up = false;
    {
      std::lock_guard<std::mutex> lk(snap_mu_);
      wifi_up = snapshot_.wifi.connected;
    }
    bool policy_due = wifi_up && !token_revoked_latch_.load() &&
                      (policy_explicit || last_policy_epoch == 0 ||
                       (now_epoch - last_policy_epoch) >= kStreamingPollIntervalSecs);
    if (policy_due) {
      AppConfig cfg_now = CopyConfig();
      if (!EffectiveServerUrl(cfg_now).empty() && !EffectiveRetroToken(cfg_now).empty()) {
        DeviceSelfPolicy pol = FetchDeviceSelfSync();
        {
          std::lock_guard<std::mutex> lk(wake_mu_);
          last_policy_sync_epoch_ = static_cast<int64_t>(std::time(nullptr));
        }
        if (pol.revoked) {
          token_revoked_latch_.store(true);
          std::lock_guard<std::mutex> lk(snap_mu_);
          snapshot_.host.token_revoked = true;
          snapshot_.host.auth_failed = true;
          ++snapshot_.sync_seq;
        }
        if (pol.valid || pol.revoked) {
          std::lock_guard<std::mutex> lk(policy_mu_);
          pending_policy_ = std::move(pol);
          has_pending_policy_ = true;
        }
      }
    }
  }
}

}  // namespace kk
