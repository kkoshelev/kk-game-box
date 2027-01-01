#pragma once

#include "models.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace kk {

class SyncClient {
 public:
  explicit SyncClient(const AppConfig& cfg, bool demo_mode = false,
                      const std::string& demo_covers_dir = "");
  ~SyncClient();

  void Start();
  void Stop();

  // Live-update config after enrollment, Leave Server, or settings changes.
  void UpdateConfig(const AppConfig& cfg);

  // Pause/resume periodic background polling (e.g., while a Moonlight stream is active).
  // Explicit synchronous helpers (PollWakeStatusSync, CancelServerApp, etc.) remain usable.
  void SetPaused(bool paused);

  // Update streaming visibility mode live (AlwaysHide skips all server network polling).
  void SetStreamingTabMode(StreamingTabMode mode);

  // Inform SyncClient whether the Streaming ("Games") tab is currently active.
  // Background streaming server polling runs at most once per minute and ONLY while active.
  void SetStreamingTabActive(bool active);

  // Trigger an asynchronous refresh (include_apps=true fetches apps + covers; false refreshes live status only).
  void TriggerRefresh(bool include_apps = true);

  // Fast status-only poll (Companion API GET /api/streaming/servers[?fresh=true])
  // or direct reachability check (Direct Mode).
  HostWakeState PollWakeStatusSync(std::vector<ServerRuntimeState>* out_servers = nullptr,
                                   bool fresh = false);

  // Send Companion API POST /api/streaming/servers/{server}:wake OR native LAN UDP WoL in Direct Mode.
  bool SendWakeRequest(std::string* out_message = nullptr, const std::string& server_id = "");

  // Close the running app on a specific server (POST /api/streaming/servers/{server}:closeApp,
  // fallback to direct Moonlight /cancel in Direct Mode).
  bool CancelServerApp(const std::string& server_id);

  // Close app and wait until status reports idle (or timeout).
  bool CancelAndWaitClear(const std::string& server_id, int timeout_ms = 6000);

  // Query live /serverinfo for a single server (plain HTTP reachability / Direct Mode currentgame).
  bool QueryServerInfoSync(const std::string& server_id, ServerRuntimeState* out_state) const;

  // Submit a 4-digit Moonlight pairing PIN via POST /api/streaming/servers/{server}:pairClient.
  bool SubmitPairPin(const std::string& server_id, const std::string& pin,
                     std::string* out_error = nullptr) const;

  // Verify local pairing for a reachable server and automatically run zero-touch pairing
  // (:pairClient) if the handheld cert is missing or unpaired on that host.
  bool EnsureServerPaired(const std::string& server_id, std::string* out_error = nullptr);

  // Invalidate cached paired-server status (e.g., if a stream launch reports "not paired").
  void InvalidateServerPairing(const std::string& server_id);

  // RFC 8628 Enrollment & Self-Revoke ("Leave Server") endpoints.
  static EnrollmentStartResult StartEnrollment(const std::string& server_url,
                                               const std::string& model,
                                               int hardware_tier,
                                               const std::string& app_version);
  static EnrollmentPollResult PollEnrollment(const std::string& server_url,
                                             const std::string& device_code);
  bool LeaveServer(std::string* out_error = nullptr) const;

  // Query GET /api/devices/me for live server-managed scopes, name, tier, and allowed servers.
  DeviceSelfPolicy FetchDeviceSelfSync() const;
  void TriggerPolicySync();
  bool TakePendingDevicePolicy(DeviceSelfPolicy* out_policy);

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
               int timeout_secs = 6,
               const std::string& if_none_match = "",
               std::string* out_etag = nullptr) const;

  static bool HttpPostRaw(const std::string& url,
                          std::string* out_body,
                          long* out_http_code,
                          const std::string& bearer_token = "",
                          int timeout_secs = 8,
                          const std::string& json_body = "");

  bool HttpPost(const std::string& url,
                std::string* out_body,
                long* out_http_code,
                const std::string& bearer_token = "",
                int timeout_secs = 8,
                const std::string& json_body = "") const;

  enum class FetchAppsStatus {
    Ok,
    NotModified,
    EmptyList,
    AuthOrPairingFailed,
    NetworkFailed,
  };

  AppConfig CopyConfig() const;
  bool FetchServerInfo(const AppConfig& cfg, const ServerConfig& srv,
                       ServerRuntimeState* state) const;
  bool CheckServerPairedMtls(const AppConfig& cfg, const ServerConfig& srv) const;
  FetchAppsStatus FetchServerApps(const AppConfig& cfg, const ServerConfig& srv,
                                  std::vector<GameEntry>* out_games) const;
  FetchAppsStatus FetchUnifiedServerApps(const AppConfig& cfg,
                                         std::vector<GameEntry>* out_games,
                                         bool fresh);
  void EnsureCoverArt(const AppConfig& cfg, GameEntry* game, const ServerConfig* srv) const;
  std::string LoadUniqueId(const AppConfig& cfg) const;
  std::string CertFingerprint(const AppConfig& cfg) const;
  bool IsServerRecordedPaired(const AppConfig& cfg, const std::string& server_id) const;
  void RecordServerPaired(const AppConfig& cfg, const std::string& server_id) const;

  mutable std::mutex cfg_mu_;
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
  bool policy_sync_requested_ = false;
  int64_t last_streaming_sync_epoch_ = 0;
  int64_t last_policy_sync_epoch_ = 0;
  std::mutex policy_mu_;
  bool has_pending_policy_ = false;
  DeviceSelfPolicy pending_policy_;
  std::string streaming_apps_etag_;
  std::unordered_map<std::string, ServerApplistBackoff> applist_backoff_;
  std::unordered_map<std::string, int64_t> autopair_backoff_until_;
  std::atomic<bool> token_revoked_latch_{false};
  std::atomic<bool> streaming_forbidden_latch_{false};
  std::atomic<bool> paused_{false};
  std::atomic<bool> running_{false};
  std::atomic<bool> streaming_tab_active_{false};
  std::atomic<int> streaming_tab_mode_{static_cast<int>(StreamingTabMode::Auto)};
  bool prev_wifi_connected_ = false;
  bool wifi_reconnect_pending_ = false;
  std::thread worker_;
};

}  // namespace kk
