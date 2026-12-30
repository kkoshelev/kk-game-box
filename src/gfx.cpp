#include "gfx.h"

#include <SDL_image.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <vector>

namespace kk {

namespace {

inline float Clamp01(float v) {
  return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// Signed distance to axis-aligned rounded box centered at (0,0) with half-extents (hx, hy).
inline float SdfRoundedBox(float px, float py, float hx, float hy, float r) {
  float qx = std::fabs(px) - (hx - r);
  float qy = std::fabs(py) - (hy - r);
  float ox = std::max(qx, 0.0f);
  float oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

inline uint32_t PackRGBA(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  // SDL_PIXELFORMAT_ABGR8888 in little-endian memory order is R, G, B, A bytes.
  return (static_cast<uint32_t>(a) << 24) |
         (static_cast<uint32_t>(b) << 16) |
         (static_cast<uint32_t>(g) << 8) |
         static_cast<uint32_t>(r);
}

inline void SplitRGB(uint32_t rgb, uint8_t& r, uint8_t& g, uint8_t& b) {
  r = static_cast<uint8_t>((rgb >> 16) & 0xFF);
  g = static_cast<uint8_t>((rgb >> 8) & 0xFF);
  b = static_cast<uint8_t>(rgb & 0xFF);
}

inline uint8_t LerpU8(uint8_t a, uint8_t b, float t) {
  return static_cast<uint8_t>(std::lround(a + (b - a) * t));
}

}  // namespace

GfxCache::~GfxCache() {
  Clear();
}

void GfxCache::Init(SDL_Renderer* ren) {
  if (ren_ != ren) {
    Clear();
    ren_ = ren;
  }
}

void GfxCache::Clear() {
  for (auto& kv : cache_) {
    if (kv.second) SDL_DestroyTexture(kv.second);
  }
  cache_.clear();
  for (auto& kv : img_cache_) {
    if (kv.second.first) SDL_DestroyTexture(kv.second.first);
  }
  img_cache_.clear();
  img_lru_.clear();
}

SDL_Texture* GfxCache::SurfaceToTexture(SDL_Surface* surf) {
  if (!surf || !ren_) return nullptr;
  SDL_Texture* tex = SDL_CreateTextureFromSurface(ren_, surf);
  if (tex) {
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
  }
  return tex;
}

void GfxCache::DrawRoundedBox(int x, int y, int w, int h, float radius,
                              uint32_t fill_rgb, uint8_t fill_a,
                              float border_w, uint32_t border_rgb, uint8_t border_a) {
  if (!ren_ || w <= 0 || h <= 0) return;

  char key[128];
  std::snprintf(key, sizeof(key), "rb:%dx%d:%.1f:%06x:%u:%.1f:%06x:%u",
                w, h, radius, fill_rgb, fill_a, border_w, border_rgb, border_a);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;

    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float r = std::min({radius, hx, hy});
    uint8_t fr, fg, fb, br, bg, bb;
    SplitRGB(fill_rgb, fr, fg, fb);
    SplitRGB(border_rgb, br, bg, bb);

    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    for (int py = 0; py < h; ++py) {
      float dy = (py + 0.5f) - hy;
      for (int px = 0; px < w; ++px) {
        float dx = (px + 0.5f) - hx;
        float d = SdfRoundedBox(dx, dy, hx - 0.5f, hy - 0.5f, r);
        float outer_cov = Clamp01(0.5f - d);
        if (outer_cov <= 0.001f) {
          pixels[py * stride + px] = 0;
          continue;
        }
        if (border_w > 0.0f && border_a > 0) {
          float inner_cov = Clamp01(0.5f - (d + border_w));
          float b_mix = Clamp01(outer_cov - inner_cov);
          // Premultiplied-like blend between fill and border
          float fa = (fill_a / 255.0f) * inner_cov;
          float ba = (border_a / 255.0f) * b_mix;
          float out_a = fa + ba;
          if (out_a <= 0.001f) {
            pixels[py * stride + px] = 0;
          } else {
            uint8_t rr = static_cast<uint8_t>(std::lround((fr * fa + br * ba) / out_a));
            uint8_t gg = static_cast<uint8_t>(std::lround((fg * fa + bg * ba) / out_a));
            uint8_t bb_out = static_cast<uint8_t>(std::lround((fb * fa + bb * ba) / out_a));
            uint8_t aa = static_cast<uint8_t>(std::lround(Clamp01(out_a) * 255.0f));
            pixels[py * stride + px] = PackRGBA(rr, gg, bb_out, aa);
          }
        } else {
          uint8_t aa = static_cast<uint8_t>(std::lround(fill_a * outer_cov));
          pixels[py * stride + px] = PackRGBA(fr, fg, fb, aa);
        }
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }

  if (tex) {
    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawGradientBox(int x, int y, int w, int h, float radius,
                               uint32_t top_rgb, uint32_t bot_rgb, uint8_t alpha,
                               float border_w, uint32_t border_rgb, uint8_t border_a) {
  if (!ren_ || w <= 0 || h <= 0) return;

  char key[144];
  std::snprintf(key, sizeof(key), "gb:%dx%d:%.1f:%06x:%06x:%u:%.1f:%06x:%u",
                w, h, radius, top_rgb, bot_rgb, alpha, border_w, border_rgb, border_a);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;

    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float r = std::min({radius, hx, hy});
    uint8_t tr, tg, tb, lr, lg, lb, br, bg, bb;
    SplitRGB(top_rgb, tr, tg, tb);
    SplitRGB(bot_rgb, lr, lg, lb);
    SplitRGB(border_rgb, br, bg, bb);

    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    for (int py = 0; py < h; ++py) {
      float t = (h > 1) ? static_cast<float>(py) / static_cast<float>(h - 1) : 0.0f;
      uint8_t fr = LerpU8(tr, lr, t);
      uint8_t fg = LerpU8(tg, lg, t);
      uint8_t fb = LerpU8(tb, lb, t);
      float dy = (py + 0.5f) - hy;
      for (int px = 0; px < w; ++px) {
        float dx = (px + 0.5f) - hx;
        float d = SdfRoundedBox(dx, dy, hx - 0.5f, hy - 0.5f, r);
        float outer_cov = Clamp01(0.5f - d);
        if (outer_cov <= 0.001f) {
          pixels[py * stride + px] = 0;
          continue;
        }
        if (border_w > 0.0f && border_a > 0) {
          float inner_cov = Clamp01(0.5f - (d + border_w));
          float b_mix = Clamp01(outer_cov - inner_cov);
          float fa = (alpha / 255.0f) * inner_cov;
          float ba = (border_a / 255.0f) * b_mix;
          float out_a = fa + ba;
          if (out_a <= 0.001f) {
            pixels[py * stride + px] = 0;
          } else {
            uint8_t rr = static_cast<uint8_t>(std::lround((fr * fa + br * ba) / out_a));
            uint8_t gg = static_cast<uint8_t>(std::lround((fg * fa + bg * ba) / out_a));
            uint8_t bb_out = static_cast<uint8_t>(std::lround((fb * fa + bb * ba) / out_a));
            uint8_t aa = static_cast<uint8_t>(std::lround(Clamp01(out_a) * 255.0f));
            pixels[py * stride + px] = PackRGBA(rr, gg, bb_out, aa);
          }
        } else {
          uint8_t aa = static_cast<uint8_t>(std::lround(alpha * outer_cov));
          pixels[py * stride + px] = PackRGBA(fr, fg, fb, aa);
        }
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }

  if (tex) {
    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawGlowBox(int x, int y, int w, int h, float radius, int spread,
                           uint32_t glow_rgb, uint8_t max_alpha) {
  if (!ren_ || w <= 0 || h <= 0 || spread <= 0) return;

  int tw = w + spread * 2;
  int th = h + spread * 2;
  char key[128];
  std::snprintf(key, sizeof(key), "gl:%dx%d:%.1f:%d:%06x:%u",
                w, h, radius, spread, glow_rgb, max_alpha);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;

    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float cx = tw * 0.5f;
    float cy = th * 0.5f;
    float r = std::min({radius, hx, hy});
    float sigma = spread * 0.42f;
    uint8_t gr, gg, gb;
    SplitRGB(glow_rgb, gr, gg, gb);

    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    for (int py = 0; py < th; ++py) {
      float dy = (py + 0.5f) - cy;
      for (int px = 0; px < tw; ++px) {
        float dx = (px + 0.5f) - cx;
        float d = SdfRoundedBox(dx, dy, hx, hy, r);
        if (d <= 0.0f) {
          pixels[py * stride + px] = PackRGBA(gr, gg, gb, max_alpha);
        } else if (d >= spread) {
          pixels[py * stride + px] = 0;
        } else {
          float gval = std::exp(-(d * d) / (2.0f * sigma * sigma));
          float edge_fade = Clamp01(1.0f - d / static_cast<float>(spread));
          uint8_t aa = static_cast<uint8_t>(std::lround(max_alpha * gval * edge_fade));
          pixels[py * stride + px] = PackRGBA(gr, gg, gb, aa);
        }
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }

  if (tex) {
    SDL_Rect dst{x - spread, y - spread, tw, th};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawCircle(int cx, int cy, float radius,
                          uint32_t fill_rgb, uint8_t fill_a,
                          float border_w, uint32_t border_rgb, uint8_t border_a) {
  int d = static_cast<int>(std::ceil(radius * 2.0f)) + 2;
  DrawRoundedBox(cx - d / 2, cy - d / 2, d, d, d * 0.5f,
                 fill_rgb, fill_a, border_w, border_rgb, border_a);
}

bool GfxCache::DrawRoundedImage(const std::string& path, int x, int y, int w, int h,
                                float radius, float dim_factor, bool contain) {
  if (!ren_ || path.empty() || w <= 0 || h <= 0) return false;

  char key[544];
  std::snprintf(key, sizeof(key), "img:%s:%dx%d:%.1f:%.2f:%d",
                path.c_str(), w, h, radius, dim_factor, contain ? 1 : 0);
  std::string skey(key);

  SDL_Texture* tex = nullptr;
  auto it = img_cache_.find(skey);
  if (it != img_cache_.end()) {
    tex = it->second.first;
    img_lru_.splice(img_lru_.begin(), img_lru_, it->second.second);
  } else {
    if (img_cache_.size() >= kMaxImageCacheEntries && !img_lru_.empty()) {
      const std::string& victim = img_lru_.back();
      auto vit = img_cache_.find(victim);
      if (vit != img_cache_.end()) {
        if (vit->second.first) SDL_DestroyTexture(vit->second.first);
        img_cache_.erase(vit);
      }
      img_lru_.pop_back();
    }

    SDL_Surface* raw = IMG_Load(path.c_str());
    if (!raw) {
      img_lru_.push_front(skey);
      img_cache_[skey] = {nullptr, img_lru_.begin()};
      return false;
    }
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(raw);
    if (!rgba) {
      img_lru_.push_front(skey);
      img_cache_[skey] = {nullptr, img_lru_.begin()};
      return false;
    }

    float src_ar = static_cast<float>(rgba->w) / static_cast<float>(rgba->h);
    float dst_ar = static_cast<float>(w) / static_cast<float>(h);
    float crop_x = 0.0f, crop_y = 0.0f;
    float crop_w = static_cast<float>(rgba->w);
    float crop_h = static_cast<float>(rgba->h);
    float dst_x0 = 0.0f, dst_y0 = 0.0f, dst_w_f = static_cast<float>(w), dst_h_f = static_cast<float>(h);

    if (contain) {
      if (src_ar > dst_ar) {
        dst_h_f = static_cast<float>(w) / src_ar;
        dst_y0 = (h - dst_h_f) * 0.5f;
      } else {
        dst_w_f = static_cast<float>(h) * src_ar;
        dst_x0 = (w - dst_w_f) * 0.5f;
      }
    } else {
      if (src_ar > dst_ar) {
        crop_w = rgba->h * dst_ar;
        crop_x = (rgba->w - crop_w) * 0.5f;
      } else {
        crop_h = rgba->w / dst_ar;
        crop_y = (rgba->h - crop_h) * 0.5f;
      }
    }

    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!out) {
      SDL_FreeSurface(rgba);
      return false;
    }

    auto* src_px = static_cast<const uint32_t*>(rgba->pixels);
    int src_stride = rgba->pitch / 4;
    auto* dst_px = static_cast<uint32_t*>(out->pixels);
    int dst_stride = out->pitch / 4;

    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float r = std::min({radius, hx, hy});
    float dim = Clamp01(dim_factor);

    // Bilinear resample + sub-pixel SDF rounded-corner mask
    for (int py = 0; py < h; ++py) {
      float dy = (py + 0.5f) - hy;
      for (int px = 0; px < w; ++px) {
        float dx = (px + 0.5f) - hx;
        float dist = SdfRoundedBox(dx, dy, hx - 0.5f, hy - 0.5f, r);
        float mask = Clamp01(0.5f - dist);
        if (mask <= 0.001f) {
          dst_px[py * dst_stride + px] = 0;
          continue;
        }

        if (contain &&
            ((px + 0.5f) < dst_x0 || (px + 0.5f) >= dst_x0 + dst_w_f ||
             (py + 0.5f) < dst_y0 || (py + 0.5f) >= dst_y0 + dst_h_f)) {
          dst_px[py * dst_stride + px] =
              PackRGBA(11, 15, 23, static_cast<uint8_t>(std::lround(255.0f * mask)));
          continue;
        }

        float sy = contain
                       ? (((py + 0.5f - dst_y0) / dst_h_f) * rgba->h - 0.5f)
                       : (crop_y + ((py + 0.5f) / static_cast<float>(h)) * crop_h - 0.5f);
        float sx = contain
                       ? (((px + 0.5f - dst_x0) / dst_w_f) * rgba->w - 0.5f)
                       : (crop_x + ((px + 0.5f) / static_cast<float>(w)) * crop_w - 0.5f);

        int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, rgba->h - 1);
        int y1 = std::min(y0 + 1, rgba->h - 1);
        float fy = Clamp01(sy - y0);
        int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, rgba->w - 1);
        int x1 = std::min(x0 + 1, rgba->w - 1);
        float fx = Clamp01(sx - x0);

        uint32_t p00 = src_px[y0 * src_stride + x0];
        uint32_t p10 = src_px[y0 * src_stride + x1];
        uint32_t p01 = src_px[y1 * src_stride + x0];
        uint32_t p11 = src_px[y1 * src_stride + x1];

        auto bilerp = [&](int shift) -> uint8_t {
          float c00 = static_cast<float>((p00 >> shift) & 0xFF);
          float c10 = static_cast<float>((p10 >> shift) & 0xFF);
          float c01 = static_cast<float>((p01 >> shift) & 0xFF);
          float c11 = static_cast<float>((p11 >> shift) & 0xFF);
          float top = c00 + (c10 - c00) * fx;
          float bot = c01 + (c11 - c01) * fx;
          return static_cast<uint8_t>(std::lround((top + (bot - top) * fy) * dim));
        };

        uint8_t rr = bilerp(0);
        uint8_t gg = bilerp(8);
        uint8_t bb = bilerp(16);
        uint8_t sa = bilerp(24);
        if (contain && sa < 255) {
          float a_f = sa / 255.0f;
          rr = static_cast<uint8_t>(std::lround(rr * a_f + 11.0f * (1.0f - a_f)));
          gg = static_cast<uint8_t>(std::lround(gg * a_f + 15.0f * (1.0f - a_f)));
          bb = static_cast<uint8_t>(std::lround(bb * a_f + 23.0f * (1.0f - a_f)));
        }
        uint8_t aa = static_cast<uint8_t>(std::lround(255.0f * mask));
        dst_px[py * dst_stride + px] = PackRGBA(rr, gg, bb, aa);
      }
    }

    SDL_FreeSurface(rgba);
    tex = SurfaceToTexture(out);
    SDL_FreeSurface(out);
    img_lru_.push_front(skey);
    img_cache_[skey] = {tex, img_lru_.begin()};
  }

  if (!tex) return false;
  SDL_Rect dst{x, y, w, h};
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
  return true;
}

bool GfxCache::DrawSystemCardBackdrop(const std::string& path, int x, int y, int w, int h,
                                      float radius, bool selected) {
  if (!ren_ || path.empty() || w <= 0 || h <= 0) return false;

  char key[544];
  std::snprintf(key, sizeof(key), "syscard:%s:%dx%d:%.1f:%d",
                path.c_str(), w, h, radius, selected ? 1 : 0);
  std::string skey(key);

  SDL_Texture* tex = nullptr;
  auto it = img_cache_.find(skey);
  if (it != img_cache_.end()) {
    tex = it->second.first;
    img_lru_.splice(img_lru_.begin(), img_lru_, it->second.second);
  } else {
    if (img_cache_.size() >= kMaxImageCacheEntries && !img_lru_.empty()) {
      const std::string& victim = img_lru_.back();
      auto vit = img_cache_.find(victim);
      if (vit != img_cache_.end()) {
        if (vit->second.first) SDL_DestroyTexture(vit->second.first);
        img_cache_.erase(vit);
      }
      img_lru_.pop_back();
    }

    SDL_Surface* raw = IMG_Load(path.c_str());
    if (!raw) {
      img_lru_.push_front(skey);
      img_cache_[skey] = {nullptr, img_lru_.begin()};
      return false;
    }
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(raw);
    if (!rgba) {
      img_lru_.push_front(skey);
      img_cache_[skey] = {nullptr, img_lru_.begin()};
      return false;
    }

    float src_ar = static_cast<float>(rgba->w) / static_cast<float>(rgba->h);
    float dst_ar = static_cast<float>(w) / static_cast<float>(h);
    float crop_x = 0.0f, crop_y = 0.0f;
    float crop_w = static_cast<float>(rgba->w);
    float crop_h = static_cast<float>(rgba->h);
    if (src_ar > dst_ar) {
      crop_w = rgba->h * dst_ar;
      crop_x = (rgba->w - crop_w) * 0.5f;
    } else {
      crop_h = rgba->w / dst_ar;
      crop_y = (rgba->h - crop_h) * 0.5f;
    }

    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!out) {
      SDL_FreeSurface(rgba);
      return false;
    }

    auto* src_px = static_cast<const uint32_t*>(rgba->pixels);
    int src_stride = rgba->pitch / 4;
    auto* dst_px = static_cast<uint32_t*>(out->pixels);
    int dst_stride = out->pitch / 4;

    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float r = std::min({radius, hx, hy});

    // Unselected: faded & gently desaturated (28% color, 46% brightness)
    // Selected: full vibrant natural studio color (118% color, 106% brightness)
    const float sat = selected ? 1.18f : 0.28f;
    const float bri = selected ? 1.06f : 0.46f;
    const float con = selected ? 1.08f : 0.95f;

    for (int py = 0; py < h; ++py) {
      float dy = (py + 0.5f) - hy;
      float t = (h > 1) ? static_cast<float>(py) / static_cast<float>(h - 1) : 0.0f;
      // Smooth dark obsidian bottom scrim matching approved Style 1 test mockups
      float scrim_a;
      if (t < 0.34f) {
        scrim_a = (selected ? 12.0f : 72.0f) / 255.0f;
      } else {
        float k = (t - 0.34f) / 0.66f;
        float base = selected ? 12.0f : 72.0f;
        float span = selected ? 212.0f : 160.0f;
        scrim_a = std::min(232.0f, base + span * std::pow(k, 1.3f)) / 255.0f;
      }

      float sy = crop_y + ((py + 0.5f) / static_cast<float>(h)) * crop_h - 0.5f;
      int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, rgba->h - 1);
      int y1 = std::min(y0 + 1, rgba->h - 1);
      float fy = Clamp01(sy - y0);

      for (int px = 0; px < w; ++px) {
        float dx = (px + 0.5f) - hx;
        float dist = SdfRoundedBox(dx, dy, hx - 0.5f, hy - 0.5f, r);
        float mask = Clamp01(0.5f - dist);
        if (mask <= 0.001f) {
          dst_px[py * dst_stride + px] = 0;
          continue;
        }

        float sx = crop_x + ((px + 0.5f) / static_cast<float>(w)) * crop_w - 0.5f;
        int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, rgba->w - 1);
        int x1 = std::min(x0 + 1, rgba->w - 1);
        float fx = Clamp01(sx - x0);

        uint32_t p00 = src_px[y0 * src_stride + x0];
        uint32_t p10 = src_px[y0 * src_stride + x1];
        uint32_t p01 = src_px[y1 * src_stride + x0];
        uint32_t p11 = src_px[y1 * src_stride + x1];

        auto bilerp_f = [&](int shift) -> float {
          float c00 = static_cast<float>((p00 >> shift) & 0xFF);
          float c10 = static_cast<float>((p10 >> shift) & 0xFF);
          float c01 = static_cast<float>((p01 >> shift) & 0xFF);
          float c11 = static_cast<float>((p11 >> shift) & 0xFF);
          float top = c00 + (c10 - c00) * fx;
          float bot = c01 + (c11 - c01) * fx;
          return top + (bot - top) * fy;
        };

        float fr = bilerp_f(0);
        float fg = bilerp_f(8);
        float fb = bilerp_f(16);

        // Saturation + brightness + contrast
        float luma = 0.299f * fr + 0.587f * fg + 0.114f * fb;
        fr = (luma + (fr - luma) * sat) * bri;
        fg = (luma + (fg - luma) * sat) * bri;
        fb = (luma + (fb - luma) * sat) * bri;
        fr = (fr - 128.0f) * con + 128.0f;
        fg = (fg - 128.0f) * con + 128.0f;
        fb = (fb - 128.0f) * con + 128.0f;

        // Blend dark obsidian scrim (#090D15) over image
        fr = fr * (1.0f - scrim_a) + 9.0f * scrim_a;
        fg = fg * (1.0f - scrim_a) + 13.0f * scrim_a;
        fb = fb * (1.0f - scrim_a) + 21.0f * scrim_a;

        uint8_t rr = static_cast<uint8_t>(std::clamp(std::lround(fr), 0L, 255L));
        uint8_t gg = static_cast<uint8_t>(std::clamp(std::lround(fg), 0L, 255L));
        uint8_t bb = static_cast<uint8_t>(std::clamp(std::lround(fb), 0L, 255L));
        uint8_t aa = static_cast<uint8_t>(std::lround(255.0f * mask));
        dst_px[py * dst_stride + px] = PackRGBA(rr, gg, bb, aa);
      }
    }

    SDL_FreeSurface(rgba);
    tex = SurfaceToTexture(out);
    SDL_FreeSurface(out);
    img_lru_.push_front(skey);
    img_cache_[skey] = {tex, img_lru_.begin()};
  }

  if (!tex) return false;
  SDL_Rect dst{x, y, w, h};
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
  return true;
}

bool GfxCache::DrawSvgLogo(const std::string& svg_path, int cx, int cy, int max_w, int max_h) {
  if (!ren_ || svg_path.empty() || max_w <= 8 || max_h <= 8) return false;

  char key[544];
  std::snprintf(key, sizeof(key), "svglogo:%s:%dx%d", svg_path.c_str(), max_w, max_h);
  std::string skey(key);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(skey);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_RWops* rw = SDL_RWFromFile(svg_path.c_str(), "rb");
    if (!rw) {
      cache_[skey] = nullptr;
      return false;
    }
    // 2x supersampled SVG rasterization for crisp anti-aliased console logos
    SDL_Surface* raw = IMG_LoadSizedSVG_RW(rw, max_w * 2, max_h * 2);
    SDL_RWclose(rw);
    if (!raw) {
      cache_[skey] = nullptr;
      return false;
    }
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(raw);
    if (!rgba) {
      cache_[skey] = nullptr;
      return false;
    }

    // Trim transparent margins so every logo scales cleanly to its visual bounds
    auto* src_px = static_cast<const uint32_t*>(rgba->pixels);
    int src_stride = rgba->pitch / 4;
    int min_x = rgba->w, min_y = rgba->h, max_x = -1, max_y = -1;
    for (int py = 0; py < rgba->h; ++py) {
      for (int px = 0; px < rgba->w; ++px) {
        if (((src_px[py * src_stride + px] >> 24) & 0xFF) > 10) {
          if (px < min_x) min_x = px;
          if (px > max_x) max_x = px;
          if (py < min_y) min_y = py;
          if (py > max_y) max_y = py;
        }
      }
    }
    if (max_x < min_x || max_y < min_y) {
      SDL_FreeSurface(rgba);
      cache_[skey] = nullptr;
      return false;
    }

    int trim_w = max_x - min_x + 1;
    int trim_h = max_y - min_y + 1;
    float s = std::min(static_cast<float>(max_w) / trim_w, static_cast<float>(max_h) / trim_h);
    int nw = std::max(8, static_cast<int>(std::lround(trim_w * s)));
    int nh = std::max(8, static_cast<int>(std::lround(trim_h * s)));

    // Add 8px padding around logo to hold soft dark drop shadow
    constexpr int kPad = 8;
    int ow = nw + kPad * 2;
    int oh = nh + kPad * 2;
    std::vector<float> alpha_grid(static_cast<size_t>(ow) * oh, 0.0f);

    for (int py = 0; py < nh; ++py) {
      float sy = min_y + ((py + 0.5f) / static_cast<float>(nh)) * trim_h - 0.5f;
      int y0 = std::clamp(static_cast<int>(std::floor(sy)), min_y, max_y);
      int y1 = std::min(y0 + 1, max_y);
      float fy = Clamp01(sy - y0);
      for (int px = 0; px < nw; ++px) {
        float sx = min_x + ((px + 0.5f) / static_cast<float>(nw)) * trim_w - 0.5f;
        int x0 = std::clamp(static_cast<int>(std::floor(sx)), min_x, max_x);
        int x1 = std::min(x0 + 1, max_x);
        float fx = Clamp01(sx - x0);
        float a00 = static_cast<float>((src_px[y0 * src_stride + x0] >> 24) & 0xFF) / 255.0f;
        float a10 = static_cast<float>((src_px[y0 * src_stride + x1] >> 24) & 0xFF) / 255.0f;
        float a01 = static_cast<float>((src_px[y1 * src_stride + x0] >> 24) & 0xFF) / 255.0f;
        float a11 = static_cast<float>((src_px[y1 * src_stride + x1] >> 24) & 0xFF) / 255.0f;
        float top = a00 + (a10 - a00) * fx;
        float bot = a01 + (a11 - a01) * fx;
        alpha_grid[(py + kPad) * ow + (px + kPad)] = top + (bot - top) * fy;
      }
    }
    SDL_FreeSurface(rgba);

    // 2-pass separable box blur on offset alpha for crisp soft dark drop shadow
    std::vector<float> sh_tmp(static_cast<size_t>(ow) * oh, 0.0f);
    std::vector<float> sh_blur(static_cast<size_t>(ow) * oh, 0.0f);
    constexpr int kR = 3;
    for (int py = 0; py < oh; ++py) {
      int src_y = std::clamp(py - 2, 0, oh - 1);
      for (int px = 0; px < ow; ++px) {
        float sum = 0.0f;
        for (int dx = -kR; dx <= kR; ++dx) {
          sum += alpha_grid[src_y * ow + std::clamp(px + dx, 0, ow - 1)];
        }
        sh_tmp[py * ow + px] = sum / (2 * kR + 1);
      }
    }
    for (int py = 0; py < oh; ++py) {
      for (int px = 0; px < ow; ++px) {
        float sum = 0.0f;
        for (int dy = -kR; dy <= kR; ++dy) {
          sum += sh_tmp[std::clamp(py + dy, 0, oh - 1) * ow + px];
        }
        sh_blur[py * ow + px] = std::min(1.0f, (sum / (2 * kR + 1)) * 0.90f);
      }
    }

    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!out) return false;
    auto* dst_px = static_cast<uint32_t*>(out->pixels);
    int dst_stride = out->pitch / 4;

    for (int py = 0; py < oh; ++py) {
      for (int px = 0; px < ow; ++px) {
        float fa = alpha_grid[py * ow + px];
        float sa = sh_blur[py * ow + px];
        float out_a = fa + sa * (1.0f - fa);
        if (out_a <= 0.002f) {
          dst_px[py * dst_stride + px] = 0;
        } else {
          // Pure crisp white (#FFFFFF) over dark obsidian drop shadow (#05080F)
          float rr = (255.0f * fa + 5.0f * sa * (1.0f - fa)) / out_a;
          float gg = (255.0f * fa + 8.0f * sa * (1.0f - fa)) / out_a;
          float bb = (255.0f * fa + 15.0f * sa * (1.0f - fa)) / out_a;
          dst_px[py * dst_stride + px] = PackRGBA(
              static_cast<uint8_t>(std::clamp(std::lround(rr), 0L, 255L)),
              static_cast<uint8_t>(std::clamp(std::lround(gg), 0L, 255L)),
              static_cast<uint8_t>(std::clamp(std::lround(bb), 0L, 255L)),
              static_cast<uint8_t>(std::clamp(std::lround(out_a * 255.0f), 0L, 255L)));
        }
      }
    }

    tex = SurfaceToTexture(out);
    SDL_FreeSurface(out);
    cache_[skey] = tex;
  }

  if (!tex) return false;
  int tw = 0, th = 0;
  SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
  SDL_Rect dst{cx - tw / 2, cy - th / 2, tw, th};
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
  return true;
}

bool GfxCache::DrawIconImage(const std::string& path, int x, int y, int w, int h, uint8_t alpha) {
  if (!ren_ || path.empty()) return false;
  std::string key = "icon:" + path;
  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* surf = IMG_Load(path.c_str());
    if (surf) {
      tex = SurfaceToTexture(surf);
      SDL_FreeSurface(surf);
    }
    cache_[key] = tex;
  }
  if (!tex) return false;
  SDL_SetTextureAlphaMod(tex, alpha);
  SDL_Rect dst{x, y, w, h};
  SDL_RenderCopy(ren_, tex, nullptr, &dst);
  return true;
}

void GfxCache::DrawCardRibbon(int card_x, int card_y, int card_w, int card_h, float card_r,
                              int band_h, float tilt_px, uint32_t bg_rgb, uint8_t bg_a) {
  if (!ren_ || card_w <= 0 || card_h <= 0) return;

  char key[128];
  std::snprintf(key, sizeof(key), "rib:%dx%d:%.1f:%d:%.1f:%06x:%u",
                card_w, card_h, card_r, band_h, tilt_px, bg_rgb, bg_a);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, card_w, card_h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;

    float hx = card_w * 0.5f;
    float hy = card_h * 0.5f;
    float r = std::min({card_r, hx, hy});
    float half_band = band_h * 0.5f;
    uint8_t br, bg, bb;
    SplitRGB(bg_rgb, br, bg, bb);

    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    for (int py = 0; py < card_h; ++py) {
      float dy = (py + 0.5f) - hy;
      for (int px = 0; px < card_w; ++px) {
        float dx = (px + 0.5f) - hx;
        float card_mask = Clamp01(0.5f - SdfRoundedBox(dx, dy, hx - 0.5f, hy - 0.5f, r));
        if (card_mask <= 0.001f) {
          pixels[py * stride + px] = 0;
          continue;
        }
        // Center line of ribbon tilts cleanly from bottom-left to top-right
        float center_y = -tilt_px * (dx / hx);
        float band_dist = std::fabs(dy - center_y) - half_band;
        float band_cov = Clamp01(0.5f - band_dist);
        if (band_cov > 0.001f) {
          // Subtle top highlight / bottom depth inside amber ribbon
          float v = Clamp01(((dy - center_y) + half_band) / static_cast<float>(band_h));
          uint8_t rr = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(br * (1.04f - 0.08f * v)), 0, 255));
          uint8_t gg = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(bg * (1.04f - 0.12f * v)), 0, 255));
          uint8_t bb_o = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(bb * (1.00f - 0.15f * v)), 0, 255));
          uint8_t aa = static_cast<uint8_t>(std::lround(bg_a * band_cov * card_mask));
          pixels[py * stride + px] = PackRGBA(rr, gg, bb_o, aa);
        } else if (band_dist > 0.0f && band_dist < 8.0f) {
          // Soft drop shadow hugging the ribbon
          float sh = (1.0f - band_dist / 8.0f);
          uint8_t aa = static_cast<uint8_t>(std::lround(115.0f * sh * sh * card_mask));
          pixels[py * stride + px] = PackRGBA(0, 0, 0, aa);
        } else {
          pixels[py * stride + px] = 0;
        }
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }

  if (tex) {
    SDL_Rect dst{card_x, card_y, card_w, card_h};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawWifiIcon(int x, int y, int size, int signal_pct, bool connected, uint32_t rgb) {
  if (!ren_ || size <= 0) return;
  int bars = !connected ? 0 : (signal_pct >= 70 ? 3 : (signal_pct >= 35 ? 2 : 1));
  char key[64];
  std::snprintf(key, sizeof(key), "wifi:%d:%d:%06x", size, bars, rgb);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;

    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    float cx = size * 0.5f;
    float cy = size * 0.80f;
    float stroke = std::max(1.8f, size * 0.105f);
    float radii[3] = {size * 0.25f, size * 0.44f, size * 0.63f};

    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    for (int py = 0; py < size; ++py) {
      for (int px = 0; px < size; ++px) {
        float dx = (px + 0.5f) - cx;
        float dy = (py + 0.5f) - cy;
        float dist = std::sqrt(dx * dx + dy * dy);
        float alpha = 0.0f;

        // Bottom dot
        float dot_cov = Clamp01(0.5f - (dist - size * 0.095f));
        if (dot_cov > 0.0f) alpha = std::max(alpha, dot_cov * (connected ? 1.0f : 0.35f));

        // 3 concentric upward 90-degree arcs (-135 deg to -45 deg)
        if (dy < 0.0f && std::fabs(dx) <= (-dy) * 1.02f) {
          for (int i = 0; i < 3; ++i) {
            float ad = std::fabs(dist - radii[i]) - stroke * 0.5f;
            float cov = Clamp01(0.5f - ad);
            if (cov > 0.0f) {
              float lit = (i < bars) ? 1.0f : 0.28f;
              alpha = std::max(alpha, cov * lit);
            }
          }
        }
        pixels[py * stride + px] = PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(alpha * 255.0f)));
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }

  if (tex) {
    SDL_Rect dst{x, y, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawBatteryIcon(int x, int y, int w, int h, int pct, bool charging, uint32_t rgb) {
  if (!ren_ || w <= 6 || h <= 6) return;
  int body_w = w - 4;
  // Crisp rounded outer shell
  DrawRoundedBox(x, y, body_w, h, 3.5f, 0x000000, 0, 1.8f, rgb, 235);
  // Right terminal nub
  int nub_h = std::max(6, h / 2);
  DrawRoundedBox(x + body_w + 1, y + (h - nub_h) / 2, 3, nub_h, 1.2f, rgb, 210);
  // Inner charge fill
  int pad = 3;
  int max_fill = body_w - pad * 2;
  int fill_w = std::max(2, static_cast<int>(std::lround(max_fill * std::clamp(pct, 0, 100) / 100.0f)));
  uint32_t fill_col = charging ? 0x22C55E : (pct <= 20 ? 0xEF4444 : rgb);
  DrawRoundedBox(x + pad, y + pad, fill_w, h - pad * 2, 1.5f, fill_col, 240);
}

void GfxCache::DrawLockIcon(int x, int y, int size, uint32_t rgb, uint8_t alpha) {
  if (!ren_ || size < 10) return;
  char key[64];
  std::snprintf(key, sizeof(key), "lock:%d:%06x:%u", size, rgb, alpha);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;

    float cx = size * 0.5f;
    float body_top = size * 0.44f;
    float body_bot = size * 0.92f;
    float body_hx = size * 0.34f;
    float body_cy = (body_top + body_bot) * 0.5f;
    float body_hy = (body_bot - body_top) * 0.5f;

    float shackle_cy = size * 0.36f;
    float shackle_r = size * 0.20f;
    float shackle_w = std::max(1.8f, size * 0.11f);

    for (int py = 0; py < size; ++py) {
      for (int px = 0; px < size; ++px) {
        float fx = (px + 0.5f) - cx;
        float fy = (py + 0.5f);

        float bd = SdfRoundedBox(fx, fy - body_cy, body_hx, body_hy, size * 0.10f);
        float cov = Clamp01(0.5f - bd);

        // Upper arch shackle
        if (fy <= body_top + 1.0f) {
          float sd = 100.0f;
          if (fy <= shackle_cy) {
            float dist = std::sqrt(fx * fx + (fy - shackle_cy) * (fy - shackle_cy));
            sd = std::fabs(dist - shackle_r) - shackle_w * 0.5f;
          } else {
            sd = std::fabs(std::fabs(fx) - shackle_r) - shackle_w * 0.5f;
          }
          cov = std::max(cov, Clamp01(0.5f - sd));
        }

        pixels[py * stride + px] = PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(alpha * cov)));
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{x, y, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawSlider(int x, int cy, int w, float value_0_1, uint32_t fill_rgb) {
  if (!ren_ || w <= 16) return;
  float v = Clamp01(value_0_1);
  int track_h = 6;
  DrawRoundedBox(x, cy - track_h / 2, w, track_h, 3.0f, 0x2A3447, 255);
  int fw = std::max(track_h, static_cast<int>(std::lround(w * v)));
  DrawRoundedBox(x, cy - track_h / 2, fw, track_h, 3.0f, fill_rgb, 255);
  int thumb_x = x + static_cast<int>(std::lround((w - 14) * v)) + 7;
  DrawCircle(thumb_x, cy, 7.5f, fill_rgb, 255, 1.5f, 0x0E1117, 180);
}

void GfxCache::DrawPlayIcon(int cx, int cy, int size, uint32_t rgb) {
  if (!ren_ || size < 6) return;
  char key[64];
  std::snprintf(key, sizeof(key), "play:%d:%06x", size, rgb);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    // Right-pointing equilateral triangle with smooth anti-aliased edges
    float x0 = size * 0.18f, x1 = size * 0.88f;
    float y_mid = size * 0.5f;
    float half_h = size * 0.42f;
    for (int py = 0; py < size; ++py) {
      float fy = (py + 0.5f) - y_mid;
      for (int px = 0; px < size; ++px) {
        float fx = (px + 0.5f);
        float t = (fx - x0) / (x1 - x0);
        float d_left = x0 - fx;
        float max_y = half_h * (1.0f - t);
        // Perpendicular distance to slanted edges
        float slope_len = std::sqrt((x1 - x0) * (x1 - x0) + half_h * half_h);
        float d_edge = (std::fabs(fy) - max_y) * (x1 - x0) / slope_len;
        float d = std::max(d_left, d_edge);
        float cov = Clamp01(0.5f - d);
        pixels[py * stride + px] = PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(255.0f * cov)));
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawStopIcon(int cx, int cy, int size, uint32_t rgb) {
  int side = std::max(8, size * 72 / 100);
  DrawRoundedBox(cx - side / 2, cy - side / 2, side, side, 2.5f, rgb, 255);
}

void GfxCache::DrawStarIcon(int cx, int cy, int size, uint32_t rgb, uint8_t alpha) {
  if (!ren_ || size < 8) return;
  char key[64];
  std::snprintf(key, sizeof(key), "star:%d:%06x:%u", size, rgb, alpha);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;

    float half = size * 0.5f;
    float ro = size * 0.45f;
    float ri = ro * 0.43f;
    float vx[10], vy[10];
    for (int i = 0; i < 10; ++i) {
      float ang = static_cast<float>((-90.0 + i * 36.0) * M_PI / 180.0);
      float rr = (i % 2 == 0) ? ro : ri;
      vx[i] = half + std::cos(ang) * rr;
      vy[i] = half + std::sin(ang) * rr;
    }

    auto pt_in_star = [&](float px, float py) {
      bool inside = false;
      for (int i = 0, j = 9; i < 10; j = i++) {
        if (((vy[i] > py) != (vy[j] > py)) &&
            (px < (vx[j] - vx[i]) * (py - vy[i]) / (vy[j] - vy[i] + 1e-6f) + vx[i])) {
          inside = !inside;
        }
      }
      return inside;
    };

    // 4x4 supersampled crisp vector star
    for (int py = 0; py < size; ++py) {
      for (int px = 0; px < size; ++px) {
        int hits = 0;
        for (int sy = 0; sy < 4; ++sy) {
          for (int sx = 0; sx < 4; ++sx) {
            if (pt_in_star(px + (sx + 0.5f) * 0.25f, py + (sy + 0.5f) * 0.25f)) ++hits;
          }
        }
        uint8_t aa = static_cast<uint8_t>(std::lround((alpha * hits) / 16.0f));
        pixels[py * stride + px] = (aa > 0) ? PackRGBA(r, g, b, aa) : 0;
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawSpeakerIcon(int x, int cy, int size, bool muted, uint32_t rgb) {
  if (!ren_ || size < 12) return;
  char key[64];
  std::snprintf(key, sizeof(key), "spk:%d:%d:%06x", size, muted ? 1 : 0, rgb);

  int w = size + 4;
  int h = size;
  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    float mid_y = h * 0.5f;

    for (int py = 0; py < h; ++py) {
      float fy = py + 0.5f;
      for (int px = 0; px < w; ++px) {
        float fx = px + 0.5f;
        float cov = 0.0f;
        uint8_t cr = r, cg = g, cb = b;

        // Speaker cone left block + flare
        float x_box_l = size * 0.06f, x_box_r = size * 0.28f;
        float x_cone_r = size * 0.54f;
        if (fx >= x_box_l && fx <= x_box_r && std::fabs(fy - mid_y) <= size * 0.18f) {
          cov = 1.0f;
        } else if (fx > x_box_r && fx <= x_cone_r) {
          float t = (fx - x_box_r) / (x_cone_r - x_box_r);
          float max_dy = size * (0.18f + 0.26f * t);
          cov = Clamp01(0.5f - (std::fabs(fy - mid_y) - max_dy));
        }

        if (muted) {
          // Red X on right side
          float xcx = size * 0.86f;
          float d1 = std::fabs((fx - xcx) - (fy - mid_y)) * 0.7071f;
          float d2 = std::fabs((fx - xcx) + (fy - mid_y)) * 0.7071f;
          float box = std::max(std::fabs(fx - xcx), std::fabs(fy - mid_y));
          if (box <= size * 0.24f) {
            float xcov = Clamp01(0.5f - (std::min(d1, d2) - 1.1f));
            if (xcov > cov) {
              cov = xcov;
              cr = 239; cg = 68; cb = 68;
            }
          }
        } else {
          // Sound arcs on right side
          float ax = size * 0.54f;
          if (fx > ax + 1.0f) {
            float dist = std::sqrt((fx - ax) * (fx - ax) + (fy - mid_y) * (fy - mid_y));
            float ang = std::fabs(std::atan2(fy - mid_y, fx - ax));
            if (ang < 0.85f) {
              float a1 = Clamp01(0.5f - (std::fabs(dist - size * 0.24f) - 0.9f));
              float a2 = Clamp01(0.5f - (std::fabs(dist - size * 0.44f) - 0.9f));
              cov = std::max({cov, a1, a2});
            }
          }
        }
        pixels[py * stride + px] = (cov > 0.01f)
            ? PackRGBA(cr, cg, cb, static_cast<uint8_t>(std::lround(255.0f * cov)))
            : 0;
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{x, cy - h / 2, w, h};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawChevronIcon(int cx, int cy, int size, bool left, uint32_t rgb) {
  if (!ren_ || size < 6) return;
  char key[64];
  std::snprintf(key, sizeof(key), "chev:%d:%d:%06x", size, left ? 1 : 0, rgb);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    float mid = size * 0.5f;
    float thick = std::max(1.2f, size * 0.14f);

    for (int py = 0; py < size; ++py) {
      float fy = (py + 0.5f) - mid;
      for (int px = 0; px < size; ++px) {
        float fx = (px + 0.5f) - mid;
        if (left) fx = -fx;
        // Right-pointing chevron '>' : peak at fx = +0.20*size, arms go left as |fy| grows
        float target_x = size * 0.22f - std::fabs(fy) * 0.85f;
        float dist = std::fabs(fx - target_x) * 0.76f;
        float cov = (std::fabs(fy) <= size * 0.36f) ? Clamp01(0.5f - (dist - thick)) : 0.0f;
        pixels[py * stride + px] = (cov > 0.01f)
            ? PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(255.0f * cov)))
            : 0;
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

static float DistToSegment(float px, float py, float ax, float ay, float bx, float by) {
  float vx = bx - ax;
  float vy = by - ay;
  float wx = px - ax;
  float wy = py - ay;
  float c1 = vx * wx + vy * wy;
  if (c1 <= 0.0f) return std::sqrt(wx * wx + wy * wy);
  float c2 = vx * vx + vy * vy;
  if (c2 <= c1) {
    float dx = px - bx, dy = py - by;
    return std::sqrt(dx * dx + dy * dy);
  }
  float t = c1 / c2;
  float projx = ax + t * vx;
  float projy = ay + t * vy;
  float dx = px - projx, dy = py - projy;
  return std::sqrt(dx * dx + dy * dy);
}

void GfxCache::DrawCheckIcon(int cx, int cy, int size, uint32_t rgb) {
  if (!ren_ || size < 6) return;
  char key[64];
  std::snprintf(key, sizeof(key), "chk:%d:%06x", size, rgb);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    float ax = size * 0.16f, ay = size * 0.54f;
    float bx = size * 0.42f, by = size * 0.80f;
    float dx = size * 0.86f, dy = size * 0.24f;
    float half_w = std::max(0.95f, size * 0.11f);

    for (int py = 0; py < size; ++py) {
      float fy = py + 0.5f;
      for (int px = 0; px < size; ++px) {
        float fx = px + 0.5f;
        float d = std::min(DistToSegment(fx, fy, ax, ay, bx, by),
                           DistToSegment(fx, fy, bx, by, dx, dy));
        float cov = Clamp01(0.5f - (d - half_w));
        pixels[py * stride + px] = (cov > 0.01f)
            ? PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(255.0f * cov)))
            : 0;
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawDownArrowIcon(int cx, int cy, int size, uint32_t rgb) {
  if (!ren_ || size < 6) return;
  char key[64];
  std::snprintf(key, sizeof(key), "darr:%d:%06x", size, rgb);

  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t r, g, b;
    SplitRGB(rgb, r, g, b);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    float mx = size * 0.50f;
    float y0 = size * 0.16f;
    float y1 = size * 0.80f;
    float wy = size * 0.50f;
    float half_w = std::max(0.95f, size * 0.105f);

    for (int py = 0; py < size; ++py) {
      float fy = py + 0.5f;
      for (int px = 0; px < size; ++px) {
        float fx = px + 0.5f;
        float d1 = DistToSegment(fx, fy, mx, y0, mx, y1);
        float d2 = DistToSegment(fx, fy, size * 0.22f, wy, mx, y1);
        float d3 = DistToSegment(fx, fy, size * 0.78f, wy, mx, y1);
        float d = std::min({d1, d2, d3});
        float cov = Clamp01(0.5f - (d - half_w));
        pixels[py * stride + px] = (cov > 0.01f)
            ? PackRGBA(r, g, b, static_cast<uint8_t>(std::lround(255.0f * cov)))
            : 0;
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - size / 2, cy - size / 2, size, size};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

void GfxCache::DrawProgressRing(int cx, int cy, int radius, float progress_0_1,
                                uint32_t bg_rgb, uint32_t track_rgb, uint32_t arc_rgb) {
  if (!ren_ || radius < 6) return;
  int pct_q = std::clamp(static_cast<int>(std::lround(progress_0_1 * 50.0f)) * 2, 0, 100);
  char key[96];
  std::snprintf(key, sizeof(key), "pring:%d:%d:%06x:%06x:%06x",
                radius, pct_q, bg_rgb, track_rgb, arc_rgb);

  int sz = radius * 2 + 4;
  SDL_Texture* tex = nullptr;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    tex = it->second;
  } else {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, sz, sz, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    uint8_t bgr, bgg, bgb, tr, tg, tb, ar, ag, ab;
    SplitRGB(bg_rgb, bgr, bgg, bgb);
    SplitRGB(track_rgb, tr, tg, tb);
    SplitRGB(arc_rgb, ar, ag, ab);
    auto* pixels = static_cast<uint32_t*>(s->pixels);
    int stride = s->pitch / 4;
    float mid = sz * 0.5f;
    float r_out = static_cast<float>(radius);
    float r_in = r_out - 2.6f;
    float sweep_rad = (pct_q / 100.0f) * 2.0f * static_cast<float>(M_PI);

    for (int py = 0; py < sz; ++py) {
      float dy = (py + 0.5f) - mid;
      for (int px = 0; px < sz; ++px) {
        float dx = (px + 0.5f) - mid;
        float dist = std::sqrt(dx * dx + dy * dy);
        float outer_cov = Clamp01(0.5f - (dist - r_out));
        if (outer_cov <= 0.01f) {
          pixels[py * stride + px] = 0;
          continue;
        }
        float ring_cov = Clamp01(0.5f - (r_in - dist));
        // Clockwise angle starting from 12 o'clock (dx=0, dy=-1)
        float ang = std::atan2(dx, -dy);
        if (ang < 0.0f) ang += 2.0f * static_cast<float>(M_PI);
        bool in_arc = (pct_q > 0 && ang <= sweep_rad);

        uint8_t rr = bgr, gg = bgg, bb = bgb;
        float bg_a = 0.90f;
        if (ring_cov > 0.01f) {
          uint8_t fr = in_arc ? ar : tr;
          uint8_t fg = in_arc ? ag : tg;
          uint8_t fb = in_arc ? ab : tb;
          rr = static_cast<uint8_t>(std::lround(fr * ring_cov + bgr * (1.0f - ring_cov)));
          gg = static_cast<uint8_t>(std::lround(fg * ring_cov + bgg * (1.0f - ring_cov)));
          bb = static_cast<uint8_t>(std::lround(fb * ring_cov + bgb * (1.0f - ring_cov)));
          bg_a = std::max(bg_a, ring_cov);
        }
        pixels[py * stride + px] = PackRGBA(
            rr, gg, bb, static_cast<uint8_t>(std::lround(255.0f * outer_cov * bg_a)));
      }
    }
    tex = SurfaceToTexture(s);
    SDL_FreeSurface(s);
    cache_[key] = tex;
  }
  if (tex) {
    SDL_Rect dst{cx - sz / 2, cy - sz / 2, sz, sz};
    SDL_RenderCopy(ren_, tex, nullptr, &dst);
  }
}

}  // namespace kk
