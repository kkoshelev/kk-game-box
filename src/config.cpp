#include "config.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

std::string ReadTrimmedFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return "";
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string s = ss.str();
  while (!s.empty() && (s.back() == '\0' || s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
    s.pop_back();
  }
  return s;
}

std::string ToLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

std::string RunCmdCapture(const char* cmd) {
  std::array<char, 512> buf{};
  std::string out;
  FILE* pipe = popen(cmd, "r");
  if (!pipe) return out;
  while (fgets(buf.data(), static_cast<int>(buf.size()), pipe) != nullptr) {
    out += buf.data();
  }
  pclose(pipe);
  return out;
}

std::string NormalizeUrlSimple(std::string url) {
  while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) url.erase(url.begin());
  while (!url.empty() && (std::isspace(static_cast<unsigned char>(url.back())) || url.back() == '/')) {
    url.pop_back();
  }
  if (!url.empty() && url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
    url = "https://" + url;
  }
  return url;
}

}  // namespace

DeviceProfile DetectDeviceProfile(const std::string& override_model) {
  std::string raw = override_model.empty()
                        ? ReadTrimmedFile("/sys/firmware/devicetree/base/model")
                        : override_model;
  std::string low = ToLower(raw);

  DeviceProfile p;
  p.model_id = raw.empty() ? "Desktop" : raw;

  if (low.find("rg503") != std::string::npos) {
    p.display_name = "Anbernic RG503";
    p.has_f_button = false;  // RG503 has no dedicated [F] button -> uses Hold SELECT + START
    p.dual_band_wifi = true;
    p.default_width = 960;
    p.default_height = 544;
    p.hardware_tier = 2;
    p.default_codec = "h264";
    p.presets = {
        {"Auto", 15000, 60},
        {"Low", 6000, 60},
        {"Balanced", 12000, 60},
        {"High", 15000, 60},
        {"Max", 25000, 60},
    };
  } else if (low.find("rg353") != std::string::npos) {
    p.display_name = "Anbernic RG353P";
    p.has_f_button = true;
    p.dual_band_wifi = true;
    p.default_width = 640;
    p.default_height = 480;
    p.hardware_tier = 2;
    p.default_codec = "h264";
    p.presets = {
        {"Auto", 12000, 60},
        {"Low", 6000, 60},
        {"Balanced", 10000, 60},
        {"High", 12000, 60},
        {"Max", 20000, 60},
    };
  } else if (low.find("rg351") != std::string::npos) {
    p.display_name = "Anbernic RG351V";
    p.has_f_button = true;
    p.dual_band_wifi = false;
    p.default_width = 640;
    p.default_height = 480;
    p.hardware_tier = 1;
    p.default_codec = "h264";
    p.presets = {
        {"Auto", 8000, 60},
        {"Low", 4000, 60},
        {"Balanced", 8000, 60},
        {"High", 12000, 60},
    };
  } else if (low.find("odroid-go super") != std::string::npos ||
             low.find("odroid-go3") != std::string::npos) {
    p.display_name = "ODROID-Go Super";
    p.has_f_button = true;
    p.dual_band_wifi = false;
    p.default_width = 854;
    p.default_height = 480;
    p.hardware_tier = 1;
    p.default_codec = "h264";
    p.presets = {
        {"Auto", 6000, 60},
        {"Low", 3000, 30},
        {"Balanced", 6000, 60},
        {"High", 8000, 60},
        {"Max", 12000, 60},
    };
  } else {
    p.display_name = raw.empty() ? "KK Game Box (Preview)" : raw;
    p.has_f_button = true;
    p.dual_band_wifi = true;
    p.default_width = 960;
    p.default_height = 544;
    p.hardware_tier = 3;
    p.default_codec = "h264";
    p.presets = {
        {"Auto", 15000, 60},
        {"Low", 6000, 60},
        {"Balanced", 12000, 60},
        {"High", 15000, 60},
        {"Max", 25000, 60},
    };
  }
  return p;
}

LayoutMode SelectLayoutMode(int width, int height) {
  if (height <= 0) return LayoutMode::Wide16x9;
  float aspect = static_cast<float>(width) / static_cast<float>(height);
  return (aspect >= 1.50f) ? LayoutMode::Wide16x9 : LayoutMode::Compact4x3;
}

AppConfig LoadAppConfig(const std::string& config_path) {
  AppConfig cfg;
  // Clean unconfigured boot starts with zero servers (offline Retro-first; no broken placeholder host).
  cfg.servers.clear();
  cfg.scope_streaming = false;

  // Pick sensible defaults when running on desktop vs ROCKNIX (/storage)
  if (!fs::exists("/storage")) {
    const char* home = std::getenv("HOME");
    std::string h = home ? std::string(home) : "/tmp";
    cfg.config_dir = h + "/.config/kk-game-box";
    cfg.cache_dir = h + "/.cache/kk-game-box";
    cfg.moonlight_cert_dir = h + "/.cache/moonlight";
  }

  std::string env_cfg;
  if (const char* e = std::getenv("KK_GAME_BOX_CONFIG"); e && e[0] != '\0') {
    env_cfg = e;
  }
  std::string path = !config_path.empty()
                         ? config_path
                         : (!env_cfg.empty() ? env_cfg : (cfg.config_dir + "/config.json"));
  if ((!config_path.empty() || !env_cfg.empty()) && fs::path(path).has_parent_path()) {
    cfg.config_dir = fs::path(path).parent_path().string();
  }
  std::ifstream f(path);
  if (!f) {
    // Also check standalone token file if present
    std::string tok = ReadTrimmedFile(cfg.config_dir + "/wake_token");
    if (!tok.empty()) cfg.wake_token = tok;
    IngestPendingProvisionFile(&cfg, config_path);
    return cfg;
  }

  try {
    json j;
    f >> j;
    if (j.contains("app_title") && j["app_title"].is_string() && !j["app_title"].get<std::string>().empty())
      cfg.app_title = j["app_title"];
    if (j.contains("host_label") && j["host_label"].is_string() && !j["host_label"].get<std::string>().empty())
      cfg.host_label = j["host_label"];
    if (j.contains("brand_icon_path") && j["brand_icon_path"].is_string())
      cfg.brand_icon_path = j["brand_icon_path"];
    if (j.contains("config_dir") && j["config_dir"].is_string() && !j["config_dir"].get<std::string>().empty())
      cfg.config_dir = j["config_dir"];
    if (j.contains("cache_dir") && j["cache_dir"].is_string()) cfg.cache_dir = j["cache_dir"];
    if (j.contains("moonlight_cert_dir") && j["moonlight_cert_dir"].is_string())
      cfg.moonlight_cert_dir = j["moonlight_cert_dir"];
    if (j.contains("moonlight_bin") && j["moonlight_bin"].is_string())
      cfg.moonlight_bin = j["moonlight_bin"];
    if (j.contains("gamecontrollerdb_path") && j["gamecontrollerdb_path"].is_string())
      cfg.gamecontrollerdb_path = j["gamecontrollerdb_path"];
    if (j.contains("wifi_interface") && j["wifi_interface"].is_string())
      cfg.wifi_interface = j["wifi_interface"];
    if (j.contains("hotkey_menu_key") && j["hotkey_menu_key"].is_string())
      cfg.hotkey_menu_key = j["hotkey_menu_key"];
    if (j.contains("hotkey_select_key") && j["hotkey_select_key"].is_string())
      cfg.hotkey_select_key = j["hotkey_select_key"];
    if (j.contains("hotkey_start_key") && j["hotkey_start_key"].is_string())
      cfg.hotkey_start_key = j["hotkey_start_key"];
    if (j.contains("retro_command") && j["retro_command"].is_string() && !j["retro_command"].get<std::string>().empty())
      cfg.retro_command = j["retro_command"];
    if (j.contains("retro_es_systems_cfg") && j["retro_es_systems_cfg"].is_string() &&
        !j["retro_es_systems_cfg"].get<std::string>().empty())
      cfg.retro_es_systems_cfg = j["retro_es_systems_cfg"];
    if (j.contains("retro_roms_dirs") && j["retro_roms_dirs"].is_array() && !j["retro_roms_dirs"].empty()) {
      cfg.retro_roms_dirs.clear();
      for (const auto& d : j["retro_roms_dirs"]) {
        if (d.is_string() && !d.get<std::string>().empty()) cfg.retro_roms_dirs.push_back(d.get<std::string>());
      }
    }
    if (j.contains("server_url") && j["server_url"].is_string())
      cfg.server_url = j["server_url"];
    if (j.contains("enrolled_device_name") && j["enrolled_device_name"].is_string())
      cfg.enrolled_device_name = j["enrolled_device_name"];
    if (j.contains("tier_override") && j["tier_override"].is_number_integer())
      cfg.tier_override = std::clamp(j["tier_override"].get<int>(), 0, 3);
    bool has_scope_streaming_key = false;
    if (j.contains("scope_retro") && j["scope_retro"].is_boolean())
      cfg.scope_retro = j["scope_retro"];
    if (j.contains("scope_streaming") && j["scope_streaming"].is_boolean()) {
      cfg.scope_streaming = j["scope_streaming"];
      has_scope_streaming_key = true;
    }
    if (j.contains("wake_api_base") && j["wake_api_base"].is_string())
      cfg.wake_api_base = j["wake_api_base"];
    if (j.contains("wake_token") && j["wake_token"].is_string())
      cfg.wake_token = j["wake_token"];
    if (j.contains("retro_api_base") && j["retro_api_base"].is_string())
      cfg.retro_api_base = j["retro_api_base"];
    if (j.contains("retro_token") && j["retro_token"].is_string())
      cfg.retro_token = j["retro_token"];
    if (j.contains("retro_store_enabled") && j["retro_store_enabled"].is_boolean())
      cfg.retro_store_enabled = j["retro_store_enabled"];
    if (j.contains("wake_eta_secs") && j["wake_eta_secs"].is_number_integer())
      cfg.wake_eta_secs = std::clamp(j["wake_eta_secs"].get<int>(), 10, 300);
    if (j.contains("streaming_tab_mode") && j["streaming_tab_mode"].is_string())
      cfg.streaming_tab_mode = StreamingTabModeFromString(j["streaming_tab_mode"].get<std::string>());
    if (j.contains("quality_preset") && j["quality_preset"].is_string())
      cfg.quality_preset = j["quality_preset"];
    if (j.contains("custom_bitrate_kbps") && j["custom_bitrate_kbps"].is_number_integer())
      cfg.custom_bitrate_kbps = j["custom_bitrate_kbps"];
    if (j.contains("target_fps") && j["target_fps"].is_number_integer())
      cfg.target_fps = j["target_fps"];
    if (j.contains("show_stats_hud") && j["show_stats_hud"].is_boolean())
      cfg.show_stats_hud = j["show_stats_hud"];
    if (j.contains("show_launch_osd") && j["show_launch_osd"].is_boolean())
      cfg.show_launch_osd = j["show_launch_osd"];
    if (j.contains("retro_video_previews") && j["retro_video_previews"].is_boolean())
      cfg.retro_video_previews = j["retro_video_previews"];
    if (j.contains("retro_video_muted") && j["retro_video_muted"].is_boolean())
      cfg.retro_video_muted = j["retro_video_muted"];
    if (j.contains("download_storage_mode") && j["download_storage_mode"].is_string())
      cfg.download_storage_mode =
          DownloadStorageModeFromString(j["download_storage_mode"].get<std::string>());

    if (j.contains("servers") && j["servers"].is_array()) {
      cfg.servers.clear();
      int idx = 0;
      for (const auto& sj : j["servers"]) {
        ++idx;
        ServerConfig sc;
        sc.id = sj.value("id", "pc" + std::to_string(idx));
        sc.label = sj.value("label", "PC " + std::to_string(idx));
        sc.vm_name = sj.value("vm_name", sc.id);
        sc.host = sj.value("host", "");
        sc.http_port = sj.value("http_port", 47989);
        sc.https_port = sj.value("https_port", sc.http_port - 5);
        sc.mac = sj.value("mac", "");
        sc.accent_rgb = sj.value("accent_rgb", (idx % 2 == 1) ? 0x22D3EEu : 0x34D399u);
        if (!sc.host.empty()) cfg.servers.push_back(sc);
      }
    }
    // Backward compatibility: pre-AIP config.json files have servers[] without an explicit
    // "scope_streaming" key — preserve streaming access whenever servers are configured.
    if (!has_scope_streaming_key && !cfg.servers.empty()) {
      cfg.scope_streaming = true;
    }
  } catch (...) {
    // Keep safe defaults on malformed JSON
  }

  if (cfg.wake_token.empty()) {
    std::string tok = ReadTrimmedFile(cfg.config_dir + "/wake_token");
    if (!tok.empty()) cfg.wake_token = tok;
  }
  if (cfg.retro_token.empty()) {
    std::string rtok = ReadTrimmedFile(cfg.config_dir + "/retro_token");
    if (!rtok.empty()) cfg.retro_token = rtok;
  }

  IngestPendingProvisionFile(&cfg, config_path);
  return cfg;
}

bool SaveAppConfig(const AppConfig& cfg, const std::string& config_path) {
  std::string path = config_path.empty() ? (cfg.config_dir + "/config.json") : config_path;
  try {
    fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path());

    json j;
    j["app_title"] = cfg.app_title;
    j["host_label"] = cfg.host_label;
    j["brand_icon_path"] = cfg.brand_icon_path;
    j["config_dir"] = cfg.config_dir;
    j["cache_dir"] = cfg.cache_dir;
    j["moonlight_cert_dir"] = cfg.moonlight_cert_dir;
    j["moonlight_bin"] = cfg.moonlight_bin;
    j["gamecontrollerdb_path"] = cfg.gamecontrollerdb_path;
    j["wifi_interface"] = cfg.wifi_interface;
    if (!cfg.hotkey_menu_key.empty()) j["hotkey_menu_key"] = cfg.hotkey_menu_key;
    if (!cfg.hotkey_select_key.empty()) j["hotkey_select_key"] = cfg.hotkey_select_key;
    if (!cfg.hotkey_start_key.empty()) j["hotkey_start_key"] = cfg.hotkey_start_key;
    j["retro_command"] = cfg.retro_command;
    j["retro_es_systems_cfg"] = cfg.retro_es_systems_cfg;
    j["retro_roms_dirs"] = cfg.retro_roms_dirs;
    if (!cfg.server_url.empty()) j["server_url"] = cfg.server_url;
    if (!cfg.enrolled_device_name.empty()) j["enrolled_device_name"] = cfg.enrolled_device_name;
    if (cfg.tier_override >= 1 && cfg.tier_override <= 3) j["tier_override"] = cfg.tier_override;
    j["scope_retro"] = cfg.scope_retro;
    j["scope_streaming"] = cfg.scope_streaming;
    j["wake_api_base"] = cfg.wake_api_base;
    if (!cfg.wake_token.empty() && !fs::exists(cfg.config_dir + "/wake_token")) {
      j["wake_token"] = cfg.wake_token;
    }
    if (!cfg.retro_api_base.empty()) j["retro_api_base"] = cfg.retro_api_base;
    if (!cfg.retro_token.empty() && !fs::exists(cfg.config_dir + "/retro_token")) {
      j["retro_token"] = cfg.retro_token;
    }
    j["retro_store_enabled"] = cfg.retro_store_enabled;
    j["wake_eta_secs"] = cfg.wake_eta_secs;
    j["streaming_tab_mode"] = StreamingTabModeToString(cfg.streaming_tab_mode);
    j["quality_preset"] = cfg.quality_preset;
    j["custom_bitrate_kbps"] = cfg.custom_bitrate_kbps;
    j["target_fps"] = cfg.target_fps;
    j["show_stats_hud"] = cfg.show_stats_hud;
    j["show_launch_osd"] = cfg.show_launch_osd;
    j["retro_video_previews"] = cfg.retro_video_previews;
    j["retro_video_muted"] = cfg.retro_video_muted;
    j["download_storage_mode"] = DownloadStorageModeToString(cfg.download_storage_mode);

    json arr = json::array();
    for (const auto& s : cfg.servers) {
      arr.push_back({
          {"id", s.id},
          {"label", s.label},
          {"vm_name", s.vm_name},
          {"host", s.host},
          {"http_port", s.http_port},
          {"https_port", s.https_port},
          {"mac", s.mac},
          {"accent_rgb", s.accent_rgb},
      });
    }
    j["servers"] = arr;

    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return false;
      out << j.dump(2) << "\n";
    }
    chmod(tmp.c_str(), 0600);
    fs::rename(tmp, path);
    return true;
  } catch (...) {
    return false;
  }
}

bool WriteSecureTokenFile(const std::string& path, const std::string& token) {
  try {
    fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (!out) return false;
      out << token << "\n";
      if (!out) return false;
    }
    chmod(tmp.c_str(), 0600);
    fs::rename(tmp, path);
    chmod(path.c_str(), 0600);
    return true;
  } catch (...) {
    return false;
  }
}

bool ParseProvisioningJson(const std::string& json_text,
                           const std::string& fallback_server_url,
                           EnrollmentProvisioning* out_prov) {
  if (!out_prov || json_text.empty()) return false;
  try {
    json root = json::parse(json_text);
    const json& p = (root.contains("provisioning") && root["provisioning"].is_object())
                        ? root["provisioning"]
                        : root;
    if (!p.is_object()) return false;

    EnrollmentProvisioning prov;
    prov.device_name = p.value("deviceName", "");
    prov.device_token = p.value("deviceToken", "");
    prov.server_url = NormalizeUrlSimple(p.value("serverUrl", fallback_server_url));
    if (p.contains("branding") && p["branding"].is_object()) {
      const auto& b = p["branding"];
      prov.app_title = b.value("appTitle", "");
      prov.host_label = b.value("hostLabel", "");
      prov.icon_url = b.value("iconUrl", "");
    }
    if (p.contains("scopes") && p["scopes"].is_object()) {
      const auto& sc = p["scopes"];
      prov.scope_retro = sc.value("retroStore", true);
      prov.scope_streaming = sc.value("streaming", false);
      if (sc.contains("allowedServers") && sc["allowedServers"].is_array()) {
        for (const auto& sid : sc["allowedServers"]) {
          if (sid.is_string()) prov.allowed_servers.push_back(sid.get<std::string>());
        }
      }
    }
    if (p.contains("tierOverride") && p["tierOverride"].is_number_integer()) {
      prov.tier_override = std::clamp(p["tierOverride"].get<int>(), 0, 3);
    }
    prov.retro_store_enabled = p.value("retroStoreEnabled", prov.scope_retro);
    prov.retro_api_base = NormalizeUrlSimple(p.value("retroApiBase", ""));
    prov.streaming_tab_mode = p.value("streamingTabMode", prov.scope_streaming ? "auto" : "off");
    prov.wake_api_base = NormalizeUrlSimple(p.value("wakeApiBase", ""));

    if (p.contains("servers") && p["servers"].is_array()) {
      int idx = 0;
      for (const auto& sj : p["servers"]) {
        ++idx;
        ServerConfig sc;
        sc.id = sj.value("id", "pc" + std::to_string(idx));
        sc.label = sj.value("label", "PC " + std::to_string(idx));
        sc.vm_name = sj.value("vmName", sj.value("vm_name", sc.id));
        sc.host = sj.value("host", "");
        sc.http_port = sj.value("httpPort", sj.value("http_port", 47989));
        sc.https_port = sj.value("httpsPort", sj.value("https_port", std::max(1, sc.http_port - 5)));
        sc.mac = sj.value("mac", "");
        sc.accent_rgb = sj.value("accentRgb", sj.value("accent_rgb", (idx % 2 == 1) ? 0x22D3EEu : 0x34D399u));
        if (!sc.id.empty() && !sc.host.empty()) prov.servers.push_back(std::move(sc));
      }
    }

    if (prov.device_token.empty() && prov.server_url.empty()) return false;
    *out_prov = std::move(prov);
    return true;
  } catch (...) {
    return false;
  }
}

bool ApplyEnrollmentProvisioning(AppConfig* cfg, const EnrollmentProvisioning& prov,
                                 const std::string& config_path) {
  if (!cfg) return false;
  std::string tok_path = cfg->config_dir + "/wake_token";
  if (!prov.device_token.empty()) {
    if (!WriteSecureTokenFile(tok_path, prov.device_token)) return false;
  }
  // Remove any stale separate retro_token so wake_token is the single enrolled token
  std::error_code ec;
  fs::remove(cfg->config_dir + "/retro_token", ec);

  cfg->enrolled_device_name = prov.device_name;
  cfg->server_url = prov.server_url;
  cfg->wake_token = prov.device_token;
  cfg->retro_token.clear();

  if (!prov.app_title.empty()) cfg->app_title = prov.app_title;
  if (!prov.host_label.empty()) cfg->host_label = prov.host_label;
  cfg->scope_retro = prov.scope_retro;
  cfg->scope_streaming = prov.scope_streaming;
  cfg->tier_override = std::clamp(prov.tier_override, 0, 3);
  cfg->retro_store_enabled = prov.retro_store_enabled;
  cfg->retro_api_base = prov.retro_api_base;
  cfg->wake_api_base = prov.wake_api_base;
  if (!prov.streaming_tab_mode.empty()) {
    cfg->streaming_tab_mode = StreamingTabModeFromString(prov.streaming_tab_mode);
  }
  cfg->servers = prov.servers;

  return SaveAppConfig(*cfg, config_path);
}

bool IngestPendingProvisionFile(AppConfig* cfg, const std::string& config_path) {
  if (!cfg || cfg->config_dir.empty()) return false;
  std::error_code ec;
  std::string prov_path = cfg->config_dir + "/provision.json";
  if (!fs::exists(prov_path, ec) || !fs::is_regular_file(prov_path, ec)) return false;

  std::ifstream in(prov_path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  in.close();

  EnrollmentProvisioning prov;
  if (!ParseProvisioningJson(ss.str(), "", &prov)) {
    std::fprintf(stderr, "[config] Ignoring invalid provision.json at %s\n", prov_path.c_str());
    return false;
  }
  bool ok = ApplyEnrollmentProvisioning(cfg, prov, config_path);
  if (ok) {
    fs::remove(prov_path, ec);
    std::fprintf(stderr, "[config] Ingested provision.json for '%s' (%s) and wiped source file\n",
                 cfg->enrolled_device_name.c_str(), cfg->server_url.c_str());
    std::fflush(stderr);
  }
  return ok;
}

bool ApplyDeviceSelfPolicy(AppConfig* cfg, const DeviceSelfPolicy& pol,
                           const std::string& config_path) {
  if (!cfg || !pol.valid) return false;

  auto servers_equal = [](const std::vector<ServerConfig>& a, const std::vector<ServerConfig>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
      if (a[i].id != b[i].id || a[i].label != b[i].label || a[i].vm_name != b[i].vm_name ||
          a[i].host != b[i].host || a[i].http_port != b[i].http_port ||
          a[i].https_port != b[i].https_port) {
        return false;
      }
    }
    return true;
  };

  bool changed = false;
  if (!pol.device_name.empty() && cfg->enrolled_device_name != pol.device_name) {
    cfg->enrolled_device_name = pol.device_name;
    changed = true;
  }
  if (!pol.server_url.empty() && cfg->server_url != pol.server_url) {
    cfg->server_url = pol.server_url;
    changed = true;
  }
  if (!pol.app_title.empty() && cfg->app_title != pol.app_title) {
    cfg->app_title = pol.app_title;
    changed = true;
  }
  if (!pol.host_label.empty() && cfg->host_label != pol.host_label) {
    cfg->host_label = pol.host_label;
    changed = true;
  }
  if (pol.icon_url.empty()) {
    if (!cfg->brand_icon_path.empty()) {
      cfg->brand_icon_path.clear();
      changed = true;
    }
  } else if (!pol.brand_icon_path.empty() && cfg->brand_icon_path != pol.brand_icon_path) {
    cfg->brand_icon_path = pol.brand_icon_path;
    changed = true;
  }
  if (cfg->scope_retro != pol.scope_retro) {
    cfg->scope_retro = pol.scope_retro;
    changed = true;
  }
  bool was_streaming = cfg->scope_streaming;
  if (cfg->scope_streaming != pol.scope_streaming) {
    cfg->scope_streaming = pol.scope_streaming;
    changed = true;
  }
  int clamped_tier = std::clamp(pol.tier_override, 0, 3);
  if (cfg->tier_override != clamped_tier) {
    cfg->tier_override = clamped_tier;
    changed = true;
  }
  if (cfg->retro_store_enabled != pol.retro_store_enabled) {
    cfg->retro_store_enabled = pol.retro_store_enabled;
    changed = true;
  }
  if (cfg->retro_api_base != pol.retro_api_base) {
    cfg->retro_api_base = pol.retro_api_base;
    changed = true;
  }
  if (cfg->wake_api_base != pol.wake_api_base) {
    cfg->wake_api_base = pol.wake_api_base;
    changed = true;
  }
  if (!servers_equal(cfg->servers, pol.servers)) {
    cfg->servers = pol.servers;
    changed = true;
  }
  // If streaming was previously off/disabled and admin just granted streaming + servers,
  // automatically restore streaming_tab_mode to Auto so the Streaming tab appears cleanly.
  if (!was_streaming && cfg->scope_streaming && !cfg->servers.empty() &&
      cfg->streaming_tab_mode == StreamingTabMode::AlwaysHide) {
    cfg->streaming_tab_mode = StreamingTabMode::Auto;
    changed = true;
  }

  if (changed) {
    SaveAppConfig(*cfg, config_path);
    std::fprintf(stderr,
                 "[config] Synced live device policy: name='%s' retro=%d streaming=%d servers=%zu tier=%d\n",
                 cfg->enrolled_device_name.c_str(), cfg->scope_retro ? 1 : 0,
                 cfg->scope_streaming ? 1 : 0, cfg->servers.size(), cfg->tier_override);
    std::fflush(stderr);
  }
  return changed;
}

bool ClearEnrolledCredentials(AppConfig* cfg, const std::string& config_path) {
  if (!cfg) return false;
  std::error_code ec;
  fs::remove(cfg->config_dir + "/wake_token", ec);
  fs::remove(cfg->config_dir + "/retro_token", ec);
  fs::remove(cfg->cache_dir + "/catalog.json", ec);
  fs::remove(cfg->cache_dir + "/paired_servers.json", ec);
  fs::remove_all(cfg->cache_dir + "/brand", ec);

  cfg->app_title = "KK Game Box";
  cfg->host_label = "Server";
  cfg->brand_icon_path.clear();
  cfg->server_url.clear();
  cfg->enrolled_device_name.clear();
  cfg->wake_api_base.clear();
  cfg->wake_token.clear();
  cfg->retro_api_base.clear();
  cfg->retro_token.clear();
  cfg->tier_override = 0;
  cfg->scope_retro = true;
  cfg->scope_streaming = false;
  cfg->retro_store_enabled = true;
  cfg->streaming_tab_mode = StreamingTabMode::Auto;
  cfg->servers.clear();

  return SaveAppConfig(*cfg, config_path);
}

WifiStatus QueryWifiStatus() {
  WifiStatus st;
  // Query active wifi connection from nmcli
  std::string out = RunCmdCapture(
      "nmcli -t -f ACTIVE,SSID,SIGNAL dev wifi list --rescan no 2>/dev/null");
  std::istringstream iss(out);
  std::string line;
  while (std::getline(iss, line)) {
    if (line.rfind("yes:", 0) == 0) {
      st.connected = true;
      auto last_colon = line.rfind(':');
      if (last_colon != std::string::npos && last_colon > 4) {
        st.ssid = line.substr(4, last_colon - 4);
        try {
          st.signal_pct = std::stoi(line.substr(last_colon + 1));
        } catch (...) {
          st.signal_pct = 75;
        }
      }
      break;
    }
  }

  std::string saved = RunCmdCapture(
      "nmcli -t -f TYPE connection show 2>/dev/null | grep -c '^802-11-wireless$' || true");
  try {
    st.saved_count = std::stoi(saved);
  } catch (...) {
    st.saved_count = 0;
  }

  std::string ip = RunCmdCapture(
      "ip -4 -o addr show scope global 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -n1");
  while (!ip.empty() && (ip.back() == '\n' || ip.back() == '\r' || ip.back() == ' ')) ip.pop_back();
  st.ip_addr = ip;
  if (!st.connected && !st.ip_addr.empty()) {
    // Wired or nmcli unavailable (e.g., desktop preview)
    st.connected = true;
    st.ssid = "Ethernet / LAN";
    st.signal_pct = 100;
  }
  return st;
}

BatteryStatus QueryBatteryStatus() {
  BatteryStatus b;
  const char* base = "/sys/class/power_supply";
  if (!fs::exists(base)) return b;
  try {
    for (const auto& entry : fs::directory_iterator(base)) {
      std::string type = ReadTrimmedFile((entry.path() / "type").string());
      if (type != "Battery") continue;
      std::string cap = ReadTrimmedFile((entry.path() / "capacity").string());
      std::string status = ReadTrimmedFile((entry.path() / "status").string());
      if (!cap.empty()) {
        b.present = true;
        b.capacity_pct = std::clamp(std::stoi(cap), 0, 100);
        b.charging = (status == "Charging" || status == "Full");
        return b;
      }
    }
  } catch (...) {
  }
  return b;
}

namespace {

bool StatFsSingle(const std::string& dir, uint64_t* out_total, uint64_t* out_free,
                  uint64_t* out_dev = nullptr) {
  std::error_code ec;
  if (dir.empty() || !fs::exists(dir, ec)) return false;
  struct stat st_node {};
  if (::stat(dir.c_str(), &st_node) != 0) return false;
  struct statvfs st {};
  if (::statvfs(dir.c_str(), &st) != 0 || st.f_blocks == 0) return false;
  uint64_t frsize = st.f_frsize ? static_cast<uint64_t>(st.f_frsize)
                                : static_cast<uint64_t>(st.f_bsize);
  if (out_total) *out_total = static_cast<uint64_t>(st.f_blocks) * frsize;
  if (out_free) *out_free = static_cast<uint64_t>(st.f_bavail) * frsize;
  if (out_dev) *out_dev = static_cast<uint64_t>(st_node.st_dev);
  return true;
}

bool HasDistinctDualCards(const AppConfig& cfg) {
  if (cfg.retro_roms_dirs.size() < 2) return false;
  uint64_t d0 = 0, d1 = 0;
  uint64_t t0 = 0, f0 = 0, t1 = 0, f1 = 0;
  if (!StatFsSingle(cfg.retro_roms_dirs[0], &t0, &f0, &d0)) return false;
  if (!StatFsSingle(cfg.retro_roms_dirs[1], &t1, &f1, &d1)) return false;
  return d0 != d1;
}

}  // namespace

std::vector<std::string> OrderedDownloadRomRoots(const AppConfig& cfg) {
  std::vector<std::string> out;
  std::string ext_root = cfg.retro_roms_dirs.size() >= 1 ? cfg.retro_roms_dirs[0] : "/storage/roms";
  std::string int_root = cfg.retro_roms_dirs.size() >= 2 ? cfg.retro_roms_dirs[1] : "";

  auto push_unique_dev = [&](const std::string& p) {
    if (p.empty()) return;
    struct stat st_new {};
    bool have_new = (::stat(p.c_str(), &st_new) == 0);
    for (const auto& existing : out) {
      if (existing == p) return;
      if (have_new) {
        struct stat st_ex {};
        if (::stat(existing.c_str(), &st_ex) == 0 && st_ex.st_dev == st_new.st_dev) {
          return;  // Same card/filesystem (single-SD bind mount)
        }
      }
    }
    out.push_back(p);
  };

  if (cfg.download_storage_mode == DownloadStorageMode::ExternalTf2) {
    if (!ext_root.empty()) out.push_back(ext_root);
    return out;
  }
  if (cfg.download_storage_mode == DownloadStorageMode::InternalTf1) {
    std::error_code ec;
    if (!int_root.empty() && fs::exists(int_root, ec)) {
      out.push_back(int_root);
    } else if (!int_root.empty() && fs::exists("/storage/games-internal", ec)) {
      out.push_back(int_root);
    } else if (!ext_root.empty()) {
      out.push_back(ext_root);
    }
    return out;
  }
  // Auto: TF2 first, then automatic spillover to TF1 (and any additional distinct roots)
  for (const auto& r : cfg.retro_roms_dirs) {
    push_unique_dev(r);
  }
  if (out.empty() && !ext_root.empty()) out.push_back(ext_root);
  return out;
}

StorageInfo QueryStorageInfo(const std::vector<std::string>& rom_roots) {
  StorageInfo info;
  std::vector<std::string> candidates = rom_roots;
  candidates.push_back("/storage");
  candidates.push_back(".");
  for (const auto& dir : candidates) {
    uint64_t tot = 0, fr = 0;
    if (StatFsSingle(dir, &tot, &fr)) {
      info.total_bytes = tot;
      info.free_bytes = fr;
      info.mount_path = dir;
      info.label = "SD Storage";
      info.valid = true;
      return info;
    }
  }
  return info;
}

StorageInfo QueryStorageInfoForConfig(const AppConfig& cfg) {
  StorageInfo info;
  bool dual = HasDistinctDualCards(cfg);
  info.dual_card = dual;

  std::string ext_root = cfg.retro_roms_dirs.size() >= 1 ? cfg.retro_roms_dirs[0] : "/storage/roms";
  std::string int_root = cfg.retro_roms_dirs.size() >= 2 ? cfg.retro_roms_dirs[1] : "";

  if (cfg.download_storage_mode == DownloadStorageMode::ExternalTf2) {
    uint64_t tot = 0, fr = 0;
    if (StatFsSingle(ext_root, &tot, &fr)) {
      info.total_bytes = tot;
      info.free_bytes = fr;
      info.mount_path = ext_root;
      info.label = dual ? "External (TF2)" : "SD Storage (TF2)";
      info.valid = true;
      return info;
    }
    return QueryStorageInfo(cfg.retro_roms_dirs);
  }

  if (cfg.download_storage_mode == DownloadStorageMode::InternalTf1) {
    uint64_t tot = 0, fr = 0;
    std::string target = (!int_root.empty() && StatFsSingle(int_root, &tot, &fr)) ? int_root : ext_root;
    if (StatFsSingle(target, &tot, &fr)) {
      info.total_bytes = tot;
      info.free_bytes = fr;
      info.mount_path = target;
      info.label = dual ? "Internal (TF1)" : "SD Storage (TF1)";
      info.valid = true;
      return info;
    }
    return QueryStorageInfo(cfg.retro_roms_dirs);
  }

  // Auto mode (TF2 -> TF1 spillover): aggregate distinct cards cleanly on dual-SD handhelds!
  if (dual) {
    uint64_t t0 = 0, f0 = 0, t1 = 0, f1 = 0;
    if (StatFsSingle(ext_root, &t0, &f0) && StatFsSingle(int_root, &t1, &f1)) {
      info.total_bytes = t0 + t1;
      info.free_bytes = f0 + f1;
      info.mount_path = ext_root;
      info.label = "Storage (TF2 + TF1)";
      info.detail_line = "TF2 " + FormatBytes(f0) + "  •  TF1 " + FormatBytes(f1) + " free";
      info.valid = true;
      return info;
    }
  }
  info = QueryStorageInfo(cfg.retro_roms_dirs);
  info.dual_card = dual;
  return info;
}

std::string StorageCardTagForPath(const std::string& rom_path, const AppConfig& cfg) {
  if (rom_path.empty() || !HasDistinctDualCards(cfg)) return "";
  std::string ext_root = cfg.retro_roms_dirs[0];
  std::string int_root = cfg.retro_roms_dirs[1];
  if (!int_root.empty() && rom_path.rfind(int_root, 0) == 0) return "TF1";
  if (!ext_root.empty() && rom_path.rfind(ext_root, 0) == 0) return "TF2";
  struct stat st_rom {}, st_ext {}, st_int {};
  if (::stat(rom_path.c_str(), &st_rom) == 0) {
    if (::stat(int_root.c_str(), &st_int) == 0 && st_rom.st_dev == st_int.st_dev) return "TF1";
    if (::stat(ext_root.c_str(), &st_ext) == 0 && st_rom.st_dev == st_ext.st_dev) return "TF2";
  }
  return "";
}

int CountLocalRetroRoms() {
  const char* rom_root = "/storage/roms";
  if (!fs::exists(rom_root)) return 0;
  int count = 0;
  try {
    for (const auto& dir : fs::directory_iterator(rom_root)) {
      if (!dir.is_directory()) continue;
      std::string name = dir.path().filename().string();
      if (name == "moonlight" || name == "ports" || name == "tools") continue;
      for (const auto& f : fs::directory_iterator(dir.path())) {
        if (!f.is_regular_file()) continue;
        std::string fn = f.path().filename().string();
        if (fn.empty() || fn[0] == '.' || fn == "gamelist.xml" || fn == "systeminfo.txt") continue;
        ++count;
        if (count >= 9999) return count;
      }
    }
  } catch (...) {
  }
  return count;
}

std::string FindAssetPath(const std::string& rel_path) {
  std::vector<std::string> roots;
  if (const char* env_dir = std::getenv("KK_GAME_BOX_ASSETS_DIR"); env_dir && env_dir[0] != '\0') {
    roots.emplace_back(env_dir);
  }
  roots.push_back("/storage/.config/kk-game-box/assets");
  roots.push_back("/usr/share/kk-game-box/assets");
  roots.push_back("./assets");
  roots.push_back("../assets");
  for (const auto& r : roots) {
    std::string full = r + "/" + rel_path;
    if (fs::exists(full)) return full;
  }
  return "";
}

std::string FindFontPath(bool bold) {
  std::string bundled = FindAssetPath(bold ? "fonts/NotoSans-Bold.ttf" : "fonts/NotoSans-Regular.ttf");
  if (!bundled.empty()) return bundled;

  const std::vector<std::string> bold_candidates = {
      "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
      "/usr/share/fonts/noto/NotoSans-Bold.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
      "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
      "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
      "/usr/share/emulationstation/resources/fonts/Cabin-Bold.ttf",
      "/usr/share/emulationstation/resources/fonts/Ubuntu-Bold.ttf",
  };
  const std::vector<std::string> reg_candidates = {
      "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
      "/usr/share/fonts/noto/NotoSans-Regular.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/emulationstation/resources/fonts/Cabin-Regular.ttf",
      "/usr/share/emulationstation/resources/fonts/Ubuntu-Regular.ttf",
  };

  for (const auto& p : (bold ? bold_candidates : reg_candidates)) {
    if (fs::exists(p)) return p;
  }
  for (const auto& p : (bold ? reg_candidates : bold_candidates)) {
    if (fs::exists(p)) return p;
  }
  return "";
}

}  // namespace kk
