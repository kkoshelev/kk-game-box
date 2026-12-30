#include "hotkey_watcher.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/input.h>
#include <poll.h>
#include <sstream>
#include <unordered_map>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace kk {

namespace {

bool DeviceHasGamepadKeys(int fd) {
  unsigned long evbits[1] = {0};
  if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) return false;
  return (evbits[0] & (1UL << EV_KEY)) != 0;
}

std::string Trim(std::string s) {
  auto ws = [](unsigned char c) { return std::isspace(c) != 0; };
  while (!s.empty() && ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && ws(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string ReadEnvString(const char* name) {
  const char* v = std::getenv(name);
  return v ? Trim(v) : std::string();
}

std::string ReadSystemCfgValue(const std::string& key) {
  const char* paths[] = {
      "/storage/.config/system/configs/system.cfg",
      "/usr/config/system/configs/system.cfg",
  };
  const std::string prefix = key + "=";
  for (const char* p : paths) {
    std::ifstream f(p);
    if (!f) continue;
    std::string line;
    std::string found;
    while (std::getline(f, line)) {
      if (line.rfind(prefix, 0) == 0) {
        std::string val = Trim(line.substr(prefix.size()));
        if (!val.empty()) found = val;
      }
    }
    if (!found.empty()) return found;
  }
  return "";
}

std::vector<int> ParseKeyList(const std::string& spec) {
  std::vector<int> out;
  std::stringstream ss(spec);
  std::string item;
  while (std::getline(ss, item, ',')) {
    int code = HotkeyWatcher::ParseEvdevKeyCode(item);
    if (code >= 0 && std::find(out.begin(), out.end(), code) == out.end()) {
      out.push_back(code);
    }
  }
  return out;
}

}  // namespace

int HotkeyWatcher::ParseEvdevKeyCode(const std::string& spec) {
  std::string s = Trim(spec);
  if (s.empty()) return -1;

  // Numeric (decimal or 0x hex)
  if (std::isdigit(static_cast<unsigned char>(s[0]))) {
    try {
      size_t pos = 0;
      int v = std::stoi(s, &pos, 0);
      if (pos == s.size() && v >= 0) return v;
    } catch (...) {
    }
  }

  std::string up = s;
  std::transform(up.begin(), up.end(), up.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

  static const std::unordered_map<std::string, int> kNames = {
      {"BTN_SOUTH", BTN_SOUTH},
      {"BTN_EAST", BTN_EAST},
      {"BTN_C", BTN_C},
      {"BTN_NORTH", BTN_NORTH},
      {"BTN_WEST", BTN_WEST},
      {"BTN_Z", BTN_Z},
      {"BTN_TL", BTN_TL},
      {"BTN_TR", BTN_TR},
      {"BTN_TL2", BTN_TL2},
      {"BTN_TR2", BTN_TR2},
      {"BTN_SELECT", BTN_SELECT},
      {"BTN_START", BTN_START},
      {"BTN_MODE", BTN_MODE},
      {"BTN_THUMBL", BTN_THUMBL},
      {"BTN_THUMBR", BTN_THUMBR},
      {"BTN_BACK", BTN_BACK},
      {"BTN_EXTRA", BTN_EXTRA},
      {"BTN_TRIGGER_HAPPY1", BTN_TRIGGER_HAPPY1},
      {"BTN_TRIGGER_HAPPY2", BTN_TRIGGER_HAPPY2},
      {"BTN_TRIGGER_HAPPY3", BTN_TRIGGER_HAPPY3},
      {"BTN_TRIGGER_HAPPY4", BTN_TRIGGER_HAPPY4},
      {"BTN_TRIGGER_HAPPY5", BTN_TRIGGER_HAPPY5},
      {"BTN_TRIGGER_HAPPY6", BTN_TRIGGER_HAPPY6},
      {"KEY_ESC", KEY_ESC},
      {"KEY_F1", KEY_F1},
      {"KEY_F2", KEY_F2},
      {"KEY_F3", KEY_F3},
      {"KEY_F4", KEY_F4},
      {"KEY_F12", KEY_F12},
      {"KEY_HOME", KEY_HOME},
      {"KEY_HOMEPAGE", KEY_HOMEPAGE},
      {"KEY_MENU", KEY_MENU},
      {"KEY_BACK", KEY_BACK},
  };
  auto it = kNames.find(up);
  return (it != kNames.end()) ? it->second : -1;
}

HotkeyWatcher::~HotkeyWatcher() {
  Stop();
}

void HotkeyWatcher::Start(bool has_f_button,
                          const std::string& cfg_menu_key,
                          const std::string& cfg_select_key,
                          const std::string& cfg_start_key) {
  has_f_button_ = has_f_button;

  // Menu ([F]) key precedence: config.json -> KK_HOTKEY_MENU_KEY env -> standard defaults
  std::string menu_spec = Trim(cfg_menu_key);
  if (menu_spec.empty()) menu_spec = ReadEnvString("KK_HOTKEY_MENU_KEY");
  menu_codes_ = ParseKeyList(menu_spec);
  if (menu_codes_.empty()) {
    menu_codes_ = {BTN_BACK, KEY_F1, KEY_HOMEPAGE};
  }

  // SELECT key precedence: config.json -> KK_HOTKEY_SELECT_KEY -> ROCKNIX system.cfg key.hotkey.b -> BTN_SELECT
  std::string sel_spec = Trim(cfg_select_key);
  if (sel_spec.empty()) sel_spec = ReadEnvString("KK_HOTKEY_SELECT_KEY");
  if (sel_spec.empty()) sel_spec = ReadSystemCfgValue("key.hotkey.b");
  select_code_ = ParseEvdevKeyCode(sel_spec);
  if (select_code_ < 0) select_code_ = BTN_SELECT;

  // START key precedence: config.json -> KK_HOTKEY_START_KEY -> ROCKNIX system.cfg key.hotkey.c -> BTN_START
  std::string st_spec = Trim(cfg_start_key);
  if (st_spec.empty()) st_spec = ReadEnvString("KK_HOTKEY_START_KEY");
  if (st_spec.empty()) st_spec = ReadSystemCfgValue("key.hotkey.c");
  start_code_ = ParseEvdevKeyCode(st_spec);
  if (start_code_ < 0) start_code_ = BTN_START;

  std::fprintf(stderr, "[hotkey] has_f=%d menu_code0=%d select=%d start=%d\n",
               has_f_button_ ? 1 : 0, menu_codes_.empty() ? -1 : menu_codes_[0],
               select_code_, start_code_);
  std::fflush(stderr);

  if (running_.exchange(true)) return;
  thread_ = std::thread(&HotkeyWatcher::Loop, this);
}

void HotkeyWatcher::Stop() {
  if (!running_.exchange(false)) return;
  if (thread_.joinable()) thread_.join();
}

bool HotkeyWatcher::ConsumeTriggered() {
  return triggered_.exchange(false);
}

void HotkeyWatcher::Loop() {
  std::vector<int> fds;
  if (fs::exists("/dev/input")) {
    try {
      for (const auto& entry : fs::directory_iterator("/dev/input")) {
        std::string name = entry.path().filename().string();
        if (name.rfind("event", 0) != 0) continue;
        int fd = open(entry.path().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (DeviceHasGamepadKeys(fd)) {
          fds.push_back(fd);
        } else {
          close(fd);
        }
      }
    } catch (...) {
    }
  }

  if (fds.empty()) return;

  bool select_down = false;
  bool start_down = false;
  bool combo_fired = false;
  auto combo_start = std::chrono::steady_clock::now();
  auto last_fire = std::chrono::steady_clock::now() - std::chrono::seconds(5);

  auto fire = [&]() {
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_fire).count() >= 600) {
      last_fire = now;
      triggered_.store(true);
    }
  };

  while (running_.load()) {
    std::vector<pollfd> pfds;
    pfds.reserve(fds.size());
    for (int fd : fds) pfds.push_back(pollfd{fd, POLLIN, 0});

    int ret = poll(pfds.data(), pfds.size(), 80);
    if (ret > 0) {
      for (const auto& p : pfds) {
        if (!(p.revents & POLLIN)) continue;
        struct input_event ev{};
        while (read(p.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
          if (ev.type != EV_KEY) continue;

          if (has_f_button_ && ev.value == 1 &&
              std::find(menu_codes_.begin(), menu_codes_.end(), static_cast<int>(ev.code)) !=
                  menu_codes_.end()) {
            fire();
          }

          if (static_cast<int>(ev.code) == select_code_) {
            select_down = (ev.value != 0);
            if (!select_down) combo_fired = false;
            else if (start_down) combo_start = std::chrono::steady_clock::now();
          } else if (static_cast<int>(ev.code) == start_code_) {
            start_down = (ev.value != 0);
            if (!start_down) combo_fired = false;
            else if (select_down) combo_start = std::chrono::steady_clock::now();
          }
        }
      }
    }

    // Universal combo: Hold SELECT + START for 1.2s
    if (select_down && start_down && !combo_fired) {
      auto now = std::chrono::steady_clock::now();
      if (std::chrono::duration_cast<std::chrono::milliseconds>(now - combo_start).count() >= 1200) {
        combo_fired = true;
        fire();
      }
    }
  }

  for (int fd : fds) close(fd);
}

}  // namespace kk
