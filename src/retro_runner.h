#pragma once

#include <string>

namespace kk {

// Launches a local retro ROM directly via ROCKNIX's /usr/bin/runemu.sh using the
// system's default emulator & core (zero core pickers for the player).
class RetroRunner {
 public:
  static int RunBlocking(const std::string& rom_path,
                         const std::string& system_id,
                         const std::string& emulator,
                         const std::string& core,
                         std::string* out_error = nullptr);
};

}  // namespace kk
