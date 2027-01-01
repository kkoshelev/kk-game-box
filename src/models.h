#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace kk {

enum class LayoutMode {
  Wide16x9,    // e.g. RG503 (960x544)
  Compact4x3,  // e.g. RG351V / RG353P (640x480)
};

enum class Tab {
  Retro = 0,
  Downloads = 1,
  Streaming = 2,
  Settings = 3,
  Help = 4,
};

enum class StreamingTabMode {
  Auto = 0,        // Show Streaming only when Wi-Fi is connected AND servers are configured
  AlwaysShow = 1,  // Always show Streaming tab (even offline)
  AlwaysHide = 2,  // Pure offline retro mode (hide Streaming tab & skip server sync)
};

enum class StreamingIssue {
  None = 0,
  NoWifi,
  NoServers,
  Unauthorized,    // Companion API 401 UNAUTHENTICATED or missing token
  StreamingDisabledByScope,  // 403 PERMISSION_DENIED or scope_streaming == false
  NotPaired,       // Server reachable, but missing/rejected Moonlight client certificate
  HostSleeping,    // Host is sleeping & can be woken
  HostWaking,      // Host is currently booting/waking
  ServerDown,      // Companion API or streaming server unreachable / powered off
  NoGamesOnHost,   // Connected & paired, but host returned 0 playable games
};

enum class ModalType {
  None,
  InUseWarning,
  LaunchWake,
  GameMenu,
  WelcomeBack,
  RetroInfo,
  RetroDeleteConfirm,
  CancelAllDownloadsConfirm,
  StoreSearch,
  AdvancedModeConfirm,
  EnrollUrl,
  EnrollCode,
  LeaveServerConfirm,
  ErrorNotice,
};

struct WifiNetwork {
  std::string ssid;
  int signal_pct = 0;
  bool secured = true;
  bool connected = false;
  bool saved = false;
  bool in_range = true;
};

struct QualityPreset {
  std::string name;  // "Auto", "Low", "Balanced", "High", "Max"
  int bitrate_kbps = 15000;
  int fps = 60;
};

struct DeviceProfile {
  std::string model_id;      // raw devicetree string or "Desktop"
  std::string display_name;  // "Anbernic RG503", "Anbernic RG353P", "Anbernic RG351V"
  bool has_f_button = true;
  bool dual_band_wifi = true;
  int default_width = 960;
  int default_height = 544;
  int hardware_tier = 2;  // 1=RK3326 (RG351V/OGS), 2=RK3566 (RG503/RG353P), 3=High/Desktop
  std::string default_codec = "h264";  // h264 or hevc
  std::vector<QualityPreset> presets;
};

struct ServerConfig {
  std::string id;       // e.g. "pc1", "pc2" (matches Companion API vms[].id)
  std::string label;    // short badge shown on cards, e.g. "PC 1", "PC 2"
  std::string vm_name;  // optional host/VM display name
  std::string host;     // LAN IP or WAN hostname (e.g. "192.168.1.50" or "stream.example.com")
  int http_port = 47989;
  int https_port = 47984;
  std::string mac;      // optional MAC ("AA:BB:CC:DD:EE:FF") for direct LAN Wake-on-LAN
  uint32_t accent_rgb = 0x22D3EE;  // fallback cover accent color
};

struct ServerRuntimeState {
  std::string id;
  std::string state;  // AIP enum: OFFLINE|WAKING|BOOTING|READY|BUSY|PAUSED|SHUTTING_DOWN|UNAVAILABLE
  bool running = false;
  bool ready = false;
  bool busy = false;
  int active_sessions = 0;
  bool paused_app = false;
  int paused_secs = 0;
  int pause_timeout_secs = 300;
  int wake_elapsed_secs = 0;
  std::string active_app_name;
  std::string current_game_id;  // from runningApp.appId or /serverinfo <currentgame>
  bool reachable = false;
  bool can_wake = true;
  bool can_close_app = false;
  bool paired_locally = true;
  bool auto_pairing = false;
};

struct GameEntry {
  std::string server_id;     // e.g. "pc1" or "pc2"
  std::string server_label;  // e.g. "PC 1" or "PC 2"
  std::string app_id;        // host numeric ID as string
  std::string title;
  std::string cover_path;    // cached PNG/JPG path on disk
  std::string cover_uri;     // optional server-side cover URI (/api/streaming/servers/.../cover)
  uint32_t accent_rgb = 0x22D3EE;
  bool is_hdr_supported = false;
  bool cached_from_server = false;
};

struct HostWakeState {
  std::string state = "unknown";  // "offline", "waking", "online", "shutting_down", "unknown"
  bool host_up = false;
  bool pending_wake = false;
  int waking_elapsed_secs = 0;
  int pause_limit_secs = 300;
  std::string device_tag;
  bool api_ok = false;
  long http_code = 0;
  bool token_missing = false;
  bool auth_failed = false;
  bool token_revoked = false;
  bool streaming_forbidden = false;
  std::string aip_error_status;
  std::string aip_error_message;
  std::string last_error;
};

struct EnrollmentStartResult {
  bool ok = false;
  long http_code = 0;
  std::string device_code;
  std::string user_code;
  std::string verification_uri;
  std::string verification_uri_complete;
  int expires_in = 600;
  int interval = 5;
  std::string error_status;
  std::string error_message;
};

struct EnrollmentProvisioning {
  std::string device_name;
  std::string device_token;
  std::string server_url;
  std::string app_title;
  std::string host_label;
  std::string icon_url;
  bool scope_retro = true;
  bool scope_streaming = false;
  std::vector<std::string> allowed_servers;
  int tier_override = 0;
  bool retro_store_enabled = true;
  std::string retro_api_base;
  std::string streaming_tab_mode;
  std::string wake_api_base;
  std::vector<ServerConfig> servers;
};

struct EnrollmentPollResult {
  bool ok = false;
  long http_code = 0;
  std::string status;  // "pending" | "slow_down" | "denied" | "expired" | "approved" | "error"
  bool has_provisioning = false;
  EnrollmentProvisioning provisioning;
  std::string error_status;
  std::string error_message;
};

struct DeviceSelfPolicy {
  bool valid = false;
  bool revoked = false;
  std::string device_name;
  std::string server_url;
  std::string app_title;
  std::string host_label;
  std::string icon_url;
  std::string brand_icon_path;
  bool scope_retro = true;
  bool scope_streaming = false;
  int tier_override = 0;
  bool retro_store_enabled = true;
  std::string retro_api_base;
  std::string wake_api_base;
  std::vector<ServerConfig> servers;
};

struct WifiStatus {
  bool connected = false;
  std::string ssid;
  int signal_pct = 0;
  std::string ip_addr;
  int saved_count = 0;
};

struct BatteryStatus {
  bool present = false;
  int capacity_pct = 100;
  bool charging = false;
};

enum class DownloadStorageMode {
  Auto = 0,         // External TF2 first, automatic spillover to Internal TF1
  ExternalTf2 = 1,  // External TF2 only (/storage/roms)
  InternalTf1 = 2,  // Internal TF1 only (/storage/games-internal/roms)
};

struct StorageInfo {
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;
  std::string mount_path;
  std::string label;        // e.g. "Storage (TF2 + TF1)", "External (TF2)", "Internal (TF1)"
  std::string detail_line;  // optional per-card breakdown on dual-SD handhelds
  bool dual_card = false;
  bool valid = false;
};

struct StoreFilePart {
  std::string filename;
  uint64_t size_bytes = 0;
  std::string download_uri;
};

struct StoreSystem {
  std::string system_id;
  std::string display_name;
  int default_tier = 1;
  int game_count = 0;
  uint64_t total_size_bytes = 0;
  std::vector<std::string> genres;
  std::string update_time;
  std::string art_path;
  std::string logo_svg_path;
};

struct StoreLetterBucket {
  std::string letter;
  int skip = 0;
  int count = 0;
};

struct StoreGame {
  std::string game_id;
  std::string system_id;
  std::string system_name;
  std::string title;
  std::string filename;
  uint64_t size_bytes = 0;
  std::string sha256;
  int min_tier = 1;
  int release_year = 0;
  std::string genre;
  std::string players;
  std::string description;
  std::string boxart_uri;
  std::string video_uri;
  std::string download_uri;
  bool has_video = false;
  bool is_directory = false;
  std::string archive_format;  // "zip" when is_directory == true
  bool detail_loaded = false;
  std::vector<StoreFilePart> files;
};

enum class DownloadStatus {
  Queued = 0,
  Downloading = 1,
  Paused = 2,
  Failed = 3,
  Completed = 4,
};

struct DownloadItem {
  std::string id;  // "<system_id>/<game_id>"
  std::string system_id;
  std::string rom_folder;  // es_systems.cfg folder basename (e.g. "tic-80", "coleco", "fbneo")
  std::string system_name;
  std::string game_id;
  std::string title;
  std::string filename;
  std::string boxart_path;  // local cached art path if available
  std::string boxart_uri;
  std::string video_uri;
  std::string download_uri;
  bool is_directory = false;
  std::string archive_format;
  std::string year;
  std::string genre;
  std::string players;
  std::string description;
  std::vector<StoreFilePart> files;
  uint64_t total_bytes = 0;
  uint64_t downloaded_bytes = 0;
  double speed_bps = 0.0;
  int eta_secs = 0;
  float progress_0_1 = 0.0f;
  DownloadStatus status = DownloadStatus::Queued;
  std::string error_msg;
};

struct DownloadSnapshot {
  std::vector<DownloadItem> items;
  bool any_active = false;
  bool any_failed = false;
  int active_count = 0;  // queued + downloading + paused + failed
  float active_progress = 0.0f;
  uint64_t seq = 0;
};

inline std::string FormatBytes(uint64_t bytes) {
  char buf[32];
  if (bytes >= 1073741824ULL) {
    double gb = static_cast<double>(bytes) / 1073741824.0;
    std::snprintf(buf, sizeof(buf), "%.1f GB", gb);
  } else if (bytes >= 1048576ULL) {
    double mb = static_cast<double>(bytes) / 1048576.0;
    if (mb >= 100.0) std::snprintf(buf, sizeof(buf), "%.0f MB", mb);
    else std::snprintf(buf, sizeof(buf), "%.1f MB", mb);
  } else if (bytes >= 1024ULL) {
    double kb = static_cast<double>(bytes) / 1024.0;
    std::snprintf(buf, sizeof(buf), "%.0f KB", kb);
  } else {
    std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  }
  return std::string(buf);
}

struct SystemSnapshot {
  HostWakeState host;
  std::vector<ServerRuntimeState> servers;
  std::vector<GameEntry> games;
  WifiStatus wifi;
  std::vector<WifiNetwork> wifi_networks;
  BatteryStatus battery;
  int local_rom_count = 0;
  bool syncing = false;
  bool cert_missing = false;
  bool pairing_failed = false;
  bool applist_empty = false;
  int64_t last_sync_epoch = 0;
  uint64_t sync_seq = 0;
};

inline bool MatchesRunningGame(const GameEntry& g, const ServerRuntimeState* srv) {
  if (!srv || (!srv->busy && !srv->paused_app)) return false;
  if (!srv->current_game_id.empty() && srv->current_game_id == g.app_id) return true;
  if (srv->active_app_name.empty()) return false;
  auto norm = [](std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  return norm(srv->active_app_name) == norm(g.title);
}

struct AppConfig {
  std::string app_title = "KK Game Box";
  std::string host_label = "Server";
  std::string brand_icon_path;  // optional custom PNG override; empty uses bundled logo-icon.png
  std::string config_dir = "/storage/.config/kk-game-box";
  std::string cache_dir = "/storage/.cache/kk-game-box";
  std::string moonlight_cert_dir = "/storage/.cache/moonlight";
  std::string moonlight_bin = "/usr/bin/moonlight";
  std::string gamecontrollerdb_path = "/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt";
  std::string wifi_interface = "wlan0";
  std::string hotkey_menu_key;    // optional evdev key name/code override (else KK_HOTKEY_MENU_KEY / defaults)
  std::string hotkey_select_key;  // optional evdev key name/code override (else KK_HOTKEY_SELECT_KEY / system.cfg)
  std::string hotkey_start_key;   // optional evdev key name/code override (else KK_HOTKEY_START_KEY / system.cfg)
  std::string retro_command = "/usr/bin/emulationstation --log-path /var/log --no-splash";
  std::string retro_es_systems_cfg = "/usr/config/emulationstation/es_systems.cfg";
  std::vector<std::string> retro_roms_dirs = {"/storage/roms", "/storage/games-internal/roms"};
  std::string server_url;            // Enrolled kk-game-server base URL (e.g. https://play.example.com)
  std::string enrolled_device_name;  // Enrolled device name returned by server
  int tier_override = 0;             // Optional server-assigned hardware tier override (0 = auto)
  bool scope_retro = true;           // Device scope: Retro Game Store access
  bool scope_streaming = true;       // Device scope: PC Streaming access
  std::string wake_api_base;  // empty = Direct Mode (no companion API); set URL to enable Companion API
  std::string wake_token;
  std::string retro_api_base;  // optional override for /api/retro/*; empty inherits wake_api_base
  std::string retro_token;     // optional override Bearer token; empty inherits retro_token file or wake_token
  bool retro_store_enabled = true;
  int wake_eta_secs = 90;
  std::vector<ServerConfig> servers;

  // User preferences
  StreamingTabMode streaming_tab_mode = StreamingTabMode::Auto;
  std::string quality_preset = "Auto";
  int custom_bitrate_kbps = 0;  // 0 = use preset
  int target_fps = 60;
  bool show_stats_hud = false;
  bool show_launch_osd = true;
  bool retro_video_previews = true;
  bool retro_video_muted = false;  // plays at low volume by default; toggled via (X)
  DownloadStorageMode download_storage_mode = DownloadStorageMode::Auto;
};

inline std::string DownloadStorageModeToString(DownloadStorageMode m) {
  switch (m) {
    case DownloadStorageMode::ExternalTf2: return "external";
    case DownloadStorageMode::InternalTf1: return "internal";
    case DownloadStorageMode::Auto:
    default: return "auto";
  }
}

inline std::string DownloadStorageModeLabel(DownloadStorageMode m) {
  switch (m) {
    case DownloadStorageMode::ExternalTf2: return "External (TF2)";
    case DownloadStorageMode::InternalTf1: return "Internal (TF1)";
    case DownloadStorageMode::Auto:
    default: return "Auto (TF2 -> TF1)";
  }
}

inline std::string DownloadStorageModeShortLabel(DownloadStorageMode m) {
  switch (m) {
    case DownloadStorageMode::ExternalTf2: return "TF2";
    case DownloadStorageMode::InternalTf1: return "TF1";
    case DownloadStorageMode::Auto:
    default: return "Auto";
  }
}

inline DownloadStorageMode DownloadStorageModeFromString(const std::string& s) {
  std::string low = s;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (low == "external" || low == "tf2" || low == "external_tf2") return DownloadStorageMode::ExternalTf2;
  if (low == "internal" || low == "tf1" || low == "internal_tf1") return DownloadStorageMode::InternalTf1;
  return DownloadStorageMode::Auto;
}

inline std::string StreamingTabModeToString(StreamingTabMode m) {
  switch (m) {
    case StreamingTabMode::AlwaysShow: return "show";
    case StreamingTabMode::AlwaysHide: return "hide";
    case StreamingTabMode::Auto:
    default: return "auto";
  }
}

inline std::string StreamingTabModeLabel(StreamingTabMode m) {
  switch (m) {
    case StreamingTabMode::AlwaysShow: return "Always Show";
    case StreamingTabMode::AlwaysHide: return "Always Hide";
    case StreamingTabMode::Auto:
    default: return "Auto";
  }
}

inline StreamingTabMode StreamingTabModeFromString(const std::string& s) {
  std::string low = s;
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (low == "show" || low == "always_show" || low == "always") return StreamingTabMode::AlwaysShow;
  if (low == "hide" || low == "always_hide" || low == "off") return StreamingTabMode::AlwaysHide;
  return StreamingTabMode::Auto;
}

inline std::string EffectiveServerUrl(const AppConfig& cfg) {
  if (!cfg.server_url.empty()) return cfg.server_url;
  if (!cfg.wake_api_base.empty()) return cfg.wake_api_base;
  return cfg.retro_api_base;
}

inline std::string EffectiveRetroApiBase(const AppConfig& cfg) {
  if (!cfg.retro_api_base.empty()) return cfg.retro_api_base;
  if (!cfg.wake_api_base.empty()) return cfg.wake_api_base;
  return cfg.server_url;
}

inline std::string EffectiveRetroToken(const AppConfig& cfg) {
  return !cfg.retro_token.empty() ? cfg.retro_token : cfg.wake_token;
}

inline int EffectiveHardwareTier(const AppConfig& cfg, const DeviceProfile& dev) {
  if (cfg.tier_override >= 1 && cfg.tier_override <= 3) return cfg.tier_override;
  return std::clamp(dev.hardware_tier, 1, 3);
}

inline bool IsDeviceEnrolled(const AppConfig& cfg) {
  return !EffectiveServerUrl(cfg).empty() && !EffectiveRetroToken(cfg).empty();
}

inline bool IsStreamingTabVisible(const AppConfig& cfg, const SystemSnapshot& snap) {
  if (cfg.streaming_tab_mode == StreamingTabMode::AlwaysHide) return false;
  if (!cfg.scope_streaming || snap.host.streaming_forbidden) {
    return cfg.streaming_tab_mode == StreamingTabMode::AlwaysShow;
  }
  if (cfg.streaming_tab_mode == StreamingTabMode::AlwaysShow) return true;
  // Auto: show Streaming only when Wi-Fi is connected AND at least one server is configured
  return snap.wifi.connected && !cfg.servers.empty();
}

inline bool IsRetroStoreAvailable(const AppConfig& cfg, const SystemSnapshot& snap) {
  return cfg.retro_store_enabled && cfg.scope_retro && !EffectiveRetroApiBase(cfg).empty() &&
         snap.wifi.connected;
}

inline std::vector<Tab> VisibleTabs(const AppConfig& cfg, const SystemSnapshot& snap,
                                    bool show_downloads = false) {
  std::vector<Tab> out;
  out.push_back(Tab::Retro);
  if (show_downloads) out.push_back(Tab::Downloads);
  if (IsStreamingTabVisible(cfg, snap)) out.push_back(Tab::Streaming);
  out.push_back(Tab::Settings);
  out.push_back(Tab::Help);
  return out;
}

inline StreamingIssue ResolveStreamingIssue(const AppConfig& cfg, const SystemSnapshot& snap) {
  if (!snap.wifi.connected) return StreamingIssue::NoWifi;
  if (!cfg.scope_streaming || snap.host.streaming_forbidden) {
    return StreamingIssue::StreamingDisabledByScope;
  }
  if (cfg.servers.empty()) return StreamingIssue::NoServers;
  if (!cfg.wake_api_base.empty() &&
      (snap.host.token_revoked || snap.host.auth_failed || snap.host.token_missing ||
       snap.host.http_code == 401)) {
    return StreamingIssue::Unauthorized;
  }
  if (snap.host.state == "waking" || snap.host.state == "shutting_down") {
    return StreamingIssue::HostWaking;
  }
  if (snap.host.state == "offline") {
    return StreamingIssue::HostSleeping;
  }

  bool any_reachable = false;
  for (const auto& s : snap.servers) {
    if (s.reachable || s.ready) {
      any_reachable = true;
      break;
    }
  }

  if (!any_reachable) {
    if (snap.syncing) return StreamingIssue::None;
    if (!cfg.wake_api_base.empty() && snap.host.api_ok && !snap.host.host_up) {
      return StreamingIssue::HostSleeping;
    }
    return StreamingIssue::ServerDown;
  }

  if (snap.cert_missing || snap.pairing_failed) {
    return StreamingIssue::NotPaired;
  }
  if (snap.applist_empty && snap.games.empty()) {
    return StreamingIssue::NoGamesOnHost;
  }
  return StreamingIssue::None;
}

// Exit codes used by start_es.sh wrapper
constexpr int kExitNormal = 0;
constexpr int kExitLaunchRetro = 42;

}  // namespace kk
