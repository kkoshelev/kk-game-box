#pragma once

#include "models.h"
#include <string>
#include <vector>

namespace kk {

class WifiManager {
 public:
  // Optional override for Wi-Fi interface name (empty = auto-detect wlan*/wlp*).
  static void SetInterface(const std::string& ifname);

  // Scans nearby Wi-Fi networks and merges saved NetworkManager profiles.
  // Safe fork/execvp nmcli invocation (no shell interpolation).
  static std::vector<WifiNetwork> Scan(bool rescan);

  // Connects to a saved or new Wi-Fi network.
  static bool Connect(const std::string& ssid,
                      const std::string& password,
                      bool already_saved,
                      std::string* out_error = nullptr);

  // Disconnects active Wi-Fi profile.
  static bool Disconnect(const std::string& ssid, std::string* out_error = nullptr);

  // Permanently deletes a saved NetworkManager Wi-Fi profile.
  static bool Forget(const std::string& ssid, std::string* out_error = nullptr);
};

}  // namespace kk
