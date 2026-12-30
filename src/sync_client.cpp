#include "sync_client.h"
#include "config.h"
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
                 [](unsigned char c) { return std::tolower(c); });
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

}  // namespace

SyncClient::SyncClient(const AppConfig& cfg, bool demo_mode, const std::string& demo_covers_dir)
    : cfg_(cfg),
      demo_mode_(demo_mode),
      streaming_tab_mode_(static_cast<int>(cfg.streaming_tab_mode)) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  unique_id_ = LoadUniqueId();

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

std::string SyncClient::LoadUniqueId() const {
  std::ifstream f(cfg_.moonlight_cert_dir + "/uniqueid.dat");
  if (!f) return "0123456789ABCDEF";
  std::string s;
  std::getline(f, s);
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
  return s.empty() ? "0123456789ABCDEF" : s;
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
  {
    std::lock_guard<std::mutex> lk(wake_mu_);
    refresh_requested_ = true;
    if (include_apps) refresh_apps_requested_ = true;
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
  s1.running = true;
  s1.ready = true;
  s1.reachable = true;
  s1.busy = false;
  s1.active_sessions = 0;

  ServerRuntimeState s2;
  s2.id = "pc2";
  s2.running = true;
  s2.ready = true;
  s2.reachable = true;
  s2.busy = true;
  s2.active_sessions = 1;
  s2.active_app_name = "Crimson Horizon";

  snapshot_.servers = {s1, s2};

  snapshot_.games = {
      {"pc1", "PC 1", "101", "Neon Drift", "", 0x22D3EE, true},
      {"pc1", "PC 1", "102", "Starfall Odyssey", "", 0x22D3EE, true},
      {"pc2", "PC 2", "201", "Iron Crown", "", 0x34D399, true},
      {"pc2", "PC 2", "202", "Crimson Horizon", "", 0x34D399, true},
      {"pc1", "PC 1", "103", "Aether Quest", "", 0x22D3EE, false},
      {"pc2", "PC 2", "203", "Shadow Keep", "", 0x34D399, true},
  };
}

void SyncClient::LoadCachedCatalog() {
  std::string path = cfg_.cache_dir + "/catalog.json";
  std::ifstream f(path);
  if (!f) return;
  try {
    json j;
    f >> j;
    std::vector<GameEntry> loaded;
    if (j.contains("games") && j["games"].is_array()) {
      for (const auto& g : j["games"]) {
        GameEntry e;
        std::string def_id = cfg_.servers.empty() ? "pc1" : cfg_.servers[0].id;
        std::string def_lbl = cfg_.servers.empty() ? "PC 1" : cfg_.servers[0].label;
        e.server_id = g.value("server_id", def_id);
        e.server_label = g.value("server_label", def_lbl);
        e.app_id = g.value("app_id", "");
        e.title = g.value("title", "");
        e.cover_path = g.value("cover_path", "");
        e.accent_rgb = g.value("accent_rgb", 0x22D3EEu);
        e.is_hdr_supported = g.value("is_hdr_supported", false);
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
  try {
    fs::create_directories(cfg_.cache_dir);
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
          {"accent_rgb", g.accent_rgb},
          {"is_hdr_supported", g.is_hdr_supported},
      });
    }
    j["games"] = arr;
    std::string path = cfg_.cache_dir + "/catalog.json";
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
                         int timeout_secs) const {
  CURL* curl = curl_easy_init();
  if (!curl) return false;

  out_body->clear();
  if (out_http_code) *out_http_code = 0;

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, out_body);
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
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

  std::string cert_path = cfg_.moonlight_cert_dir + "/client.pem";
  std::string key_path = cfg_.moonlight_cert_dir + "/key.pem";
  if (use_client_cert) {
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
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, std::min(4, timeout_secs));
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  struct curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, "Connection: close");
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

HostWakeState SyncClient::PollWakeStatusSync(std::vector<ServerRuntimeState>* out_servers,
                                             bool fresh) {
  HostWakeState hs;
  if (demo_mode_) {
    std::lock_guard<std::mutex> lk(snap_mu_);
    if (out_servers) *out_servers = snapshot_.servers;
    return snapshot_.host;
  }
  if (cfg_.wake_api_base.empty()) {
    // Direct Mode (no Companion API): probe each configured server directly via HTTP /serverinfo
    bool any_up = false;
    bool any_wol = false;
    if (out_servers) out_servers->clear();
    for (const auto& sc : cfg_.servers) {
      ServerRuntimeState st;
      st.id = sc.id;
      if (!sc.mac.empty()) any_wol = true;
      if (FetchServerInfo(sc, &st)) {
        st.running = true;
        any_up = true;
      }
      if (out_servers) out_servers->push_back(std::move(st));
    }
    hs.api_ok = false;
    hs.host_up = any_up;
    hs.state = any_up ? "online" : (any_wol ? "offline" : "unknown");
    return hs;
  }
  if (cfg_.wake_token.empty()) {
    hs.token_missing = true;
    hs.auth_failed = true;
    hs.last_error = "No wake token configured";
    return hs;
  }

  std::string body;
  long code = 0;
  std::string url = cfg_.wake_api_base + "/api/handheld/status" + (fresh ? "?fresh=1" : "");
  if (!HttpGet(url, &body, &code, cfg_.wake_token, false, 6)) {
    hs.http_code = code;
    if (code == 401 || code == 403) {
      hs.auth_failed = true;
    }
    hs.last_error = code ? ("HTTP " + std::to_string(code)) : "Wake API unreachable";
    return hs;
  }
  hs.http_code = code;

  try {
    json j = json::parse(body);
    hs.api_ok = true;
    hs.state = j.value("state", "unknown");
    hs.host_up = j.value("host_up", false);
    hs.pending_wake = j.value("pending_wake", false);
    hs.waking_elapsed_secs = j.value("waking_elapsed_secs", 0);
    hs.pause_limit_secs = j.value("pause_limit_secs", 300);
    hs.device_tag = j.value("device", "");

    if (out_servers && j.contains("vms") && j["vms"].is_array()) {
      out_servers->clear();
      for (const auto& vj : j["vms"]) {
        ServerRuntimeState st;
        st.id = vj.value("id", "");
        st.running = vj.value("running", false);
        st.ready = vj.value("ready", false);
        st.busy = vj.value("busy", false);
        st.active_sessions = vj.value("activeSessions", 0);
        st.paused_app = vj.value("paused_app", false);
        st.paused_secs = vj.value("paused_secs", 0);
        st.active_app_name = vj.value("appName", "");
        st.reachable = st.ready;
        out_servers->push_back(std::move(st));
      }
    }
  } catch (...) {
    hs.last_error = "Invalid status JSON";
  }
  return hs;
}

bool SyncClient::SendWakeRequest(std::string* out_message, const std::string& server_id) {
  if (demo_mode_) {
    if (out_message) {
      *out_message = "Wake packet sent (~" + std::to_string(cfg_.wake_eta_secs) + "s boot time)";
    }
    return true;
  }
  if (cfg_.wake_api_base.empty()) {
    // Direct Mode: send native LAN UDP Wake-on-LAN magic packet(s)
    bool any_sent = false;
    for (const auto& s : cfg_.servers) {
      if (!server_id.empty() && s.id != server_id) continue;
      if (!s.mac.empty() && SendWolMagicPacket(s.mac)) any_sent = true;
    }
    if (any_sent) {
      if (out_message) *out_message = "Sent LAN Wake-on-LAN to " + cfg_.host_label + "...";
      return true;
    }
    if (out_message) *out_message = "No MAC address or Companion API configured for wake";
    return false;
  }
  if (cfg_.wake_token.empty()) {
    if (out_message) *out_message = "Console isn't authorized (missing access token)";
    return false;
  }
  std::string body;
  long code = 0;
  std::string url = cfg_.wake_api_base + "/api/handheld/wake";
  if (!HttpPost(url, &body, &code, cfg_.wake_token, 8)) {
    if (out_message) {
      if (code == 401 || code == 403) {
        *out_message = "Console isn't authorized (invalid access token)";
      } else if (code > 0) {
        *out_message = cfg_.host_label + " wake service unavailable";
      } else {
        *out_message = "Cannot reach " + cfg_.host_label + " right now";
      }
    }
    return false;
  }
  try {
    json j = json::parse(body);
    if (out_message) *out_message = j.value("message", "Waking " + cfg_.host_label + "...");
    return j.value("ok", true);
  } catch (...) {
    if (out_message) *out_message = "Waking " + cfg_.host_label + "...";
    return true;
  }
}

bool SyncClient::CancelServerApp(const std::string& server_id) {
  if (demo_mode_) return true;

  // Prefer Companion API POST /api/handheld/close -> host Admin API /api/apps/close.
  // Works reliably for paused/cross-session games and avoids touching :47984 mTLS!
  if (!cfg_.wake_api_base.empty() && !cfg_.wake_token.empty()) {
    std::string body;
    long code = 0;
    std::string url = cfg_.wake_api_base + "/api/handheld/close";
    std::string payload = std::string("{\"server\":\"") + server_id + "\"}";
    if (HttpPost(url, &body, &code, cfg_.wake_token, 12, payload)) {
      return true;
    }
  }

  // Fallback to direct Moonlight HTTPS /cancel (Direct Mode / stock Sunshine)
  for (const auto& s : cfg_.servers) {
    if (s.id != server_id) continue;
    std::string body;
    long code = 0;
    std::string url = "https://" + s.host + ":" + std::to_string(s.https_port) +
                      "/cancel?uniqueid=" + unique_id_ + "&uuid=" + RandomUuid();
    return HttpGet(url, &body, &code, "", true, 5);
  }
  return false;
}

bool SyncClient::QueryServerInfoSync(const std::string& server_id,
                                     ServerRuntimeState* out_state) const {
  if (!out_state) return false;
  for (const auto& s : cfg_.servers) {
    if (s.id != server_id) continue;
    out_state->id = s.id;
    return FetchServerInfo(s, out_state);
  }
  return false;
}

bool SyncClient::CancelAndWaitClear(const std::string& server_id, int timeout_ms) {
  if (demo_mode_) return true;
  CancelServerApp(server_id);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    if (!cfg_.wake_api_base.empty()) {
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

bool SyncClient::FetchServerInfo(const ServerConfig& srv, ServerRuntimeState* state) const {
  std::string body;
  long code = 0;
  // Plain HTTP /serverinfo confirms direct reachability without mTLS load on :47984.
  // In Companion API mode, Vibepollo intentionally reports <currentgame>0</currentgame>
  // on /serverinfo for multi-client support, so never overwrite Companion API busy/appName!
  std::string url = "http://" + srv.host + ":" + std::to_string(srv.http_port) +
                    "/serverinfo?uniqueid=" + unique_id_ + "&uuid=" + RandomUuid();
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
  } else if (cfg_.wake_api_base.empty()) {
    // In Direct Mode (stock Sunshine), <currentgame>0</currentgame> is authoritative
    state->current_game_id.clear();
    state->busy = false;
    state->paused_app = false;
    state->active_app_name.clear();
  }
  return true;
}

SyncClient::FetchAppsStatus SyncClient::FetchServerApps(const ServerConfig& srv,
                                                        std::vector<GameEntry>* out_games) const {
  std::string cert_path = cfg_.moonlight_cert_dir + "/client.pem";
  std::string key_path = cfg_.moonlight_cert_dir + "/key.pem";
  if (!fs::exists(cert_path) || !fs::exists(key_path)) {
    return FetchAppsStatus::AuthOrPairingFailed;
  }

  std::string body;
  long code = 0;
  std::string url = "https://" + srv.host + ":" + std::to_string(srv.https_port) +
                    "/applist?uniqueid=" + unique_id_ + "&uuid=" + RandomUuid();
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

void SyncClient::EnsureCoverArt(GameEntry* game, const ServerConfig& srv) const {
  try {
    std::string cover_dir = cfg_.cache_dir + "/covers";
    fs::create_directories(cover_dir);
    std::string dest = cover_dir + "/" + srv.id + "_" + game->app_id + ".png";
    if (fs::exists(dest) && fs::file_size(dest) > 256) {
      game->cover_path = dest;
      return;
    }

    std::string body;
    long code = 0;
    std::string url = "https://" + srv.host + ":" + std::to_string(srv.https_port) +
                      "/appasset?uniqueid=" + unique_id_ + "&uuid=" + RandomUuid() +
                      "&appid=" + game->app_id + "&AssetType=2&AssetIdx=0";
    if (HttpGet(url, &body, &code, "", true, 12) && body.size() > 256) {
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

  auto tab_mode = static_cast<StreamingTabMode>(streaming_tab_mode_.load());
  bool wifi_just_connected = (!prev_wifi_connected_ && wifi.connected) ||
                             (wifi_reconnect_pending_ && wifi.connected);
  prev_wifi_connected_ = wifi.connected;
  if (wifi.connected) wifi_reconnect_pending_ = false;

  // Skip all server probes and never flash "Syncing..." when offline, AlwaysHide, or no servers configured
  bool should_sync_streaming =
      (tab_mode != StreamingTabMode::AlwaysHide) && !cfg_.servers.empty() && wifi.connected;

  if (!should_sync_streaming) {
    std::lock_guard<std::mutex> lk(snap_mu_);
    snapshot_.wifi = wifi;
    if (!wifi_nets.empty()) snapshot_.wifi_networks = std::move(wifi_nets);
    snapshot_.battery = batt;
    snapshot_.local_rom_count = roms;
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
  // In Direct Mode (wake_api_base empty), api_servers already holds live /serverinfo probes.
  // In Companion API mode, if the API transiently failed (!host.api_ok), preserve last-known
  // busy/paused/appName instead of falsely marking busy servers as idle!
  std::vector<ServerRuntimeState> merged_servers;
  const bool direct_mode = cfg_.wake_api_base.empty();
  for (const auto& sc : cfg_.servers) {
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
      FetchServerInfo(sc, &st);
    }
    merged_servers.push_back(st);
  }

  // Keep existing cached games per server if that server is currently offline/unreachable
  std::vector<GameEntry> existing_games;
  {
    std::lock_guard<std::mutex> lk(snap_mu_);
    existing_games = snapshot_.games;
  }

  int64_t now_epoch = static_cast<int64_t>(std::time(nullptr));

  std::vector<GameEntry> fresh_games;
  bool any_server_updated = false;
  bool any_pairing_failed = false;
  bool any_applist_empty = false;
  int apps_queried = 0;

  bool cert_missing = (!fs::exists(cfg_.moonlight_cert_dir + "/client.pem") ||
                       !fs::exists(cfg_.moonlight_cert_dir + "/key.pem"));

  for (size_t i = 0; i < cfg_.servers.size(); ++i) {
    const auto& sc = cfg_.servers[i];
    const auto& st = merged_servers[i];
    auto& backoff = applist_backoff_[sc.id];

    // Query NVHTTPS /applist only when this server is reachable and either:
    //  - explicit user/boot refresh (fetch_apps == true), OR
    //  - first attempt / backoff timer has elapsed (never retry every 10s on failure or empty list).
    bool due_for_server =
        st.reachable && !paused_.load() && running_.load() &&
        (fetch_apps || backoff.next_applist_epoch == 0 || now_epoch >= backoff.next_applist_epoch);

    if (due_for_server) {
      ++apps_queried;
      std::vector<GameEntry> srv_games;
      FetchAppsStatus fst = FetchServerApps(sc, &srv_games);
      if (fst == FetchAppsStatus::Ok && !srv_games.empty()) {
        backoff.applist_failures = 0;
        backoff.next_applist_epoch = now_epoch + 300;
        any_server_updated = true;
        for (auto& g : srv_games) {
          if (paused_.load() || !running_.load()) break;
          EnsureCoverArt(&g, sc);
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
      // Preserve cached entries for this server without altering backoff on other servers
      for (const auto& old : existing_games) {
        if (old.server_id == sc.id) fresh_games.push_back(old);
      }
    }
  }

  if (any_server_updated) {
    // Sort deterministically: alphabetical by title, then server label
    std::sort(fresh_games.begin(), fresh_games.end(), [](const GameEntry& a, const GameEntry& b) {
      std::string ta = a.title, tb = b.title;
      std::transform(ta.begin(), ta.end(), ta.begin(), [](unsigned char c) { return std::tolower(c); });
      std::transform(tb.begin(), tb.end(), tb.begin(), [](unsigned char c) { return std::tolower(c); });
      if (ta != tb) return ta < tb;
      return a.server_label < b.server_label;
    });
    SaveCachedCatalog(fresh_games);
  }

  std::fprintf(stderr, "[sync] wifi=%d host=%s api_ok=%d auth_fail=%d games=%zu nets=%zu apps_queried=%d\n",
               wifi.connected ? 1 : 0, host.state.c_str(), host.api_ok ? 1 : 0,
               host.auth_failed ? 1 : 0, fresh_games.size(), wifi_nets.size(), apps_queried);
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
      snapshot_.pairing_failed = false;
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

  while (running_.load()) {
    bool fetch_apps = false;
    bool explicit_refresh = false;
    bool tab_wake = false;
    int64_t last_stream_epoch = 0;
    {
      std::unique_lock<std::mutex> lk(wake_mu_);
      while (running_.load() && paused_.load()) {
        wake_cv_.wait(lk, [&] { return !paused_.load() || !running_.load(); });
      }
      if (!running_.load()) break;

      if (!refresh_requested_ && !tab_sync_requested_) {
        wake_cv_.wait_for(lk, std::chrono::seconds(kLocalTelemetryIntervalSecs), [&] {
          return refresh_requested_ || tab_sync_requested_ || paused_.load() || !running_.load();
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
      last_stream_epoch = last_streaming_sync_epoch_;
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
  }
}

}  // namespace kk
