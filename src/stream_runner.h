#pragma once

#include "models.h"
#include <functional>
#include <sys/types.h>
#include <string>

namespace kk {

struct StreamLaunchParams {
  ServerConfig server;
  GameEntry game;
  int width = 960;
  int height = 544;
  int fps = 60;
  int bitrate_kbps = 15000;
  std::string codec = "h264";
  std::string key_dir;
  std::string moonlight_bin = "/usr/bin/moonlight";
  std::string mapping_path;
  bool sops = false;
  bool quit_app_after = false;
  bool show_stats_hud = false;
};

class StreamRunner {
 public:
  StreamRunner() = default;
  ~StreamRunner();

  // Starts moonlight-embedded asynchronously (non-blocking so hotkey/sleep/overlay work live).
  bool Start(const StreamLaunchParams& params, std::string* out_error = nullptr);

  // Polls whether the stream process is still alive. Returns false if exited (sets out_exit_code).
  bool PollRunning(int* out_exit_code = nullptr);

  // Cleanly terminates moonlight-embedded (does NOT send /cancel).
  void StopActive();

  bool IsRunning() const { return active_pid_ > 0; }
  const StreamLaunchParams& LastParams() const { return last_params_; }

  // Zero-touch Moonlight client pairing against a streaming host.
  // Generates or reuses client.pem/key.pem/uniqueid.dat strictly on-device, spawns
  // `moonlight pair` (moonlight-qt --pin or moonlight-embedded stdout PIN), and invokes
  // `on_pin_ready(pin)` as soon as the host is ready to receive the 4-digit PIN via :pairClient.
  static bool PairWithServer(const ServerConfig& server,
                             const std::string& key_dir,
                             const std::string& moonlight_bin,
                             const std::function<bool(const std::string& pin, std::string* out_err)>& on_pin_ready,
                             std::string* out_error = nullptr);

  // Returns true if client.pem, key.pem, and uniqueid.dat exist in key_dir.
  static bool HasLocalClientCerts(const std::string& key_dir);

  // System helpers (safe fork/execvp, no shell injection)
  static void ShowLaunchOsdToast(bool has_f_button, const std::string& app_title = "KK Game Box");
  static int ReadBrightnessPct();
  static void SetBrightnessPct(int pct);
  static int ReadVolumePct();
  static void SetVolumePct(int pct);
  static void TriggerSystemSleep();
  static void TriggerSystemReboot();
  static void TriggerSystemPowerOff();

 private:
  pid_t active_pid_ = -1;
  StreamLaunchParams last_params_;
};

}  // namespace kk
