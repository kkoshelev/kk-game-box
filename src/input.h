#pragma once

#include <SDL.h>
#include <string>
#include <vector>

namespace kk {

enum class Action {
  None,
  Left,
  Right,
  Up,
  Down,
  Confirm,   // A / Enter
  Back,      // B / Escape
  ActionX,   // X
  ActionY,   // Y / R
  TabPrev,   // L1 / [
  TabNext,   // R1 / ]
  PagePrev,  // L2 / PageUp
  PageNext,  // R2 / PageDown
  Start,     // START / Tab
  Select,    // SELECT / F / /
  Quit,      // Window close / Ctrl+Q
};

class InputManager {
 public:
  InputManager() = default;
  ~InputManager();

  void Init(const std::string& gamecontrollerdb_path);
  void Shutdown();

  // Polls all pending SDL events and returns high-level UI actions.
  std::vector<Action> Poll();

 private:
  void OpenConnectedControllers();
  void CloseControllers();

  std::vector<SDL_GameController*> controllers_;
  int stick_dir_x_ = 0;
  int stick_dir_y_ = 0;
  bool trig_l_down_ = false;
  bool trig_r_down_ = false;
  uint32_t last_stick_move_ms_ = 0;
};

}  // namespace kk
