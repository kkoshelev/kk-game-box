#include "app.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
  kk::LaunchOptions opts;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--demo") {
      opts.demo_mode = true;
    } else if (arg == "--width" && i + 1 < argc) {
      opts.width = std::atoi(argv[++i]);
    } else if (arg == "--height" && i + 1 < argc) {
      opts.height = std::atoi(argv[++i]);
    } else if (arg == "--model" && i + 1 < argc) {
      opts.override_model = argv[++i];
    } else if (arg == "--config" && i + 1 < argc) {
      opts.config_path = argv[++i];
    } else if (arg == "--screenshot" && i + 1 < argc) {
      opts.screenshot_path = argv[++i];
    } else if (arg == "--view" && i + 1 < argc) {
      opts.demo_view = argv[++i];
    } else if (arg == "--demo-covers" && i + 1 < argc) {
      opts.demo_covers_dir = argv[++i];
    } else if (arg == "--offline") {
      opts.demo_offline = true;
    } else if (arg == "--streaming-mode" && i + 1 < argc) {
      opts.demo_streaming_mode = argv[++i];
    } else if (arg == "--help" || arg == "-h") {
      std::printf(
          "Usage: kk-game-box [--demo] [--offline] [--streaming-mode auto|show|hide]\n"
          "                   [--width W --height H] [--model NAME] [--config PATH]\n"
          "                   [--screenshot OUT.png --view retro|streaming|settings|help|...]\n");
      return 0;
    }
  }

  kk::App app(opts);
  return app.Run();
}
