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

  // Registers a ScummVM game directory in /storage/.config/scummvm/scummvm.ini (via
  // `/usr/bin/scummvm --add`) and ensures a ROCKNIX-compatible `.scummvm` launcher stub exists
  // under /storage/.config/scummvm/games/. Safe on both TF2 and TF1 ROM roots.
  static bool EnsureScummVmStub(const std::string& game_dir,
                                std::string* out_stub_path,
                                std::string* out_error = nullptr);

  // Removes any `.scummvm` launcher stub and `scummvm.ini` section pointing at `game_dir`.
  static void RemoveScummVmRegistration(const std::string& game_dir);
};

}  // namespace kk
