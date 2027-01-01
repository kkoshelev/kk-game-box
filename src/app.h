#pragma once

#include "config.h"
#include "download_manager.h"
#include "hotkey_watcher.h"
#include "input.h"
#include "models.h"
#include "retro_library.h"
#include "retro_store.h"
#include "stream_runner.h"
#include "sync_client.h"
#include "ui_renderer.h"
#include "video_preview.h"

#include <SDL.h>
#include <atomic>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace kk {

struct LaunchOptions {
  bool demo_mode = false;
  bool demo_offline = false;
  int width = 0;   // 0 = auto fullscreen
  int height = 0;  // 0 = auto fullscreen
  std::string override_model;
  std::string config_path;
  std::string screenshot_path;
  std::string demo_view = "retro";
  std::string demo_covers_dir;
  std::string demo_streaming_mode;  // optional "auto" | "show" | "hide"
};

class App {
 public:
  explicit App(const LaunchOptions& opts);
  ~App();

  // Returns process exit code (0 = normal, 42 = launch Advanced Mode / EmulationStation).
  int Run();

 private:
  bool InitSdlWindow();
  void DestroySdlWindow();

  void HandleAction(Action act, const SystemSnapshot& snap);
  void HandleRetroAction(Action act, const SystemSnapshot& snap);
  void HandleStoreAction(Action act, const SystemSnapshot& snap);
  void HandleStoreSearchAction(Action act);
  void HandleEnrollUrlAction(Action act);
  void HandleDownloadsAction(Action act);
  void HandleSettingsAction(Action act, const SystemSnapshot& snap);
  void HandleManageStorageAction(Action act);
  void HandleWifiAction(Action act, const SystemSnapshot& snap);
  void HandleOskAction(Action act, const SystemSnapshot& snap);
  void HandleGameMenuAction(Action act, const SystemSnapshot& snap);
  void HandleWelcomeBackAction(Action act, const SystemSnapshot& snap);

  void BeginGameLaunch(const GameEntry& game, const SystemSnapshot& snap, bool skip_inuse_check);
  void LaunchStreamNow(const GameEntry& game);
  void LaunchRetroGame(const RetroGame& game);
  void RunStreamingSessionLoop();
  void TickWakeModal();
  void TickPostWakeAsync();
  void TickSwitchGameAsync();
  void TickQuitGameAsync();
  void TickWifiAsync();
  void TickRetroScanAsync();
  void TickRetroVideoPreview();
  void TickStoreAsync();
  void TickDownloadsAsync();
  void StartEnrollmentFlow(const std::string& server_url);
  void TickEnrollmentAsync();
  void StartLeaveServerAsync();
  void TickLeaveServerAsync();
  void StartAutoPairHostsAsync(const std::string& single_server_id,
                               const std::optional<GameEntry>& launch_after);
  void TickAutoPairAsync();
  void StopRetroVideoPreview();
  void StartRetroRescanAsync();
  void StartStoreSystemsFetch(bool force_refresh = false);
  void StartStoreGamesFetch(int skip, bool append, bool force_refresh = false);
  void CancelStoreMediaFetches();
  void ResetStorePreviewMedia();
  void RefreshStoreInstalledFilter();
  void ShowStoreToast(const std::string& msg, bool is_error, uint32_t duration_ms = 3200);
  void SelectStoreSystemById(const std::string& sys_id);
  void SelectRetroSystemById(const std::string& sys_id);
  void OpenStoreForSystemGames(const std::string& store_sys_id, const std::string& disp_name,
                               bool from_local_games);
  std::vector<RetroSystem> DisplayRetroSystems() const;
  void StartQuitServerAppAsync(const std::string& server_id);
  void StartWifiConnectAsync(const std::string& ssid, const std::string& password, bool saved);
  void HandlePendingSystemSignals();
  void BeginPostWakeFlow();

  void SaveLastSessionForSleep(const GameEntry& game) const;
  bool LoadLastSessionForWake(GameEntry* out_game, int* out_elapsed_secs) const;
  void ClearLastSessionFile() const;

  const ServerConfig* FindServerConfig(const std::string& id) const;
  int ResolveBitrateKbps() const;
  void CycleQualityPreset(int delta);
  void CycleStreamingTabMode(int delta);
  void CycleDownloadStorageMode(int delta);
  const RetroGame* CurrentRetroGame() const;
  int IncomingCountForSelectedRetroSystem() const;

  LaunchOptions opts_;
  AppConfig cfg_;
  DeviceProfile device_;
  std::unique_ptr<SyncClient> sync_;
  std::unique_ptr<RetroStoreClient> store_;
  std::unique_ptr<DownloadManager> downloads_;
  RetroLibrary retro_;
  VideoPreviewPlayer video_preview_;
  InputManager input_;
  HotkeyWatcher hotkey_;
  UiRenderer renderer_;
  StreamRunner stream_;

  SDL_Window* window_ = nullptr;
  SDL_Renderer* sdl_ren_ = nullptr;
  int win_w_ = 960;
  int win_h_ = 544;

  UiState ui_;
  GameEntry active_stream_game_;
  bool stream_overlay_visible_ = false;
  bool wake_for_catalog_only_ = false;
  bool needs_redraw_ = true;
  bool user_interacted_ = false;
  bool quit_ = false;
  int exit_code_ = kExitNormal;

  // Non-blocking wake, post-sleep resume, game-switch, Wi-Fi & Retro scan async state
  int64_t last_suspend_offset_ms_ = 0;
  uint32_t wake_started_ms_ = 0;
  uint32_t last_wake_poll_ms_ = 0;
  std::future<std::pair<HostWakeState, std::vector<ServerRuntimeState>>> wake_poll_future_;
  std::future<std::pair<bool, std::string>> wake_post_future_;

  bool post_wake_active_ = false;
  bool post_wake_wifi_ready_ = false;
  bool post_wake_auto_resume_ = false;
  uint32_t post_wake_started_ms_ = 0;
  uint32_t last_post_wake_poll_ms_ = 0;
  struct PostWakeCheckResult {
    bool wifi_connected = false;
    bool server_checked = false;
    bool still_running = false;
    int remaining_secs = 290;
  };
  std::future<PostWakeCheckResult> post_wake_future_;

  bool switching_game_ = false;
  GameEntry switch_target_game_;
  std::future<bool> switch_game_future_;
  std::future<bool> quit_game_future_;
  uint32_t delayed_refresh_at_ms_ = 0;

  std::future<std::pair<bool, std::string>> wifi_op_future_;
  std::string wifi_op_ssid_;

  // Non-blocking RFC 8628 Enrollment, Leave Server, and Zero-Touch Auto-Pair async state
  bool enroll_active_ = false;
  std::string enroll_server_url_;
  std::string enroll_device_code_;
  int enroll_interval_secs_ = 5;
  int enroll_expires_secs_ = 600;
  uint32_t enroll_started_ms_ = 0;
  uint32_t enroll_last_poll_ms_ = 0;
  std::future<EnrollmentStartResult> enroll_start_future_;
  std::future<EnrollmentPollResult> enroll_poll_future_;

  std::future<std::pair<bool, std::string>> leave_server_future_;

  bool autopair_active_ = false;
  std::optional<GameEntry> autopair_launch_game_;
  std::future<std::pair<bool, std::string>> autopair_future_;
  std::unordered_set<std::string> bg_autopair_attempted_;
  std::future<std::pair<bool, std::string>> bg_autopair_future_;

  std::future<RetroLibrary> retro_scan_future_;

  // Non-blocking Store API, detail, and debounced media fetches
  struct StoreSystemsResult {
    bool ok = false;
    std::vector<StoreSystem> systems;
    StoreError err;
  };
  struct StoreGamesResult {
    bool ok = false;
    bool append = false;
    int req_seq = 0;
    StoreGamesPage page;
    StoreError err;
  };
  struct StoreDetailResult {
    bool ok = false;
    std::string key;
    StoreGame game;
  };
  struct StoreMediaResult {
    bool ok = false;
    std::string key;
    std::string local_path;
  };
  std::future<StoreSystemsResult> store_systems_future_;
  std::future<StoreGamesResult> store_games_future_;
  std::future<StoreDetailResult> store_detail_future_;
  std::future<StoreMediaResult> store_art_future_;
  std::future<StoreMediaResult> store_vid_future_;
  std::shared_ptr<std::atomic<bool>> store_art_cancel_;
  std::shared_ptr<std::atomic<bool>> store_vid_cancel_;
  std::string store_detail_requested_key_;
  std::string store_art_requested_key_;
  std::string store_vid_requested_key_;
  int store_games_req_seq_ = 0;
  std::vector<StoreGame> store_games_raw_;  // unfiltered server window before client hide-installed filter
  uint64_t last_dl_seq_ = 0;

  // Saved per-system focus & bidirectional Retro <-> Store navigation memory
  struct SavedListCursor {
    int skip = 0;
    int selected = 0;
    int scroll_top = 0;
  };
  std::unordered_map<std::string, SavedListCursor> retro_saved_cursor_;
  std::unordered_map<std::string, SavedListCursor> store_saved_cursor_;
  bool store_entered_from_local_games_ = false;
  std::string store_pending_focus_sys_id_;
  std::optional<SavedListCursor> store_pending_game_cursor_;
};

}  // namespace kk
