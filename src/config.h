#pragma once

#include "models.h"
#include <string>

namespace kk {

DeviceProfile DetectDeviceProfile(const std::string& override_model = "");
LayoutMode SelectLayoutMode(int width, int height);

AppConfig LoadAppConfig(const std::string& config_path = "");
bool SaveAppConfig(const AppConfig& cfg, const std::string& config_path = "");

// Atomically persists a Bearer token file with chmod 0600.
bool WriteSecureTokenFile(const std::string& path, const std::string& token);

// Applies an enrollment provisioning bundle to cfg, persists deviceToken (0600) & config.json.
bool ApplyEnrollmentProvisioning(AppConfig* cfg, const EnrollmentProvisioning& prov,
                                 const std::string& config_path = "");

// Clears enrolled server tokens and server configuration locally and persists config.json.
bool ClearEnrolledCredentials(AppConfig* cfg, const std::string& config_path = "");

// Reads Wi-Fi (nmcli) and battery (/sys/class/power_supply) status quickly.
WifiStatus QueryWifiStatus();
BatteryStatus QueryBatteryStatus();
StorageInfo QueryStorageInfo(const std::vector<std::string>& rom_roots);
StorageInfo QueryStorageInfoForConfig(const AppConfig& cfg);
// Ordered writable candidate ROM roots according to cfg.download_storage_mode (deduplicated by st_dev).
std::vector<std::string> OrderedDownloadRomRoots(const AppConfig& cfg);
// Returns "TF2" / "TF1" tag for a local ROM path when two distinct ROM cards exist, else "".
std::string StorageCardTagForPath(const std::string& rom_path, const AppConfig& cfg);
int CountLocalRetroRoms();

// Finds a readable Sans font and bundled assets on ROCKNIX or desktop Linux.
std::string FindFontPath(bool bold);
std::string FindAssetPath(const std::string& rel_path);

}  // namespace kk
