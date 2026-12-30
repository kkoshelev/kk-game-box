#pragma once

#include "models.h"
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
