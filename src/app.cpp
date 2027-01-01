#include "app.h"
#include "retro_runner.h"
#include "wifi_manager.h"

#include <SDL_image.h>
#include <SDL_ttf.h>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

volatile sig_atomic_t g_sig_pre_sleep = 0;   // SIGUSR1 from sleep.sh pre
volatile sig_atomic_t g_sig_post_wake = 0;   // SIGUSR2 from sleep.sh post
volatile sig_atomic_t g_sig_terminate = 0;   // SIGTERM / SIGINT (poweroff / shutdown)

void SignalHandler(int sig) {
  if (sig == SIGUSR1) g_sig_pre_sleep = 1;
  else if (sig == SIGUSR2) g_sig_post_wake = 1;
  else if (sig == SIGTERM || sig == SIGINT) g_sig_terminate = 1;
}

const char* kLastSessionPath = "/run/kk-game-box/last_session.json";

int64_t GetSuspendOffsetMs() {
  struct timespec bt{}, mono{};
  clock_gettime(CLOCK_BOOTTIME, &bt);
  clock_gettime(CLOCK_MONOTONIC, &mono);
  int64_t bt_ms = static_cast<int64_t>(bt.tv_sec) * 1000LL + bt.tv_nsec / 1000000LL;
  int64_t mono_ms = static_cast<int64_t>(mono.tv_sec) * 1000LL + mono.tv_nsec / 1000000LL;
  return bt_ms - mono_ms;
}

const std::vector<std::vector<std::string>>& OskCharRows(bool compact) {
  static const std::vector<std::vector<std::string>> kWide = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L", ";"},
      {"Z", "X", "C", "V", "B", "N", "M", ",", ".", "/"},
  };
  static const std::vector<std::vector<std::string>> kCompact = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L"},
      {"Z", "X", "C", "V", "B", "N", "M"},
  };
  return compact ? kCompact : kWide;
}

}  // namespace

App::App(const LaunchOptions& opts) : opts_(opts) {
  cfg_ = LoadAppConfig(opts_.config_path);
  if (opts_.demo_mode && !opts_.demo_offline && cfg_.servers.empty()) {
    ServerConfig s1;
    s1.id = "pc1";
    s1.label = "PC 1";
    s1.vm_name = "gaming-pc-1";
    s1.host = "stream.example.com";
    s1.http_port = 47989;
    s1.https_port = 47984;
    s1.accent_rgb = 0x22D3EEu;
    ServerConfig s2;
    s2.id = "pc2";
    s2.label = "PC 2";
    s2.vm_name = "gaming-pc-2";
    s2.host = "stream.example.com";
    s2.http_port = 48009;
    s2.https_port = 48004;
    s2.accent_rgb = 0x34D399u;
    cfg_.servers = {s1, s2};
    cfg_.scope_streaming = true;
  }
  if (!opts_.demo_streaming_mode.empty()) {
    cfg_.streaming_tab_mode = StreamingTabModeFromString(opts_.demo_streaming_mode);
  }
  device_ = DetectDeviceProfile(opts_.override_model);
}

App::~App() {
  CancelStoreMediaFetches();
  StopRetroVideoPreview();
  video_preview_.DestroyTexture();
  hotkey_.Stop();
  if (stream_.IsRunning()) stream_.StopActive();
  if (downloads_) downloads_->Stop();
  if (sync_) sync_->Stop();
  DestroySdlWindow();
  IMG_Quit();
  TTF_Quit();
  SDL_Quit();
}

bool App::InitSdlWindow() {
  bool windowed = (opts_.width > 0 && opts_.height > 0);
  if (windowed) {
    win_w_ = opts_.width;
    win_h_ = opts_.height;
  } else {
    SDL_DisplayMode dm{};
    if (SDL_GetCurrentDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0) {
      win_w_ = dm.w;
      win_h_ = dm.h;
    } else {
      win_w_ = device_.default_width;
      win_h_ = device_.default_height;
    }
  }

  uint32_t wflags = SDL_WINDOW_SHOWN;
  if (!windowed && opts_.screenshot_path.empty()) {
    wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
  }

  window_ = SDL_CreateWindow(cfg_.app_title.empty() ? "KK Game Box" : cfg_.app_title.c_str(),
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             win_w_, win_h_, wflags);
  if (!window_) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    return false;
  }

  uint32_t rflags = opts_.screenshot_path.empty()
                        ? (SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
                        : SDL_RENDERER_SOFTWARE;
  sdl_ren_ = SDL_CreateRenderer(window_, -1, rflags);
  if (!sdl_ren_) {
    sdl_ren_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
  }
  if (!sdl_ren_) {
    std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
    return false;
  }

  SDL_GetRendererOutputSize(sdl_ren_, &win_w_, &win_h_);
  SDL_ShowCursor(SDL_DISABLE);
  WifiManager::SetInterface(cfg_.wifi_interface);
  return renderer_.Init(sdl_ren_, win_w_, win_h_, cfg_.brand_icon_path);
}

void App::DestroySdlWindow() {
  StopRetroVideoPreview();
  video_preview_.DestroyTexture();
  renderer_.Shutdown();
  if (sdl_ren_) {
    SDL_DestroyRenderer(sdl_ren_);
    sdl_ren_ = nullptr;
  }
  if (window_) {
    SDL_DestroyWindow(window_);
    window_ = nullptr;
  }
}

std::vector<RetroSystem> App::DisplayRetroSystems() const {
  DownloadSnapshot dl = downloads_ ? downloads_->GetSnapshot() : DownloadSnapshot{};
  return retro_.DisplaySystemsWithDownloads(dl);
}

int App::IncomingCountForSelectedRetroSystem() const {
  if (!downloads_ || ui_.store_open) return 0;
  auto sys_list = DisplayRetroSystems();
  if (!ui_.retro_in_games || ui_.retro_sys_selected < 0 ||
      ui_.retro_sys_selected >= static_cast<int>(sys_list.size())) {
    return 0;
  }
  const auto& sys = sys_list[ui_.retro_sys_selected];
  if (sys.is_virtual) return 0;
  DownloadSnapshot dl = downloads_->GetSnapshot();
  int cnt = 0;
  for (const auto& di : dl.items) {
    if (RetroLibrary::SystemIdsMatch(di.system_id, sys.id) &&
        (di.status == DownloadStatus::Downloading || di.status == DownloadStatus::Queued ||
         di.status == DownloadStatus::Paused)) {
      ++cnt;
    }
  }
  return cnt;
}

const RetroGame* App::CurrentRetroGame() const {
  auto sys_list = DisplayRetroSystems();
  if (!ui_.retro_in_games || ui_.store_open || ui_.retro_sys_selected < 0 ||
      ui_.retro_sys_selected >= static_cast<int>(sys_list.size())) {
    return nullptr;
  }
  int n_inc = IncomingCountForSelectedRetroSystem();
  int local_idx = ui_.retro_game_selected - n_inc;
  const auto& target_sys = sys_list[ui_.retro_sys_selected];
  if (local_idx < 0 || local_idx >= static_cast<int>(target_sys.games.size())) {
    return nullptr;
  }
  // Return stable pointer into retro_.Systems() (never into temporary vector)
  for (const auto& rs : retro_.Systems()) {
    if (rs.id == target_sys.id && local_idx < static_cast<int>(rs.games.size())) {
      return &rs.games[local_idx];
    }
  }
  return nullptr;
}

void App::StopRetroVideoPreview() {
  if (video_preview_.IsActive()) {
    video_preview_.Stop();
  }
}

void App::TickRetroVideoPreview() {
  if (opts_.demo_mode || !opts_.screenshot_path.empty()) return;

  // Store video preview playback (once cached locally by TickStoreAsync)
  if (ui_.active_tab == Tab::Retro && ui_.store_open && ui_.store_in_games &&
      ui_.modal == ModalType::None && cfg_.retro_video_previews &&
      !ui_.store_preview_video_path.empty()) {
    if (video_preview_.IsActive()) {
      if (video_preview_.ActivePath() != ui_.store_preview_video_path) {
        video_preview_.Stop();
      } else {
        needs_redraw_ = true;
        return;
      }
    }
    uint32_t now = SDL_GetTicks();
    if (now >= ui_.store_sel_changed_ms && (now - ui_.store_sel_changed_ms) >= 650) {
      int max_w = (renderer_.Mode() == LayoutMode::Wide16x9) ? 380 : 280;
      int max_h = (renderer_.Mode() == LayoutMode::Wide16x9) ? 240 : 190;
      video_preview_.Start(ui_.store_preview_video_path, max_w, max_h, cfg_.retro_video_muted);
      needs_redraw_ = true;
    }
    return;
  }

  const RetroGame* g = CurrentRetroGame();
  bool should_play = (ui_.active_tab == Tab::Retro &&
                      !ui_.store_open &&
                      ui_.retro_in_games &&
                      ui_.modal == ModalType::None &&
                      cfg_.retro_video_previews &&
                      g != nullptr &&
                      !g->video_path.empty());
  if (!should_play) {
    StopRetroVideoPreview();
    return;
  }

  if (video_preview_.IsActive()) {
    if (video_preview_.ActivePath() != g->video_path) {
      video_preview_.Stop();
    } else {
      needs_redraw_ = true;  // keep video frames animating smoothly
      return;
    }
  }

  uint32_t now = SDL_GetTicks();
  if (now >= ui_.retro_sel_changed_ms && (now - ui_.retro_sel_changed_ms) >= 1200) {
    int max_w = (renderer_.Mode() == LayoutMode::Wide16x9) ? 380 : 280;
    int max_h = (renderer_.Mode() == LayoutMode::Wide16x9) ? 240 : 190;
    video_preview_.Start(g->video_path, max_w, max_h, cfg_.retro_video_muted);
  }
}

void App::StartRetroRescanAsync() {
  if (opts_.demo_mode || retro_scan_future_.valid()) return;
  StopRetroVideoPreview();
  ui_.retro_scanning = true;
  needs_redraw_ = true;
  auto roots = cfg_.retro_roms_dirs;
  auto es_cfg = cfg_.retro_es_systems_cfg;
  auto cdir = cfg_.config_dir;
  auto cachedir = cfg_.cache_dir;
  retro_scan_future_ = std::async(std::launch::async, [roots, es_cfg, cdir, cachedir]() {
    RetroLibrary lib;
    lib.Load(roots, es_cfg, cdir, cachedir, /*force_rescan=*/true);
    return lib;
  });
}

void App::TickRetroScanAsync() {
  if (!retro_scan_future_.valid()) return;
  if (retro_scan_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
    return;
  }
  retro_ = retro_scan_future_.get();
  ui_.retro_scanning = false;
  ui_.retro_sys_selected = 0;
  ui_.retro_sys_scroll_row = 0;
  ui_.retro_in_games = false;
  ui_.retro_game_selected = 0;
  ui_.retro_game_scroll_top = 0;
  ui_.retro_status_banner = "Found " + std::to_string(retro_.TotalSystemCount()) + " systems  •  " +
                            std::to_string(retro_.TotalGameCount()) + " games";
  ui_.retro_status_until_ms = SDL_GetTicks() + 3500;
  needs_redraw_ = true;
}

void App::LaunchRetroGame(const RetroGame& game) {
  StopRetroVideoPreview();
  ui_.modal = ModalType::None;

  if (opts_.demo_mode) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Demo Launch";
    ui_.error_body = "Would launch " + game.title + " (" + game.system_name + ") via runemu.sh.";
    return;
  }

  std::string emu = "retroarch";
  std::string core;
  retro_.LookupLaunchSpec(game.system_id, &emu, &core);

  // Save current system_id & rom_path so we land right back on the same game after RecordPlayed()
  std::string return_sys_id;
  {
    auto dsys = DisplayRetroSystems();
    if (ui_.retro_sys_selected >= 0 &&
        ui_.retro_sys_selected < static_cast<int>(dsys.size())) {
      return_sys_id = dsys[ui_.retro_sys_selected].id;
    }
  }
  std::string return_rom = game.rom_path;
  retro_.RecordPlayed(game.rom_path);

  // Pause background SyncClient polling AND background downloads while playing Retro games
  struct GameplayPauseGuard {
    SyncClient* sync = nullptr;
    DownloadManager* dl = nullptr;
    GameplayPauseGuard(SyncClient* s, DownloadManager* d) : sync(s), dl(d) {
      if (sync) sync->SetPaused(true);
      if (dl) dl->SetPaused(true);
    }
    ~GameplayPauseGuard() {
      if (sync) sync->SetPaused(false);
      if (dl) dl->SetPaused(false);
    }
  };
  GameplayPauseGuard pause_guard(sync_.get(), downloads_.get());

  // Release hotkey watcher & SDL controller/window cleanly so RetroArch owns display + gamepad
  hotkey_.Stop();
  input_.Shutdown();
  SDL_HideWindow(window_);

  std::string err;
  int rc = RetroRunner::RunBlocking(game.rom_path, game.system_id, emu, core, &err);

  SDL_ShowWindow(window_);
  SDL_RaiseWindow(window_);
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
  input_.Init(cfg_.gamecontrollerdb_path);
  hotkey_.Start(device_.has_f_button);
  last_suspend_offset_ms_ = GetSuspendOffsetMs();

  // Restore exact system & game selection after Recent list updated
  auto sys_list = DisplayRetroSystems();
  for (size_t si = 0; si < sys_list.size(); ++si) {
    if (sys_list[si].id == return_sys_id) {
      ui_.retro_sys_selected = static_cast<int>(si);
      int n_inc = IncomingCountForSelectedRetroSystem();
      const auto& gs = sys_list[si].games;
      for (size_t gi = 0; gi < gs.size(); ++gi) {
        if (gs[gi].rom_path == return_rom) {
          ui_.retro_game_selected = n_inc + static_cast<int>(gi);
          int vis = renderer_.RetroGameVisibleRows();
          ui_.retro_game_scroll_top = std::max(0, ui_.retro_game_selected - vis / 2);
          break;
        }
      }
      break;
    }
  }
  ui_.retro_sel_changed_ms = SDL_GetTicks();
  needs_redraw_ = true;

  if (rc < 0 && !err.empty()) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Retro Launch Failed";
    ui_.error_body = err;
  }
}

const ServerConfig* App::FindServerConfig(const std::string& id) const {
  for (const auto& s : cfg_.servers) {
    if (s.id == id) return &s;
  }
  return cfg_.servers.empty() ? nullptr : &cfg_.servers[0];
}

int App::ResolveBitrateKbps() const {
  if (cfg_.custom_bitrate_kbps > 0) return cfg_.custom_bitrate_kbps;
  for (const auto& p : device_.presets) {
    if (p.name == cfg_.quality_preset) return p.bitrate_kbps;
  }
  return device_.presets.empty() ? 12000 : device_.presets[0].bitrate_kbps;
}

void App::CycleQualityPreset(int delta) {
  if (device_.presets.empty()) return;
  int idx = 0;
  for (size_t i = 0; i < device_.presets.size(); ++i) {
    if (device_.presets[i].name == cfg_.quality_preset) {
      idx = static_cast<int>(i);
      break;
    }
  }
  int n = static_cast<int>(device_.presets.size());
  idx = (idx + delta + n) % n;
  cfg_.quality_preset = device_.presets[idx].name;
  cfg_.custom_bitrate_kbps = 0;
  cfg_.target_fps = device_.presets[idx].fps;
  ui_.game_menu_quality_dirty = true;
  if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
}

void App::CycleStreamingTabMode(int delta) {
  int cur = static_cast<int>(cfg_.streaming_tab_mode);
  cur = (cur + delta + 3) % 3;
  cfg_.streaming_tab_mode = static_cast<StreamingTabMode>(cur);
  if (cfg_.streaming_tab_mode == StreamingTabMode::AlwaysHide) {
    ui_.settings_sub_focus = 0;
  }
  if (sync_) sync_->SetStreamingTabMode(cfg_.streaming_tab_mode);
  if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
}

void App::CycleDownloadStorageMode(int delta) {
  int cur = static_cast<int>(cfg_.download_storage_mode);
  cur = (cur + delta + 3) % 3;
  cfg_.download_storage_mode = static_cast<DownloadStorageMode>(cur);
  if (downloads_) downloads_->UpdateConfig(cfg_);
  if (!opts_.demo_mode) {
    SaveAppConfig(cfg_, opts_.config_path);
    ui_.storage = QueryStorageInfoForConfig(cfg_);
  }
}

void App::SaveLastSessionForSleep(const GameEntry& game) const {
  try {
    fs::create_directories("/run/kk-game-box");
    json j = {
        {"server_id", game.server_id},
        {"server_label", game.server_label},
        {"app_id", game.app_id},
        {"title", game.title},
        {"cover_path", game.cover_path},
        {"sleep_epoch", static_cast<int64_t>(std::time(nullptr))},
    };
    std::ofstream f(kLastSessionPath, std::ios::trunc);
    if (f) f << j.dump(2) << "\n";
  } catch (...) {
  }
}

bool App::LoadLastSessionForWake(GameEntry* out_game, int* out_elapsed_secs) const {
  std::ifstream f(kLastSessionPath);
  if (!f) return false;
  try {
    json j;
    f >> j;
    out_game->server_id = j.value("server_id", "arr");
    std::string def_lbl = cfg_.servers.empty() ? "PC 1" : cfg_.servers[0].label;
    out_game->server_label = j.value("server_label", def_lbl);
    out_game->app_id = j.value("app_id", "");
    out_game->title = j.value("title", "");
    out_game->cover_path = j.value("cover_path", "");
    int64_t sleep_ep = j.value("sleep_epoch", int64_t{0});
    int64_t now_ep = static_cast<int64_t>(std::time(nullptr));
    if (out_elapsed_secs) *out_elapsed_secs = static_cast<int>(std::max<int64_t>(0, now_ep - sleep_ep));
    return !out_game->title.empty();
  } catch (...) {
    return false;
  }
}

void App::ClearLastSessionFile() const {
  std::error_code ec;
  fs::remove(kLastSessionPath, ec);
}

void App::BeginGameLaunch(const GameEntry& game, const SystemSnapshot& snap, bool skip_inuse_check) {
  StreamingIssue issue = ResolveStreamingIssue(cfg_, snap);
  std::string host_lbl = cfg_.host_label.empty() ? "Server" : cfg_.host_label;
  if (issue == StreamingIssue::NoWifi) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Not Connected to Wi-Fi";
    ui_.error_body = "Connect to Wi-Fi in Settings to stream PC games, or play local Retro games offline.";
    return;
  }
  if (issue == StreamingIssue::Unauthorized) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Console Access Not Authorized";
    ui_.error_body = "This console isn't authorized to connect to " + host_lbl +
                     ". Your access token may be invalid or revoked — ask the server owner to re-authorize this console.";
    return;
  }
  if (issue == StreamingIssue::NotPaired) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Console Not Paired";
    ui_.error_body = "This console isn't paired with " + game.server_label +
                     " yet. Re-pair it on the streaming PC, then press (Y) to refresh.";
    return;
  }
  if (issue == StreamingIssue::ServerDown) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Streaming Server Unavailable";
    ui_.error_body = "Couldn't reach " + host_lbl +
                     " right now. The server may be turned off or temporarily unavailable.";
    return;
  }

  const ServerRuntimeState* srv_state = nullptr;
  for (const auto& s : snap.servers) {
    if (s.id == game.server_id) {
      srv_state = &s;
      break;
    }
  }

  bool is_this_running = MatchesRunningGame(game, srv_state);

  // If THIS exact game is already running on the server, resume it directly (no In-Use warning)!
  if (is_this_running && srv_state && srv_state->ready) {
    LaunchStreamNow(game);
    return;
  }

  if (!skip_inuse_check && srv_state && (srv_state->busy || srv_state->paused_app)) {
    ui_.modal = ModalType::InUseWarning;
    ui_.modal_focus = 0;
    ui_.modal_game = game;
    ui_.modal_active_app = srv_state->active_app_name;
    if (ui_.modal_active_app.empty() && !srv_state->current_game_id.empty()) {
      for (const auto& g : snap.games) {
        if (g.server_id == game.server_id && g.app_id == srv_state->current_game_id) {
          ui_.modal_active_app = g.title;
          break;
        }
      }
    }
    return;
  }

  if (srv_state && srv_state->ready) {
    if (!opts_.demo_mode && !cfg_.wake_api_base.empty() && cfg_.scope_streaming &&
        !srv_state->paired_locally) {
      StartAutoPairHostsAsync(game.server_id, game);
      return;
    }
    LaunchStreamNow(game);
    return;
  }

  ui_.modal = ModalType::LaunchWake;
  ui_.modal_game = game;
  ui_.modal_status_line = game.server_label + "  •  Waking " + host_lbl + "...";
  ui_.wake_elapsed_secs = 0;
  ui_.wake_failed = false;
  wake_started_ms_ = SDL_GetTicks();
  last_wake_poll_ms_ = 0;

  if (!opts_.demo_mode) {
    std::string srv_id = game.server_id;
    wake_post_future_ = std::async(std::launch::async, [this, srv_id]() {
      std::string msg;
      bool ok = sync_->SendWakeRequest(&msg, srv_id);
      return std::make_pair(ok, msg);
    });
  }
}

void App::LaunchStreamNow(const GameEntry& game) {
  ui_.modal = ModalType::None;
  const ServerConfig* sc = FindServerConfig(game.server_id);
  if (!sc) return;

  if (opts_.demo_mode) {
    ui_.modal = ModalType::GameMenu;
    ui_.modal_game = game;
    ui_.game_menu_focus = 0;
    return;
  }

  active_stream_game_ = game;
  ClearLastSessionFile();
  last_suspend_offset_ms_ = GetSuspendOffsetMs();

  StreamLaunchParams p;
  p.server = *sc;
  p.game = game;
  p.width = win_w_;
  p.height = win_h_;
  p.fps = cfg_.target_fps;
  p.bitrate_kbps = ResolveBitrateKbps();
  p.codec = device_.default_codec;
  p.key_dir = cfg_.moonlight_cert_dir;
  p.moonlight_bin = cfg_.moonlight_bin;
  p.mapping_path = cfg_.gamecontrollerdb_path;
  // Enable SOPS on 640x480 4:3 streams so host dd_mode_remapping (e.g., 1280x960 -> 640x480)
  // engages, while keeping non-640x480 profiles (e.g., 960x544) on sops=false.
  p.sops = (p.width == 640 && p.height == 480);
  p.quit_app_after = false;
  p.show_stats_hud = cfg_.show_stats_hud;

  // Pause background SyncClient polling AND background downloads during active Moonlight stream
  struct SyncPauseGuard {
    SyncClient* sync = nullptr;
    DownloadManager* dl = nullptr;
    SyncPauseGuard(SyncClient* s, DownloadManager* d) : sync(s), dl(d) {
      if (sync) sync->SetPaused(true);
      if (dl) dl->SetPaused(true);
    }
    ~SyncPauseGuard() {
      if (sync) sync->SetPaused(false);
      if (dl) dl->SetPaused(false);
    }
    SyncPauseGuard(const SyncPauseGuard&) = delete;
    SyncPauseGuard& operator=(const SyncPauseGuard&) = delete;
  };
  SyncPauseGuard sync_pause_guard(sync_.get(), downloads_.get());

  // Hide our Wayland window so moonlight-embedded owns KWin fullscreen cleanly
  SDL_HideWindow(window_);

  std::string err;
  if (!stream_.Start(p, &err)) {
    SDL_ShowWindow(window_);
    SDL_RaiseWindow(window_);
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Launch Failed";
    ui_.error_body = err;
    return;
  }

  if (cfg_.show_launch_osd) {
    StreamRunner::ShowLaunchOsdToast(device_.has_f_button, cfg_.app_title);
  }

  stream_overlay_visible_ = false;
  ui_.game_menu_quality_dirty = false;
  ui_.brightness_pct = StreamRunner::ReadBrightnessPct();
  ui_.volume_pct = StreamRunner::ReadVolumePct();
  hotkey_.ConsumeTriggered();

  RunStreamingSessionLoop();
}

void App::RunStreamingSessionLoop() {
  uint32_t stream_started_ms = SDL_GetTicks();
  int exit_rc = 0;
  bool woke_from_sleep = false;

  while (!quit_ && stream_.IsRunning()) {
    // Detect hardware sleep/wake immediately via CLOCK_BOOTTIME - CLOCK_MONOTONIC jump
    int64_t cur_off = GetSuspendOffsetMs();
    if (cur_off - last_suspend_offset_ms_ >= 1500) {
      last_suspend_offset_ms_ = cur_off;
      SaveLastSessionForSleep(active_stream_game_);
      stream_.StopActive();
      stream_overlay_visible_ = false;
      woke_from_sleep = true;
      g_sig_post_wake = 1;
      break;
    }

    HandlePendingSystemSignals();
    if (!stream_.IsRunning() || quit_) break;

    if (!stream_.PollRunning(&exit_rc)) {
      break;
    }

    // Check [F] or SELECT+START evdev hotkey
    if (hotkey_.ConsumeTriggered()) {
      stream_overlay_visible_ = !stream_overlay_visible_;
      if (stream_overlay_visible_) {
        ui_.modal = ModalType::GameMenu;
        ui_.modal_game = active_stream_game_;
        ui_.game_menu_focus = 0;
        ui_.brightness_pct = StreamRunner::ReadBrightnessPct();
        ui_.volume_pct = StreamRunner::ReadVolumePct();
        SDL_ShowWindow(window_);
        SDL_RaiseWindow(window_);
      } else {
        ui_.modal = ModalType::None;
        SDL_HideWindow(window_);
      }
    }

    if (stream_overlay_visible_) {
      SystemSnapshot snap = sync_->GetSnapshot();
      for (Action act : input_.Poll()) {
        HandleGameMenuAction(act, snap);
        if (!stream_overlay_visible_ || !stream_.IsRunning() || quit_) break;
      }
      if (stream_overlay_visible_ && stream_.IsRunning()) {
        DownloadSnapshot dl_empty;
        renderer_.Render(snap, retro_, dl_empty, nullptr, device_, cfg_, ui_);
      }
      SDL_Delay(16);
    } else {
      // Drain stale SDL events while hidden
      SDL_PumpEvents();
      SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
      SDL_Delay(33);
    }
  }

  stream_overlay_visible_ = false;
  if (ui_.modal == ModalType::GameMenu) ui_.modal = ModalType::None;
  SDL_ShowWindow(window_);
  SDL_RaiseWindow(window_);
  needs_redraw_ = true;

  if (woke_from_sleep || g_sig_post_wake) {
    HandlePendingSystemSignals();
    return;
  }

  // If moonlight failed fast (e.g., Wi-Fi blip, refused connection, or unpaired host), inform cleanly
  uint32_t ran_ms = SDL_GetTicks() - stream_started_ms;
  if (exit_rc != 0) {
    std::ifstream lf("/tmp/moonlight-stream.log");
    std::string ltxt;
    if (lf) {
      std::ostringstream lss;
      lss << lf.rdbuf();
      ltxt = lss.str();
    }
    if (ltxt.find("has not been paired") != std::string::npos ||
        ltxt.find("Not paired") != std::string::npos ||
        ltxt.find("not paired") != std::string::npos) {
      sync_->InvalidateServerPairing(active_stream_game_.server_id);
    }
  }
  if (ran_ms < 2500 && exit_rc != 0 && !fs::exists(kLastSessionPath)) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Connection Interrupted";
    ui_.error_body = "Could not connect to " + active_stream_game_.server_label +
                     ". Check Wi-Fi or press A to retry.";
  }

  // Immediate status refresh + follow-up fresh refresh 2.5s later so slow-exiting DX12 games clear cleanly
  sync_->TriggerRefresh(/*include_apps=*/false);
  delayed_refresh_at_ms_ = SDL_GetTicks() + 2500;
}

void App::HandlePendingSystemSignals() {
  if (g_sig_terminate) {
    g_sig_terminate = 0;
    if (stream_.IsRunning()) {
      stream_.StopActive();
      sync_->CancelServerApp(active_stream_game_.server_id);
      ClearLastSessionFile();
    }
    quit_ = true;
    return;
  }

  if (g_sig_pre_sleep) {
    g_sig_pre_sleep = 0;
    if (stream_.IsRunning()) {
      // Sleep disconnects WITHOUT closing the remote game so the host holds it paused!
      SaveLastSessionForSleep(active_stream_game_);
      stream_.StopActive();
      stream_overlay_visible_ = false;
    }
    return;
  }

  // Also detect kernel suspend/wake natively even if sleep.sh hasn't sent SIGUSR2
  if (!opts_.demo_mode) {
    int64_t cur_off = GetSuspendOffsetMs();
    if (cur_off - last_suspend_offset_ms_ >= 1500) {
      last_suspend_offset_ms_ = cur_off;
      g_sig_post_wake = 1;
    }
  }

  if (g_sig_post_wake) {
    g_sig_post_wake = 0;
    BeginPostWakeFlow();
  }
}

void App::BeginPostWakeFlow() {
  GameEntry prev;
  int elapsed = 0;
  if (!LoadLastSessionForWake(&prev, &elapsed)) {
    // No game was running when we slept -> stay cleanly on main screen & refresh
    post_wake_active_ = false;
    sync_->TriggerRefresh(/*include_apps=*/false);
    return;
  }

  // Open Welcome Back immediately (0ms hang!) and probe Wi-Fi + server asynchronously
  ui_.modal = ModalType::WelcomeBack;
  ui_.modal_focus = 0;
  ui_.modal_game = prev;
  ui_.resume_remaining_secs = std::max(5, 300 - elapsed);
  ui_.modal_status_line = "Reconnecting Wi-Fi...";
  post_wake_active_ = true;
  post_wake_wifi_ready_ = false;
  post_wake_auto_resume_ = false;
  post_wake_started_ms_ = SDL_GetTicks();
  last_post_wake_poll_ms_ = 0;
  SDL_ShowWindow(window_);
  SDL_RaiseWindow(window_);
  needs_redraw_ = true;
}

void App::TickPostWakeAsync() {
  if (!post_wake_active_ || opts_.demo_mode) return;
  if (ui_.modal != ModalType::WelcomeBack) {
    post_wake_active_ = false;
    return;
  }

  uint32_t now = SDL_GetTicks();
  if (post_wake_future_.valid() &&
      post_wake_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    PostWakeCheckResult r = post_wake_future_.get();
    if (r.wifi_connected && r.server_checked) {
      if (r.still_running) {
        post_wake_wifi_ready_ = true;
        ui_.resume_remaining_secs = r.remaining_secs;
        ui_.modal_status_line.clear();
        needs_redraw_ = true;
        sync_->TriggerRefresh(/*include_apps=*/false);
        if (post_wake_auto_resume_) {
          GameEntry target = ui_.modal_game;
          post_wake_active_ = false;
          post_wake_auto_resume_ = false;
          ui_.modal = ModalType::None;
          ClearLastSessionFile();
          LaunchStreamNow(target);
          return;
        }
      } else {
        // Game already ended on server while sleeping -> drop cleanly to main menu!
        post_wake_active_ = false;
        post_wake_auto_resume_ = false;
        ClearLastSessionFile();
        ui_.modal = ModalType::None;
        SystemSnapshot cur_snap = sync_->GetSnapshot();
        ui_.active_tab = IsStreamingTabVisible(cfg_, cur_snap) ? Tab::Streaming : Tab::Retro;
        needs_redraw_ = true;
        sync_->TriggerRefresh(/*include_apps=*/false);
        return;
      }
    } else if (!r.wifi_connected && now - post_wake_started_ms_ >= 12000) {
      // Wi-Fi did not return within 12s -> drop cleanly to Retro instead of hanging
      post_wake_active_ = false;
      post_wake_auto_resume_ = false;
      ClearLastSessionFile();
      ui_.modal = ModalType::None;
      ui_.active_tab = Tab::Retro;
      needs_redraw_ = true;
      sync_->TriggerRefresh(/*include_apps=*/false);
      return;
    }
  }

  if (!post_wake_wifi_ready_ && !post_wake_future_.valid() &&
      (last_post_wake_poll_ms_ == 0 || now - last_post_wake_poll_ms_ >= 900)) {
    last_post_wake_poll_ms_ = now;
    std::string srv_id = ui_.modal_game.server_id;
    std::string app_id = ui_.modal_game.app_id;
    post_wake_future_ = std::async(std::launch::async, [this, srv_id, app_id]() {
      PostWakeCheckResult out;
      if (!QueryWifiStatus().connected) {
        return out;
      }
      out.wifi_connected = true;

      // Live post-wake status check (Companion API ?fresh=1, or direct /serverinfo in Direct Mode)
      std::vector<ServerRuntimeState> srvs;
      HostWakeState hs = sync_->PollWakeStatusSync(&srvs, /*fresh=*/true);
      int limit = hs.pause_limit_secs > 0 ? hs.pause_limit_secs : 300;
      int elapsed = 0;
      bool api_running = false;
      bool server_reachable = false;
      for (const auto& s : srvs) {
        if (s.id == srv_id) {
          server_reachable = s.reachable || s.ready;
          if (s.paused_app || s.busy || !s.current_game_id.empty()) api_running = true;
          if (s.paused_secs > 0) elapsed = s.paused_secs;
          break;
        }
      }

      if (hs.api_ok) {
        out.server_checked = true;
        out.still_running = api_running && (hs.state == "online");
        out.remaining_secs = std::max(5, limit - elapsed);
      } else if (cfg_.wake_api_base.empty() && server_reachable) {
        out.server_checked = true;
        out.still_running = api_running;
        out.remaining_secs = std::max(5, limit - elapsed);
      }
      return out;
    });
  }
}

void App::TickSwitchGameAsync() {
  if (!switching_game_) return;
  if (!switch_game_future_.valid()) {
    switching_game_ = false;
    return;
  }
  if (switch_game_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
    return;
  }
  bool cleared = switch_game_future_.get();
  switching_game_ = false;
  GameEntry target = switch_target_game_;
  ui_.modal = ModalType::None;
  needs_redraw_ = true;

  if (!cleared) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Could Not Switch Game";
    ui_.error_body = target.server_label + " did not close the previous game in time. Try quitting it first.";
    sync_->TriggerRefresh();
    return;
  }

  LaunchStreamNow(target);
}

void App::StartQuitServerAppAsync(const std::string& server_id) {
  if (opts_.demo_mode || quit_game_future_.valid()) return;
  quit_game_future_ = std::async(std::launch::async, [this, server_id]() {
    return sync_->CancelAndWaitClear(server_id, 6000);
  });
}

void App::TickQuitGameAsync() {
  if (!quit_game_future_.valid()) return;
  if (quit_game_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
  (void)quit_game_future_.get();
  sync_->TriggerRefresh(/*include_apps=*/false);
  needs_redraw_ = true;
}

void App::TickWakeModal() {
  if (ui_.modal != ModalType::LaunchWake || opts_.demo_mode) return;

  uint32_t now = SDL_GetTicks();
  int eta = std::max(15, cfg_.wake_eta_secs);
  std::string host_lbl = cfg_.host_label.empty() ? "Server" : cfg_.host_label;
  int local_elapsed = static_cast<int>((now - wake_started_ms_) / 1000);
  // Strictly monotonic elapsed time -> progress bar never jumps backward or flickers
  if (local_elapsed > ui_.wake_elapsed_secs) {
    ui_.wake_elapsed_secs = local_elapsed;
    if (!ui_.wake_failed) {
      int rem = std::max(5, eta - ui_.wake_elapsed_secs);
      ui_.modal_status_line = ui_.modal_game.server_label + "  •  Waking " + host_lbl + " (~" +
                              std::to_string(rem) + "s)";
    }
    needs_redraw_ = true;
  }

  if (wake_post_future_.valid() &&
      wake_post_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = wake_post_future_.get();
    if (!res.first) {
      ui_.wake_failed = true;
      ui_.modal_status_line = res.second.empty() ? "Wake request failed" : res.second;
      needs_redraw_ = true;
    }
  }

  if (wake_poll_future_.valid() &&
      wake_poll_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = wake_poll_future_.get();
    const auto& hs = res.first;
    const auto& srvs = res.second;
    if (hs.waking_elapsed_secs > ui_.wake_elapsed_secs) {
      ui_.wake_elapsed_secs = hs.waking_elapsed_secs;
    }
    if (hs.state == "shutting_down") {
      ui_.modal_status_line = ui_.modal_game.server_label + "  •  Finishing shutdown, wake queued...";
    } else if (!ui_.wake_failed) {
      int rem = std::max(5, eta - ui_.wake_elapsed_secs);
      ui_.modal_status_line = ui_.modal_game.server_label + "  •  Waking " + host_lbl + " (~" +
                              std::to_string(rem) + "s)";
    }

    for (const auto& s : srvs) {
      if (wake_for_catalog_only_ && s.ready) {
        wake_for_catalog_only_ = false;
        ui_.modal = ModalType::None;
        sync_->TriggerRefresh();
        needs_redraw_ = true;
        return;
      }
      if (!wake_for_catalog_only_ && s.id == ui_.modal_game.server_id && s.ready) {
        if (!opts_.demo_mode && !cfg_.wake_api_base.empty() && cfg_.scope_streaming &&
            !s.paired_locally) {
          StartAutoPairHostsAsync(ui_.modal_game.server_id, ui_.modal_game);
          return;
        }
        LaunchStreamNow(ui_.modal_game);
        return;
      }
    }
    needs_redraw_ = true;
  }

  if (!ui_.wake_failed && !wake_poll_future_.valid() &&
      (last_wake_poll_ms_ == 0 || now - last_wake_poll_ms_ >= 3000)) {
    last_wake_poll_ms_ = now;
    wake_poll_future_ = std::async(std::launch::async, [this]() {
      std::vector<ServerRuntimeState> srvs;
      HostWakeState hs = sync_->PollWakeStatusSync(&srvs);
      return std::make_pair(hs, srvs);
    });
  }
}

void App::StartWifiConnectAsync(const std::string& ssid, const std::string& password, bool saved) {
  if (ssid.empty()) return;
  if (wifi_op_future_.valid()) return;
  if (opts_.demo_mode) {
    ui_.wifi_status_banner = "Demo: Connected to " + ssid;
    needs_redraw_ = true;
    return;
  }
  wifi_op_ssid_ = ssid;
  ui_.wifi_status_banner = "Connecting to " + ssid + "...";
  needs_redraw_ = true;
  wifi_op_future_ = std::async(std::launch::async, [ssid, password, saved]() {
    std::string err;
    bool ok = WifiManager::Connect(ssid, password, saved, &err);
    return std::make_pair(ok, ok ? ("Connected to " + ssid) : (err.empty() ? "Connection failed" : err));
  });
}

void App::TickWifiAsync() {
  if (!wifi_op_future_.valid()) return;
  if (wifi_op_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
  auto res = wifi_op_future_.get();
  ui_.wifi_status_banner = res.second;
  if (res.first) {
    ui_.wifi_kbd_open = false;
    ui_.wifi_focus_kbd = false;
    ui_.wifi_password.clear();
  }
  sync_->TriggerRefresh();
  needs_redraw_ = true;
}

void App::StartEnrollmentFlow(const std::string& server_url) {
  std::string url = server_url;
  while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) url.erase(url.begin());
  while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back()))) url.pop_back();
  if (url.empty()) {
    ui_.modal = ModalType::ErrorNotice;
    ui_.error_title = "Missing Server URL";
    ui_.error_body = "Enter your KK Game Server address (e.g. https://play.example.com).";
    return;
  }
  if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
    url = "https://" + url;
  }

  enroll_active_ = true;
  enroll_server_url_ = url;
  enroll_device_code_.clear();
  enroll_interval_secs_ = 5;
  enroll_expires_secs_ = 600;
  enroll_started_ms_ = SDL_GetTicks();
  enroll_last_poll_ms_ = 0;

  ui_.modal = ModalType::EnrollCode;
  ui_.enroll_user_code.clear();
  ui_.enroll_verification_uri.clear();
  ui_.enroll_verification_uri_complete.clear();
  ui_.enroll_starting = true;
  ui_.enroll_failed = false;
  ui_.enroll_expires_remaining = 0;
  ui_.enroll_status_line = "Contacting " + url + "...";
  needs_redraw_ = true;

  if (opts_.demo_mode) {
    ui_.enroll_starting = false;
    ui_.enroll_user_code = "ABCD-EFGH";
    ui_.enroll_verification_uri = url + "/enroll";
    ui_.enroll_verification_uri_complete = url + "/enroll?code=ABCD-EFGH";
    ui_.enroll_expires_remaining = 582;
    ui_.enroll_status_line = "Demo: Waiting for admin approval...";
    return;
  }

  std::string model = device_.display_name;
  int tier = device_.hardware_tier;
  enroll_start_future_ = std::async(std::launch::async, [url, model, tier]() {
    return SyncClient::StartEnrollment(url, model, tier, "0.2.1");
  });
}

void App::TickEnrollmentAsync() {
  if (!enroll_active_ || opts_.demo_mode) return;
  if (ui_.modal != ModalType::EnrollCode) {
    enroll_active_ = false;
    return;
  }

  uint32_t now = SDL_GetTicks();

  if (enroll_start_future_.valid() &&
      enroll_start_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    EnrollmentStartResult r = enroll_start_future_.get();
    ui_.enroll_starting = false;
    if (!r.ok) {
      ui_.enroll_failed = true;
      ui_.enroll_status_line = r.error_message.empty() ? "Could not start enrollment." : r.error_message;
      enroll_active_ = false;
      needs_redraw_ = true;
      return;
    }
    enroll_device_code_ = r.device_code;
    enroll_interval_secs_ = std::max(2, r.interval);
    enroll_expires_secs_ = std::max(30, r.expires_in);
    enroll_started_ms_ = now;
    enroll_last_poll_ms_ = now;
    ui_.enroll_user_code = r.user_code;
    ui_.enroll_verification_uri = r.verification_uri;
    ui_.enroll_verification_uri_complete = r.verification_uri_complete;
    ui_.enroll_expires_remaining = enroll_expires_secs_;
    ui_.enroll_status_line = "Waiting for approval in Web Admin...";
    needs_redraw_ = true;
    return;
  }

  if (enroll_device_code_.empty()) return;

  int elapsed_s = static_cast<int>((now - enroll_started_ms_) / 1000);
  int rem_s = std::max(0, enroll_expires_secs_ - elapsed_s);
  if (rem_s != ui_.enroll_expires_remaining) {
    ui_.enroll_expires_remaining = rem_s;
    needs_redraw_ = true;
  }
  if (rem_s <= 0) {
    ui_.enroll_failed = true;
    ui_.enroll_status_line = "Enrollment code expired. Press (B) and try again.";
    enroll_active_ = false;
    needs_redraw_ = true;
    return;
  }

  if (enroll_poll_future_.valid() &&
      enroll_poll_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    EnrollmentPollResult pr = enroll_poll_future_.get();
    if (pr.status == "approved" && pr.has_provisioning) {
      enroll_active_ = false;
      if (ApplyEnrollmentProvisioning(&cfg_, pr.provisioning, opts_.config_path)) {
        bg_autopair_attempted_.clear();
        renderer_.SetBrandIconPath(cfg_.brand_icon_path);
        if (window_) {
          SDL_SetWindowTitle(window_, cfg_.app_title.empty() ? "KK Game Box" : cfg_.app_title.c_str());
        }
        sync_->UpdateConfig(cfg_);
        if (store_) store_->UpdateConfig(cfg_, EffectiveHardwareTier(cfg_, device_));
        if (downloads_) downloads_->UpdateConfig(cfg_);
        ui_.modal = ModalType::None;
        std::string dname = cfg_.enrolled_device_name.empty() ? "this console" : cfg_.enrolled_device_name;
        ui_.server_status_banner = "Enrolled as " + dname +
                                   (cfg_.scope_streaming ? " (Retro + Streaming)" : " (Retro Store)");
        sync_->TriggerPolicySync();
        sync_->TriggerRefresh(/*include_apps=*/true);
      } else {
        ui_.enroll_failed = true;
        ui_.enroll_status_line = "Approved, but failed to save config/token to disk.";
      }
      needs_redraw_ = true;
      return;
    } else if (pr.status == "denied") {
      enroll_active_ = false;
      ui_.enroll_failed = true;
      ui_.enroll_status_line = "Enrollment request was denied by the server admin.";
      needs_redraw_ = true;
      return;
    } else if (pr.status == "expired") {
      enroll_active_ = false;
      ui_.enroll_failed = true;
      ui_.enroll_status_line = "Enrollment code expired. Press (B) and start a new code.";
      needs_redraw_ = true;
      return;
    } else if (pr.status == "slow_down") {
      enroll_interval_secs_ = std::min(30, enroll_interval_secs_ + 5);
    } else if (pr.status == "error" && !pr.error_message.empty()) {
      ui_.enroll_status_line = "Waiting... (" + pr.error_message + ")";
      needs_redraw_ = true;
    }
  }

  uint32_t interval_ms = static_cast<uint32_t>(enroll_interval_secs_) * 1000u;
  if (!enroll_poll_future_.valid() && (now - enroll_last_poll_ms_) >= interval_ms) {
    enroll_last_poll_ms_ = now;
    std::string url = enroll_server_url_;
    std::string dcode = enroll_device_code_;
    enroll_poll_future_ = std::async(std::launch::async, [url, dcode]() {
      return SyncClient::PollEnrollment(url, dcode);
    });
  }
}

void App::StartLeaveServerAsync() {
  if (leave_server_future_.valid()) return;
  if (opts_.demo_mode) {
    ui_.modal = ModalType::None;
    ui_.server_status_banner = "Demo: Disconnected from server";
    needs_redraw_ = true;
    return;
  }
  ui_.modal = ModalType::None;
  ui_.server_status_banner = "Revoking token and leaving server...";
  needs_redraw_ = true;
  leave_server_future_ = std::async(std::launch::async, [this]() {
    std::string err;
    bool ok = sync_->LeaveServer(&err);
    return std::make_pair(ok, err);
  });
}

void App::TickLeaveServerAsync() {
  if (!leave_server_future_.valid()) return;
  if (leave_server_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
  auto res = leave_server_future_.get();
  // Always clear local credentials cleanly even if server was unreachable (user explicitly chose Leave)
  ClearEnrolledCredentials(&cfg_, opts_.config_path);
  bg_autopair_attempted_.clear();
  renderer_.SetBrandIconPath(cfg_.brand_icon_path);
  if (window_) {
    SDL_SetWindowTitle(window_, cfg_.app_title.empty() ? "KK Game Box" : cfg_.app_title.c_str());
  }
  sync_->UpdateConfig(cfg_);
  if (store_) store_->UpdateConfig(cfg_, EffectiveHardwareTier(cfg_, device_));
  if (downloads_) downloads_->UpdateConfig(cfg_);
  if (ui_.store_open) {
    ResetStorePreviewMedia();
    ui_.store_open = false;
    ui_.store_in_games = false;
  }
  ui_.settings_sub_focus = 0;
  ui_.server_status_banner =
      res.first ? "Left server and revoked access token."
                : ("Cleared local server config (" + res.second + ")");
  needs_redraw_ = true;
}

void App::StartAutoPairHostsAsync(const std::string& single_server_id,
                                  const std::optional<GameEntry>& launch_after) {
  if (autopair_future_.valid()) return;
  autopair_active_ = true;
  autopair_launch_game_ = launch_after;

  if (launch_after.has_value()) {
    ui_.modal = ModalType::LaunchWake;
    ui_.modal_game = *launch_after;
    ui_.modal_status_line = launch_after->server_label + "  •  Auto-pairing Moonlight...";
    ui_.wake_elapsed_secs = 0;
    ui_.wake_failed = false;
    wake_started_ms_ = SDL_GetTicks();
  } else {
    ui_.server_status_banner = "Auto-pairing with streaming host(s)...";
  }
  needs_redraw_ = true;

  if (opts_.demo_mode) {
    autopair_active_ = false;
    if (launch_after.has_value()) {
      LaunchStreamNow(*launch_after);
    } else {
      ui_.server_status_banner = "Demo: All streaming hosts paired.";
    }
    return;
  }

  std::vector<std::string> targets;
  if (!single_server_id.empty()) {
    targets.push_back(single_server_id);
  } else {
    for (const auto& s : cfg_.servers) {
      sync_->InvalidateServerPairing(s.id);
      targets.push_back(s.id);
    }
  }

  autopair_future_ = std::async(std::launch::async, [this, targets]() {
    int ok_cnt = 0;
    std::string last_err;
    for (const auto& sid : targets) {
      std::string err;
      if (sync_->EnsureServerPaired(sid, &err)) {
        ++ok_cnt;
      } else if (!err.empty()) {
        last_err = err;
      }
    }
    if (ok_cnt == static_cast<int>(targets.size()) && ok_cnt > 0) {
      return std::make_pair(true, std::string("Paired ") + std::to_string(ok_cnt) +
                                      (ok_cnt == 1 ? " streaming host." : " streaming hosts."));
    }
    if (ok_cnt > 0) {
      return std::make_pair(true, std::string("Paired ") + std::to_string(ok_cnt) + "/" +
                                      std::to_string(targets.size()) + " hosts (offline hosts will pair when awake).");
    }
    return std::make_pair(false, last_err.empty() ? "No reachable hosts to pair right now." : last_err);
  });
}

void App::TickAutoPairAsync() {
  // Poll silent background auto-pair (auto-pairs card-burned or newly enrolled devices when a host is awake)
  if (bg_autopair_future_.valid()) {
    if (bg_autopair_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
      auto bg = bg_autopair_future_.get();
      if (bg.first) {
        std::fprintf(stderr, "[autopair] background pairing succeeded: %s\n", bg.second.c_str());
        std::fflush(stderr);
        sync_->TriggerRefresh(/*include_apps=*/true);
      } else if (!bg.second.empty()) {
        std::fprintf(stderr, "[autopair] background pairing skipped/deferred: %s\n", bg.second.c_str());
        std::fflush(stderr);
      }
      needs_redraw_ = true;
    }
  } else if (!opts_.demo_mode && !autopair_active_ && !autopair_future_.valid() &&
             cfg_.scope_streaming && !EffectiveServerUrl(cfg_).empty() &&
             !cfg_.servers.empty() && ui_.modal == ModalType::None && !stream_overlay_visible_) {
    SystemSnapshot snap = sync_->GetSnapshot();
    if (snap.wifi.connected && !snap.host.token_revoked && !snap.host.streaming_forbidden) {
      for (const auto& s : snap.servers) {
        if (s.ready && !s.paired_locally && bg_autopair_attempted_.count(s.id) == 0) {
          bg_autopair_attempted_.insert(s.id);
          std::string sid = s.id;
          bg_autopair_future_ = std::async(std::launch::async, [this, sid]() {
            std::string err;
            bool ok = sync_->EnsureServerPaired(sid, &err);
            return std::make_pair(ok, ok ? sid : err);
          });
          break;
        }
      }
    }
  }

  if (!autopair_future_.valid()) return;
  if (autopair_future_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
  auto res = autopair_future_.get();
  autopair_active_ = false;
  auto launch_game = autopair_launch_game_;
  autopair_launch_game_.reset();

  if (launch_game.has_value()) {
    if (res.first) {
      LaunchStreamNow(*launch_game);
    } else {
      ui_.modal = ModalType::ErrorNotice;
      ui_.error_title = "Auto-Pairing Failed";
      ui_.error_body = res.second;
    }
  } else {
    ui_.server_status_banner = res.second;
    sync_->TriggerRefresh(/*include_apps=*/true);
  }
  needs_redraw_ = true;
}

void App::HandleGameMenuAction(Action act, const SystemSnapshot& snap) {
  bool wide = (renderer_.Mode() == LayoutMode::Wide16x9);
  int max_idx = wide ? 6 : 5;

  if (act == Action::Back) {
    stream_overlay_visible_ = false;
    ui_.modal = ModalType::None;
    SDL_HideWindow(window_);
    return;
  }

  if (act == Action::Up) {
    ui_.game_menu_focus = (ui_.game_menu_focus + max_idx) % (max_idx + 1);
    return;
  }
  if (act == Action::Down) {
    ui_.game_menu_focus = (ui_.game_menu_focus + 1) % (max_idx + 1);
    return;
  }

  // Left/Right adjusts Quality, Brightness, Volume, or Sleep/PowerOff split on Compact
  if (act == Action::Left || act == Action::Right) {
    int delta = (act == Action::Right) ? 1 : -1;
    if (ui_.game_menu_focus == 2) {
      CycleQualityPreset(delta);
    } else if (ui_.game_menu_focus == 3) {
      ui_.brightness_pct = std::clamp(ui_.brightness_pct + delta * 10, 10, 100);
      StreamRunner::SetBrightnessPct(ui_.brightness_pct);
    } else if (wide && ui_.game_menu_focus == 4) {
      ui_.volume_pct = std::clamp(ui_.volume_pct + delta * 10, 0, 100);
      StreamRunner::SetVolumePct(ui_.volume_pct);
    } else if (!wide && (ui_.game_menu_focus == 4 || ui_.game_menu_focus == 5)) {
      ui_.game_menu_focus = (ui_.game_menu_focus == 4) ? 5 : 4;
    }
    return;
  }

  if (act != Action::Confirm) return;

  int sleep_idx = wide ? 5 : 4;
  int power_idx = wide ? 6 : 5;

  if (ui_.game_menu_focus == 0) {
    // Resume Game (or Apply & Resume if quality changed)
    bool dirty = ui_.game_menu_quality_dirty;
    ui_.game_menu_quality_dirty = false;
    stream_overlay_visible_ = false;
    ui_.modal = ModalType::None;
    SDL_HideWindow(window_);
    if (dirty && !opts_.demo_mode) {
      StreamLaunchParams p = stream_.LastParams();
      p.bitrate_kbps = ResolveBitrateKbps();
      p.fps = cfg_.target_fps;
      p.quit_app_after = false;
      p.show_stats_hud = cfg_.show_stats_hud;
      stream_.StopActive();
      // Give Vibepollo ~900ms to release the previous RTSP stream before re-attaching
      SDL_Delay(900);
      stream_.Start(p);
    }
  } else if (ui_.game_menu_focus == 1) {
    // Quit Game -> stop stream + close app via Admin API & wait clear asynchronously
    stream_overlay_visible_ = false;
    ui_.modal = ModalType::None;
    stream_.StopActive();
    ClearLastSessionFile();
    StartQuitServerAppAsync(active_stream_game_.server_id);
  } else if (ui_.game_menu_focus == 2) {
    CycleQualityPreset(1);
  } else if (ui_.game_menu_focus == sleep_idx) {
    // Sleep Console -> disconnect without /cancel, save last_session, suspend
    SaveLastSessionForSleep(active_stream_game_);
    stream_overlay_visible_ = false;
    ui_.modal = ModalType::None;
    stream_.StopActive();
    last_suspend_offset_ms_ = GetSuspendOffsetMs();
    if (!opts_.demo_mode) StreamRunner::TriggerSystemSleep();
  } else if (ui_.game_menu_focus == power_idx) {
    // Power Off -> stop stream + /cancel + poweroff
    stream_overlay_visible_ = false;
    ui_.modal = ModalType::None;
    stream_.StopActive();
    sync_->CancelServerApp(active_stream_game_.server_id);
    ClearLastSessionFile();
    if (!opts_.demo_mode) StreamRunner::TriggerSystemPowerOff();
    quit_ = true;
  }
}

void App::HandleWelcomeBackAction(Action act, const SystemSnapshot& snap) {
  Tab fallback_tab = IsStreamingTabVisible(cfg_, snap) ? Tab::Streaming : Tab::Retro;
  if (act == Action::Up) ui_.modal_focus = (ui_.modal_focus + 2) % 3;
  else if (act == Action::Down) ui_.modal_focus = (ui_.modal_focus + 1) % 3;
  else if (act == Action::Back) {
    // (B) immediately drops back to the library without waiting
    post_wake_active_ = false;
    post_wake_auto_resume_ = false;
    ClearLastSessionFile();
    ui_.modal = ModalType::None;
    ui_.active_tab = fallback_tab;
    sync_->TriggerRefresh(/*include_apps=*/false);
  } else if (act == Action::Confirm) {
    if (ui_.modal_focus == 0) {
      if (post_wake_active_ && !post_wake_wifi_ready_) {
        post_wake_auto_resume_ = true;
        ui_.modal_status_line = "Waiting for Wi-Fi to resume...";
        needs_redraw_ = true;
        return;
      }
      GameEntry target = ui_.modal_game;
      post_wake_active_ = false;
      post_wake_auto_resume_ = false;
      ui_.modal = ModalType::None;
      ClearLastSessionFile();
      LaunchStreamNow(target);
    } else if (ui_.modal_focus == 1) {
      post_wake_active_ = false;
      post_wake_auto_resume_ = false;
      ClearLastSessionFile();
      ui_.modal = ModalType::None;
      ui_.active_tab = fallback_tab;
      StartQuitServerAppAsync(ui_.modal_game.server_id);
    } else {
      post_wake_active_ = false;
      post_wake_auto_resume_ = false;
      ClearLastSessionFile();
      ui_.modal = ModalType::None;
      ui_.active_tab = fallback_tab;
      sync_->TriggerRefresh(/*include_apps=*/false);
    }
  }
}

void App::HandleOskAction(Action act, const SystemSnapshot& snap) {
  bool compact = (renderer_.Mode() == LayoutMode::Compact4x3);
  const auto& rows = OskCharRows(compact);

  auto submit_connect = [&]() {
    bool saved = false;
    for (const auto& n : snap.wifi_networks) {
      if (n.ssid == ui_.wifi_target_ssid) saved = n.saved;
    }
    StartWifiConnectAsync(ui_.wifi_target_ssid, ui_.wifi_password, saved);
  };

  if (act == Action::Back) {
    ui_.wifi_kbd_open = false;
    ui_.wifi_focus_kbd = false;
    return;
  }
  if (act == Action::ActionX) {
    if (!ui_.wifi_password.empty()) ui_.wifi_password.pop_back();
    return;
  }
  if (act == Action::ActionY) {
    ui_.wifi_show_pw = !ui_.wifi_show_pw;
    return;
  }
  if (act == Action::Start) {
    submit_connect();
    return;
  }

  if (act == Action::Up) {
    ui_.osk_row = (ui_.osk_row + 4) % 5;
  } else if (act == Action::Down) {
    ui_.osk_row = (ui_.osk_row + 1) % 5;
  } else if (act == Action::Left) {
    int max_c = (ui_.osk_row < 4) ? static_cast<int>(rows[ui_.osk_row].size()) : 4;
    if (!compact && ui_.osk_col == 0) {
      ui_.wifi_focus_kbd = false;
      return;
    }
    ui_.osk_col = (ui_.osk_col + max_c - 1) % max_c;
  } else if (act == Action::Right) {
    int max_c = (ui_.osk_row < 4) ? static_cast<int>(rows[ui_.osk_row].size()) : 4;
    ui_.osk_col = (ui_.osk_col + 1) % max_c;
  } else if (act == Action::Confirm) {
    if (ui_.osk_row < 4) {
      int max_c = static_cast<int>(rows[ui_.osk_row].size());
      int col = std::clamp(ui_.osk_col, 0, max_c - 1);
      std::string ch = rows[ui_.osk_row][col];
      if (!ui_.osk_shift && ch.size() == 1 && ch[0] >= 'A' && ch[0] <= 'Z') {
        ch[0] = static_cast<char>(ch[0] - 'A' + 'a');
      }
      if (ui_.wifi_password.size() < 63) ui_.wifi_password += ch;
    } else {
      if (ui_.osk_col == 0) ui_.osk_shift = !ui_.osk_shift;
      else if (ui_.osk_col == 1 && ui_.wifi_password.size() < 63) ui_.wifi_password += " ";
      else if (ui_.osk_col == 2 && !ui_.wifi_password.empty()) ui_.wifi_password.pop_back();
      else if (ui_.osk_col == 3) submit_connect();
    }
  }

  int max_c = (ui_.osk_row < 4) ? static_cast<int>(rows[ui_.osk_row].size()) : 4;
  ui_.osk_col = std::clamp(ui_.osk_col, 0, max_c - 1);
}

void App::HandleWifiAction(Action act, const SystemSnapshot& snap) {
  bool compact = (renderer_.Mode() == LayoutMode::Compact4x3);
  if ((compact && ui_.wifi_kbd_open) || (!compact && ui_.wifi_focus_kbd)) {
    HandleOskAction(act, snap);
    return;
  }

  const auto& nets = snap.wifi_networks;
  int n = static_cast<int>(nets.size());
  if (act == Action::Back) {
    ui_.settings_view = SettingsView::Menu;
    return;
  }
  if (act == Action::ActionY) {
    if (!wifi_op_future_.valid()) {
      ui_.wifi_status_banner = "Scanning Wi-Fi...";
      needs_redraw_ = true;
      if (!opts_.demo_mode) {
        wifi_op_future_ = std::async(std::launch::async, []() {
          auto nets = WifiManager::Scan(true);
          return std::make_pair(true, "Found " + std::to_string(nets.size()) + " network(s)");
        });
      }
    }
    return;
  }
  if (n <= 0) return;

  if (act == Action::Up) ui_.wifi_selected = std::max(0, ui_.wifi_selected - 1);
  else if (act == Action::Down) ui_.wifi_selected = std::min(n - 1, ui_.wifi_selected + 1);
  else if (act == Action::Right && !compact) {
    ui_.wifi_target_ssid = nets[ui_.wifi_selected].ssid;
    ui_.wifi_focus_kbd = true;
  } else if (act == Action::Start) {
    // START anywhere on Wi-Fi tab connects immediately (with typed password if present, or saved profile)
    const auto& sel = nets[ui_.wifi_selected];
    ui_.wifi_target_ssid = sel.ssid;
    StartWifiConnectAsync(sel.ssid, ui_.wifi_password, sel.saved);
  } else if (act == Action::ActionX) {
    const auto& sel = nets[ui_.wifi_selected];
    if (!opts_.demo_mode && !wifi_op_future_.valid()) {
      std::string ssid = sel.ssid;
      bool was_conn = sel.connected;
      bool was_saved = sel.saved;
      if (was_conn || was_saved) {
        ui_.wifi_status_banner = (was_conn ? "Disconnecting " : "Forgetting ") + ssid + "...";
        wifi_op_future_ = std::async(std::launch::async, [ssid, was_conn]() {
          std::string err;
          bool ok = was_conn ? WifiManager::Disconnect(ssid, &err)
                             : WifiManager::Forget(ssid, &err);
          std::string msg = ok ? ((was_conn ? "Disconnected " : "Forgot ") + ssid)
                               : (err.empty() ? "Action failed" : err);
          return std::make_pair(ok, msg);
        });
      }
    }
  } else if (act == Action::Confirm) {
    const auto& sel = nets[ui_.wifi_selected];
    ui_.wifi_target_ssid = sel.ssid;
    ui_.wifi_password.clear();
    if (sel.saved && !sel.connected && sel.in_range) {
      StartWifiConnectAsync(sel.ssid, "", true);
      return;
    }
    if (!sel.secured) {
      StartWifiConnectAsync(sel.ssid, "", false);
      return;
    }
    if (compact) ui_.wifi_kbd_open = true;
    else ui_.wifi_focus_kbd = true;
  }

  if (n > 0) {
    ui_.wifi_selected = std::clamp(ui_.wifi_selected, 0, n - 1);
    ui_.wifi_target_ssid = nets[ui_.wifi_selected].ssid;
  }
}

void App::ShowStoreToast(const std::string& msg, bool is_error, uint32_t duration_ms) {
  ui_.store_toast_msg = msg;
  ui_.store_toast_error = is_error;
  ui_.store_toast_until_ms = SDL_GetTicks() + duration_ms;
  needs_redraw_ = true;
}

void App::CancelStoreMediaFetches() {
  if (store_art_cancel_) store_art_cancel_->store(true);
  if (store_vid_cancel_) store_vid_cancel_->store(true);
}

void App::ResetStorePreviewMedia() {
  CancelStoreMediaFetches();
  StopRetroVideoPreview();
  ui_.store_preview_art_path.clear();
  ui_.store_preview_video_path.clear();
  ui_.store_video_loading = false;
  store_detail_requested_key_.clear();
  store_art_requested_key_.clear();
  store_vid_requested_key_.clear();
}

void App::SelectStoreSystemById(const std::string& sys_id) {
  if (sys_id.empty() || ui_.store_systems.empty()) return;
  auto to_low = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  std::string want = to_low(sys_id);
  int n_sys = static_cast<int>(ui_.store_systems.size());
  int match_idx = -1;
  for (int i = 0; i < n_sys; ++i) {
    if (to_low(ui_.store_systems[i].system_id) == want) {
      match_idx = i;
      break;
    }
  }
  if (match_idx < 0) {
    for (int i = 0; i < n_sys; ++i) {
      if (RetroLibrary::SystemIdsMatch(ui_.store_systems[i].system_id, sys_id)) {
        match_idx = i;
        break;
      }
    }
  }
  if (match_idx >= 0) {
    ui_.store_sys_selected = match_idx;
    int cols = renderer_.RetroSystemCols();
    int rows = renderer_.RetroSystemRows();
    int total_rows = (n_sys + cols - 1) / cols;
    int cur_row = match_idx / cols;
    ui_.store_sys_scroll_row = std::clamp(cur_row, 0, std::max(0, total_rows - rows));
  }
}

void App::SelectRetroSystemById(const std::string& sys_id) {
  if (sys_id.empty()) return;
  auto to_low = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  std::string want = to_low(sys_id);
  auto sys_list = DisplayRetroSystems();
  int n_sys = static_cast<int>(sys_list.size());
  int match_idx = -1;
  for (int i = 0; i < n_sys; ++i) {
    if (!sys_list[i].is_virtual && to_low(sys_list[i].id) == want) {
      match_idx = i;
      break;
    }
  }
  if (match_idx < 0) {
    for (int i = 0; i < n_sys; ++i) {
      if (!sys_list[i].is_virtual && RetroLibrary::SystemIdsMatch(sys_list[i].id, sys_id)) {
        match_idx = i;
        break;
      }
    }
  }
  if (match_idx >= 0) {
    ui_.retro_sys_selected = match_idx;
    int cols = renderer_.RetroSystemCols();
    int rows = renderer_.RetroSystemRows();
    int total_rows = (n_sys + cols - 1) / cols;
    int cur_row = match_idx / cols;
    ui_.retro_sys_scroll_row = std::clamp(cur_row, 0, std::max(0, total_rows - rows));
  }
}

void App::OpenStoreForSystemGames(const std::string& store_sys_id, const std::string& disp_name,
                                  bool from_local_games) {
  StopRetroVideoPreview();
  ResetStorePreviewMedia();
  store_entered_from_local_games_ = from_local_games;
  ui_.store_open = true;
  ui_.store_in_games = true;
  ui_.store_active_sys_id = store_sys_id;
  ui_.store_active_sys_name = disp_name.empty() ? store_sys_id : disp_name;
  // Prefer exact case-insensitive systemId match first, then synonym fallback
  auto to_low = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  std::string want = to_low(store_sys_id);
  const StoreSystem* matched = nullptr;
  for (const auto& ss : ui_.store_systems) {
    if (to_low(ss.system_id) == want) {
      matched = &ss;
      break;
    }
  }
  if (!matched) {
    for (const auto& ss : ui_.store_systems) {
      if (RetroLibrary::SystemIdsMatch(ss.system_id, store_sys_id)) {
        matched = &ss;
        break;
      }
    }
  }
  if (matched) {
    ui_.store_active_sys_id = matched->system_id;
    ui_.store_active_sys_name = matched->display_name;
  }
  ui_.store_search_query.clear();
  ui_.storage = QueryStorageInfoForConfig(cfg_);

  int start_skip = 0;
  store_pending_game_cursor_.reset();
  auto cit = store_saved_cursor_.find(ui_.store_active_sys_id);
  if (cit != store_saved_cursor_.end()) {
    start_skip = cit->second.skip;
    store_pending_game_cursor_ = cit->second;
  }
  StartStoreGamesFetch(start_skip, false, false);
}

void App::RefreshStoreInstalledFilter() {
  std::string keep_id;
  if (ui_.store_game_selected >= 0 &&
      ui_.store_game_selected < static_cast<int>(ui_.store_games.size())) {
    keep_id = ui_.store_games[ui_.store_game_selected].system_id + "/" +
              ui_.store_games[ui_.store_game_selected].game_id;
  }

  ui_.store_games.clear();
  for (const auto& g : store_games_raw_) {
    if (ui_.store_hide_installed && retro_.HasLocalFile(g.system_id, g.filename)) {
      continue;
    }
    ui_.store_games.push_back(g);
  }

  int n = static_cast<int>(ui_.store_games.size());
  if (n <= 0) {
    ui_.store_game_selected = 0;
    ui_.store_game_scroll_top = 0;
    ResetStorePreviewMedia();
    return;
  }
  int new_sel = std::clamp(ui_.store_game_selected, 0, n - 1);
  if (!keep_id.empty()) {
    for (int i = 0; i < n; ++i) {
      if ((ui_.store_games[i].system_id + "/" + ui_.store_games[i].game_id) == keep_id) {
        new_sel = i;
        break;
      }
    }
  }
  ui_.store_game_selected = new_sel;
  int vis = renderer_.StoreGameVisibleRows();
  ui_.store_game_scroll_top = std::clamp(ui_.store_game_scroll_top, 0, std::max(0, n - vis));
  if (ui_.store_game_selected < ui_.store_game_scroll_top) {
    ui_.store_game_scroll_top = ui_.store_game_selected;
  } else if (ui_.store_game_selected >= ui_.store_game_scroll_top + vis) {
    ui_.store_game_scroll_top = ui_.store_game_selected - vis + 1;
  }
}

void App::StartStoreSystemsFetch(bool force_refresh) {
  if (!store_ || store_systems_future_.valid()) return;
  ui_.store_loading = true;
  ui_.store_error_badge.clear();
  ui_.store_error_title.clear();
  ui_.store_error_body.clear();
  ui_.storage = QueryStorageInfoForConfig(cfg_);
  needs_redraw_ = true;

  auto* sc = store_.get();
  store_systems_future_ = std::async(std::launch::async, [sc, force_refresh]() {
    StoreSystemsResult r;
    r.ok = sc->FetchSystems(&r.systems, &r.err, force_refresh);
    return r;
  });
}

void App::StartStoreGamesFetch(int skip, bool append, bool force_refresh) {
  if (!store_) return;
  int seq = ++store_games_req_seq_;
  std::string sys_id = ui_.store_active_sys_id.empty() ? "-" : ui_.store_active_sys_id;
  std::string q = ui_.store_search_query;

  // Instant synchronous cache hit when returning to a previously visited system/page (0 network!)
  if (!append && !force_refresh && !opts_.demo_mode) {
    StoreGamesPage cached_page;
    if (store_->TryGetCachedGamesPage(sys_id, q, "", skip, 60, &cached_page)) {
      ui_.store_loading = false;
      ui_.store_error_badge.clear();
      ui_.store_error_title.clear();
      ui_.store_error_body.clear();
      ui_.store_games_total = cached_page.total_size;
      if (!cached_page.letter_index.empty()) {
        ui_.store_letters = std::move(cached_page.letter_index);
      }
      store_games_raw_ = std::move(cached_page.games);
      ui_.store_games_skip = cached_page.skip;
      ui_.store_game_selected = 0;
      ui_.store_game_scroll_top = 0;
      if (store_pending_game_cursor_.has_value()) {
        ui_.store_game_selected = store_pending_game_cursor_->selected;
        ui_.store_game_scroll_top = store_pending_game_cursor_->scroll_top;
        store_pending_game_cursor_.reset();
      }
      ui_.store_sel_changed_ms = SDL_GetTicks();
      ResetStorePreviewMedia();
      RefreshStoreInstalledFilter();
      needs_redraw_ = true;
      return;
    }
  }

  ui_.store_loading = true;
  if (!append) {
    ui_.store_error_badge.clear();
    ui_.store_error_title.clear();
    ui_.store_error_body.clear();
    store_games_raw_.clear();
    ui_.store_games.clear();
    ui_.store_games_skip = skip;
    ui_.store_game_selected = 0;
    ui_.store_game_scroll_top = 0;
    ui_.store_sel_changed_ms = SDL_GetTicks();
    ResetStorePreviewMedia();
  }
  needs_redraw_ = true;

  auto* sc = store_.get();
  store_games_future_ =
      std::async(std::launch::async, [sc, sys_id, q, skip, append, force_refresh, seq]() {
        StoreGamesResult r;
        r.append = append;
        r.req_seq = seq;
        r.ok = sc->FetchGamesPage(sys_id, q, "", skip, 60, &r.page, &r.err, force_refresh);
        return r;
      });
}

void App::TickStoreAsync() {
  if (!store_) return;

  if (store_systems_future_.valid() &&
      store_systems_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = store_systems_future_.get();
    ui_.store_loading = false;
    if (res.ok) {
      // Filter out any Store platform that this handheld has no installed emulator/core for!
      std::vector<StoreSystem> filtered;
      filtered.reserve(res.systems.size());
      for (auto& s : res.systems) {
        if (!opts_.demo_mode && retro_.HasEsConfig() && !retro_.IsSystemSupported(s.system_id)) {
          continue;
        }
        filtered.push_back(std::move(s));
      }
      ui_.store_systems = std::move(filtered);
      ui_.store_sys_selected = std::clamp(ui_.store_sys_selected, 0,
                                          std::max(0, static_cast<int>(ui_.store_systems.size()) - 1));
      if (!store_pending_focus_sys_id_.empty()) {
        SelectStoreSystemById(store_pending_focus_sys_id_);
        store_pending_focus_sys_id_.clear();
      }
      // Update active Store system display name if we jumped straight into a game list before systems finished
      if (ui_.store_in_games && ui_.store_active_sys_id != "-") {
        for (const auto& ss : ui_.store_systems) {
          if (RetroLibrary::SystemIdsMatch(ss.system_id, ui_.store_active_sys_id)) {
            ui_.store_active_sys_name = ss.display_name;
            break;
          }
        }
      }
    } else {
      if (res.err.kind == StoreErrorKind::Forbidden || res.err.kind == StoreErrorKind::Unauthorized) {
        sync_->TriggerPolicySync();
      }
      ui_.store_error_badge = RetroStoreClient::FriendlyErrorBadge(res.err);
      ui_.store_error_title = RetroStoreClient::FriendlyErrorTitle(res.err);
      ui_.store_error_body = RetroStoreClient::FriendlyErrorBody(res.err);
    }
    needs_redraw_ = true;
  }

  if (store_games_future_.valid() &&
      store_games_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = store_games_future_.get();
    if (res.req_seq == store_games_req_seq_) {
      ui_.store_loading = false;
      if (res.ok) {
        ui_.store_games_total = res.page.total_size;
        if (!res.page.letter_index.empty()) {
          ui_.store_letters = std::move(res.page.letter_index);
        }
        if (res.append) {
          // Keep sliding window bounded (max 360 slim games in RAM on 1 GB handhelds!)
          for (auto& g : res.page.games) store_games_raw_.push_back(std::move(g));
          if (store_games_raw_.size() > 360) {
            size_t trim = store_games_raw_.size() - 360;
            store_games_raw_.erase(store_games_raw_.begin(),
                                   store_games_raw_.begin() + static_cast<ptrdiff_t>(trim));
            ui_.store_games_skip += static_cast<int>(trim);
            ui_.store_game_selected = std::max(0, ui_.store_game_selected - static_cast<int>(trim));
            ui_.store_game_scroll_top = std::max(0, ui_.store_game_scroll_top - static_cast<int>(trim));
          }
        } else {
          store_games_raw_ = std::move(res.page.games);
          ui_.store_games_skip = res.page.skip;
          if (store_pending_game_cursor_.has_value()) {
            ui_.store_game_selected = store_pending_game_cursor_->selected;
            ui_.store_game_scroll_top = store_pending_game_cursor_->scroll_top;
            store_pending_game_cursor_.reset();
          }
          ui_.store_sel_changed_ms = SDL_GetTicks();
        }
        RefreshStoreInstalledFilter();
      } else if (!res.append) {
        ui_.store_error_badge = RetroStoreClient::FriendlyErrorBadge(res.err);
        ui_.store_error_title = RetroStoreClient::FriendlyErrorTitle(res.err);
        ui_.store_error_body = RetroStoreClient::FriendlyErrorBody(res.err);
      }
      needs_redraw_ = true;
    }
  }

  if (store_detail_future_.valid() &&
      store_detail_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = store_detail_future_.get();
    if (res.ok) {
      for (auto& g : store_games_raw_) {
        if ((g.system_id + "/" + g.game_id) == res.key) {
          g = res.game;
          break;
        }
      }
      for (auto& g : ui_.store_games) {
        if ((g.system_id + "/" + g.game_id) == res.key) {
          g = res.game;
          break;
        }
      }
      needs_redraw_ = true;
    }
  }

  if (store_art_future_.valid() &&
      store_art_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = store_art_future_.get();
    if (res.ok && res.key == store_art_requested_key_) {
      ui_.store_preview_art_path = res.local_path;
      needs_redraw_ = true;
    }
  }

  if (store_vid_future_.valid() &&
      store_vid_future_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
    auto res = store_vid_future_.get();
    ui_.store_video_loading = false;
    if (res.ok && res.key == store_vid_requested_key_) {
      ui_.store_preview_video_path = res.local_path;
    }
    needs_redraw_ = true;
  }

  // Trigger debounced detail / boxart / video fetches for the currently highlighted Store game
  if (opts_.demo_mode || !ui_.store_open || !ui_.store_in_games || ui_.active_tab != Tab::Retro ||
      ui_.modal != ModalType::None || ui_.store_games.empty()) {
    return;
  }
  int idx = std::clamp(ui_.store_game_selected, 0, static_cast<int>(ui_.store_games.size()) - 1);
  const auto& sg = ui_.store_games[idx];
  std::string key = sg.system_id + "/" + sg.game_id;
  uint32_t dwell = SDL_GetTicks() - ui_.store_sel_changed_ms;

  // Immediate cache checks (zero network wait for revisited items!)
  if (!sg.detail_loaded) {
    StoreGame cached_detail;
    if (store_->TryGetCachedDetail(sg.system_id, sg.game_id, &cached_detail)) {
      ui_.store_games[idx] = cached_detail;
      for (auto& rg : store_games_raw_) {
        if ((rg.system_id + "/" + rg.game_id) == key) { rg = cached_detail; break; }
      }
      store_detail_requested_key_ = key;
      needs_redraw_ = true;
    }
  }
  const auto& cur_sg = ui_.store_games[idx];

  if (ui_.store_preview_art_path.empty() && !cur_sg.boxart_uri.empty()) {
    std::string cached = store_->FindCachedMedia(cur_sg.boxart_uri, "images");
    if (!cached.empty()) {
      ui_.store_preview_art_path = cached;
      store_art_requested_key_ = key;
      needs_redraw_ = true;
    }
  }

  if (cfg_.retro_video_previews && ui_.store_preview_video_path.empty() &&
      cur_sg.detail_loaded && !cur_sg.video_uri.empty()) {
    std::string cached_vid = store_->FindCachedMedia(cur_sg.video_uri, "videos");
    if (!cached_vid.empty()) {
      ui_.store_preview_video_path = cached_vid;
      ui_.store_video_loading = false;
      store_vid_requested_key_ = key;
      needs_redraw_ = true;
    }
  }

  // 80ms dwell -> fetch full detail (description, videoUri, downloadUri, files[])
  if (!cur_sg.detail_loaded && dwell >= 80 && store_detail_requested_key_ != key &&
      !store_detail_future_.valid()) {
    store_detail_requested_key_ = key;
    std::string sid = cur_sg.system_id, gid = cur_sg.game_id;
    auto* sc = store_.get();
    store_detail_future_ = std::async(std::launch::async, [sc, sid, gid, key]() {
      StoreDetailResult r;
      r.key = key;
      StoreError err;
      r.ok = sc->FetchGameDetail(sid, gid, &r.game, &err);
      return r;
    });
  }

  // 120ms dwell -> fetch boxart into bounded 100 MB disk LRU
  if (ui_.store_preview_art_path.empty() && !cur_sg.boxart_uri.empty() && dwell >= 120 &&
      store_art_requested_key_ != key && !store_art_future_.valid()) {
    store_art_requested_key_ = key;
    store_art_cancel_ = std::make_shared<std::atomic<bool>>(false);
    auto cancel = store_art_cancel_;
    std::string uri = cur_sg.boxart_uri;
    auto* sc = store_.get();
    store_art_future_ = std::async(std::launch::async, [sc, uri, key, cancel]() {
      StoreMediaResult r;
      r.key = key;
      r.ok = sc->FetchMediaToCache(uri, "images", &r.local_path, cancel.get());
      return r;
    });
  }

  // 400ms dwell -> fetch .mp4 clip (if available & previews enabled) into bounded disk LRU
  if (cfg_.retro_video_previews && ui_.store_preview_video_path.empty() &&
      cur_sg.detail_loaded && !cur_sg.video_uri.empty() && dwell >= 400 &&
      store_vid_requested_key_ != key && !store_vid_future_.valid()) {
    store_vid_requested_key_ = key;
    ui_.store_video_loading = true;
    needs_redraw_ = true;
    store_vid_cancel_ = std::make_shared<std::atomic<bool>>(false);
    auto cancel = store_vid_cancel_;
    std::string uri = cur_sg.video_uri;
    auto* sc = store_.get();
    store_vid_future_ = std::async(std::launch::async, [sc, uri, key, cancel]() {
      StoreMediaResult r;
      r.key = key;
      r.ok = sc->FetchMediaToCache(uri, "videos", &r.local_path, cancel.get());
      return r;
    });
  }
}

void App::TickDownloadsAsync() {
  if (!downloads_) return;

  auto finished = downloads_->TakeCompletedGames();
  if (!finished.empty()) {
    for (const auto& rg : finished) {
      retro_.AddInstalledGame(rg);
      ui_.retro_status_banner = "Ready to play: " + rg.title;
      ui_.retro_status_until_ms = SDL_GetTicks() + 4500;
    }
    ui_.storage = QueryStorageInfoForConfig(cfg_);
    if (ui_.store_open && ui_.store_in_games && ui_.store_hide_installed) {
      RefreshStoreInstalledFilter();
    }
    needs_redraw_ = true;
  }

  DownloadSnapshot snap = downloads_->GetSnapshot();
  if (snap.seq != last_dl_seq_) {
    last_dl_seq_ = snap.seq;
    needs_redraw_ = true;
    if (ui_.active_tab == Tab::Downloads && snap.items.empty()) {
      ui_.active_tab = Tab::Retro;
    }
    // Keep local Retro selection valid if a synthetic pending-only system was added/removed
    auto dsys = DisplayRetroSystems();
    if (dsys.empty()) {
      ui_.retro_in_games = false;
      ui_.retro_sys_selected = 0;
    } else {
      ui_.retro_sys_selected = std::clamp(ui_.retro_sys_selected, 0, static_cast<int>(dsys.size()) - 1);
      if (ui_.retro_in_games && !ui_.store_open) {
        int total_g = IncomingCountForSelectedRetroSystem() +
                      static_cast<int>(dsys[ui_.retro_sys_selected].games.size());
        if (total_g <= 0) {
          ui_.retro_in_games = false;
        } else {
          ui_.retro_game_selected = std::clamp(ui_.retro_game_selected, 0, total_g - 1);
        }
      }
    }
  }
}

void App::HandleStoreSearchAction(Action act) {
  static const std::vector<std::vector<std::string>> kRows = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L"},
      {"Z", "X", "C", "V", "B", "N", "M"},
  };

  auto submit_search = [&]() {
    ui_.modal = ModalType::None;
    ui_.store_search_query = ui_.store_search_draft;
    if (!ui_.store_in_games) {
      ui_.store_active_sys_id = "-";
      ui_.store_active_sys_name = "All Systems";
      ui_.store_in_games = true;
    }
    StartStoreGamesFetch(0, false);
  };

  if (act == Action::Back) {
    ui_.modal = ModalType::None;
    return;
  }
  if (act == Action::Start) {
    submit_search();
    return;
  }
  if (act == Action::ActionX) {
    if (!ui_.store_search_draft.empty()) ui_.store_search_draft.pop_back();
    return;
  }

  int max_r = 4;
  int row_cols = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
  if (act == Action::Left) ui_.osk_col = (ui_.osk_col + row_cols - 1) % row_cols;
  else if (act == Action::Right) ui_.osk_col = (ui_.osk_col + 1) % row_cols;
  else if (act == Action::Up) {
    ui_.osk_row = (ui_.osk_row + max_r) % (max_r + 1);
    int nc = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
    ui_.osk_col = std::clamp(ui_.osk_col, 0, nc - 1);
  } else if (act == Action::Down) {
    ui_.osk_row = (ui_.osk_row + 1) % (max_r + 1);
    int nc = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
    ui_.osk_col = std::clamp(ui_.osk_col, 0, nc - 1);
  } else if (act == Action::Confirm) {
    if (ui_.osk_row < 4) {
      if (ui_.store_search_draft.size() < 48) {
        std::string ch = kRows[ui_.osk_row][ui_.osk_col];
        if (!ui_.store_search_draft.empty() && ch.size() == 1 && ch[0] >= 'A' && ch[0] <= 'Z') {
          ch[0] = static_cast<char>(ch[0] - 'A' + 'a');
        }
        ui_.store_search_draft += ch;
      }
    } else if (ui_.osk_col == 0) {
      ui_.store_search_draft.clear();
    } else if (ui_.osk_col == 1) {
      if (ui_.store_search_draft.size() < 48) ui_.store_search_draft.push_back(' ');
    } else if (ui_.osk_col == 2) {
      if (!ui_.store_search_draft.empty()) ui_.store_search_draft.pop_back();
    } else if (ui_.osk_col == 3) {
      submit_search();
    }
  }
}

void App::HandleEnrollUrlAction(Action act) {
  static const std::vector<std::vector<std::string>> kRows = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
      {"a", "s", "d", "f", "g", "h", "j", "k", "l", ":"},
      {"z", "x", "c", "v", "b", "n", "m", ".", "-", "/"},
  };

  if (act == Action::Back) {
    ui_.modal = ModalType::None;
    return;
  }
  if (act == Action::Start) {
    StartEnrollmentFlow(ui_.enroll_url_draft);
    return;
  }
  if (act == Action::ActionX) {
    if (!ui_.enroll_url_draft.empty()) ui_.enroll_url_draft.pop_back();
    return;
  }

  int max_r = 4;
  int row_cols = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
  if (act == Action::Left) ui_.osk_col = (ui_.osk_col + row_cols - 1) % row_cols;
  else if (act == Action::Right) ui_.osk_col = (ui_.osk_col + 1) % row_cols;
  else if (act == Action::Up) {
    ui_.osk_row = (ui_.osk_row + max_r) % (max_r + 1);
    int nc = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
    ui_.osk_col = std::clamp(ui_.osk_col, 0, nc - 1);
  } else if (act == Action::Down) {
    ui_.osk_row = (ui_.osk_row + 1) % (max_r + 1);
    int nc = (ui_.osk_row < 4) ? static_cast<int>(kRows[ui_.osk_row].size()) : 4;
    ui_.osk_col = std::clamp(ui_.osk_col, 0, nc - 1);
  } else if (act == Action::Confirm) {
    if (ui_.osk_row < 4) {
      if (ui_.enroll_url_draft.size() < 96) {
        ui_.enroll_url_draft += kRows[ui_.osk_row][ui_.osk_col];
      }
    } else if (ui_.osk_col == 0) {
      ui_.enroll_url_draft.clear();
    } else if (ui_.osk_col == 1) {
      if (ui_.enroll_url_draft.rfind("https://", 0) != 0) {
        ui_.enroll_url_draft = "https://" + ui_.enroll_url_draft;
      }
    } else if (ui_.osk_col == 2) {
      if (!ui_.enroll_url_draft.empty()) ui_.enroll_url_draft.pop_back();
    } else if (ui_.osk_col == 3) {
      StartEnrollmentFlow(ui_.enroll_url_draft);
    }
  }
}

void App::HandleStoreAction(Action act, const SystemSnapshot& snap) {
  (void)snap;
  if (!ui_.store_error_title.empty()) {
    if (act == Action::Back) {
      ResetStorePreviewMedia();
      ui_.store_open = false;
      ui_.store_in_games = false;
      ui_.store_error_title.clear();
      store_entered_from_local_games_ = false;
    } else if (act == Action::ActionY) {
      if (ui_.store_in_games) StartStoreGamesFetch(ui_.store_games_skip, false, true);
      else StartStoreSystemsFetch(true);
    }
    return;
  }

  if (!ui_.store_in_games) {
    if (act == Action::Back) {
      std::string leaving_sys_id;
      if (ui_.store_sys_selected >= 0 &&
          ui_.store_sys_selected < static_cast<int>(ui_.store_systems.size())) {
        leaving_sys_id = ui_.store_systems[ui_.store_sys_selected].system_id;
      }
      ResetStorePreviewMedia();
      ui_.store_open = false;
      store_entered_from_local_games_ = false;
      SelectRetroSystemById(leaving_sys_id);
      return;
    }
    if (act == Action::ActionY) {
      StartStoreSystemsFetch(true);
      return;
    }
    if (act == Action::Select) {
      ui_.store_active_sys_id = "-";
      ui_.store_active_sys_name = "All Systems";
      ui_.store_search_draft = ui_.store_search_query;
      ui_.osk_row = 1;
      ui_.osk_col = 2;
      ui_.modal = ModalType::StoreSearch;
      return;
    }
    int n_sys = static_cast<int>(ui_.store_systems.size());
    if (n_sys <= 0) return;

    int cols = renderer_.RetroSystemCols();
    int rows = renderer_.RetroSystemRows();
    int total_rows = (n_sys + cols - 1) / cols;

    if (act == Action::Left) ui_.store_sys_selected = std::max(0, ui_.store_sys_selected - 1);
    else if (act == Action::Right) ui_.store_sys_selected = std::min(n_sys - 1, ui_.store_sys_selected + 1);
    else if (act == Action::Up) ui_.store_sys_selected = std::max(0, ui_.store_sys_selected - cols);
    else if (act == Action::Down) ui_.store_sys_selected = std::min(n_sys - 1, ui_.store_sys_selected + cols);
    else if (act == Action::PagePrev) ui_.store_sys_selected = std::max(0, ui_.store_sys_selected - cols * rows);
    else if (act == Action::PageNext) ui_.store_sys_selected = std::min(n_sys - 1, ui_.store_sys_selected + cols * rows);
    else if (act == Action::Confirm) {
      const auto& sys = ui_.store_systems[ui_.store_sys_selected];
      OpenStoreForSystemGames(sys.system_id, sys.display_name, /*from_local_games=*/false);
      return;
    }

    ui_.store_sys_selected = std::clamp(ui_.store_sys_selected, 0, n_sys - 1);
    int cur_row = ui_.store_sys_selected / cols;
    if (cur_row < ui_.store_sys_scroll_row) ui_.store_sys_scroll_row = cur_row;
    if (cur_row >= ui_.store_sys_scroll_row + rows) ui_.store_sys_scroll_row = cur_row - rows + 1;
    ui_.store_sys_scroll_row = std::clamp(ui_.store_sys_scroll_row, 0, std::max(0, total_rows - rows));
    return;
  }

  // Inside Store Games Browser
  if (act == Action::Back) {
    ResetStorePreviewMedia();
    if (!ui_.store_search_query.empty() && ui_.store_active_sys_id != "-") {
      ui_.store_search_query.clear();
      StartStoreGamesFetch(0, false, false);
      return;
    }
    // Save per-system Store scroll/selection before leaving
    if (!ui_.store_active_sys_id.empty() && ui_.store_active_sys_id != "-" &&
        ui_.store_search_query.empty()) {
      store_saved_cursor_[ui_.store_active_sys_id] = {
          ui_.store_games_skip, ui_.store_game_selected, ui_.store_game_scroll_top};
    }
    std::string leaving_sys_id = ui_.store_active_sys_id;
    ui_.store_in_games = false;
    ui_.store_search_query.clear();
    if (store_entered_from_local_games_) {
      store_entered_from_local_games_ = false;
      ui_.store_open = false;
      SelectRetroSystemById(leaving_sys_id);
      auto dsys = DisplayRetroSystems();
      if (ui_.retro_sys_selected >= 0 &&
          ui_.retro_sys_selected < static_cast<int>(dsys.size())) {
        const auto& rsys = dsys[ui_.retro_sys_selected];
        ui_.retro_in_games = true;
        int n_inc = IncomingCountForSelectedRetroSystem();
        int total_g = n_inc + static_cast<int>(rsys.games.size());
        int vis_r = renderer_.RetroGameVisibleRows();
        auto rit = retro_saved_cursor_.find(rsys.id);
        if (rit != retro_saved_cursor_.end() && total_g > 0) {
          ui_.retro_game_selected = std::clamp(rit->second.selected, 0, total_g - 1);
          ui_.retro_game_scroll_top =
              std::clamp(rit->second.scroll_top, 0, std::max(0, total_g - vis_r));
        } else {
          ui_.retro_game_selected = 0;
          ui_.retro_game_scroll_top = 0;
        }
        ui_.retro_sel_changed_ms = SDL_GetTicks();
      }
    } else {
      SelectStoreSystemById(leaving_sys_id);
    }
    return;
  }
  if (act == Action::Select) {
    ResetStorePreviewMedia();
    ui_.store_search_draft = ui_.store_search_query;
    ui_.osk_row = 1;
    ui_.osk_col = 2;
    ui_.modal = ModalType::StoreSearch;
    return;
  }
  if (act == Action::ActionY) {
    ui_.store_hide_installed = !ui_.store_hide_installed;
    RefreshStoreInstalledFilter();
    return;
  }

  int n_games = static_cast<int>(ui_.store_games.size());
  if (n_games <= 0) return;

  int vis = renderer_.StoreGameVisibleRows();
  int prev_sel = ui_.store_game_selected;

  if (act == Action::Up) {
    if (ui_.store_game_selected > 0) {
      --ui_.store_game_selected;
    } else if (ui_.store_games_skip > 0 && !store_games_future_.valid()) {
      int prev_skip = std::max(0, ui_.store_games_skip - 60);
      int prev_len = ui_.store_games_skip - prev_skip;
      store_pending_game_cursor_ = {prev_skip, std::max(0, prev_len - 1),
                                    std::max(0, prev_len - vis)};
      StartStoreGamesFetch(prev_skip, false);
      return;
    }
  } else if (act == Action::Down) {
    if (ui_.store_game_selected + 1 < n_games) {
      ++ui_.store_game_selected;
    }
  } else if (act == Action::Left) {
    ui_.store_game_selected = std::max(0, ui_.store_game_selected - vis);
  } else if (act == Action::Right) {
    ui_.store_game_selected = std::min(n_games - 1, ui_.store_game_selected + vis);
  } else if ((act == Action::PageNext || act == Action::PagePrev) && !ui_.store_letters.empty()) {
    // Server-indexed A-Z jump across 20k+ titles in 1 request!
    int cur_abs = ui_.store_games_skip + ui_.store_game_selected;
    int cur_bi = 0;
    for (size_t i = 0; i < ui_.store_letters.size(); ++i) {
      if (ui_.store_letters[i].skip <= cur_abs) cur_bi = static_cast<int>(i);
    }
    int nb = static_cast<int>(ui_.store_letters.size());
    int next_bi = (act == Action::PageNext) ? ((cur_bi + 1) % nb) : ((cur_bi + nb - 1) % nb);
    ui_.retro_jump_letter = ui_.store_letters[next_bi].letter;
    ui_.retro_jump_until_ms = SDL_GetTicks() + 900;
    StartStoreGamesFetch(ui_.store_letters[next_bi].skip, false);
    return;
  } else if (act == Action::ActionX) {
    if (!ui_.store_preview_video_path.empty() && cfg_.retro_video_previews) {
      cfg_.retro_video_muted = !cfg_.retro_video_muted;
      video_preview_.SetMuted(cfg_.retro_video_muted);
      if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
    }
    return;
  } else if (act == Action::Start) {
    StopRetroVideoPreview();
    ui_.retro_info_scroll = 0;
    ui_.modal = ModalType::RetroInfo;
    return;
  } else if (act == Action::Confirm) {
    const auto& sg = ui_.store_games[ui_.store_game_selected];
    // 1) Already installed locally -> launch directly!
    if (const RetroGame* loc = retro_.FindLocalGame(sg.system_id, sg.filename)) {
      RetroGame chosen = *loc;
      LaunchRetroGame(chosen);
      return;
    }
    // 2) Already downloading/queued -> jump to Downloads or unqueue immediately!
    if (downloads_) {
      DownloadStatus dst = DownloadStatus::Queued;
      if (downloads_->FindState(sg.system_id, sg.game_id, &dst)) {
        if (dst == DownloadStatus::Queued || dst == DownloadStatus::Failed) {
          downloads_->CancelOrRemove(sg.system_id + "/" + sg.game_id);
          ShowStoreToast("Removed " + sg.title + " from queue", false, 1800);
        } else {
          ResetStorePreviewMedia();
          ui_.active_tab = Tab::Downloads;
          ui_.dl_selected = 0;
        }
        return;
      }
      // 3) Available -> instant 1-click queue (zero popup!)
      std::string err;
      std::string cached_art = store_ ? store_->FindCachedMedia(sg.boxart_uri, "images") : "";
      std::string rom_folder = retro_.ResolveRomFolder(sg.system_id);
      if (!downloads_->Enqueue(sg, cached_art, rom_folder, &err)) {
        ShowStoreToast(err.empty() ? "Could not queue download" : err, true, 3600);
      } else {
        ui_.storage = QueryStorageInfoForConfig(cfg_);
      }
    }
    return;
  }

  ui_.store_game_selected = std::clamp(ui_.store_game_selected, 0, n_games - 1);
  if (ui_.store_game_selected < ui_.store_game_scroll_top) {
    ui_.store_game_scroll_top = ui_.store_game_selected;
  } else if (ui_.store_game_selected >= ui_.store_game_scroll_top + vis) {
    ui_.store_game_scroll_top = ui_.store_game_selected - vis + 1;
  }
  ui_.store_game_scroll_top = std::clamp(ui_.store_game_scroll_top, 0, std::max(0, n_games - vis));

  // Prefetch next page smoothly when cursor nears bottom of loaded window
  int loaded_end = ui_.store_games_skip + static_cast<int>(store_games_raw_.size());
  if (!store_games_future_.valid() && loaded_end < ui_.store_games_total &&
      ui_.store_game_selected >= n_games - 15) {
    StartStoreGamesFetch(loaded_end, /*append=*/true);
  }

  if (ui_.store_game_selected != prev_sel) {
    ui_.store_sel_changed_ms = SDL_GetTicks();
    ResetStorePreviewMedia();
  }
}

void App::HandleDownloadsAction(Action act) {
  if (!downloads_) return;
  DownloadSnapshot dl = downloads_->GetSnapshot();
  int n = static_cast<int>(dl.items.size());
  if (n <= 0) return;

  ui_.dl_selected = std::clamp(ui_.dl_selected, 0, n - 1);
  if (act == Action::Up) {
    ui_.dl_selected = (ui_.dl_selected > 0) ? (ui_.dl_selected - 1) : (n - 1);
  } else if (act == Action::Down) {
    ui_.dl_selected = (ui_.dl_selected + 1) % n;
  } else if (act == Action::ActionX) {
    downloads_->CancelOrRemove(dl.items[ui_.dl_selected].id);
    if (ui_.dl_selected >= n - 1) ui_.dl_selected = std::max(0, n - 2);
  } else if (act == Action::ActionY) {
    if (n > 1) {
      ui_.modal = ModalType::CancelAllDownloadsConfirm;
      ui_.modal_focus = 0;
    } else {
      downloads_->CancelAll();
    }
  } else if (act == Action::Confirm) {
    const auto& it = dl.items[ui_.dl_selected];
    if (it.status == DownloadStatus::Failed) {
      downloads_->RetryFailed(it.id);
    }
  }

  // Keep queued list scroll synced when selecting below item 0
  if (ui_.dl_selected > 0) {
    int q_idx = ui_.dl_selected - 1;
    int max_vis = 3;
    if (q_idx < ui_.dl_scroll_top) ui_.dl_scroll_top = q_idx;
    if (q_idx >= ui_.dl_scroll_top + max_vis) ui_.dl_scroll_top = q_idx - max_vis + 1;
  } else {
    ui_.dl_scroll_top = 0;
  }
}

void App::HandleManageStorageAction(Action act) {
  if (act == Action::Back) {
    ui_.settings_view = SettingsView::RetroLib;
    return;
  }
  if (act == Action::ActionY && ui_.storage.dual_card) {
    CycleDownloadStorageMode(1);
    return;
  }
  int n = static_cast<int>(ui_.storage_games.size());
  if (n <= 0) return;
  constexpr int kVis = 5;
  if (act == Action::Up) {
    ui_.storage_selected = (ui_.storage_selected > 0) ? (ui_.storage_selected - 1) : (n - 1);
  } else if (act == Action::Down) {
    ui_.storage_selected = (ui_.storage_selected + 1) % n;
  } else if (act == Action::PagePrev || act == Action::Left) {
    ui_.storage_selected = std::max(0, ui_.storage_selected - kVis);
  } else if (act == Action::PageNext || act == Action::Right) {
    ui_.storage_selected = std::min(n - 1, ui_.storage_selected + kVis);
  } else if (act == Action::ActionX) {
    ui_.delete_target_game = ui_.storage_games[ui_.storage_selected];
    ui_.delete_from_storage_page = true;
    ui_.modal = ModalType::RetroDeleteConfirm;
    ui_.modal_focus = 0;
    return;
  }
  ui_.storage_selected = std::clamp(ui_.storage_selected, 0, n - 1);
  if (ui_.storage_selected < ui_.storage_scroll_top) ui_.storage_scroll_top = ui_.storage_selected;
  if (ui_.storage_selected >= ui_.storage_scroll_top + kVis) {
    ui_.storage_scroll_top = ui_.storage_selected - kVis + 1;
  }
  ui_.storage_scroll_top = std::clamp(ui_.storage_scroll_top, 0, std::max(0, n - kVis));
}

void App::HandleRetroAction(Action act, const SystemSnapshot& snap) {
  if (ui_.store_open) {
    HandleStoreAction(act, snap);
    return;
  }

  auto systems = DisplayRetroSystems();
  int n_sys = static_cast<int>(systems.size());

  if (!ui_.retro_in_games) {
    if (act == Action::ActionX && !IsRetroStoreAvailable(cfg_, snap) && !IsDeviceEnrolled(cfg_)) {
      StopRetroVideoPreview();
      if (snap.wifi.connected || opts_.demo_mode) {
        std::string cur_url = EffectiveServerUrl(cfg_);
        ui_.enroll_url_draft = cur_url.empty() ? "https://" : cur_url;
        ui_.osk_row = 1;
        ui_.osk_col = 2;
        ui_.modal = ModalType::EnrollUrl;
      } else {
        ui_.active_tab = Tab::Settings;
        ui_.settings_view = SettingsView::Wifi;
        ui_.settings_selected = 0;
        ui_.wifi_selected = 0;
        ui_.wifi_kbd_open = false;
        ui_.wifi_focus_kbd = false;
        ui_.wifi_status_banner = "Connect to Wi-Fi, then open Server & Account to link a server.";
      }
      return;
    }
    if (act == Action::ActionX && IsRetroStoreAvailable(cfg_, snap)) {
      StopRetroVideoPreview();
      std::string cur_sys_id;
      if (ui_.retro_sys_selected >= 0 && ui_.retro_sys_selected < n_sys &&
          !systems[ui_.retro_sys_selected].is_virtual) {
        cur_sys_id = systems[ui_.retro_sys_selected].id;
      }
      store_entered_from_local_games_ = false;
      ui_.store_open = true;
      ui_.store_in_games = false;
      ui_.storage = QueryStorageInfoForConfig(cfg_);
      if (ui_.store_systems.empty()) {
        store_pending_focus_sys_id_ = cur_sys_id;
        StartStoreSystemsFetch(false);
      } else {
        SelectStoreSystemById(cur_sys_id);
      }
      return;
    }
    if (act == Action::ActionY) {
      StartRetroRescanAsync();
      return;
    }
    if (n_sys <= 0) return;

    int cols = renderer_.RetroSystemCols();
    int rows = renderer_.RetroSystemRows();
    int total_rows = (n_sys + cols - 1) / cols;

    if (act == Action::Left) ui_.retro_sys_selected = std::max(0, ui_.retro_sys_selected - 1);
    else if (act == Action::Right) ui_.retro_sys_selected = std::min(n_sys - 1, ui_.retro_sys_selected + 1);
    else if (act == Action::Up) ui_.retro_sys_selected = std::max(0, ui_.retro_sys_selected - cols);
    else if (act == Action::Down) ui_.retro_sys_selected = std::min(n_sys - 1, ui_.retro_sys_selected + cols);
    else if (act == Action::PagePrev) ui_.retro_sys_selected = std::max(0, ui_.retro_sys_selected - cols * rows);
    else if (act == Action::PageNext) ui_.retro_sys_selected = std::min(n_sys - 1, ui_.retro_sys_selected + cols * rows);
    else if (act == Action::Confirm) {
      ui_.retro_in_games = true;
      const auto& chosen_sys = systems[ui_.retro_sys_selected];
      int n_inc = IncomingCountForSelectedRetroSystem();
      int total_g = n_inc + static_cast<int>(chosen_sys.games.size());
      int vis_r = renderer_.RetroGameVisibleRows();
      auto cit = retro_saved_cursor_.find(chosen_sys.id);
      if (cit != retro_saved_cursor_.end() && total_g > 0) {
        ui_.retro_game_selected = std::clamp(cit->second.selected, 0, total_g - 1);
        ui_.retro_game_scroll_top =
            std::clamp(cit->second.scroll_top, 0, std::max(0, total_g - vis_r));
      } else {
        ui_.retro_game_selected = 0;
        ui_.retro_game_scroll_top = 0;
      }
      ui_.retro_sel_changed_ms = SDL_GetTicks();
      StopRetroVideoPreview();
      return;
    }

    ui_.retro_sys_selected = std::clamp(ui_.retro_sys_selected, 0, n_sys - 1);
    int cur_row = ui_.retro_sys_selected / cols;
    if (cur_row < ui_.retro_sys_scroll_row) ui_.retro_sys_scroll_row = cur_row;
    if (cur_row >= ui_.retro_sys_scroll_row + rows) ui_.retro_sys_scroll_row = cur_row - rows + 1;
    ui_.retro_sys_scroll_row = std::clamp(ui_.retro_sys_scroll_row, 0, std::max(0, total_rows - rows));
    return;
  }

  // Inside Retro Game List for selected system
  if (n_sys <= 0 || ui_.retro_sys_selected < 0 || ui_.retro_sys_selected >= n_sys) {
    ui_.retro_in_games = false;
    return;
  }
  const auto& cur_sys = systems[ui_.retro_sys_selected];

  if (act == Action::Back) {
    retro_saved_cursor_[cur_sys.id] = {0, ui_.retro_game_selected, ui_.retro_game_scroll_top};
    StopRetroVideoPreview();
    ui_.retro_in_games = false;
    return;
  }
  if (act == Action::Select && !cur_sys.is_virtual && IsRetroStoreAvailable(cfg_, snap)) {
    retro_saved_cursor_[cur_sys.id] = {0, ui_.retro_game_selected, ui_.retro_game_scroll_top};
    std::string store_sid = RetroLibrary::ToStoreSystemId(cur_sys.id);
    if (ui_.store_systems.empty()) {
      store_pending_focus_sys_id_ = store_sid;
      StartStoreSystemsFetch(false);
    } else {
      SelectStoreSystemById(store_sid);
    }
    OpenStoreForSystemGames(store_sid, cur_sys.name, /*from_local_games=*/true);
    return;
  }

  int n_inc = IncomingCountForSelectedRetroSystem();
  const auto& games = cur_sys.games;
  int n_loc = static_cast<int>(games.size());
  int n_games = n_inc + n_loc;
  if (n_games <= 0) {
    ui_.retro_in_games = false;
    return;
  }

  int vis = renderer_.RetroGameVisibleRows();
  int prev_sel = ui_.retro_game_selected;

  auto first_letter_of = [](const std::string& title) -> char {
    for (unsigned char c : title) {
      if (std::isalpha(c)) return static_cast<char>(std::toupper(c));
      if (std::isdigit(c)) return '#';
    }
    return '#';
  };

  if (act == Action::Up) {
    ui_.retro_game_selected = (ui_.retro_game_selected > 0) ? (ui_.retro_game_selected - 1) : (n_games - 1);
  } else if (act == Action::Down) {
    ui_.retro_game_selected = (ui_.retro_game_selected + 1) % n_games;
  } else if (act == Action::Left) {
    ui_.retro_game_selected = std::max(0, ui_.retro_game_selected - vis);
  } else if (act == Action::Right) {
    ui_.retro_game_selected = std::min(n_games - 1, ui_.retro_game_selected + vis);
  } else if ((act == Action::PageNext || act == Action::PagePrev) && n_loc > 0) {
    int loc_idx = std::clamp(ui_.retro_game_selected - n_inc, 0, n_loc - 1);
    char cur_ch = first_letter_of(games[loc_idx].title);
    int target = loc_idx;
    if (act == Action::PageNext) {
      for (int i = loc_idx + 1; i < n_loc; ++i) {
        if (first_letter_of(games[i].title) != cur_ch) { target = i; break; }
      }
      if (target == loc_idx) target = 0;
    } else {
      char prev_ch = 0;
      for (int i = loc_idx - 1; i >= 0; --i) {
        char c = first_letter_of(games[i].title);
        if (c != cur_ch) { prev_ch = c; target = i; break; }
      }
      if (prev_ch != 0) {
        while (target > 0 && first_letter_of(games[target - 1].title) == prev_ch) --target;
      } else {
        target = n_loc - 1;
        char lc = first_letter_of(games[target].title);
        while (target > 0 && first_letter_of(games[target - 1].title) == lc) --target;
      }
    }
    ui_.retro_game_selected = n_inc + target;
    ui_.retro_jump_letter = std::string(1, first_letter_of(games[target].title));
    ui_.retro_jump_until_ms = SDL_GetTicks() + 900;
  } else if (act == Action::ActionX) {
    if (const RetroGame* g = CurrentRetroGame()) {
      if (!g->video_path.empty() && cfg_.retro_video_previews) {
        cfg_.retro_video_muted = !cfg_.retro_video_muted;
        video_preview_.SetMuted(cfg_.retro_video_muted);
        if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
      }
    }
    return;
  } else if (act == Action::ActionY) {
    const RetroGame* g = CurrentRetroGame();
    if (!g) return;
    std::string cur_sys_id = cur_sys.id;
    std::string cur_rom = g->rom_path;
    retro_.ToggleFavorite(cur_rom);
    auto updated = DisplayRetroSystems();
    bool found_sys = false;
    for (size_t si = 0; si < updated.size(); ++si) {
      if (updated[si].id == cur_sys_id) {
        ui_.retro_sys_selected = static_cast<int>(si);
        found_sys = true;
        int ng = static_cast<int>(updated[si].games.size());
        int total_u = n_inc + ng;
        if (total_u == 0) {
          ui_.retro_in_games = false;
        } else {
          ui_.retro_game_selected = std::clamp(ui_.retro_game_selected, 0, total_u - 1);
          for (int gi = 0; gi < ng; ++gi) {
            if (updated[si].games[gi].rom_path == cur_rom) {
              ui_.retro_game_selected = n_inc + gi;
              break;
            }
          }
        }
        break;
      }
    }
    if (!found_sys) {
      ui_.retro_in_games = false;
      ui_.retro_sys_selected = std::clamp(ui_.retro_sys_selected, 0, std::max(0, static_cast<int>(updated.size()) - 1));
    }
    return;
  } else if (act == Action::Start) {
    if (CurrentRetroGame()) {
      StopRetroVideoPreview();
      ui_.retro_info_scroll = 0;
      ui_.modal = ModalType::RetroInfo;
    }
    return;
  } else if (act == Action::Confirm) {
    if (ui_.retro_game_selected < n_inc) {
      StopRetroVideoPreview();
      ui_.active_tab = Tab::Downloads;
      ui_.dl_selected = 0;
      return;
    }
    RetroGame chosen = games[ui_.retro_game_selected - n_inc];
    LaunchRetroGame(chosen);
    return;
  }

  ui_.retro_game_selected = std::clamp(ui_.retro_game_selected, 0, n_games - 1);
  if (ui_.retro_game_selected < ui_.retro_game_scroll_top) {
    ui_.retro_game_scroll_top = ui_.retro_game_selected;
  } else if (ui_.retro_game_selected >= ui_.retro_game_scroll_top + vis) {
    ui_.retro_game_scroll_top = ui_.retro_game_selected - vis + 1;
  }
  ui_.retro_game_scroll_top = std::clamp(ui_.retro_game_scroll_top, 0, std::max(0, n_games - vis));

  if (ui_.retro_game_selected != prev_sel) {
    ui_.retro_sel_changed_ms = SDL_GetTicks();
    StopRetroVideoPreview();
  }
}

void App::HandleSettingsAction(Action act, const SystemSnapshot& snap) {
  if (ui_.settings_view == SettingsView::Wifi) {
    HandleWifiAction(act, snap);
    return;
  }
  if (ui_.settings_view == SettingsView::ManageStorage) {
    HandleManageStorageAction(act);
    return;
  }

  if (ui_.settings_view == SettingsView::Menu) {
    constexpr int kCount = 7;
    if (act == Action::Up) ui_.settings_selected = (ui_.settings_selected + kCount - 1) % kCount;
    else if (act == Action::Down) ui_.settings_selected = (ui_.settings_selected + 1) % kCount;
    else if (act == Action::Confirm) {
      ui_.settings_sub_focus = 0;
      if (ui_.settings_selected == 0) {
        ui_.settings_view = SettingsView::Wifi;
        ui_.wifi_kbd_open = false;
        ui_.wifi_focus_kbd = false;
      } else if (ui_.settings_selected == 1) {
        ui_.settings_view = SettingsView::Server;
        ui_.settings_sub_focus = 0;
      } else if (ui_.settings_selected == 2) {
        ui_.settings_view = SettingsView::Streaming;
        ui_.settings_sub_focus = 0;
      } else if (ui_.settings_selected == 3) {
        ui_.brightness_pct = StreamRunner::ReadBrightnessPct();
        ui_.volume_pct = StreamRunner::ReadVolumePct();
        ui_.settings_view = SettingsView::DisplayAudio;
      } else if (ui_.settings_selected == 4) {
        ui_.storage = QueryStorageInfoForConfig(cfg_);
        ui_.settings_view = SettingsView::RetroLib;
      } else if (ui_.settings_selected == 5) {
        ui_.modal = ModalType::AdvancedModeConfirm;
        ui_.modal_focus = 0;
      } else if (ui_.settings_selected == 6) {
        ui_.settings_view = SettingsView::System;
      }
    }
    return;
  }

  // Inside Settings subpages
  if (act == Action::Back) {
    ui_.settings_view = SettingsView::Menu;
    return;
  }

  if (ui_.settings_view == SettingsView::Server) {
    bool enrolled = IsDeviceEnrolled(cfg_);
    bool has_pair_row = enrolled && cfg_.scope_streaming && !snap.host.streaming_forbidden &&
                        !cfg_.servers.empty();
    int rows = !enrolled ? 1 : (has_pair_row ? 3 : 2);
    ui_.settings_sub_focus = std::clamp(ui_.settings_sub_focus, 0, rows - 1);
    if (act == Action::Up) ui_.settings_sub_focus = (ui_.settings_sub_focus + rows - 1) % rows;
    else if (act == Action::Down) ui_.settings_sub_focus = (ui_.settings_sub_focus + 1) % rows;
    else if (act == Action::Confirm) {
      if (ui_.settings_sub_focus == 0) {
        if (!snap.wifi.connected && !opts_.demo_mode) {
          ui_.server_status_banner = "Connect Wi-Fi first to enroll with a server.";
          return;
        }
        std::string cur_url = EffectiveServerUrl(cfg_);
        ui_.enroll_url_draft = cur_url.empty() ? "https://" : cur_url;
        ui_.osk_row = 1;
        ui_.osk_col = 2;
        ui_.modal = ModalType::EnrollUrl;
      } else if (has_pair_row && ui_.settings_sub_focus == 1) {
        StartAutoPairHostsAsync("", std::nullopt);
      } else {
        ui_.modal = ModalType::LeaveServerConfirm;
        ui_.modal_focus = 0;
      }
    }
    return;
  }

  if (ui_.settings_view == SettingsView::Streaming) {
    int rows = (cfg_.streaming_tab_mode == StreamingTabMode::AlwaysHide) ? 1 : 4;
    ui_.settings_sub_focus = std::clamp(ui_.settings_sub_focus, 0, rows - 1);
    if (act == Action::Up) ui_.settings_sub_focus = (ui_.settings_sub_focus + rows - 1) % rows;
    else if (act == Action::Down) ui_.settings_sub_focus = (ui_.settings_sub_focus + 1) % rows;
    else if (act == Action::Left || act == Action::Right || act == Action::Confirm) {
      int delta = (act == Action::Left) ? -1 : 1;
      if (ui_.settings_sub_focus == 0) {
        CycleStreamingTabMode(delta);
      } else if (ui_.settings_sub_focus == 1) {
        CycleQualityPreset(delta);
        ui_.game_menu_quality_dirty = false;
      } else if (ui_.settings_sub_focus == 2) {
        cfg_.show_launch_osd = !cfg_.show_launch_osd;
        if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
      } else if (ui_.settings_sub_focus == 3) {
        cfg_.show_stats_hud = !cfg_.show_stats_hud;
        if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
      }
    }
  } else if (ui_.settings_view == SettingsView::DisplayAudio) {
    constexpr int kRows = 2;
    ui_.settings_sub_focus = std::clamp(ui_.settings_sub_focus, 0, kRows - 1);
    if (act == Action::Up) ui_.settings_sub_focus = (ui_.settings_sub_focus + kRows - 1) % kRows;
    else if (act == Action::Down) ui_.settings_sub_focus = (ui_.settings_sub_focus + 1) % kRows;
    else if (act == Action::Left || act == Action::Right) {
      int delta = (act == Action::Right) ? 10 : -10;
      if (ui_.settings_sub_focus == 0) {
        ui_.brightness_pct = std::clamp(ui_.brightness_pct + delta, 10, 100);
        if (!opts_.demo_mode) StreamRunner::SetBrightnessPct(ui_.brightness_pct);
      } else if (ui_.settings_sub_focus == 1) {
        ui_.volume_pct = std::clamp(ui_.volume_pct + delta, 0, 100);
        if (!opts_.demo_mode) StreamRunner::SetVolumePct(ui_.volume_pct);
      }
    }
  } else if (ui_.settings_view == SettingsView::RetroLib) {
    bool dual = ui_.storage.dual_card;
    int rows = dual ? 5 : 4;
    ui_.settings_sub_focus = std::clamp(ui_.settings_sub_focus, 0, rows - 1);
    if (act == Action::Up) ui_.settings_sub_focus = (ui_.settings_sub_focus + rows - 1) % rows;
    else if (act == Action::Down) ui_.settings_sub_focus = (ui_.settings_sub_focus + 1) % rows;
    else if (act == Action::Confirm || act == Action::Left || act == Action::Right) {
      int delta = (act == Action::Left) ? -1 : 1;
      int vid_row = dual ? 3 : 2;
      int mute_row = dual ? 4 : 3;
      if (ui_.settings_sub_focus == 0 && act == Action::Confirm) {
        StartRetroRescanAsync();
      } else if (ui_.settings_sub_focus == 1 && act == Action::Confirm) {
        ui_.storage = QueryStorageInfoForConfig(cfg_);
        ui_.storage_games = retro_.ListGamesBySizeDesc();
        ui_.storage_selected = 0;
        ui_.storage_scroll_top = 0;
        ui_.settings_view = SettingsView::ManageStorage;
      } else if (dual && ui_.settings_sub_focus == 2) {
        CycleDownloadStorageMode(delta);
      } else if (ui_.settings_sub_focus == vid_row) {
        cfg_.retro_video_previews = !cfg_.retro_video_previews;
        if (!cfg_.retro_video_previews) StopRetroVideoPreview();
        if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
      } else if (ui_.settings_sub_focus == mute_row) {
        cfg_.retro_video_muted = !cfg_.retro_video_muted;
        video_preview_.SetMuted(cfg_.retro_video_muted);
        if (!opts_.demo_mode) SaveAppConfig(cfg_, opts_.config_path);
      }
    }
  } else if (ui_.settings_view == SettingsView::System) {
    constexpr int kRows = 3;
    if (act == Action::Up) ui_.settings_sub_focus = (ui_.settings_sub_focus + kRows - 1) % kRows;
    else if (act == Action::Down) ui_.settings_sub_focus = (ui_.settings_sub_focus + 1) % kRows;
    else if (act == Action::Confirm) {
      if (ui_.settings_sub_focus == 0) {
        last_suspend_offset_ms_ = GetSuspendOffsetMs();
        if (!opts_.demo_mode) StreamRunner::TriggerSystemSleep();
      } else if (ui_.settings_sub_focus == 1) {
        if (!opts_.demo_mode) StreamRunner::TriggerSystemReboot();
        quit_ = true;
      } else if (ui_.settings_sub_focus == 2) {
        if (!opts_.demo_mode) StreamRunner::TriggerSystemPowerOff();
        quit_ = true;
      }
    }
  }
}

void App::HandleAction(Action act, const SystemSnapshot& snap) {
  user_interacted_ = true;
  if (act == Action::Quit) {
    quit_ = true;
    return;
  }

  if (ui_.modal == ModalType::GameMenu) {
    HandleGameMenuAction(act, snap);
    return;
  }
  if (ui_.modal == ModalType::WelcomeBack) {
    HandleWelcomeBackAction(act, snap);
    return;
  }
  if (ui_.modal == ModalType::StoreSearch) {
    HandleStoreSearchAction(act);
    return;
  }
  if (ui_.modal == ModalType::EnrollUrl) {
    HandleEnrollUrlAction(act);
    return;
  }
  if (ui_.modal == ModalType::EnrollCode) {
    if (act == Action::Back) {
      enroll_active_ = false;
      ui_.modal = ModalType::None;
    }
    return;
  }
  if (ui_.modal == ModalType::LeaveServerConfirm) {
    if (act == Action::Left || act == Action::Right) {
      ui_.modal_focus = (ui_.modal_focus == 0) ? 1 : 0;
    } else if (act == Action::Back) {
      ui_.modal = ModalType::None;
    } else if (act == Action::Confirm) {
      if (ui_.modal_focus == 1) {
        StartLeaveServerAsync();
      } else {
        ui_.modal = ModalType::None;
      }
    }
    return;
  }
  if (ui_.modal == ModalType::RetroDeleteConfirm) {
    if (act == Action::Left || act == Action::Right) {
      ui_.modal_focus = (ui_.modal_focus == 0) ? 1 : 0;
    } else if (act == Action::Back) {
      ui_.modal = ModalType::None;
    } else if (act == Action::Confirm) {
      if (ui_.modal_focus == 1) {
        std::string err;
        std::string deleted_title = ui_.delete_target_game.title;
        std::string card_tag = StorageCardTagForPath(ui_.delete_target_game.rom_path, cfg_);
        bool had_dup = retro_.IsDuplicatePath(ui_.delete_target_game.rom_path);
        if (retro_.DeleteLocalGame(ui_.delete_target_game.rom_path, &err)) {
          ui_.storage = QueryStorageInfoForConfig(cfg_);
          ui_.storage_games = retro_.ListGamesBySizeDesc();
          ui_.storage_selected = std::clamp(ui_.storage_selected, 0,
                                            std::max(0, static_cast<int>(ui_.storage_games.size()) - 1));
          auto sys_list = DisplayRetroSystems();
          if (sys_list.empty()) {
            ui_.retro_in_games = false;
            ui_.retro_sys_selected = 0;
          } else {
            ui_.retro_sys_selected = std::clamp(ui_.retro_sys_selected, 0,
                                                static_cast<int>(sys_list.size()) - 1);
            int n_inc = IncomingCountForSelectedRetroSystem();
            int ng = n_inc + static_cast<int>(sys_list[ui_.retro_sys_selected].games.size());
            if (ng == 0) ui_.retro_in_games = false;
            else ui_.retro_game_selected = std::clamp(ui_.retro_game_selected, 0, ng - 1);
          }
          if (had_dup && !card_tag.empty()) {
            ui_.retro_status_banner = "Deleted " + deleted_title + " from " + card_tag + " (other copy kept)";
          } else if (!card_tag.empty()) {
            ui_.retro_status_banner = "Deleted " + deleted_title + " from " + card_tag + " (saves kept)";
          } else {
            ui_.retro_status_banner = "Deleted " + deleted_title + " (saves kept)";
          }
          ui_.retro_status_until_ms = SDL_GetTicks() + 3500;
          ui_.modal = ModalType::None;
        } else {
          ui_.modal = ModalType::ErrorNotice;
          ui_.error_title = "Delete Failed";
          ui_.error_body = err.empty() ? "Could not remove ROM file." : err;
        }
      } else {
        ui_.modal = ModalType::None;
      }
    }
    return;
  }
  if (ui_.modal == ModalType::CancelAllDownloadsConfirm) {
    if (act == Action::Left || act == Action::Right) {
      ui_.modal_focus = (ui_.modal_focus == 0) ? 1 : 0;
    } else if (act == Action::Back) {
      ui_.modal = ModalType::None;
    } else if (act == Action::Confirm) {
      if (ui_.modal_focus == 1 && downloads_) {
        downloads_->CancelAll();
      }
      ui_.modal = ModalType::None;
    }
    return;
  }
  if (ui_.modal == ModalType::RetroInfo) {
    if (act == Action::Back || act == Action::Start) {
      ui_.modal = ModalType::None;
      ui_.retro_sel_changed_ms = SDL_GetTicks();
      ui_.store_sel_changed_ms = SDL_GetTicks();
    } else if (act == Action::Up) {
      ui_.retro_info_scroll = std::max(0, ui_.retro_info_scroll - 2);
    } else if (act == Action::Down) {
      ui_.retro_info_scroll += 2;
    } else if (act == Action::ActionX && !ui_.store_open) {
      if (const RetroGame* g = CurrentRetroGame()) {
        ui_.delete_target_game = *g;
        ui_.delete_from_storage_page = false;
        ui_.modal = ModalType::RetroDeleteConfirm;
        ui_.modal_focus = 0;
      }
    } else if (act == Action::Confirm) {
      if (ui_.store_open) {
        ui_.modal = ModalType::None;
        HandleStoreAction(Action::Confirm, snap);
      } else if (const RetroGame* g = CurrentRetroGame()) {
        RetroGame chosen = *g;
        LaunchRetroGame(chosen);
      }
    }
    return;
  }
  if (ui_.modal == ModalType::AdvancedModeConfirm) {
    if (act == Action::Left || act == Action::Right) {
      ui_.modal_focus = (ui_.modal_focus == 0) ? 1 : 0;
    } else if (act == Action::Back) {
      ui_.modal = ModalType::None;
    } else if (act == Action::Confirm) {
      if (ui_.modal_focus == 0) {
        StopRetroVideoPreview();
        exit_code_ = kExitLaunchRetro;
        quit_ = true;
      } else {
        ui_.modal = ModalType::None;
      }
    }
    return;
  }
  if (ui_.modal == ModalType::InUseWarning) {
    if (act == Action::Up || act == Action::Left) ui_.modal_focus = (ui_.modal_focus + 2) % 3;
    else if (act == Action::Down || act == Action::Right) ui_.modal_focus = (ui_.modal_focus + 1) % 3;
    else if (act == Action::Back) ui_.modal = ModalType::None;
    else if (act == Action::Confirm) {
      if (ui_.modal_focus == 0) {
        GameEntry target = ui_.modal_game;
        std::string active_name = ui_.modal_active_app;
        switching_game_ = true;
        switch_target_game_ = target;
        ui_.modal = ModalType::LaunchWake;
        ui_.modal_game = target;
        ui_.modal_status_line = target.server_label + "  •  Switching" +
                                (active_name.empty() ? " game..." : (" from " + active_name + "..."));
        ui_.wake_elapsed_secs = 55;
        ui_.wake_failed = false;
        wake_started_ms_ = SDL_GetTicks();
        needs_redraw_ = true;
        switch_game_future_ = std::async(std::launch::async, [this, sid = target.server_id]() {
          return sync_->CancelAndWaitClear(sid, 6000);
        });
      } else if (ui_.modal_focus == 1) {
        GameEntry target = ui_.modal_game;
        ui_.modal = ModalType::None;
        BeginGameLaunch(target, snap, /*skip_inuse_check=*/true);
      } else {
        ui_.modal = ModalType::None;
      }
    }
    return;
  }
  if (ui_.modal == ModalType::LaunchWake) {
    if (act == Action::Back && !switching_game_ && !autopair_active_) ui_.modal = ModalType::None;
    return;
  }
  if (ui_.modal == ModalType::ErrorNotice) {
    if (act == Action::Confirm || act == Action::Back) ui_.modal = ModalType::None;
    return;
  }

  // While Compact OSK is open, keep L1/R1 from jumping out accidentally
  bool in_compact_osk = (ui_.active_tab == Tab::Settings &&
                         ui_.settings_view == SettingsView::Wifi &&
                         renderer_.Mode() == LayoutMode::Compact4x3 && ui_.wifi_kbd_open);
  if (!in_compact_osk) {
    if (act == Action::TabPrev || act == Action::TabNext) {
      StopRetroVideoPreview();
      CancelStoreMediaFetches();
      bool show_dl = downloads_ && (downloads_->GetSnapshot().active_count > 0 ||
                                    ui_.active_tab == Tab::Downloads);
      std::vector<Tab> tabs = VisibleTabs(cfg_, snap, show_dl);
      int n = static_cast<int>(tabs.size());
      int cur = 0;
      for (int i = 0; i < n; ++i) {
        if (tabs[i] == ui_.active_tab) {
          cur = i;
          break;
        }
      }
      int next = (act == Action::TabNext) ? ((cur + 1) % n) : ((cur + n - 1) % n);
      ui_.active_tab = tabs[next];
      ui_.wifi_focus_kbd = false;
      ui_.settings_view = SettingsView::Menu;
      ui_.retro_sel_changed_ms = SDL_GetTicks();
      ui_.store_sel_changed_ms = SDL_GetTicks();
      if (ui_.active_tab == Tab::Downloads) {
        ui_.storage = QueryStorageInfoForConfig(cfg_);
      }
      return;
    }
  }

  if (ui_.active_tab == Tab::Retro) {
    HandleRetroAction(act, snap);
    return;
  }

  if (ui_.active_tab == Tab::Downloads) {
    HandleDownloadsAction(act);
    return;
  }

  if (ui_.active_tab == Tab::Settings) {
    HandleSettingsAction(act, snap);
    return;
  }

  if (ui_.active_tab == Tab::Streaming) {
    if (act == Action::ActionY) {
      if (snap.wifi.connected && !cfg_.servers.empty()) {
        sync_->TriggerRefresh();
      }
      return;
    }
    int n = static_cast<int>(snap.games.size());
    if (n <= 0) {
      if (act == Action::Confirm) {
        StreamingIssue issue = ResolveStreamingIssue(cfg_, snap);
        if (issue == StreamingIssue::NoWifi) {
          ui_.active_tab = Tab::Settings;
          ui_.settings_view = SettingsView::Wifi;
          ui_.settings_selected = 0;
          ui_.wifi_kbd_open = false;
          ui_.wifi_focus_kbd = false;
          return;
        }
        if (issue == StreamingIssue::NoServers) {
          ui_.active_tab = Tab::Settings;
          ui_.settings_view = SettingsView::Streaming;
          ui_.settings_selected = 2;
          ui_.settings_sub_focus = 0;
          return;
        }
        if (issue == StreamingIssue::Unauthorized ||
            issue == StreamingIssue::StreamingDisabledByScope) {
          ui_.active_tab = Tab::Settings;
          ui_.settings_view = SettingsView::Server;
          ui_.settings_selected = 1;
          ui_.settings_sub_focus = 0;
          return;
        }
        if (issue == StreamingIssue::HostSleeping) {
          wake_for_catalog_only_ = true;
          ui_.modal = ModalType::LaunchWake;
          std::string def_id = cfg_.servers.empty() ? "pc1" : cfg_.servers[0].id;
          std::string def_lbl = cfg_.servers.empty() ? "PC 1" : cfg_.servers[0].label;
          std::string host_lbl = cfg_.host_label.empty() ? "Server" : cfg_.host_label;
          ui_.modal_game = GameEntry{def_id, def_lbl, "", "Game Library", "", "", 0x22D3EE, false, false};
          ui_.modal_status_line = "Waking " + host_lbl + "...";
          ui_.wake_elapsed_secs = 0;
          ui_.wake_failed = false;
          wake_started_ms_ = SDL_GetTicks();
          last_wake_poll_ms_ = 0;
          if (!opts_.demo_mode) {
            wake_post_future_ = std::async(std::launch::async, [this]() {
              std::string msg;
              bool ok = sync_->SendWakeRequest(&msg);
              return std::make_pair(ok, msg);
            });
          }
        }
      }
      return;
    }
    int cols = renderer_.Columns();
    if (act == Action::Left) ui_.selected_game = std::max(0, ui_.selected_game - 1);
    else if (act == Action::Right) ui_.selected_game = std::min(n - 1, ui_.selected_game + 1);
    else if (act == Action::Up) ui_.selected_game = std::max(0, ui_.selected_game - cols);
    else if (act == Action::Down) ui_.selected_game = std::min(n - 1, ui_.selected_game + cols);
    else if (act == Action::Confirm) {
      wake_for_catalog_only_ = false;
      BeginGameLaunch(snap.games[ui_.selected_game], snap, false);
    } else if (act == Action::ActionX) {
      const auto& sel = snap.games[ui_.selected_game];
      for (const auto& s : snap.servers) {
        if (s.id == sel.server_id && MatchesRunningGame(sel, &s)) {
          ClearLastSessionFile();
          StartQuitServerAppAsync(sel.server_id);
          break;
        }
      }
    }
    ui_.selected_game = std::clamp(ui_.selected_game, 0, n - 1);
    ui_.scroll_row = ui_.selected_game / cols;
  }
}

int App::Run() {
  std::signal(SIGUSR1, SignalHandler);
  std::signal(SIGUSR2, SignalHandler);
  std::signal(SIGTERM, SignalHandler);
  std::signal(SIGINT, SignalHandler);

  if (!opts_.screenshot_path.empty()) {
    SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy");
  }
  uint32_t sdl_flags = SDL_INIT_VIDEO;
  if (opts_.screenshot_path.empty()) {
    sdl_flags |= SDL_INIT_GAMECONTROLLER;
  }
  if (SDL_Init(sdl_flags) != 0) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  if (TTF_Init() != 0) {
    std::fprintf(stderr, "TTF_Init failed: %s\n", TTF_GetError());
    return 1;
  }
  IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);

  if (!InitSdlWindow()) return 1;

  sync_ = std::make_unique<SyncClient>(cfg_, opts_.demo_mode, opts_.demo_covers_dir);
  sync_->SetStreamingTabActive(ui_.active_tab == Tab::Streaming);
  sync_->Start();

  store_ = std::make_unique<RetroStoreClient>(cfg_, EffectiveHardwareTier(cfg_, device_), opts_.demo_mode);
  downloads_ = std::make_unique<DownloadManager>(cfg_, store_.get(), opts_.demo_mode);
  downloads_->Start();

  if (opts_.demo_mode) {
    retro_.PopulateDemo(opts_.demo_covers_dir);
    ui_.storage.total_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
    ui_.storage.free_bytes = 15247133900ULL;  // 14.2 GB
    ui_.storage.valid = true;
  } else {
    retro_.Load(cfg_.retro_roms_dirs, cfg_.retro_es_systems_cfg, cfg_.config_dir, cfg_.cache_dir);
    ui_.storage = QueryStorageInfoForConfig(cfg_);
    ui_.brightness_pct = StreamRunner::ReadBrightnessPct();
    ui_.volume_pct = StreamRunner::ReadVolumePct();
  }

  if (opts_.screenshot_path.empty()) {
    input_.Init(cfg_.gamecontrollerdb_path);
    if (!opts_.demo_mode) {
      hotkey_.Start(device_.has_f_button, cfg_.hotkey_menu_key, cfg_.hotkey_select_key,
                    cfg_.hotkey_start_key);
    }
  }

  // Headless preview screenshot mode
  if (!opts_.screenshot_path.empty()) {
    SystemSnapshot snap = sync_->GetSnapshot();
    if (opts_.demo_offline) {
      snap.wifi.connected = false;
      snap.wifi.ssid.clear();
      snap.wifi.signal_pct = 0;
      snap.wifi.ip_addr.clear();
      for (auto& n : snap.wifi_networks) n.connected = false;
      for (auto& s : snap.servers) {
        s.ready = false;
        s.reachable = false;
        s.busy = false;
      }
    }

    if (opts_.demo_view == "games" || opts_.demo_view == "streaming") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = (renderer_.Mode() == LayoutMode::Wide16x9) ? 0 : 1;
    } else if (opts_.demo_view == "streaming-syncing") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = 0;
      snap.syncing = true;
    } else if (opts_.demo_view == "streaming-unauth") {
      ui_.active_tab = Tab::Streaming;
      cfg_.wake_api_base = "https://stream.example.com";
      snap.games.clear();
      snap.servers.clear();
      snap.host.api_ok = false;
      snap.host.auth_failed = true;
      snap.host.http_code = 401;
    } else if (opts_.demo_view == "streaming-unauth-cached") {
      ui_.active_tab = Tab::Streaming;
      cfg_.wake_api_base = "https://stream.example.com";
      ui_.selected_game = 0;
      snap.host.api_ok = false;
      snap.host.auth_failed = true;
      snap.host.http_code = 401;
    } else if (opts_.demo_view == "streaming-down") {
      ui_.active_tab = Tab::Streaming;
      cfg_.wake_api_base = "https://stream.example.com";
      snap.games.clear();
      for (auto& s : snap.servers) { s.ready = false; s.reachable = false; s.busy = false; }
      snap.host.api_ok = false;
      snap.host.state = "unknown";
    } else if (opts_.demo_view == "streaming-unpaired") {
      ui_.active_tab = Tab::Streaming;
      snap.games.clear();
      snap.pairing_failed = true;
    } else if (opts_.demo_view == "streaming-sleeping") {
      ui_.active_tab = Tab::Streaming;
      snap.games.clear();
      for (auto& s : snap.servers) { s.ready = false; s.reachable = false; s.busy = false; }
      snap.host.api_ok = true;
      snap.host.host_up = false;
      snap.host.state = "offline";
    } else if (opts_.demo_view == "streaming-nowifi") {
      ui_.active_tab = Tab::Streaming;
      cfg_.streaming_tab_mode = StreamingTabMode::AlwaysShow;
      snap.wifi.connected = false;
      snap.wifi.ssid.clear();
      snap.wifi.ip_addr.clear();
      snap.games.clear();
    } else if (opts_.demo_view == "inuse") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = 2;
      ui_.modal = ModalType::InUseWarning;
      ui_.modal_focus = 0;
      if (snap.games.size() > 2) ui_.modal_game = snap.games[2];
      ui_.modal_active_app = "Crimson Horizon";
    } else if (opts_.demo_view == "waking") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = 0;
      ui_.modal = ModalType::LaunchWake;
      if (!snap.games.empty()) ui_.modal_game = snap.games[0];
      std::string lbl = cfg_.servers.empty() ? "PC 1" : cfg_.servers[0].label;
      std::string host_lbl = cfg_.host_label.empty() ? "Server" : cfg_.host_label;
      ui_.modal_status_line = lbl + "  •  Waking " + host_lbl + " (~45s)";
      ui_.wake_elapsed_secs = 48;
      for (auto& s : snap.servers) {
        s.ready = false;
        s.running = true;
      }
    } else if (opts_.demo_view == "retro") {
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = false;
      ui_.retro_sys_selected = std::min(5, std::max(0, static_cast<int>(retro_.Systems().size()) - 1));
    } else if (opts_.demo_view == "retro-empty") {
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = false;
      retro_ = RetroLibrary();
    } else if (opts_.demo_view == "retro-games") {
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = true;
      for (size_t i = 0; i < retro_.Systems().size(); ++i) {
        if (retro_.Systems()[i].id == "snes") ui_.retro_sys_selected = static_cast<int>(i);
      }
      ui_.retro_game_selected = 1;  // Chrono Quest
    } else if (opts_.demo_view == "retro-info") {
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = true;
      for (size_t i = 0; i < retro_.Systems().size(); ++i) {
        if (retro_.Systems()[i].id == "snes") ui_.retro_sys_selected = static_cast<int>(i);
      }
      ui_.retro_game_selected = 1;  // Chrono Quest
      ui_.modal = ModalType::RetroInfo;
    } else if (opts_.demo_view == "retro-store-ready") {
      cfg_.retro_api_base = "https://catalog.example.com";
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = false;
      ui_.retro_sys_selected = std::min(5, std::max(0, static_cast<int>(retro_.Systems().size()) - 1));
      downloads_->PopulateDemoQueue();
    } else if (opts_.demo_view == "store-systems") {
      cfg_.retro_api_base = "https://catalog.example.com";
      ui_.active_tab = Tab::Retro;
      ui_.store_open = true;
      ui_.store_in_games = false;
      ui_.store_systems = store_->DemoSystems();
      ui_.store_sys_selected = 0;
      downloads_->PopulateDemoQueue();
    } else if (opts_.demo_view == "store-games" || opts_.demo_view == "store-lowspace") {
      cfg_.retro_api_base = "https://catalog.example.com";
      ui_.active_tab = Tab::Retro;
      ui_.store_open = true;
      ui_.store_in_games = true;
      ui_.store_active_sys_id = "psx";
      ui_.store_active_sys_name = "PlayStation";
      auto pg = store_->DemoGamesPage("psx", "");
      ui_.store_games = pg.games;
      ui_.store_games_total = 184;
      ui_.store_game_selected = 0;  // Apex Turismo
      if (!opts_.demo_covers_dir.empty()) {
        std::string art = opts_.demo_covers_dir + "/apex_turismo.jpg";
        if (std::filesystem::exists(art)) ui_.store_preview_art_path = art;
      }
      downloads_->PopulateDemoQueue();
      if (opts_.demo_view == "store-lowspace") {
        ui_.storage.free_bytes = 220ULL * 1024ULL * 1024ULL;
        ui_.store_toast_msg = "Not enough SD space (610 MB needed) — free up games in Retro or Settings";
        ui_.store_toast_error = true;
        ui_.store_toast_until_ms = 9999999;
      }
    } else if (opts_.demo_view == "store-offline") {
      cfg_.retro_api_base = "https://catalog.example.com";
      ui_.active_tab = Tab::Retro;
      ui_.store_open = true;
      ui_.store_in_games = false;
      StoreError se{StoreErrorKind::NetworkError, 0, "", ""};
      ui_.store_error_badge = RetroStoreClient::FriendlyErrorBadge(se);
      ui_.store_error_title = RetroStoreClient::FriendlyErrorTitle(se);
      ui_.store_error_body = RetroStoreClient::FriendlyErrorBody(se);
    } else if (opts_.demo_view == "downloads") {
      cfg_.retro_api_base = "https://catalog.example.com";
      ui_.active_tab = Tab::Downloads;
      ui_.dl_selected = 0;
      downloads_->PopulateDemoQueue();
    } else if (opts_.demo_view == "retro-delete") {
      ui_.active_tab = Tab::Retro;
      ui_.retro_in_games = true;
      for (size_t i = 0; i < retro_.Systems().size(); ++i) {
        if (retro_.Systems()[i].id == "psx") ui_.retro_sys_selected = static_cast<int>(i);
      }
      ui_.retro_game_selected = 0;
      if (const RetroGame* g = CurrentRetroGame()) {
        ui_.delete_target_game = *g;
      }
      ui_.modal = ModalType::RetroDeleteConfirm;
      ui_.modal_focus = 1;
    } else if (opts_.demo_view == "manage-storage") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::ManageStorage;
      ui_.storage.total_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
      ui_.storage.free_bytes = 1800ULL * 1024ULL * 1024ULL;  // Low space (< 2 GB -> red bar)
      ui_.storage.label = "Storage (TF2 + TF1)";
      ui_.storage.dual_card = true;
      ui_.storage.valid = true;
      ui_.storage_games = retro_.ListGamesBySizeDesc();
      ui_.storage_selected = 0;
    } else if (opts_.demo_view == "settings") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Menu;
      ui_.settings_selected = 2;
    } else if (opts_.demo_view == "settings-streaming") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Streaming;
      ui_.settings_selected = 2;
      ui_.settings_sub_focus = 0;
    } else if (opts_.demo_view == "settings-retro") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::RetroLib;
      ui_.settings_selected = 4;
      ui_.settings_sub_focus = 2;
      ui_.storage.total_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
      ui_.storage.free_bytes = 15247133900ULL;
      ui_.storage.label = "Storage (TF2 + TF1)";
      ui_.storage.detail_line = "TF2 2.4 GB  •  TF1 11.8 GB free";
      ui_.storage.dual_card = true;
      ui_.storage.valid = true;
    } else if (opts_.demo_view == "settings-advanced") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Menu;
      ui_.settings_selected = 5;
      ui_.modal = ModalType::AdvancedModeConfirm;
      ui_.modal_focus = 0;
    } else if (opts_.demo_view == "help") {
      ui_.active_tab = Tab::Help;
    } else if (opts_.demo_view == "wifi") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Wifi;
      ui_.wifi_selected = 0;
      ui_.wifi_kbd_open = false;
      ui_.wifi_focus_kbd = true;
      ui_.wifi_target_ssid = "HomeWiFi-5G";
      ui_.wifi_password = "MySecretPwd";
      ui_.osk_row = 1;
      ui_.osk_col = 2;
    } else if (opts_.demo_view == "wifi-kbd") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Wifi;
      ui_.wifi_selected = 0;
      ui_.wifi_kbd_open = true;
      ui_.wifi_target_ssid = "HomeWiFi-5G";
      ui_.wifi_password = "MySecretPwd";
      ui_.osk_row = 1;
      ui_.osk_col = 2;
    } else if (opts_.demo_view == "gamemenu") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = 0;
      ui_.modal = ModalType::GameMenu;
      ui_.game_menu_focus = 0;
      if (!snap.games.empty()) ui_.modal_game = snap.games[0];
    } else if (opts_.demo_view == "resume") {
      ui_.active_tab = Tab::Streaming;
      ui_.selected_game = 0;
      ui_.modal = ModalType::WelcomeBack;
      ui_.modal_focus = 0;
      ui_.resume_remaining_secs = 220;
      if (!snap.games.empty()) ui_.modal_game = snap.games[0];
    } else if (opts_.demo_view == "settings-server") {
      cfg_.server_url = "https://play.example.com";
      cfg_.enrolled_device_name = "rg503-livingroom";
      cfg_.wake_token = "demo-token";
      cfg_.scope_retro = true;
      cfg_.scope_streaming = true;
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Server;
      ui_.settings_selected = 1;
      ui_.settings_sub_focus = 0;
    } else if (opts_.demo_view == "enroll-url") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Server;
      ui_.enroll_url_draft = "https://play.example.com";
      ui_.osk_row = 4;
      ui_.osk_col = 3;
      ui_.modal = ModalType::EnrollUrl;
    } else if (opts_.demo_view == "enroll-code") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Server;
      ui_.modal = ModalType::EnrollCode;
      ui_.enroll_starting = false;
      ui_.enroll_failed = false;
      ui_.enroll_user_code = "ABCD-EFGH";
      ui_.enroll_verification_uri = "https://play.example.com/enroll";
      ui_.enroll_verification_uri_complete = "https://play.example.com/enroll?code=ABCD-EFGH";
      ui_.enroll_expires_remaining = 542;
      ui_.enroll_status_line = "Waiting for approval in Web Admin...";
    } else if (opts_.demo_view == "leave-server") {
      ui_.active_tab = Tab::Settings;
      ui_.settings_view = SettingsView::Server;
      ui_.modal = ModalType::LeaveServerConfirm;
      ui_.modal_focus = 1;
    } else if (opts_.demo_view == "streaming-scope") {
      ui_.active_tab = Tab::Streaming;
      cfg_.streaming_tab_mode = StreamingTabMode::AlwaysShow;
      cfg_.scope_streaming = false;
      snap.games.clear();
      snap.host.streaming_forbidden = true;
    }

    DownloadSnapshot dl_snap = downloads_ ? downloads_->GetSnapshot() : DownloadSnapshot{};
    renderer_.Render(snap, retro_, dl_snap, nullptr, device_, cfg_, ui_);
    bool saved = renderer_.SaveScreenshotPng(opts_.screenshot_path);
    return saved ? 0 : 1;
  }

  // Always start on Retro so offline and online boots feel calm, instant, and predictable.
  last_suspend_offset_ms_ = GetSuspendOffsetMs();
  uint64_t last_rendered_sync_seq = UINT64_MAX;
  needs_redraw_ = true;

  while (!quit_) {
    HandlePendingSystemSignals();
    if (quit_) break;

    if (delayed_refresh_at_ms_ != 0 &&
        static_cast<int32_t>(SDL_GetTicks() - delayed_refresh_at_ms_) >= 0) {
      delayed_refresh_at_ms_ = 0;
      sync_->TriggerRefresh(/*include_apps=*/false);
    }

    SystemSnapshot snap = sync_->GetSnapshot();

    // Apply live server-side device policy updates (GET /api/devices/me) seamlessly in the background
    DeviceSelfPolicy live_pol;
    if (sync_->TakePendingDevicePolicy(&live_pol)) {
      if (live_pol.valid && ApplyDeviceSelfPolicy(&cfg_, live_pol, opts_.config_path)) {
        bg_autopair_attempted_.clear();
        renderer_.SetBrandIconPath(cfg_.brand_icon_path);
        if (window_) {
          SDL_SetWindowTitle(window_, cfg_.app_title.empty() ? "KK Game Box" : cfg_.app_title.c_str());
        }
        sync_->UpdateConfig(cfg_);
        if (store_) store_->UpdateConfig(cfg_, EffectiveHardwareTier(cfg_, device_));
        if (downloads_) downloads_->UpdateConfig(cfg_);
        if (!cfg_.scope_retro && ui_.store_open) {
          ResetStorePreviewMedia();
          ui_.store_open = false;
          ui_.store_in_games = false;
          ui_.store_error_title.clear();
          ui_.store_error_body.clear();
          ui_.store_error_badge.clear();
        }
        snap = sync_->GetSnapshot();
        needs_redraw_ = true;
      } else if (live_pol.revoked) {
        needs_redraw_ = true;
      }
    }

    // If Streaming tab just became hidden (e.g. Wi-Fi dropped in Auto mode),
    // cleanly return focus to Retro and dismiss any streaming-only modals.
    if (ui_.active_tab == Tab::Streaming && !IsStreamingTabVisible(cfg_, snap)) {
      ui_.active_tab = Tab::Retro;
      if (ui_.modal == ModalType::InUseWarning || ui_.modal == ModalType::LaunchWake) {
        ui_.modal = ModalType::None;
        switching_game_ = false;
        wake_for_catalog_only_ = false;
      }
      needs_redraw_ = true;
    }
    sync_->SetStreamingTabActive(ui_.active_tab == Tab::Streaming);

    if (snap.sync_seq != last_rendered_sync_seq) {
      needs_redraw_ = true;
    }

    if (!snap.games.empty()) {
      ui_.selected_game = std::clamp(ui_.selected_game, 0, static_cast<int>(snap.games.size()) - 1);
      ui_.scroll_row = ui_.selected_game / renderer_.Columns();
    }

    auto actions = input_.Poll();
    if (!actions.empty()) {
      needs_redraw_ = true;
      for (Action act : actions) {
        HandleAction(act, snap);
        if (quit_) break;
      }
      sync_->SetStreamingTabActive(ui_.active_tab == Tab::Streaming);
    }
    if (quit_) break;

    if (!switching_game_ && !autopair_active_) TickWakeModal();
    TickSwitchGameAsync();
    TickQuitGameAsync();
    TickPostWakeAsync();
    TickWifiAsync();
    TickEnrollmentAsync();
    TickLeaveServerAsync();
    TickAutoPairAsync();
    TickRetroScanAsync();
    TickStoreAsync();
    TickDownloadsAsync();
    TickRetroVideoPreview();

    DownloadSnapshot dl_snap = downloads_ ? downloads_->GetSnapshot() : DownloadSnapshot{};
    if (ui_.store_open && !IsRetroStoreAvailable(cfg_, snap)) {
      ResetStorePreviewMedia();
      ui_.store_open = false;
      ui_.store_in_games = false;
      needs_redraw_ = true;
    }

    uint32_t now_ms = SDL_GetTicks();
    bool retro_animating = (ui_.active_tab == Tab::Retro && !ui_.store_open && ui_.retro_in_games &&
                            ui_.modal == ModalType::None &&
                            (video_preview_.IsActive() ||
                             (now_ms < ui_.retro_jump_until_ms) ||
                             (CurrentRetroGame() && CurrentRetroGame()->desc.size() > 110 &&
                              now_ms - ui_.retro_sel_changed_ms >= 2400)));
    bool store_animating = (ui_.active_tab == Tab::Retro && ui_.store_open && ui_.store_in_games &&
                            ui_.modal == ModalType::None &&
                            (video_preview_.IsActive() ||
                             (now_ms < ui_.retro_jump_until_ms) ||
                             (ui_.store_toast_until_ms > 0 && now_ms >= ui_.store_toast_until_ms) ||
                             (!ui_.store_games.empty() &&
                              ui_.store_games[std::clamp(ui_.store_game_selected, 0,
                                                         static_cast<int>(ui_.store_games.size()) - 1)]
                                      .description.size() > 110 &&
                              now_ms - ui_.store_sel_changed_ms >= 2400)));
    bool dl_icon_animating = dl_snap.any_active;

    if (retro_animating || store_animating || dl_icon_animating ||
        (ui_.retro_status_until_ms > 0 && now_ms >= ui_.retro_status_until_ms)) {
      if (ui_.retro_status_until_ms > 0 && now_ms >= ui_.retro_status_until_ms) {
        ui_.retro_status_until_ms = 0;
      }
      if (ui_.store_toast_until_ms > 0 && now_ms >= ui_.store_toast_until_ms) {
        ui_.store_toast_until_ms = 0;
        ui_.store_toast_msg.clear();
      }
      needs_redraw_ = true;
    }

    if (needs_redraw_) {
      ui_.anim_tick_ms = now_ms;
      renderer_.Render(snap, retro_, dl_snap, &video_preview_, device_, cfg_, ui_);
      last_rendered_sync_seq = snap.sync_seq;
      needs_redraw_ = false;
      SDL_Delay(dl_icon_animating && !video_preview_.IsActive() ? 50 : 16);
    } else {
      // Idle power-saving sleep (<1% CPU on handhelds)
      SDL_Delay(50);
    }
  }

  return exit_code_;
}

}  // namespace kk
