#pragma once

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace kk {

// Lightweight background Linux input_event watcher (/dev/input/event*).
// Completely device-agnostic: resolves evdev keycodes from config.json, OS
// environment variables (KK_HOTKEY_{MENU,SELECT,START}_KEY), or ROCKNIX
// system.cfg (key.hotkey.b / key.hotkey.c), falling back to standard Linux
// defaults (BTN_BACK / KEY_F1 / KEY_HOMEPAGE for [F], BTN_SELECT + BTN_START).
class HotkeyWatcher {
 public:
  HotkeyWatcher() = default;
  ~HotkeyWatcher();

  void Start(bool has_f_button,
             const std::string& cfg_menu_key = "",
             const std::string& cfg_select_key = "",
             const std::string& cfg_start_key = "");
  void Stop();

  // Returns true once per hotkey press/hold (clears pending trigger).
  bool ConsumeTriggered();

  // Parses standard Linux evdev key names (e.g. "BTN_TR2", "KEY_F1") or decimal/hex codes.
  // Returns -1 if unrecognized.
  static int ParseEvdevKeyCode(const std::string& spec);

 private:
  void Loop();

  bool has_f_button_ = false;
  std::vector<int> menu_codes_;
  int select_code_ = -1;
  int start_code_ = -1;
  std::atomic<bool> running_{false};
  std::atomic<bool> triggered_{false};
  std::thread thread_;
};

}  // namespace kk
