#include "retro_store.h"
#include "retro_library.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

size_t WriteToStringCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* out = static_cast<std::string*>(userdata);
  size_t total = size * nmemb;
  out->append(ptr, total);
  return total;
}

size_t HeaderCaptureCb(char* buffer, size_t size, size_t nitems, void* userdata) {
  auto* out_etag = static_cast<std::string*>(userdata);
  size_t total = size * nitems;
  std::string line(buffer, total);
  std::string low = line;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (low.rfind("etag:", 0) == 0) {
    std::string val = line.substr(5);
    while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
    while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ')) val.pop_back();
    if (!val.empty()) *out_etag = val;
  }
  return total;
}

struct FileWriteCtx {
  FILE* fp = nullptr;
  const std::atomic<bool>* cancel = nullptr;
  bool cancelled = false;
};

size_t WriteToFileCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* ctx = static_cast<FileWriteCtx*>(userdata);
  if (ctx->cancel && ctx->cancel->load()) {
    ctx->cancelled = true;
    return 0;
  }
  return std::fwrite(ptr, size, nmemb, ctx->fp);
}

int CancelProgressCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  auto* ctx = static_cast<FileWriteCtx*>(clientp);
  if (ctx && ctx->cancel && ctx->cancel->load()) {
    ctx->cancelled = true;
    return 1;
  }
  return 0;
}

uint64_t Fnv1a64(const std::string& s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

std::string HexHash64(const std::string& s) {
  char hex[24];
  std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(Fnv1a64(s)));
  return std::string(hex);
}

bool ReadWholeFileIfFresh(const fs::path& p, int64_t max_age_secs, std::string* out) {
  std::error_code ec;
  if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) return false;
  if (max_age_secs > 0) {
    auto ftime = fs::last_write_time(p, ec);
    if (ec) return false;
    auto age = std::chrono::duration_cast<std::chrono::seconds>(
                   fs::file_time_type::clock::now() - ftime)
                   .count();
    if (age > max_age_secs) return false;
  }
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return !out->empty();
}

void WriteAtomicFile(const fs::path& p, const std::string& data) {
  std::error_code ec;
  if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
  fs::path tmp = p.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) return;
  }
  fs::rename(tmp, p, ec);
}

std::string SanitizeFilterValue(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (c == '"' || c == '\\' || c < 0x20) continue;
    out.push_back(static_cast<char>(c));
  }
  return out;
}

std::string TrimTrailingSlash(std::string s) {
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

std::string ExtractExtFromUri(const std::string& uri, const std::string& fallback) {
  std::string clean = uri;
  auto q = clean.find('?');
  if (q != std::string::npos) clean.resize(q);
  auto dot = clean.rfind('.');
  auto slash = clean.rfind('/');
  if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
    std::string ext = clean.substr(dot);
    if (ext.size() >= 2 && ext.size() <= 6) {
      std::transform(ext.begin(), ext.end(), ext.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return ext;
    }
  }
  return fallback;
}

void ParseApiError(long http_code, const std::string& body, StoreError* out_err) {
  if (!out_err) return;
  out_err->http_code = http_code;
  out_err->aip_status.clear();
  out_err->message.clear();

  try {
    auto j = json::parse(body);
    if (j.contains("error") && j["error"].is_object()) {
      out_err->aip_status = j["error"].value("status", "");
      out_err->message = j["error"].value("message", "");
    } else if (j.contains("error") && j["error"].is_string()) {
      out_err->message = j["error"].get<std::string>();
    }
  } catch (...) {
  }

  if (http_code == 401 || out_err->aip_status == "UNAUTHENTICATED") {
    out_err->kind = StoreErrorKind::Unauthorized;
    if (out_err->aip_status.empty()) out_err->aip_status = "UNAUTHENTICATED";
  } else if (http_code == 403 || out_err->aip_status == "PERMISSION_DENIED") {
    out_err->kind = StoreErrorKind::Forbidden;
    if (out_err->aip_status.empty()) out_err->aip_status = "PERMISSION_DENIED";
  } else if (http_code == 404 || out_err->aip_status == "NOT_FOUND") {
    out_err->kind = StoreErrorKind::NotFound;
    if (out_err->aip_status.empty()) out_err->aip_status = "NOT_FOUND";
  } else if (http_code == 429 || out_err->aip_status == "RESOURCE_EXHAUSTED") {
    out_err->kind = StoreErrorKind::RateLimited;
    if (out_err->aip_status.empty()) out_err->aip_status = "RESOURCE_EXHAUSTED";
  } else if (http_code >= 500) {
    out_err->kind = StoreErrorKind::ServerError;
    if (out_err->aip_status.empty()) out_err->aip_status = "INTERNAL";
  } else {
    out_err->kind = StoreErrorKind::NetworkError;
  }
}

}  // namespace

RetroStoreClient::RetroStoreClient(const AppConfig& cfg, int hardware_tier, bool demo_mode)
    : cfg_(cfg), hardware_tier_(std::clamp(hardware_tier, 1, 3)), demo_mode_(demo_mode) {}

void RetroStoreClient::UpdateConfig(const AppConfig& cfg, int hardware_tier) {
  bool clear_needed = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    int new_tier = std::clamp(hardware_tier, 1, 3);
    if (EffectiveRetroApiBase(cfg_) != EffectiveRetroApiBase(cfg) ||
        EffectiveRetroToken(cfg_) != EffectiveRetroToken(cfg) ||
        hardware_tier_ != new_tier) {
      clear_needed = true;
    }
    cfg_ = cfg;
    hardware_tier_ = new_tier;
  }
  if (clear_needed) {
    ClearApiCaches();
  }
}

std::string RetroStoreClient::BaseUrl() const {
  std::lock_guard<std::mutex> lk(mu_);
  return TrimTrailingSlash(EffectiveRetroApiBase(cfg_));
}

std::string RetroStoreClient::Token() const {
  std::lock_guard<std::mutex> lk(mu_);
  return EffectiveRetroToken(cfg_);
}

std::string RetroStoreClient::UrlEncode(const std::string& s) {
  std::string out;
  out.reserve(s.size() * 2);
  static const char* kHex = "0123456789ABCDEF";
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

std::string RetroStoreClient::LookupSystemDisplayName(const std::string& sys_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = system_names_.find(sys_id);
  if (it != system_names_.end() && !it->second.empty()) return it->second;
  std::string art, svg, name;
  RetroLibrary::ResolveSystemAssets(sys_id, &art, &svg, &name);
  return name.empty() ? sys_id : name;
}

bool RetroStoreClient::HttpGetJson(const std::string& rel_path_and_query,
                                   std::string* out_body,
                                   long* out_http_code,
                                   const std::string& if_none_match,
                                   std::string* out_etag,
                                   StoreError* out_err,
                                   int timeout_secs) const {
  std::string base = BaseUrl();
  std::string tok = Token();
  if (base.empty()) {
    if (out_err) {
      out_err->kind = StoreErrorKind::Offline;
      out_err->message = "No catalog server configured.";
    }
    return false;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    if (out_err) {
      out_err->kind = StoreErrorKind::NetworkError;
      out_err->message = "Failed to initialize HTTP client.";
    }
    return false;
  }

  std::string url = base + rel_path_and_query;
  std::string resp_body;
  std::string resp_etag;
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Connection: close");
  hdrs = curl_slist_append(hdrs, "Accept: application/json");
  if (!tok.empty()) {
    std::string auth = "Authorization: Bearer " + tok;
    hdrs = curl_slist_append(hdrs, auth.c_str());
  }
  if (!if_none_match.empty()) {
    std::string inm = "If-None-Match: " + if_none_match;
    hdrs = curl_slist_append(hdrs, inm.c_str());
  }

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToStringCb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_body);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HeaderCaptureCb);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp_etag);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 2L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeout_secs));
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  CURLcode res = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);

  if (out_http_code) *out_http_code = code;
  if (out_etag && !resp_etag.empty()) *out_etag = resp_etag;

  if (res != CURLE_OK) {
    if (out_err) {
      out_err->kind = StoreErrorKind::NetworkError;
      out_err->http_code = code;
      out_err->message = curl_easy_strerror(res);
    }
    return false;
  }

  if (code == 304) {
    if (out_err) out_err->kind = StoreErrorKind::None;
    return true;
  }
  if (code < 200 || code >= 300) {
    ParseApiError(code, resp_body, out_err);
    return false;
  }

  if (out_body) *out_body = std::move(resp_body);
  if (out_err) out_err->kind = StoreErrorKind::None;
  return true;
}

std::string RetroStoreClient::ApiCacheDir() const {
  std::string cdir;
  {
    std::lock_guard<std::mutex> lk(mu_);
    cdir = cfg_.cache_dir;
  }
  if (cdir.empty()) cdir = "/tmp/kk-game-box-cache";
  return cdir + "/store-api";
}

void RetroStoreClient::ClearApiCaches() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    systems_etag_.clear();
    systems_loaded_this_session_ = false;
    page_lru_.clear();
    page_cache_.clear();
    detail_lru_.clear();
    detail_cache_.clear();
  }
  std::error_code ec;
  fs::remove_all(fs::path(ApiCacheDir()), ec);
}

void RetroStoreClient::PruneApiCacheIfNeeded() const {
  fs::path root(ApiCacheDir());
  std::error_code ec;
  if (!fs::exists(root, ec)) return;
  struct Entry {
    fs::path path;
    uint64_t size = 0;
    fs::file_time_type mtime;
  };
  std::vector<Entry> entries;
  uint64_t total = 0;
  for (const auto& it : fs::recursive_directory_iterator(root, ec)) {
    if (!it.is_regular_file(ec)) continue;
    uint64_t sz = it.file_size(ec);
    total += sz;
    entries.push_back({it.path(), sz, it.last_write_time(ec)});
  }
  if (total <= kMaxStoreApiBytes) return;
  std::sort(entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
  uint64_t target = (kMaxStoreApiBytes * 75) / 100;
  for (const auto& e : entries) {
    if (total <= target) break;
    fs::remove(e.path, ec);
    total = (total > e.size) ? (total - e.size) : 0;
  }
}

bool RetroStoreClient::ParseSystemsJson(const std::string& body,
                                        std::vector<StoreSystem>* out_list) const {
  try {
    auto j = json::parse(body);
    std::vector<StoreSystem> list;
    if (j.contains("systems") && j["systems"].is_array()) {
      for (const auto& sj : j["systems"]) {
        StoreSystem s;
        s.system_id = sj.value("systemId", "");
        s.display_name = sj.value("displayName", s.system_id);
        s.default_tier = sj.value("defaultTier", 1);
        s.game_count = sj.value("gameCount", 0);
        s.total_size_bytes = sj.value("totalSizeBytes", uint64_t{0});
        s.update_time = sj.value("updateTime", "");
        if (sj.contains("genres") && sj["genres"].is_array()) {
          for (const auto& g : sj["genres"]) {
            if (g.is_string()) s.genres.push_back(g.get<std::string>());
          }
        }
        if (s.system_id.empty() || s.game_count <= 0) continue;
        std::string fallback_name;
        RetroLibrary::ResolveSystemAssets(s.system_id, &s.art_path, &s.logo_svg_path, &fallback_name);
        if (s.display_name.empty()) s.display_name = fallback_name;
        list.push_back(std::move(s));
      }
    }
    if (out_list) *out_list = std::move(list);
    return true;
  } catch (...) {
    return false;
  }
}

bool RetroStoreClient::ParseGamesPageJson(const std::string& body, const std::string& sys, int sk,
                                          StoreGamesPage* out_page) const {
  try {
    auto j = json::parse(body);
    StoreGamesPage page;
    page.total_size = j.value("totalSize", 0);
    page.skip = sk;
    page.next_page_token = j.value("nextPageToken", "");

    if (j.contains("letterIndex") && j["letterIndex"].is_array()) {
      for (const auto& lj : j["letterIndex"]) {
        StoreLetterBucket b;
        b.letter = lj.value("letter", "");
        b.skip = lj.value("skip", 0);
        b.count = lj.value("count", 0);
        if (!b.letter.empty()) page.letter_index.push_back(std::move(b));
      }
    }

    if (j.contains("games") && j["games"].is_array()) {
      page.games.reserve(j["games"].size());
      for (const auto& gj : j["games"]) {
        StoreGame g;
        g.game_id = gj.value("gameId", "");
        g.system_id = gj.value("systemId", sys == "-" ? "" : sys);
        g.system_name = LookupSystemDisplayName(g.system_id);
        g.title = gj.value("title", "");
        g.filename = gj.value("filename", "");
        g.size_bytes = gj.value("sizeBytes", uint64_t{0});
        g.min_tier = gj.value("minTier", 1);
        g.release_year = gj.value("releaseYear", 0);
        g.genre = gj.value("genre", "");
        g.players = gj.value("players", "");
        g.boxart_uri = gj.value("boxartUri", "");
        g.has_video = gj.value("hasVideo", false);
        g.is_directory = gj.value("isDirectory", false);
        g.detail_loaded = false;
        if (!g.game_id.empty() && !g.title.empty()) {
          page.games.push_back(std::move(g));
        }
      }
    }
    if (out_page) *out_page = std::move(page);
    return true;
  } catch (...) {
    return false;
  }
}

bool RetroStoreClient::ParseGameDetailJson(const std::string& body, const std::string& system_id,
                                           const std::string& game_id, StoreGame* out_game) const {
  try {
    auto gj = json::parse(body);
    StoreGame g;
    g.game_id = gj.value("gameId", game_id);
    g.system_id = gj.value("systemId", system_id);
    g.system_name = LookupSystemDisplayName(g.system_id);
    g.title = gj.value("title", "");
    g.filename = gj.value("filename", "");
    g.size_bytes = gj.value("sizeBytes", uint64_t{0});
    g.sha256 = gj.value("sha256", "");
    g.min_tier = gj.value("minTier", 1);
    g.release_year = gj.value("releaseYear", 0);
    g.genre = gj.value("genre", "");
    g.players = gj.value("players", "");
    g.description = gj.value("description", "");
    g.boxart_uri = gj.value("boxartUri", "");
    g.video_uri = gj.value("videoUri", "");
    g.download_uri = gj.value("downloadUri", "");
    g.has_video = gj.value("hasVideo", !g.video_uri.empty());
    g.is_directory = gj.value("isDirectory", false);
    g.archive_format = gj.value("archiveFormat", "");
    g.detail_loaded = true;

    if (gj.contains("files") && gj["files"].is_array()) {
      for (const auto& fj : gj["files"]) {
        StoreFilePart p;
        p.filename = fj.value("filename", "");
        p.size_bytes = fj.value("sizeBytes", uint64_t{0});
        p.download_uri = fj.value("downloadUri", "");
        if (!p.filename.empty() && !p.download_uri.empty()) {
          g.files.push_back(std::move(p));
        }
      }
    }
    if (out_game) *out_game = std::move(g);
    return true;
  } catch (...) {
    return false;
  }
}

bool RetroStoreClient::FetchSystems(std::vector<StoreSystem>* out_systems, StoreError* out_err,
                                    bool force_refresh) {
  if (demo_mode_) {
    if (out_systems) *out_systems = DemoSystems();
    if (out_err) out_err->kind = StoreErrorKind::None;
    return true;
  }

  if (force_refresh) {
    ClearApiCaches();
  }

  std::string etag;
  int tier = 2;
  {
    std::lock_guard<std::mutex> lk(mu_);
    tier = hardware_tier_;
    if (!force_refresh && systems_loaded_this_session_ && !cached_systems_.empty()) {
      if (out_systems) *out_systems = cached_systems_;
      if (out_err) out_err->kind = StoreErrorKind::None;
      return true;
    }
    if (!force_refresh) etag = systems_etag_;
  }

  // Hydrate persisted systems + ETag from disk on first call so server returns 304 Not Modified!
  fs::path sys_json_path = fs::path(ApiCacheDir()) / ("systems_t" + std::to_string(tier) + ".json");
  fs::path sys_etag_path = fs::path(ApiCacheDir()) / ("systems_t" + std::to_string(tier) + ".etag");
  bool have_disk_systems = false;
  if (!force_refresh && etag.empty()) {
    std::string disk_json, disk_etag;
    if (ReadWholeFileIfFresh(sys_json_path, 0, &disk_json)) {
      std::vector<StoreSystem> disk_list;
      if (ParseSystemsJson(disk_json, &disk_list) && !disk_list.empty()) {
        have_disk_systems = true;
        if (ReadWholeFileIfFresh(sys_etag_path, 0, &disk_etag)) {
          while (!disk_etag.empty() &&
                 (disk_etag.back() == '\n' || disk_etag.back() == '\r' || disk_etag.back() == ' ')) {
            disk_etag.pop_back();
          }
          etag = disk_etag;
        }
        std::lock_guard<std::mutex> lk(mu_);
        cached_systems_ = std::move(disk_list);
        systems_etag_ = etag;
        system_names_.clear();
        for (const auto& s : cached_systems_) system_names_[s.system_id] = s.display_name;
      }
    }
  }

  std::string filter = "default_tier<=" + std::to_string(tier);
  std::string path = "/api/retro/systems?filter=" + UrlEncode(filter);
  std::string body;
  long code = 0;
  std::string new_etag;

  if (!HttpGetJson(path, &body, &code, etag, &new_etag, out_err, 10)) {
    // Graceful fallback to disk cache if server is briefly rate-limited/unreachable (not auth/scope error)
    if (have_disk_systems && out_err &&
        out_err->kind != StoreErrorKind::Unauthorized &&
        out_err->kind != StoreErrorKind::Forbidden) {
      std::lock_guard<std::mutex> lk(mu_);
      if (!cached_systems_.empty()) {
        if (out_systems) *out_systems = cached_systems_;
        out_err->kind = StoreErrorKind::None;
        return true;
      }
    }
    return false;
  }

  if (code == 304) {
    std::lock_guard<std::mutex> lk(mu_);
    systems_loaded_this_session_ = true;
    if (out_systems) *out_systems = cached_systems_;
    return true;
  }

  std::vector<StoreSystem> list;
  if (!ParseSystemsJson(body, &list)) {
    if (out_err) {
      out_err->kind = StoreErrorKind::ServerError;
      out_err->message = "Invalid catalog response.";
    }
    return false;
  }

  // If catalog ETag changed on server, clear stale page/detail caches so updated data appears!
  bool etag_changed = (!etag.empty() && !new_etag.empty() && new_etag != etag);
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (etag_changed) {
      page_lru_.clear();
      page_cache_.clear();
      detail_lru_.clear();
      detail_cache_.clear();
    }
    if (!new_etag.empty()) systems_etag_ = new_etag;
    systems_loaded_this_session_ = true;
    cached_systems_ = list;
    system_names_.clear();
    for (const auto& s : list) system_names_[s.system_id] = s.display_name;
  }
  if (etag_changed) {
    std::error_code ec;
    fs::remove_all(fs::path(ApiCacheDir()) / "pages", ec);
    fs::remove_all(fs::path(ApiCacheDir()) / "details", ec);
  }
  WriteAtomicFile(sys_json_path, body);
  if (!new_etag.empty()) WriteAtomicFile(sys_etag_path, new_etag);
  if (out_systems) *out_systems = std::move(list);
  return true;
}

bool RetroStoreClient::TryGetCachedGamesPage(const std::string& system_id,
                                             const std::string& search_query,
                                             const std::string& genre,
                                             int skip,
                                             int page_size,
                                             StoreGamesPage* out_page) const {
  int tier = 2;
  std::string sys = system_id.empty() ? "-" : system_id;
  int ps = std::clamp(page_size, 10, 100);
  int sk = std::max(0, skip);
  std::string key;
  {
    std::lock_guard<std::mutex> lk(mu_);
    tier = hardware_tier_;
    key = std::to_string(tier) + "|" + sys + "|" + search_query + "|" + genre + "|" +
          std::to_string(sk) + "|" + std::to_string(ps);
    auto it = page_cache_.find(key);
    if (it != page_cache_.end()) {
      page_lru_.splice(page_lru_.begin(), page_lru_, it->second.second);
      if (out_page) *out_page = it->second.first;
      return true;
    }
  }

  // Check bounded disk cache (zero network!)
  fs::path disk_p = fs::path(ApiCacheDir()) / "pages" / (HexHash64(key) + ".json");
  std::string body;
  if (ReadWholeFileIfFresh(disk_p, kDiskApiCacheTtlSecs, &body)) {
    StoreGamesPage page;
    if (ParseGamesPageJson(body, sys, sk, &page)) {
      std::lock_guard<std::mutex> lk(mu_);
      if (page_cache_.size() >= kMaxPageCacheEntries && !page_lru_.empty()) {
        page_cache_.erase(page_lru_.back());
        page_lru_.pop_back();
      }
      page_lru_.push_front(key);
      page_cache_[key] = {page, page_lru_.begin()};
      if (out_page) *out_page = std::move(page);
      return true;
    }
  }
  return false;
}

bool RetroStoreClient::FetchGamesPage(const std::string& system_id,
                                      const std::string& search_query,
                                      const std::string& genre,
                                      int skip,
                                      int page_size,
                                      StoreGamesPage* out_page,
                                      StoreError* out_err,
                                      bool force_refresh) {
  if (demo_mode_) {
    if (out_page) *out_page = DemoGamesPage(system_id, search_query);
    if (out_err) out_err->kind = StoreErrorKind::None;
    return true;
  }

  if (!force_refresh &&
      TryGetCachedGamesPage(system_id, search_query, genre, skip, page_size, out_page)) {
    if (out_err) out_err->kind = StoreErrorKind::None;
    return true;
  }

  int tier = 2;
  {
    std::lock_guard<std::mutex> lk(mu_);
    tier = hardware_tier_;
  }

  std::string sys = system_id.empty() ? "-" : system_id;
  std::string filter = "min_tier<=" + std::to_string(tier);
  std::string clean_q = SanitizeFilterValue(search_query);
  if (!clean_q.empty()) {
    filter += " AND title:\"" + clean_q + "\"";
  }
  std::string clean_g = SanitizeFilterValue(genre);
  if (!clean_g.empty()) {
    filter += " AND genre=\"" + clean_g + "\"";
  }

  int ps = std::clamp(page_size, 10, 100);
  int sk = std::max(0, skip);
  std::string path = "/api/retro/systems/" + UrlEncode(sys) + "/games?filter=" + UrlEncode(filter) +
                     "&order_by=" + UrlEncode("title asc") +
                     "&view=BASIC&page_size=" + std::to_string(ps) +
                     "&skip=" + std::to_string(sk);

  std::string body;
  long code = 0;
  if (!HttpGetJson(path, &body, &code, "", nullptr, out_err, 12)) {
    return false;
  }

  StoreGamesPage page;
  if (!ParseGamesPageJson(body, sys, sk, &page)) {
    if (out_err) {
      out_err->kind = StoreErrorKind::ServerError;
      out_err->message = "Invalid game list response.";
    }
    return false;
  }

  std::string key = std::to_string(tier) + "|" + sys + "|" + search_query + "|" + genre + "|" +
                    std::to_string(sk) + "|" + std::to_string(ps);
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = page_cache_.find(key);
    if (it != page_cache_.end()) {
      page_lru_.erase(it->second.second);
      page_cache_.erase(it);
    } else if (page_cache_.size() >= kMaxPageCacheEntries && !page_lru_.empty()) {
      page_cache_.erase(page_lru_.back());
      page_lru_.pop_back();
    }
    page_lru_.push_front(key);
    page_cache_[key] = {page, page_lru_.begin()};
  }
  WriteAtomicFile(fs::path(ApiCacheDir()) / "pages" / (HexHash64(key) + ".json"), body);
  PruneApiCacheIfNeeded();

  if (out_page) *out_page = std::move(page);
  return true;
}

bool RetroStoreClient::TryGetCachedDetail(const std::string& system_id, const std::string& game_id,
                                          StoreGame* out_game) const {
  std::string key = system_id + "/" + game_id;
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = detail_cache_.find(key);
    if (it != detail_cache_.end()) {
      detail_lru_.splice(detail_lru_.begin(), detail_lru_, it->second.second);
      if (out_game) *out_game = it->second.first;
      return true;
    }
  }
  // Check bounded disk cache so revisiting games across sessions hits disk with zero network!
  fs::path disk_p = fs::path(ApiCacheDir()) / "details" / (HexHash64(key) + ".json");
  std::string body;
  if (ReadWholeFileIfFresh(disk_p, kDiskApiCacheTtlSecs * 3, &body)) {
    StoreGame g;
    if (ParseGameDetailJson(body, system_id, game_id, &g)) {
      std::lock_guard<std::mutex> lk(mu_);
      if (detail_cache_.size() >= kMaxDetailCacheEntries && !detail_lru_.empty()) {
        detail_cache_.erase(detail_lru_.back());
        detail_lru_.pop_back();
      }
      detail_lru_.push_front(key);
      detail_cache_[key] = {g, detail_lru_.begin()};
      if (out_game) *out_game = std::move(g);
      return true;
    }
  }
  return false;
}

bool RetroStoreClient::FetchGameDetail(const std::string& system_id,
                                       const std::string& game_id,
                                       StoreGame* out_game,
                                       StoreError* out_err) {
  if (TryGetCachedDetail(system_id, game_id, out_game)) {
    if (out_err) out_err->kind = StoreErrorKind::None;
    return true;
  }
  if (demo_mode_) {
    auto page = DemoGamesPage(system_id, "");
    for (auto& g : page.games) {
      if (g.game_id == game_id) {
        g.detail_loaded = true;
        if (out_game) *out_game = g;
        if (out_err) out_err->kind = StoreErrorKind::None;
        return true;
      }
    }
    return false;
  }

  std::string path = "/api/retro/systems/" + UrlEncode(system_id) + "/games/" +
                     UrlEncode(game_id) + "?view=FULL";
  std::string body;
  long code = 0;
  if (!HttpGetJson(path, &body, &code, "", nullptr, out_err, 10)) {
    return false;
  }

  StoreGame g;
  if (!ParseGameDetailJson(body, system_id, game_id, &g)) {
    if (out_err) {
      out_err->kind = StoreErrorKind::ServerError;
      out_err->message = "Invalid game detail response.";
    }
    return false;
  }

  std::string key = system_id + "/" + game_id;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (detail_cache_.size() >= kMaxDetailCacheEntries && !detail_lru_.empty()) {
      const std::string& victim = detail_lru_.back();
      detail_cache_.erase(victim);
      detail_lru_.pop_back();
    }
    detail_lru_.push_front(key);
    detail_cache_[key] = {g, detail_lru_.begin()};
  }
  WriteAtomicFile(fs::path(ApiCacheDir()) / "details" / (HexHash64(key) + ".json"), body);
  PruneApiCacheIfNeeded();

  if (out_game) *out_game = std::move(g);
  return true;
}

std::string RetroStoreClient::MediaCachePath(const std::string& rel_uri,
                                             const std::string& subkind) const {
  std::string cdir;
  {
    std::lock_guard<std::mutex> lk(mu_);
    cdir = cfg_.cache_dir;
  }
  if (cdir.empty()) cdir = "/tmp/kk-game-box-cache";
  char hex[24];
  std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(Fnv1a64(rel_uri)));
  std::string fallback_ext = (subkind == "videos") ? ".mp4" : ".png";
  std::string ext = ExtractExtFromUri(rel_uri, fallback_ext);
  return cdir + "/store-media/" + subkind + "/" + std::string(hex) + ext;
}

std::string RetroStoreClient::FindCachedMedia(const std::string& rel_uri,
                                              const std::string& subkind) const {
  if (rel_uri.empty()) return "";
  std::string p = MediaCachePath(rel_uri, subkind);
  std::error_code ec;
  if (fs::exists(p, ec) && fs::file_size(p, ec) > 0) return p;
  return "";
}

void RetroStoreClient::PruneMediaCacheIfNeeded() const {
  std::string cdir;
  {
    std::lock_guard<std::mutex> lk(mu_);
    cdir = cfg_.cache_dir;
  }
  if (cdir.empty()) return;
  fs::path root = fs::path(cdir) / "store-media";
  std::error_code ec;
  if (!fs::exists(root, ec)) return;

  struct Entry {
    fs::path path;
    uint64_t size = 0;
    fs::file_time_type mtime;
  };
  std::vector<Entry> entries;
  uint64_t total = 0;
  for (const auto& it : fs::recursive_directory_iterator(root, ec)) {
    if (!it.is_regular_file(ec)) continue;
    uint64_t sz = it.file_size(ec);
    total += sz;
    entries.push_back({it.path(), sz, it.last_write_time(ec)});
  }
  if (total <= kMaxStoreMediaBytes) return;

  std::sort(entries.begin(), entries.end(),
            [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
  uint64_t target = (kMaxStoreMediaBytes * 80) / 100;
  for (const auto& e : entries) {
    if (total <= target) break;
    fs::remove(e.path, ec);
    total = (total > e.size) ? (total - e.size) : 0;
  }
}

bool RetroStoreClient::FetchMediaToCache(const std::string& rel_uri,
                                         const std::string& subkind,
                                         std::string* out_local_path,
                                         const std::atomic<bool>* cancel_flag) {
  if (rel_uri.empty() || demo_mode_) return false;
  std::string dest = MediaCachePath(rel_uri, subkind);
  std::error_code ec;
  if (fs::exists(dest, ec) && fs::file_size(dest, ec) > 0) {
    // Touch mtime for LRU freshness
    fs::last_write_time(dest, fs::file_time_type::clock::now(), ec);
    if (out_local_path) *out_local_path = dest;
    return true;
  }

  std::string base = BaseUrl();
  std::string tok = Token();
  if (base.empty()) return false;

  fs::path dp(dest);
  fs::create_directories(dp.parent_path(), ec);
  std::string part = dest + ".part";

  FILE* fp = std::fopen(part.c_str(), "wb");
  if (!fp) return false;

  CURL* curl = curl_easy_init();
  if (!curl) {
    std::fclose(fp);
    fs::remove(part, ec);
    return false;
  }

  std::string url = (rel_uri.rfind("http://", 0) == 0 || rel_uri.rfind("https://", 0) == 0)
                        ? rel_uri
                        : (base + rel_uri);
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Connection: close");
  if (!tok.empty()) {
    std::string auth = "Authorization: Bearer " + tok;
    hdrs = curl_slist_append(hdrs, auth.c_str());
  }

  FileWriteCtx ctx{fp, cancel_flag, false};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteToFileCb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CancelProgressCb);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, (subkind == "videos") ? 25L : 10L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  CURLcode res = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  std::fclose(fp);

  if (res != CURLE_OK || ctx.cancelled || code < 200 || code >= 300 ||
      fs::file_size(part, ec) == 0) {
    fs::remove(part, ec);
    return false;
  }

  fs::rename(part, dest, ec);
  if (ec) {
    fs::remove(part, ec);
    return false;
  }
  PruneMediaCacheIfNeeded();
  if (out_local_path) *out_local_path = dest;
  return true;
}

std::string RetroStoreClient::FriendlyErrorBadge(const StoreError& err) {
  switch (err.kind) {
    case StoreErrorKind::Unauthorized: return "ACCESS REVOKED";
    case StoreErrorKind::Forbidden: return "NOT ENABLED";
    case StoreErrorKind::RateLimited: return "PLEASE WAIT";
    case StoreErrorKind::Offline: return "NOT CONFIGURED";
    case StoreErrorKind::NotFound: return "NOT FOUND";
    default: return "STORE OFFLINE";
  }
}

std::string RetroStoreClient::FriendlyErrorTitle(const StoreError& err) {
  switch (err.kind) {
    case StoreErrorKind::Unauthorized: return "Re-Enroll This Console";
    case StoreErrorKind::Forbidden: return "Retro Store Not Enabled";
    case StoreErrorKind::RateLimited: return "Store Temporarily Busy";
    case StoreErrorKind::Offline: return "Game Store Not Configured";
    default: return "Game Store Unavailable";
  }
}

std::string RetroStoreClient::FriendlyErrorBody(const StoreError& err) {
  switch (err.kind) {
    case StoreErrorKind::Unauthorized:
      return "Your server token is invalid or was revoked. Open Settings -> Server & Account to "
             "re-enroll this console, or press (B) to play local Retro games.";
    case StoreErrorKind::Forbidden:
      return "Online Retro Store access isn't enabled for this device on the server. "
             "Ask the server admin to enable Retro Store scope, or press (B) for local games.";
    case StoreErrorKind::RateLimited:
      return "Too many catalog requests in a short time. Wait a few seconds and press (Y) to retry.";
    case StoreErrorKind::Offline:
      return "No online ROM catalog server is connected yet. Open Settings -> Server & Account to "
             "connect a server, or press (B) for your local Retro library.";
    default:
      return "Couldn't reach your online ROM catalog right now. Your local Retro games "
             "are still ready to play offline — press (Y) to retry or (B) to return to Retro.";
  }
}

std::vector<StoreSystem> RetroStoreClient::DemoSystems() const {
  int tier = hardware_tier_;
  struct Spec { const char* id; const char* name; int min_tier; int cnt; uint64_t bytes; };
  const std::vector<Spec> all = {
      {"psx", "PlayStation", 1, 184, 74200000000ULL},
      {"snes", "SNES", 1, 240, 480000000ULL},
      {"gba", "GBA", 1, 210, 1800000000ULL},
      {"megadrive", "Genesis", 1, 156, 320000000ULL},
      {"fbneo", "FBNeo", 1, 310, 4200000000ULL},
      {"gbc", "GBC", 1, 120, 140000000ULL},
      {"dreamcast", "Dreamcast", 2, 48, 28900000000ULL},
      {"psp", "PSP", 2, 64, 34100000000ULL},
      {"n64", "N64", 2, 72, 2200000000ULL},
      {"nds", "Nintendo DS", 2, 85, 6800000000ULL},
  };
  std::vector<StoreSystem> out;
  for (const auto& sp : all) {
    if (sp.min_tier > tier) continue;
    StoreSystem s;
    s.system_id = sp.id;
    s.display_name = sp.name;
    s.default_tier = sp.min_tier;
    s.game_count = sp.cnt;
    s.total_size_bytes = sp.bytes;
    std::string fn;
    RetroLibrary::ResolveSystemAssets(s.system_id, &s.art_path, &s.logo_svg_path, &fn);
    out.push_back(std::move(s));
  }
  return out;
}

StoreGamesPage RetroStoreClient::DemoGamesPage(const std::string& system_id,
                                               const std::string& search_query) const {
  StoreGamesPage page;
  std::string sys = (system_id.empty() || system_id == "-") ? "psx" : system_id;
  auto mk = [&](const char* gid, const char* title, const char* fn, uint64_t mb,
                int yr, const char* genre, const char* pl, const char* desc) {
    StoreGame g;
    g.game_id = gid;
    g.system_id = sys;
    g.system_name = (sys == "psx") ? "PlayStation" : "SNES";
    g.title = title;
    g.filename = fn;
    g.size_bytes = mb * 1024ULL * 1024ULL;
    g.min_tier = 1;
    g.release_year = yr;
    g.genre = genre;
    g.players = pl;
    g.description = desc;
    g.download_uri = "/api/retro/systems/" + sys + "/games/" + std::string(gid) + ":download";
    g.detail_loaded = true;
    return g;
  };

  std::vector<StoreGame> all = {
      mk("castlevania-sotn", "Castlevania: Symphony of the Night", "Castlevania: Symphony of the Night.rom", 384, 1997,
         "Action RPG", "1", "Explore Dracula's inverted gothic castle as Alucard in the genre-defining classic."),
      mk("crash-warped", "Crash Bandicoot: Warped", "Crash Bandicoot - Warped.chd", 212, 1998,
         "Platform", "1", "Time-traveling platforming action across medieval castles, Egypt, and futuristic cities."),
      mk("ff7-disc1", "Final Fantasy VII (Disc 1)", "Final Fantasy VII.m3u", 518, 1997,
         "RPG", "1", "Join Cloud Strife and AVALANCHE in Midgar to uncover Shinra's secrets and stop Sephiroth."),
      mk("gran-turismo-2", "Gran Turismo 2", "Gran Turismo 2.chd", 610, 1999,
         "Racing", "1-2", "Over 650 classic cars and 27 circuits in the landmark PlayStation racing simulator. Earn licenses, tune suspensions and gear ratios, and race through GT Mode."),
      mk("metal-gear-solid", "Metal Gear Solid", "Metal Gear Solid.m3u", 684, 1998,
         "Stealth Action", "1", "Infiltrate Shadow Moses Island as Solid Snake to stop rogue special forces unit FOXHOUND."),
      mk("oddworld-abes", "Oddworld: Abe's Oddysee", "Oddworld - Abes Oddysee.chd", 445, 1997,
         "Puzzle Platform", "1", "Lead Abe and fellow Mudokons to freedom across RuptureFarms using stealth and chants."),
      mk("ridge-racer-4", "Ridge Racer Type 4", "Ridge Racer Type 4.chd", 392, 1998,
         "Racing", "1-2", "High-speed arcade drifting with iconic late-90s visual style and electronic soundtrack."),
      mk("spyro-3", "Spyro: Year of the Dragon", "Chrono Quest.rom", 348, 2000,
         "Platform", "1", "Glide, flame, and explore vibrant worlds with Spyro to recover stolen dragon eggs."),
      mk("tekken-3", "Tekken 3", "Tekken 3.chd", 462, 1998,
         "Fighting", "1-2", "Fluid 60 FPS 3D arcade martial arts with a legendary roster of fighters and modes."),
  };

  std::string qlow = search_query;
  std::transform(qlow.begin(), qlow.end(), qlow.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (auto& g : all) {
    if (!qlow.empty()) {
      std::string tlow = g.title;
      std::transform(tlow.begin(), tlow.end(), tlow.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (tlow.find(qlow) == std::string::npos) continue;
    }
    page.games.push_back(std::move(g));
  }
  page.total_size = static_cast<int>(page.games.size());
  page.letter_index = {{"C", 0, 2}, {"F", 2, 1}, {"G", 3, 1}, {"M", 4, 1}, {"O", 5, 1}, {"R", 6, 1}, {"S", 7, 1}, {"T", 8, 1}};
  return page;
}

}  // namespace kk
