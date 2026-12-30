#pragma once

#include "models.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace kk {

class SyncClient {
 public:
  explicit SyncClient(const AppConfig& cfg, bool demo_mode = false,
                      const std::string& demo_covers_dir = "");
  ~SyncClient();

  void Start();
  void Stop();

  // Pause/resume periodic background polling (e.g., while a Moonlight stream is active).
  // Explicit synchronous helpers (PollWakeStatusSync, CancelServerApp, etc.) remain usable.
  void SetPaused(bool paused);

  // Update streaming visibility mode live (AlwaysHide skips all server network polling).
  void SetStreamingTabMode(StreamingTabMode mode);

  // Inform SyncClient whether the Streaming ("Games") tab is currently active.
  // Background streaming server polling runs at most once per minute and ONLY while active.
  void SetStreamingTabActive(bool active);

  // Trigger an asynchronous refresh (include_apps=true fetches /applist + covers; false refreshes live status only).
  void TriggerRefresh(bool include_apps = true);

  // Fast status-only poll (Companion API mode) or direct reachability check (Direct Mode).
  HostWakeState PollWakeStatusSync(std::vector<ServerRuntimeState>* out_servers = nullptr,
                                   bool fresh = false);

  // Send Companion API POST /api/handheld/wake OR native LAN UDP Wake-on-LAN in Direct Mode.
  bool SendWakeRequest(std::string* out_message = nullptr, const std::string& server_id = "");

  // Close the running app on a specific server (Companion API /close first, fallback to /cancel).
  bool CancelServerApp(const std::string& server_id);

  // Close app and wait until status reports idle (or timeout).
  bool CancelAndWaitClear(const std::string& server_id, int timeout_ms = 6000);

  // Query live /serverinfo for a single server (authoritative busy/currentgame).
  bool QueryServerInfoSync(const std::string& server_id, ServerRuntimeState* out_state) const;

  SystemSnapshot GetSnapshot() const;

 private:
  void WorkerLoop();
  void LoadCachedCatalog();
  void SaveCachedCatalog(const std::vector<GameEntry>& games) const;
  void PerformLocalSync();
  void PerformFullSync(bool fetch_apps, bool fresh_status);
  void PopulateDemoSnapshot();

  bool HttpGet(const std::string& url,
               std::string* out_body,
               long* out_http_code,
               const std::string& bearer_token = "",
               bool use_client_cert = false,
               int timeout_secs = 6) const;

  bool HttpPost(const std::string& url,
                std::string* out_body,
                long* out_http_code,
                const std::string& bearer_token = "",
                int timeout_secs = 8,
                const std::string& json_body = "") const;

  enum class FetchAppsStatus {
    Ok,
    EmptyList,
    AuthOrPairingFailed,
    NetworkFailed,
  };

  bool FetchServerInfo(const ServerConfig& srv, ServerRuntimeState* state) const;
  FetchAppsStatus FetchServerApps(const ServerConfig& srv, std::vector<GameEntry>* out_games) const;
  void EnsureCoverArt(GameEntry* game, const ServerConfig& srv) const;
  std::string LoadUniqueId() const;

  AppConfig cfg_;
  bool demo_mode_ = false;
  std::string unique_id_;

  mutable std::mutex snap_mu_;
  SystemSnapshot snapshot_;

  struct ServerApplistBackoff {
    int64_t next_applist_epoch = 0;
    int applist_failures = 0;
  };

  std::mutex wake_mu_;
  std::condition_variable wake_cv_;
  bool refresh_requested_ = false;
  bool refresh_apps_requested_ = false;
  bool tab_sync_requested_ = false;
  int64_t last_streaming_sync_epoch_ = 0;
  std::unordered_map<std::string, ServerApplistBackoff> applist_backoff_;
  std::atomic<bool> paused_{false};
  std::atomic<bool> running_{false};
  std::atomic<bool> streaming_tab_active_{false};
  std::atomic<int> streaming_tab_mode_{static_cast<int>(StreamingTabMode::Auto)};
  bool prev_wifi_connected_ = false;
  bool wifi_reconnect_pending_ = false;
  std::thread worker_;
};

}  // namespace kk
