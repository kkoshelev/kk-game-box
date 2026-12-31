#pragma once

#include "models.h"

#include <atomic>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace kk {

enum class StoreErrorKind {
  None = 0,
  Offline,
  Unauthorized,  // 401 UNAUTHENTICATED (revoked or invalid Bearer token)
  Forbidden,     // 403 PERMISSION_DENIED (device lacks Retro Store scope)
  NotFound,
  RateLimited,
  ServerError,
  NetworkError,
};

struct StoreError {
  StoreErrorKind kind = StoreErrorKind::None;
  long http_code = 0;
  std::string aip_status;
  std::string message;
};

struct StoreGamesPage {
  std::vector<StoreGame> games;
  int total_size = 0;
  int skip = 0;
  std::string next_page_token;
  std::vector<StoreLetterBucket> letter_index;
};

class RetroStoreClient {
 public:
  RetroStoreClient(const AppConfig& cfg, int hardware_tier, bool demo_mode = false);

  void UpdateConfig(const AppConfig& cfg, int hardware_tier);
  int HardwareTier() const { return hardware_tier_; }
  std::string BaseUrl() const;
  std::string Token() const;

  // 1. GET /api/retro/systems?filter=default_tier<=<tier> (RAM + disk ETag/304 cached)
  bool FetchSystems(std::vector<StoreSystem>* out_systems, StoreError* out_err,
                    bool force_refresh = false);

  // 2. GET /api/retro/systems/{system_id}/games (supports "-" global wildcard search;
  //    cached in 64-entry RAM LRU + bounded disk cache so scrolling/re-entering uses zero bandwidth)
  bool FetchGamesPage(const std::string& system_id,
                      const std::string& search_query,
                      const std::string& genre,
                      int skip,
                      int page_size,
                      StoreGamesPage* out_page,
                      StoreError* out_err,
                      bool force_refresh = false);

  // Look up cached games page (RAM or disk) without network I/O.
  bool TryGetCachedGamesPage(const std::string& system_id,
                             const std::string& search_query,
                             const std::string& genre,
                             int skip,
                             int page_size,
                             StoreGamesPage* out_page) const;

  // Clear RAM + disk API caches (called on explicit user Refresh).
  void ClearApiCaches();

  // 3. GET /api/retro/systems/{system_id}/games/{game_id}?view=FULL (256-entry RAM LRU + disk cache)
  bool FetchGameDetail(const std::string& system_id,
                       const std::string& game_id,
                       StoreGame* out_game,
                       StoreError* out_err);

  // 4. GET /api/retro/systems/{system}/media/{kind}/{file} -> bounded 100 MB disk LRU
  bool FetchMediaToCache(const std::string& rel_uri,
                         const std::string& subkind,
                         std::string* out_local_path,
                         const std::atomic<bool>* cancel_flag = nullptr);

  // Look up cached media file on disk without network I/O.
  std::string FindCachedMedia(const std::string& rel_uri, const std::string& subkind) const;

  // Look up cached game detail in RAM LRU without network I/O.
  bool TryGetCachedDetail(const std::string& system_id, const std::string& game_id,
                          StoreGame* out_game) const;

  // Demo helpers for --demo / --screenshot mode.
  std::vector<StoreSystem> DemoSystems() const;
  StoreGamesPage DemoGamesPage(const std::string& system_id, const std::string& search_query) const;

  static std::string UrlEncode(const std::string& s);
  static std::string FriendlyErrorTitle(const StoreError& err);
  static std::string FriendlyErrorBadge(const StoreError& err);
  static std::string FriendlyErrorBody(const StoreError& err);

 private:
  bool HttpGetJson(const std::string& rel_path_and_query,
                   std::string* out_body,
                   long* out_http_code,
                   const std::string& if_none_match,
                   std::string* out_etag,
                   StoreError* out_err,
                   int timeout_secs = 12) const;

  void PruneMediaCacheIfNeeded() const;
  void PruneApiCacheIfNeeded() const;
  std::string ApiCacheDir() const;
  std::string MediaCachePath(const std::string& rel_uri, const std::string& subkind) const;
  std::string LookupSystemDisplayName(const std::string& sys_id) const;
  bool ParseSystemsJson(const std::string& body, std::vector<StoreSystem>* out_list) const;
  bool ParseGamesPageJson(const std::string& body, const std::string& sys, int sk,
                          StoreGamesPage* out_page) const;
  bool ParseGameDetailJson(const std::string& body, const std::string& system_id,
                           const std::string& game_id, StoreGame* out_game) const;

  mutable std::mutex mu_;
  AppConfig cfg_;
  int hardware_tier_ = 2;
  bool demo_mode_ = false;

  std::string systems_etag_;
  bool systems_loaded_this_session_ = false;
  std::vector<StoreSystem> cached_systems_;
  std::unordered_map<std::string, std::string> system_names_;

  // Bounded 64-entry RAM LRU for game list pages (also backed by bounded disk cache)
  static constexpr size_t kMaxPageCacheEntries = 64;
  mutable std::list<std::string> page_lru_;
  mutable std::unordered_map<std::string, std::pair<StoreGamesPage, std::list<std::string>::iterator>>
      page_cache_;

  // Bounded 256-entry RAM LRU for full game details (also backed by bounded disk cache)
  static constexpr size_t kMaxDetailCacheEntries = 256;
  mutable std::list<std::string> detail_lru_;
  mutable std::unordered_map<std::string, std::pair<StoreGame, std::list<std::string>::iterator>>
      detail_cache_;

  // Bounded disk caches: 100 MB for Store boxart + videos, 16 MB for Store API JSON responses
  static constexpr uint64_t kMaxStoreMediaBytes = 100ULL * 1024ULL * 1024ULL;
  static constexpr uint64_t kMaxStoreApiBytes = 16ULL * 1024ULL * 1024ULL;
  static constexpr int64_t kDiskApiCacheTtlSecs = 20 * 60;
};

}  // namespace kk
