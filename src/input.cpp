#include "input.h"

#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;

namespace kk {

InputManager::~InputManager() {
  Shutdown();
}

void InputManager::Init(const std::string& gamecontrollerdb_path) {
  // Load system defaults first, then user/moonlight overrides LAST so later
  // SDL_GameControllerAddMappingsFromFile() calls take precedence for the same GUID.
  std::vector<std::string> db_paths;
  db_paths.push_back("/usr/config/SDL-GameControllerDB/gamecontrollerdb.txt");
  db_paths.push_back("/usr/share/moonlight/gamecontrollerdb.txt");
  db_paths.push_back("/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt");
  if (const char* env_db = std::getenv("SDL_GAMECONTROLLERCONFIG_FILE")) {
    if (*env_db) db_paths.emplace_back(env_db);
  }
  db_paths.push_back("/storage/.config/moonlight/gamecontrollerdb.txt");
  if (!gamecontrollerdb_path.empty() &&
      gamecontrollerdb_path != "/storage/.config/moonlight/gamecontrollerdb.txt") {
    db_paths.push_back(gamecontrollerdb_path);
  }
  for (const auto& p : db_paths) {
    if (!p.empty() && fs::exists(p)) {
      SDL_GameControllerAddMappingsFromFile(p.c_str());
    }
  }
  OpenConnectedControllers();
}

void InputManager::Shutdown() {
  CloseControllers();
}

void InputManager::OpenConnectedControllers() {
  CloseControllers();
  int n = SDL_NumJoysticks();
  for (int i = 0; i < n; ++i) {
    if (SDL_IsGameController(i)) {
      SDL_GameController* gc = SDL_GameControllerOpen(i);
      if (gc) {
        std::fprintf(stderr, "[input] opened controller %d: %s\n", i, SDL_GameControllerName(gc));
        std::fflush(stderr);
        controllers_.push_back(gc);
      }
    }
  }
}

void InputManager::CloseControllers() {
  for (auto* gc : controllers_) {
    SDL_GameControllerClose(gc);
  }
  controllers_.clear();
}

std::vector<Action> InputManager::Poll() {
  std::vector<Action> out;
  SDL_Event ev;
  while (SDL_PollEvent(&ev)) {
    switch (ev.type) {
      case SDL_QUIT:
        out.push_back(Action::Quit);
        break;
      case SDL_CONTROLLERDEVICEADDED:
      case SDL_CONTROLLERDEVICEREMOVED:
        OpenConnectedControllers();
        break;
      case SDL_CONTROLLERBUTTONDOWN:
        switch (ev.cbutton.button) {
          case SDL_CONTROLLER_BUTTON_DPAD_LEFT: out.push_back(Action::Left); break;
          case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: out.push_back(Action::Right); break;
          case SDL_CONTROLLER_BUTTON_DPAD_UP: out.push_back(Action::Up); break;
          case SDL_CONTROLLER_BUTTON_DPAD_DOWN: out.push_back(Action::Down); break;
          // Nintendo/Anbernic physical right button is A (SDL reports EAST/B on some maps, SOUTH/A on others);
          // ROCKNIX SDL_GameController maps physical confirm -> A (SOUTH) or B depending on kernel;
          // Standard ROCKNIX ES/SDL mapping uses A=confirm, B=back.
          case SDL_CONTROLLER_BUTTON_A: out.push_back(Action::Confirm); break;
          case SDL_CONTROLLER_BUTTON_B: out.push_back(Action::Back); break;
          case SDL_CONTROLLER_BUTTON_X: out.push_back(Action::ActionX); break;
          case SDL_CONTROLLER_BUTTON_Y: out.push_back(Action::ActionY); break;
          case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: out.push_back(Action::TabPrev); break;
          case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: out.push_back(Action::TabNext); break;
          case SDL_CONTROLLER_BUTTON_START: out.push_back(Action::Start); break;
          case SDL_CONTROLLER_BUTTON_BACK: out.push_back(Action::Select); break;
          default: break;
        }
        break;
      case SDL_CONTROLLERAXISMOTION: {
        constexpr int kDeadzone = 18000;
        constexpr uint32_t kRepeatMs = 210;
        uint32_t now = SDL_GetTicks();
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
          int dir = (ev.caxis.value < -kDeadzone) ? -1 : (ev.caxis.value > kDeadzone ? 1 : 0);
          if (dir != 0 && (dir != stick_dir_x_ || now - last_stick_move_ms_ > kRepeatMs)) {
            out.push_back(dir < 0 ? Action::Left : Action::Right);
            last_stick_move_ms_ = now;
          }
          stick_dir_x_ = dir;
        } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
          int dir = (ev.caxis.value < -kDeadzone) ? -1 : (ev.caxis.value > kDeadzone ? 1 : 0);
          if (dir != 0 && (dir != stick_dir_y_ || now - last_stick_move_ms_ > kRepeatMs)) {
            out.push_back(dir < 0 ? Action::Up : Action::Down);
            last_stick_move_ms_ = now;
          }
          stick_dir_y_ = dir;
        } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
          bool pressed = (ev.caxis.value > 16000);
          if (pressed && !trig_l_down_) out.push_back(Action::PagePrev);
          trig_l_down_ = pressed;
        } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
          bool pressed = (ev.caxis.value > 16000);
          if (pressed && !trig_r_down_) out.push_back(Action::PageNext);
          trig_r_down_ = pressed;
        }
        break;
      }
      case SDL_KEYDOWN:
        if (ev.key.repeat &&
            ev.key.keysym.sym != SDLK_LEFT && ev.key.keysym.sym != SDLK_RIGHT &&
            ev.key.keysym.sym != SDLK_UP && ev.key.keysym.sym != SDLK_DOWN) {
          break;
        }
        switch (ev.key.keysym.sym) {
          case SDLK_LEFT: case SDLK_a: out.push_back(Action::Left); break;
          case SDLK_RIGHT: case SDLK_d: out.push_back(Action::Right); break;
          case SDLK_UP: case SDLK_w: out.push_back(Action::Up); break;
          case SDLK_DOWN: case SDLK_s: out.push_back(Action::Down); break;
          case SDLK_RETURN: case SDLK_SPACE: out.push_back(Action::Confirm); break;
          case SDLK_ESCAPE: case SDLK_BACKSPACE: out.push_back(Action::Back); break;
          case SDLK_x: out.push_back(Action::ActionX); break;
          case SDLK_y: case SDLK_r: out.push_back(Action::ActionY); break;
          case SDLK_LEFTBRACKET: case SDLK_q: out.push_back(Action::TabPrev); break;
          case SDLK_RIGHTBRACKET: case SDLK_e: out.push_back(Action::TabNext); break;
          case SDLK_PAGEUP: out.push_back(Action::PagePrev); break;
          case SDLK_PAGEDOWN: out.push_back(Action::PageNext); break;
          case SDLK_TAB: out.push_back(Action::Start); break;
          case SDLK_f: case SDLK_SLASH: out.push_back(Action::Select); break;
          case SDLK_F4: out.push_back(Action::Quit); break;
          default: break;
        }
        break;
      default:
        break;
    }
  }
  return out;
}

}  // namespace kk
