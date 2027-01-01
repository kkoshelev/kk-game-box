#pragma once

#include "gfx.h"
#include "models.h"
#include "retro_library.h"
#include "video_preview.h"

#include <SDL.h>
#include <SDL_ttf.h>
#include <string>
#include <unordered_map>

namespace kk {

enum class SettingsView {
  Menu = 0,
  Wifi = 1,
  Server = 2,
  Streaming = 3,
  DisplayAudio = 4,
  RetroLib = 5,
  System = 6,
  ManageStorage = 7,
};

struct UiState {
  Tab active_tab = Tab::Retro;
  int selected_game = 0;
  int scroll_row = 0;

  ModalType modal = ModalType::None;
  int modal_focus = 0;  // 0 = primary/left, 1 = secondary/right
  GameEntry modal_game;
  std::string modal_active_app;
  std::string modal_status_line;
  int wake_elapsed_secs = 0;
  bool wake_failed = false;

  // Retro tab state (Systems Grid -> Games List + Preview -> START Info)
  bool retro_in_games = false;
  int retro_sys_selected = 0;
  int retro_sys_scroll_row = 0;
  int retro_game_selected = 0;
  int retro_game_scroll_top = 0;
  uint32_t retro_sel_changed_ms = 0;
  std::string retro_jump_letter;
  uint32_t retro_jump_until_ms = 0;
  int retro_info_scroll = 0;
  std::string retro_status_banner;
  uint32_t retro_status_until_ms = 0;
  bool retro_scanning = false;

  // Separate Game Store view state (entered via (X) from Retro)
  bool store_open = false;
  bool store_in_games = false;
  bool store_loading = false;
  std::string store_error_badge;
  std::string store_error_title;
  std::string store_error_body;
  std::vector<StoreSystem> store_systems;
  int store_sys_selected = 0;
  int store_sys_scroll_row = 0;
  std::string store_active_sys_id;
  std::string store_active_sys_name;
  std::string store_search_query;
  bool store_hide_installed = false;
  std::vector<StoreGame> store_games;
  int store_games_skip = 0;
  int store_games_total = 0;
  std::vector<StoreLetterBucket> store_letters;
  int store_game_selected = 0;
  int store_game_scroll_top = 0;
  uint32_t store_sel_changed_ms = 0;
  std::string store_preview_art_path;
  std::string store_preview_video_path;
  bool store_video_loading = false;
  std::string store_toast_msg;
  bool store_toast_error = false;
  uint32_t store_toast_until_ms = 0;
  std::string store_search_draft;

  // Dynamic [↓] Downloads tab state
  int dl_selected = 0;
  int dl_scroll_top = 0;

  // Local storage & delete confirmation state
  StorageInfo storage;
  std::vector<RetroGame> storage_games;
  int storage_selected = 0;
  int storage_scroll_top = 0;
  RetroGame delete_target_game;
  bool delete_from_storage_page = false;

  // Unified Settings tab state
  SettingsView settings_view = SettingsView::Menu;
  int settings_selected = 0;
  int settings_sub_focus = 0;

  // Wi-Fi sub-screen & OSK state
  int wifi_selected = 0;
  bool wifi_kbd_open = false;  // Compact 4:3 step 2 full-width keyboard
  bool wifi_focus_kbd = false; // Wide 16:9 focus toggle between network list & OSK
  std::string wifi_target_ssid = "HomeWiFi-5G";
  std::string wifi_password;
  bool wifi_show_pw = false;
  std::string wifi_status_banner;
  int osk_row = 1;
  int osk_col = 2;
  bool osk_shift = true;

  // In-Game Menu & Welcome Back modal state
  int game_menu_focus = 0;
  bool game_menu_quality_dirty = false;
  int brightness_pct = 78;
  int volume_pct = 72;
  int live_fps = 60;
  int live_ms = 12;
  int resume_remaining_secs = 220;

  // Server enrollment & account state
  std::string enroll_url_draft;
  std::string enroll_user_code;
  std::string enroll_verification_uri;
  std::string enroll_verification_uri_complete;
  std::string enroll_status_line;
  bool enroll_starting = false;
  bool enroll_failed = false;
  int enroll_expires_remaining = 0;
  std::string server_status_banner;

  std::string error_title;
  std::string error_body;
  uint32_t anim_tick_ms = 0;
};

class UiRenderer {
 public:
  UiRenderer() = default;
  ~UiRenderer();

  bool Init(SDL_Renderer* renderer, int width, int height, const std::string& brand_icon_path = "");
  void SetBrandIconPath(const std::string& brand_icon_path);
  void Shutdown();
  void Resize(int width, int height);

  LayoutMode Mode() const { return mode_; }
  int Columns() const { return mode_ == LayoutMode::Wide16x9 ? 4 : 3; }
  int RetroSystemCols() const { return mode_ == LayoutMode::Wide16x9 ? 4 : 2; }
  int RetroSystemRows() const { return mode_ == LayoutMode::Wide16x9 ? 2 : 3; }
  int RetroGameVisibleRows() const { return mode_ == LayoutMode::Wide16x9 ? 10 : 8; }
  int StoreGameVisibleRows() const { return (mode_ == LayoutMode::Wide16x9 && height_ >= 520) ? 9 : 8; }

  void Render(const SystemSnapshot& snap,
              const RetroLibrary& retro,
              const DownloadSnapshot& downloads,
              VideoPreviewPlayer* video_preview,
              const DeviceProfile& device,
              const AppConfig& cfg,
              const UiState& ui);

  bool SaveScreenshotPng(const std::string& path);

 private:
  void LoadFonts();
  void FreeFonts();

  int MeasureTextWidth(TTF_Font* font, const std::string& text);
  std::vector<std::string> WrapLines(TTF_Font* font, const std::string& text, int max_w);
  void DrawText(TTF_Font* font, const std::string& text, int x, int y, uint32_t rgb,
                uint8_t a = 255, int max_w = 0, bool center_x = false);
  void DrawTextRotated(TTF_Font* font, const std::string& text, int cx, int cy,
                       double angle_deg, uint32_t rgb, uint8_t a = 255);
  void DrawWrappedText(TTF_Font* font, const std::string& text, int x, int y, int max_w,
                       int line_h, int max_lines, uint32_t rgb, uint8_t a = 255,
                       bool center_x = false);
  void DrawHairline(int x1, int y, int x2, uint32_t rgb, uint8_t a = 255);
  void DrawScrollbar(int x, int y, int h, float thumb_frac, float pos_frac);

  int DrawCircleGlyph(int x, int cy, const std::string& ch, uint32_t border_rgb,
                      uint32_t text_rgb, int radius = 12);
  int DrawKeycapGlyph(int x, int cy, const std::string& label, int h,
                      uint32_t fill_rgb, uint8_t fill_a, uint32_t border_rgb,
                      uint32_t text_rgb, TTF_Font* font = nullptr);

  // Screens & modals
  void RenderTopBar(const SystemSnapshot& snap, const DownloadSnapshot& downloads,
                    const AppConfig& cfg, const UiState& ui);
  void RenderBottomBar(const SystemSnapshot& snap, const RetroLibrary& retro,
                       const DownloadSnapshot& downloads, const DeviceProfile& device,
                       const AppConfig& cfg, const UiState& ui);
  void RenderStreamingTab(const SystemSnapshot& snap, const DeviceProfile& device,
                          const AppConfig& cfg, const UiState& ui);
  void RenderRetroTab(const SystemSnapshot& snap, const RetroLibrary& retro,
                      const DownloadSnapshot& downloads, VideoPreviewPlayer* video_preview,
                      const DeviceProfile& device, const AppConfig& cfg, const UiState& ui);
  void RenderRetroSystemsGrid(const SystemSnapshot& snap, const RetroLibrary& retro,
                              const DownloadSnapshot& downloads, const AppConfig& cfg,
                              const UiState& ui);
  void RenderRetroGamesBrowser(const SystemSnapshot& snap, const RetroLibrary& retro,
                               const DownloadSnapshot& downloads,
                               VideoPreviewPlayer* video_preview, const AppConfig& cfg,
                               const UiState& ui);
  void RenderStoreSystemsGrid(const RetroLibrary& retro, const DeviceProfile& device,
                              const UiState& ui);
  void RenderStoreGamesBrowser(const RetroLibrary& retro, const DownloadSnapshot& downloads,
                               VideoPreviewPlayer* video_preview, const AppConfig& cfg,
                               const UiState& ui);
  void RenderDownloadsTab(const DownloadSnapshot& downloads, const UiState& ui);
  void RenderManageStoragePage(const RetroLibrary& retro, const AppConfig& cfg, const UiState& ui);
  void RenderStorageBar(int x, int y, int w, int h, const StorageInfo& st, bool force_low = false);
  void RenderStoreSearchModal(const UiState& ui);
  void RenderEnrollUrlModal(const UiState& ui);
  void RenderEnrollCodeModal(const UiState& ui);
  void RenderRetroFallbackArt(int x, int y, int w, int h, float r, const RetroGame& g);
  void RenderRetroInfoModal(const RetroLibrary& retro, const DownloadSnapshot& downloads,
                            const AppConfig& cfg, const UiState& ui);

  void RenderSettingsTab(const SystemSnapshot& snap, const RetroLibrary& retro,
                         const DeviceProfile& device, const AppConfig& cfg, const UiState& ui);
  void RenderSettingsMenu(const SystemSnapshot& snap, const RetroLibrary& retro,
                          const DeviceProfile& device, const AppConfig& cfg, const UiState& ui);
  void RenderSettingsSubpage(const SystemSnapshot& snap, const RetroLibrary& retro,
                             const DeviceProfile& device, const AppConfig& cfg, const UiState& ui);
  void RenderWifiTab(const SystemSnapshot& snap, const DeviceProfile& device, const UiState& ui);
  void RenderWifiKeyboard(int x, int y, int w, int h, const UiState& ui, bool compact_full);
  void RenderHelpTab(const SystemSnapshot& snap, const DeviceProfile& device,
                     const AppConfig& cfg, const UiState& ui);
  void RenderModal(const SystemSnapshot& snap, const RetroLibrary& retro,
                   const DownloadSnapshot& downloads, const DeviceProfile& device,
                   const AppConfig& cfg, const UiState& ui);
  void RenderGameMenuModal(const SystemSnapshot& snap, const DeviceProfile& device,
                           const AppConfig& cfg, const UiState& ui);
  void RenderWelcomeBackModal(const UiState& ui);
  void RenderFallbackCover(int x, int y, int w, int h, float r, const GameEntry& g, float dim);

  struct CachedText {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
  };

  void ClearTextCache();
  CachedText GetOrRenderText(TTF_Font* font, const std::string& text, uint32_t rgb, uint8_t a);

  SDL_Renderer* ren_ = nullptr;
  GfxCache gfx_;
  std::unordered_map<std::string, CachedText> text_cache_;
  int width_ = 960;
  int height_ = 544;
  LayoutMode mode_ = LayoutMode::Wide16x9;
  std::string brand_icon_path_;

  TTF_Font* font_hero_ = nullptr;
  TTF_Font* font_title_ = nullptr;
  TTF_Font* font_h2_ = nullptr;
  TTF_Font* font_tab_bold_ = nullptr;
  TTF_Font* font_tab_reg_ = nullptr;
  TTF_Font* font_body_ = nullptr;
  TTF_Font* font_bold_ = nullptr;
  TTF_Font* font_badge_ = nullptr;
  TTF_Font* font_small_ = nullptr;
};

}  // namespace kk
