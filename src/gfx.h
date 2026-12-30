#pragma once

#include <SDL.h>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>

namespace kk {

// Sub-pixel anti-aliased SDF 2D texture cache for SDL2.
// Produces smooth rounded rectangles, soft outer glows, rounded cover-art masks,
// diagonal/horizontal ribbons, and crisp vector Wi-Fi / Battery icons at 60 FPS.
class GfxCache {
 public:
  GfxCache() = default;
  ~GfxCache();

  void Init(SDL_Renderer* ren);
  void Clear();

  void DrawRoundedBox(int x, int y, int w, int h, float radius,
                      uint32_t fill_rgb, uint8_t fill_a,
                      float border_w = 0.0f, uint32_t border_rgb = 0, uint8_t border_a = 255);

  void DrawGradientBox(int x, int y, int w, int h, float radius,
                       uint32_t top_rgb, uint32_t bot_rgb, uint8_t alpha = 255,
                       float border_w = 0.0f, uint32_t border_rgb = 0, uint8_t border_a = 255);

  void DrawGlowBox(int x, int y, int w, int h, float radius, int spread,
                   uint32_t glow_rgb, uint8_t max_alpha);

  void DrawCircle(int cx, int cy, float radius,
                  uint32_t fill_rgb, uint8_t fill_a,
                  float border_w = 0.0f, uint32_t border_rgb = 0, uint8_t border_a = 255);

  // Loads and caches an aspect-fill (or aspect-fit if contain=true) image clipped to rounded corners.
  // Backed by a bounded LRU cache so browsing 1,000+ retro covers stays safe on 1 GB RAM handhelds.
  bool DrawRoundedImage(const std::string& path, int x, int y, int w, int h,
                        float radius, float dim_factor = 1.0f, bool contain = false);

  // Style 1 Retro System card backdrop: full-bleed rounded 3D hardware render.
  // Unselected cards softly desaturate + fade; selected cards pop into full natural studio color.
  // Both get a smooth dark obsidian bottom scrim so pure-white foreground logos read effortlessly.
  bool DrawSystemCardBackdrop(const std::string& path, int x, int y, int w, int h,
                              float radius, bool selected);

  // Rasterizes an SVG console logo at 2x native resolution via IMG_LoadSizedSVG_RW, trims padding,
  // forces crisp pure white (#FFFFFF) with a soft dark drop shadow, and centers it at (cx, cy).
  bool DrawSvgLogo(const std::string& svg_path, int cx, int cy, int max_w, int max_h);

  // Loads a raw PNG icon (e.g., gold pirate ship) with smooth scaling.
  bool DrawIconImage(const std::string& path, int x, int y, int w, int h, uint8_t alpha = 255);

  // Draws an amber IN USE ribbon clipped to a card's rounded rectangle.
  void DrawCardRibbon(int card_x, int card_y, int card_w, int card_h, float card_r,
                      int band_h, float tilt_px, uint32_t bg_rgb, uint8_t bg_a);

  // Crisp anti-aliased vector icons & controls.
  void DrawWifiIcon(int x, int y, int size, int signal_pct, bool connected, uint32_t rgb);
  void DrawBatteryIcon(int x, int y, int w, int h, int pct, bool charging, uint32_t rgb);
  void DrawLockIcon(int x, int y, int size, uint32_t rgb, uint8_t alpha = 220);
  void DrawSlider(int x, int cy, int w, float value_0_1, uint32_t fill_rgb);
  void DrawPlayIcon(int cx, int cy, int size, uint32_t rgb);
  void DrawStopIcon(int cx, int cy, int size, uint32_t rgb);
  void DrawStarIcon(int cx, int cy, int size, uint32_t rgb, uint8_t alpha = 255);
  void DrawSpeakerIcon(int x, int cy, int size, bool muted, uint32_t rgb);
  void DrawChevronIcon(int cx, int cy, int size, bool left, uint32_t rgb);
  void DrawCheckIcon(int cx, int cy, int size, uint32_t rgb);
  void DrawDownArrowIcon(int cx, int cy, int size, uint32_t rgb);
  void DrawProgressRing(int cx, int cy, int radius, float progress_0_1,
                        uint32_t bg_rgb, uint32_t track_rgb, uint32_t arc_rgb);

 private:
  SDL_Texture* SurfaceToTexture(SDL_Surface* surf);

  SDL_Renderer* ren_ = nullptr;
  std::unordered_map<std::string, SDL_Texture*> cache_;

  // Bounded LRU texture cache for game cover/box-art & system card images (max 48 textures)
  static constexpr size_t kMaxImageCacheEntries = 48;
  std::list<std::string> img_lru_;
  std::unordered_map<std::string, std::pair<SDL_Texture*, std::list<std::string>::iterator>> img_cache_;
};

}  // namespace kk
