#include "wifi_manager.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace kk {

namespace {

std::string g_wifi_interface_override;

std::string DetectWifiInterface() {
  if (!g_wifi_interface_override.empty() &&
      fs::exists("/sys/class/net/" + g_wifi_interface_override)) {
    return g_wifi_interface_override;
  }
  if (!fs::exists("/sys/class/net")) return "";
  try {
    for (const auto& entry : fs::directory_iterator("/sys/class/net")) {
      std::string name = entry.path().filename().string();
      if (fs::exists(entry.path() / "wireless") ||
          name.rfind("wlan", 0) == 0 || name.rfind("wlp", 0) == 0 || name.rfind("wlx", 0) == 0) {
        return name;
      }
    }
  } catch (...) {
  }
  return "";
}

// Safe execvp helper (zero shell invocation -> immune to SSID/password metacharacters).
int RunExecCapture(const std::vector<std::string>& args, std::string* out_combined) {
  int pipefd[2];
  if (pipe(pipefd) != 0) return -1;

  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return -1;
  }

  if (pid == 0) {
    close(pipefd[0]);
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[1]);

    int devnull = open("/dev/null", O_RDONLY);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      close(devnull);
    }

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    execvp(argv[0], argv.data());
    _exit(127);
  }

  close(pipefd[1]);
  std::string buf;
  std::array<char, 512> chunk{};
  ssize_t n = 0;
  while ((n = read(pipefd[0], chunk.data(), chunk.size())) > 0) {
    buf.append(chunk.data(), static_cast<size_t>(n));
    if (buf.size() > 256 * 1024) break;
  }
  close(pipefd[0]);

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) break;
  }

  if (out_combined) *out_combined = buf;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

// Splits nmcli terse `-t` line respecting `\:`, `\\` escaping.
std::vector<std::string> SplitNmcliTerse(const std::string& line) {
  std::vector<std::string> fields;
  std::string cur;
  bool esc = false;
  for (char c : line) {
    if (esc) {
      cur.push_back(c);
      esc = false;
    } else if (c == '\\') {
      esc = true;
    } else if (c == ':') {
      fields.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  fields.push_back(cur);
  return fields;
}

std::string FirstNonEmptyLine(const std::string& s) {
  std::istringstream iss(s);
  std::string line;
  while (std::getline(iss, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (!line.empty()) return line;
  }
  return "";
}

}  // namespace

void WifiManager::SetInterface(const std::string& ifname) {
  g_wifi_interface_override = ifname;
}

std::vector<WifiNetwork> WifiManager::Scan(bool rescan) {
  // 1. Query saved wireless profiles first
  std::unordered_set<std::string> saved_ssids;
  std::string saved_out;
  if (RunExecCapture({"nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"}, &saved_out) == 0) {
    std::istringstream iss(saved_out);
    std::string line;
    while (std::getline(iss, line)) {
      auto f = SplitNmcliTerse(line);
      if (f.size() >= 2 && f[1] == "802-11-wireless" && !f[0].empty()) {
        saved_ssids.insert(f[0]);
      }
    }
  }

  // 2. Query nearby Wi-Fi scan list
  std::string ifname = DetectWifiInterface();
  if (rescan) {
    std::vector<std::string> rescan_cmd = {"nmcli", "-w", "10", "dev", "wifi", "rescan"};
    if (!ifname.empty()) {
      rescan_cmd.push_back("ifname");
      rescan_cmd.push_back(ifname);
    }
    RunExecCapture(rescan_cmd, nullptr);
  }

  std::string scan_out;
  std::vector<std::string> cmd = {
      "nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list",
      "--rescan", "no"};
  if (!ifname.empty()) {
    cmd.push_back("ifname");
    cmd.push_back(ifname);
  }
  RunExecCapture(cmd, &scan_out);

  std::unordered_map<std::string, WifiNetwork> by_ssid;
  std::istringstream iss(scan_out);
  std::string line;
  while (std::getline(iss, line)) {
    auto f = SplitNmcliTerse(line);
    if (f.size() < 4) continue;
    std::string ssid = f[1];
    if (ssid.empty()) continue;  // skip hidden blank SSIDs

    bool active = (f[0] == "*");
    int sig = 0;
    try {
      sig = std::stoi(f[2]);
    } catch (...) {
      sig = 0;
    }
    bool sec = (!f[3].empty() && f[3] != "--");

    auto it = by_ssid.find(ssid);
    if (it == by_ssid.end()) {
      WifiNetwork net;
      net.ssid = ssid;
      net.signal_pct = sig;
      net.secured = sec;
      net.connected = active;
      net.saved = (saved_ssids.count(ssid) > 0) || active;
      net.in_range = true;
      by_ssid[ssid] = std::move(net);
    } else {
      // Deduplicate multi-BSSID APs keeping strongest signal & active flag
      it->second.signal_pct = std::max(it->second.signal_pct, sig);
      it->second.connected = it->second.connected || active;
      it->second.saved = it->second.saved || active;
    }
  }

  // 3. Append out-of-range saved networks so users can still Forget them
  for (const auto& s : saved_ssids) {
    if (by_ssid.find(s) == by_ssid.end()) {
      WifiNetwork net;
      net.ssid = s;
      net.signal_pct = 0;
      net.secured = true;
      net.connected = false;
      net.saved = true;
      net.in_range = false;
      by_ssid[s] = std::move(net);
    }
  }

  std::vector<WifiNetwork> result;
  result.reserve(by_ssid.size());
  for (auto& kv : by_ssid) result.push_back(std::move(kv.second));

  // Sort: Connected first -> Saved in-range -> In-range by signal -> Saved out-of-range
  std::sort(result.begin(), result.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
    if (a.connected != b.connected) return a.connected > b.connected;
    if (a.in_range != b.in_range) return a.in_range > b.in_range;
    if (a.saved != b.saved) return a.saved > b.saved;
    if (a.signal_pct != b.signal_pct) return a.signal_pct > b.signal_pct;
    return a.ssid < b.ssid;
  });

  return result;
}

bool WifiManager::Connect(const std::string& ssid,
                          const std::string& password,
                          bool already_saved,
                          std::string* out_error) {
  if (ssid.empty()) return false;
  std::string ifname = DetectWifiInterface();
  std::string out;
  int rc = -1;

  if (already_saved && password.empty()) {
    rc = RunExecCapture({"nmcli", "-w", "25", "connection", "up", "id", ssid}, &out);
  } else {
    // Match ROCKNIX wifictl: purge stale profile, connect with ifname + timeout, persist PSK flag 0
    RunExecCapture({"nmcli", "connection", "delete", "id", ssid}, nullptr);
    std::vector<std::string> cmd = {"nmcli", "-w", "30", "device", "wifi", "connect", ssid};
    if (!password.empty()) {
      cmd.push_back("password");
      cmd.push_back(password);
    }
    if (!ifname.empty()) {
      cmd.push_back("ifname");
      cmd.push_back(ifname);
    }
    rc = RunExecCapture(cmd, &out);
    if (rc == 0 && !password.empty()) {
      RunExecCapture({"nmcli", "connection", "modify", ssid, "wifi-sec.psk-flags", "0"}, nullptr);
    }
  }

  if (rc == 0) return true;
  if (out_error) {
    std::string msg = FirstNonEmptyLine(out);
    *out_error = msg.empty() ? "Connection failed" : msg;
  }
  return false;
}

bool WifiManager::Disconnect(const std::string& ssid, std::string* out_error) {
  if (ssid.empty()) return false;
  std::string out;
  int rc = RunExecCapture({"nmcli", "connection", "down", "id", ssid}, &out);
  if (rc == 0) return true;
  if (out_error) *out_error = FirstNonEmptyLine(out);
  return false;
}

bool WifiManager::Forget(const std::string& ssid, std::string* out_error) {
  if (ssid.empty()) return false;
  std::string out;
  int rc = RunExecCapture({"nmcli", "connection", "delete", "id", ssid}, &out);
  if (rc == 0) return true;
  if (out_error) *out_error = FirstNonEmptyLine(out);
  return false;
}

}  // namespace kk
