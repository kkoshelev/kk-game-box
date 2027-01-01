#include "ui_renderer.h"
#include "config.h"
#include "qr_code.h"

#include <SDL_image.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <vector>

namespace kk {

namespace {

// Refined obsidian + warm gold console palette
constexpr uint32_t kBgCanvas      = 0x0B0F17;
constexpr uint32_t kBgModal       = 0x131823;
constexpr uint32_t kBgSurface     = 0x1A2130;
constexpr uint32_t kBgSurfaceWarm = 0x201D17;
constexpr uint32_t kHairline      = 0x1E2636;
constexpr uint32_t kBorderMuted   = 0x2A3447;
constexpr uint32_t kGold          = 0xF5A623;
constexpr uint32_t kGoldSoft      = 0xF6B747;
constexpr uint32_t kGoldBorderDim = 0x7A561A;
constexpr uint32_t kAmberFill     = 0xEB9C18;
constexpr uint32_t kGreen         = 0x22C55E;
constexpr uint32_t kGreenPillBg   = 0x102F21;
constexpr uint32_t kGreenPillBd   = 0x1D6540;
constexpr uint32_t kAmberPillBg   = 0x2C200E;
constexpr uint32_t kAmberPillBd   = 0x7A5518;
constexpr uint32_t kRed           = 0xEF4444;
constexpr uint32_t kRedPillBg     = 0x32161A;
constexpr uint32_t kSky           = 0x38BDF8;
constexpr uint32_t kSkySoft       = 0x7DD3FC;
constexpr uint32_t kSkyPillBg     = 0x0C2538;
constexpr uint32_t kSkyPillBd     = 0x1D5E8A;
constexpr uint32_t kTextWhite     = 0xF8FAFC;
constexpr uint32_t kTextSecondary = 0x8E99AD;
constexpr uint32_t kTextDim       = 0x69758A;
constexpr uint32_t kTextDark      = 0x0E1117;

SDL_Color ToSdlColor(uint32_t rgb, uint8_t a = 255) {
  return SDL_Color{
      static_cast<uint8_t>((rgb >> 16) & 0xFF),
      static_cast<uint8_t>((rgb >> 8) & 0xFF),
      static_cast<uint8_t>(rgb & 0xFF),
      a,
  };
}

const ServerRuntimeState* FindServerState(const SystemSnapshot& snap, const std::string& id) {
  for (const auto& s : snap.servers) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

bool IsGameCurrentlyRunning(const GameEntry& g, const ServerRuntimeState* srv) {
  return MatchesRunningGame(g, srv);
}

uint32_t HashString(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

std::string ShortDeviceTag(const DeviceProfile& d) {
  if (d.display_name.find("RG503") != std::string::npos) return "RG503";
  if (d.display_name.find("RG353P") != std::string::npos) return "RG353P";
  if (d.display_name.find("RG351V") != std::string::npos) return "RG351V";
  return d.display_name;
}

std::string ToUpperAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return s;
}

std::string JoinServerLabels(const AppConfig& cfg) {
  if (cfg.servers.empty()) return "your servers";
  std::string out;
  for (size_t i = 0; i < cfg.servers.size(); ++i) {
    if (i > 0) out += (i + 1 == cfg.servers.size()) ? " & " : ", ";
    out += cfg.servers[i].label;
  }
  return out;
}

const char* TabLabel(Tab t) {
  switch (t) {
    case Tab::Retro: return "Retro";
    case Tab::Downloads: return "";
    case Tab::Streaming: return "Streaming";
    case Tab::Settings: return "Settings";
    case Tab::Help: return "Help";
  }
  return "";
}

std::string HardwareTierTag(const DeviceProfile& d) {
  if (d.hardware_tier == 1) return "RK3326";
  if (d.hardware_tier == 2) return "RK3566";
  return "High";
}

struct StreamingStatusCopy {
  std::string badge;
  std::string title;
  std::string body;
  std::string action_label;
  uint32_t pill_bg = kBgSurface;
  uint32_t pill_bd = kBorderMuted;
  uint32_t pill_fg = kTextSecondary;
  uint32_t border_col = kBorderMuted;
  uint32_t glow_col = kGold;
  uint8_t glow_alpha = 25;
};

StreamingStatusCopy BuildStreamingStatusCopy(StreamingIssue issue,
                                             const SystemSnapshot& snap,
                                             const AppConfig& cfg) {
  std::string host_lbl = cfg.host_label.empty() ? "Server" : cfg.host_label;
  std::string srv_names = JoinServerLabels(cfg);
  bool plural_srvs = (cfg.servers.size() > 1);
  StreamingStatusCopy c;

  if (snap.syncing && issue == StreamingIssue::None) {
    c.badge = "SYNCING";
    c.title = "Loading Your Games...";
    c.body = "Fetching your game library and cover art from " + srv_names + "...";
    c.pill_bg = kAmberPillBg;
    c.pill_bd = kAmberPillBd;
    c.pill_fg = kGoldSoft;
    c.border_col = kGoldBorderDim;
    c.glow_alpha = 35;
    return c;
  }

  switch (issue) {
    case StreamingIssue::NoWifi:
      c.badge = "OFFLINE";
      c.title = "Not Connected to Wi-Fi";
      c.body = "Connect to Wi-Fi in Settings to load and play your streamed PC games, "
               "or switch to Retro to play local games offline.";
      c.action_label = "Open Wi-Fi Settings";
      c.pill_bg = kBgSurface;
      c.pill_bd = kBorderMuted;
      c.pill_fg = kTextSecondary;
      c.border_col = kBorderMuted;
      c.glow_alpha = 20;
      break;

    case StreamingIssue::NoServers:
      c.badge = "NOT CONFIGURED";
      c.title = "Streaming Not Set Up";
      c.body = "No streaming PCs are configured on this console yet. "
               "You can hide this tab anytime in Settings -> Streaming.";
      c.action_label = "Open Streaming Settings";
      c.pill_bg = kBgSurface;
      c.pill_bd = kBorderMuted;
      c.pill_fg = kTextSecondary;
      c.border_col = kBorderMuted;
      c.glow_alpha = 20;
      break;

    case StreamingIssue::Unauthorized:
      c.badge = "ACCESS REVOKED";
      c.title = "Re-Enroll This Console";
      c.body = "Your access token for " + host_lbl +
               " is invalid or was revoked. Open Settings -> Server & Account to "
               "re-enroll this console with a fresh code.";
      c.action_label = "Enroll in Settings";
      c.pill_bg = 0x32161A;
      c.pill_bd = kRed;
      c.pill_fg = kRed;
      c.border_col = kRed;
      c.glow_col = kRed;
      c.glow_alpha = 40;
      break;

    case StreamingIssue::StreamingDisabledByScope:
      c.badge = "RETRO-ONLY DEVICE";
      c.title = "PC Streaming Not Enabled";
      c.body = "PC Streaming isn't enabled for this handheld on " + host_lbl +
               ". Your Retro Store and local games continue working normally — "
               "ask the server admin to grant Streaming access or hide this tab in Settings.";
      c.action_label = "Open Server Settings";
      c.pill_bg = kBgSurface;
      c.pill_bd = kBorderMuted;
      c.pill_fg = kTextSecondary;
      c.border_col = kBorderMuted;
      c.glow_alpha = 20;
      break;

    case StreamingIssue::NotPaired:
      c.badge = "PAIRING REQUIRED";
      c.title = "Console Not Paired";
      c.body = srv_names + (plural_srvs ? " are online, but this console isn't paired with them yet. "
                                        : " is online, but this console isn't paired with it yet. ") +
               "Re-pair this console on the streaming PC, then press (Y) to refresh.";
      c.pill_bg = kAmberPillBg;
      c.pill_bd = kAmberPillBd;
      c.pill_fg = kGoldSoft;
      c.border_col = kGoldBorderDim;
      c.glow_alpha = 40;
      break;

    case StreamingIssue::HostSleeping:
      c.badge = "AUTO-WAKE READY";
      c.title = host_lbl + " is Sleeping";
      c.body = "Wake " + host_lbl + " to load your PC games and cover art from " + srv_names +
               " (cached locally after the first sync).";
      c.action_label = "Wake " + host_lbl + " & Load Games";
      c.pill_bg = kAmberPillBg;
      c.pill_bd = kAmberPillBd;
      c.pill_fg = kGoldSoft;
      c.border_col = kGold;
      c.glow_alpha = 55;
      break;

    case StreamingIssue::HostWaking:
      c.badge = "STARTING UP";
      c.title = "Waking " + host_lbl + "...";
      c.body = host_lbl + " is starting up right now. Your games will appear automatically "
               "as soon as the server is ready.";
      c.pill_bg = kAmberPillBg;
      c.pill_bd = kAmberPillBd;
      c.pill_fg = kGoldSoft;
      c.border_col = kGoldBorderDim;
      c.glow_alpha = 45;
      break;

    case StreamingIssue::ServerDown:
      c.badge = "SERVER OFFLINE";
      c.title = "Streaming Server Unavailable";
      c.body = "Couldn't reach " + host_lbl + " right now. The server may be turned off "
               "or temporarily unavailable — press (Y) to try again.";
      c.pill_bg = 0x32161A;
      c.pill_bd = kRed;
      c.pill_fg = kRed;
      c.border_col = kBorderMuted;
      c.glow_col = kRed;
      c.glow_alpha = 30;
      break;

    case StreamingIssue::NoGamesOnHost:
      c.badge = "EMPTY LIBRARY";
      c.title = "No PC Games Found";
      c.body = srv_names + (plural_srvs ? " are online, " : " is online, ") +
               "but no playable games are listed yet. Add games on the host PC, then press (Y) to refresh.";
      c.pill_bg = kBgSurface;
      c.pill_bd = kBorderMuted;
      c.pill_fg = kTextSecondary;
      c.border_col = kBorderMuted;
      c.glow_alpha = 20;
      break;

    case StreamingIssue::None:
    default:
      c.badge = "READY";
      c.title = "No Games Cached Yet";
      c.body = "Press (Y) to refresh " + srv_names + " and load your PC game library.";
      c.pill_bg = kBgSurface;
      c.pill_bd = kBorderMuted;
      c.pill_fg = kTextSecondary;
      c.border_col = kBorderMuted;
      c.glow_alpha = 20;
      break;
  }
  return c;
}

}  // namespace

UiRenderer::~UiRenderer() {
  Shutdown();
}

bool UiRenderer::Init(SDL_Renderer* renderer, int width, int height,
                      const std::string& brand_icon_path) {
  ren_ = renderer;
  width_ = width;
  height_ = height;
  mode_ = SelectLayoutMode(width, height);
  gfx_.Init(ren_);
  SetBrandIconPath(brand_icon_path);
  SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
  LoadFonts();
  return font_body_ != nullptr;
}

void UiRenderer::SetBrandIconPath(const std::string& brand_icon_path) {
  if (!brand_icon_path.empty() && std::filesystem::exists(brand_icon_path)) {
    brand_icon_path_ = brand_icon_path;
  } else {
    brand_icon_path_ = FindAssetPath("logo-icon.png");
  }
}

void UiRenderer::ClearTextCache() {
  for (auto& kv : text_cache_) {
    if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
  }
  text_cache_.clear();
}

UiRenderer::CachedText UiRenderer::GetOrRenderText(TTF_Font* font, const std::string& text,
                                                   uint32_t rgb, uint8_t a) {
  if (!font || text.empty() || !ren_) return {};
  char prefix[64];
  std::snprintf(prefix, sizeof(prefix), "%p:%06x:%u:", static_cast<void*>(font), rgb, a);
  std::string key = std::string(prefix) + text;

  auto it = text_cache_.find(key);
  if (it != text_cache_.end()) return it->second;

  if (text_cache_.size() > 450) {
    ClearTextCache();
  }

  CachedText ct;
  SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), ToSdlColor(rgb, a));
  if (surf) {
    ct.tex = SDL_CreateTextureFromSurface(ren_, surf);
    ct.w = surf->w;
    ct.h = surf->h;
    if (ct.tex) SDL_SetTextureBlendMode(ct.tex, SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(surf);
  }
  text_cache_[key] = ct;
  return ct;
}

void UiRenderer::Shutdown() {
  ClearTextCache();
  gfx_.Clear();
  FreeFonts();
  ren_ = nullptr;
}

void UiRenderer::Resize(int width, int height) {
  if (width == width_ && height == height_) return;
  width_ = width;
  height_ = height;
  mode_ = SelectLayoutMode(width, height);
  ClearTextCache();
  gfx_.Clear();
  FreeFonts();
  LoadFonts();
}

void UiRenderer::LoadFonts() {
  std::string bold = FindFontPath(true);
  std::string reg = FindFontPath(false);
  if (bold.empty()) bold = reg;
  if (reg.empty()) reg = bold;
  if (bold.empty()) return;

  bool wide = (mode_ == LayoutMode::Wide16x9);
  font_hero_     = TTF_OpenFont(bold.c_str(), wide ? 28 : 26);
  font_title_    = TTF_OpenFont(bold.c_str(), wide ? 24 : 23);
  font_h2_       = TTF_OpenFont(bold.c_str(), wide ? 20 : 19);
  font_tab_bold_ = TTF_OpenFont(bold.c_str(), wide ? 17 : 18);
  font_tab_reg_  = TTF_OpenFont(reg.c_str(),  wide ? 17 : 18);
  font_bold_     = TTF_OpenFont(bold.c_str(), wide ? 16 : 16);
  font_body_     = TTF_OpenFont(reg.c_str(),  wide ? 16 : 15);
  font_badge_    = TTF_OpenFont(bold.c_str(), wide ? 13 : 13);
  font_small_    = TTF_OpenFont(reg.c_str(),  wide ? 14 : 14);
}

void UiRenderer::FreeFonts() {
  auto close = [](TTF_Font*& f) {
    if (f) {
      TTF_CloseFont(f);
      f = nullptr;
    }
  };
  close(font_hero_);
  close(font_title_);
  close(font_h2_);
  close(font_tab_bold_);
  close(font_tab_reg_);
  close(font_bold_);
  close(font_body_);
  close(font_badge_);
  close(font_small_);
}

int UiRenderer::MeasureTextWidth(TTF_Font* font, const std::string& text) {
  if (!font || text.empty()) return 0;
  int w = 0, h = 0;
  TTF_SizeUTF8(font, text.c_str(), &w, &h);
  return w;
}

void UiRenderer::DrawText(TTF_Font* font, const std::string& text, int x, int y,
                          uint32_t rgb, uint8_t a, int max_w, bool center_x) {
  if (!font || text.empty()) return;

  std::string display = text;
  if (max_w > 0 && MeasureTextWidth(font, display) > max_w) {
    while (display.size() > 3 && MeasureTextWidth(font, display + "...") > max_w) {
      display.pop_back();
    }
    display += "...";
  }

  CachedText ct = GetOrRenderText(font, display, rgb, a);
  if (ct.tex) {
    SDL_Rect dst{center_x ? (x - ct.w / 2) : x, y, ct.w, ct.h};
    SDL_RenderCopy(ren_, ct.tex, nullptr, &dst);
  }
}

void UiRenderer::DrawTextRotated(TTF_Font* font, const std::string& text, int cx, int cy,
                                 double angle_deg, uint32_t rgb, uint8_t a) {
  if (!font || text.empty()) return;
  SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), ToSdlColor(rgb, a));
  if (!surf) return;
  SDL_Texture* tex = SDL_CreateTextureFromSurface(ren_, surf);
  if (tex) {
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
    SDL_Rect dst{cx - surf->w / 2, cy - surf->h / 2, surf->w, surf->h};
    SDL_RenderCopyEx(ren_, tex, nullptr, &dst, angle_deg, nullptr, SDL_FLIP_NONE);
    SDL_DestroyTexture(tex);
  }
  SDL_FreeSurface(surf);
}

std::vector<std::string> UiRenderer::WrapLines(TTF_Font* font, const std::string& text, int max_w) {
  std::vector<std::string> out;
  if (!font || text.empty() || max_w <= 20) return out;

  // Preserve explicit paragraph breaks (\n)
  size_t start = 0;
  while (start <= text.size()) {
    size_t nl = text.find('\n', start);
    std::string para = (nl == std::string::npos) ? text.substr(start) : text.substr(start, nl - start);
    std::istringstream iss(para);
    std::string word, line;
    bool had_words = false;
    while (iss >> word) {
      had_words = true;
      std::string cand = line.empty() ? word : (line + " " + word);
      if (MeasureTextWidth(font, cand) <= max_w) {
        line = cand;
      } else {
        if (!line.empty()) out.push_back(line);
        line = word;
      }
    }
    if (!line.empty()) out.push_back(line);
    else if (!had_words && !out.empty()) out.push_back("");
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  return out;
}

void UiRenderer::DrawScrollbar(int x, int y, int h, float thumb_frac, float pos_frac) {
  if (h <= 12) return;
  gfx_.DrawRoundedBox(x, y, 4, h, 2.0f, 0x181E2C, 255);
  float tf = std::clamp(thumb_frac, 0.10f, 1.0f);
  float pf = std::clamp(pos_frac, 0.0f, 1.0f);
  int th = std::max(24, static_cast<int>(std::lround(h * tf)));
  int ty = y + static_cast<int>(std::lround((h - th) * pf));
  gfx_.DrawRoundedBox(x, ty, 4, th, 2.0f, 0x4A5872, 255);
}

void UiRenderer::DrawWrappedText(TTF_Font* font, const std::string& text, int x, int y,
                                 int max_w, int line_h, int max_lines,
                                 uint32_t rgb, uint8_t a, bool center_x) {
  if (!font || text.empty() || max_lines <= 0) return;
  std::istringstream iss(text);
  std::string word, line;
  std::vector<std::string> lines;

  while (iss >> word) {
    std::string candidate = line.empty() ? word : (line + " " + word);
    if (MeasureTextWidth(font, candidate) <= max_w) {
      line = candidate;
    } else {
      if (!line.empty()) lines.push_back(line);
      line = word;
      if (static_cast<int>(lines.size()) >= max_lines) break;
    }
  }
  if (!line.empty() && static_cast<int>(lines.size()) < max_lines) {
    lines.push_back(line);
  }

  for (size_t i = 0; i < lines.size(); ++i) {
    bool last = (static_cast<int>(i) == max_lines - 1);
    int tx = center_x ? (x + max_w / 2) : x;
    DrawText(font, lines[i], tx, y + static_cast<int>(i) * line_h, rgb, a,
             last ? max_w : 0, center_x);
  }
}

void UiRenderer::DrawHairline(int x1, int y, int x2, uint32_t rgb, uint8_t a) {
  SDL_SetRenderDrawColor(ren_,
                         static_cast<uint8_t>((rgb >> 16) & 0xFF),
                         static_cast<uint8_t>((rgb >> 8) & 0xFF),
                         static_cast<uint8_t>(rgb & 0xFF),
                         a);
  SDL_RenderDrawLine(ren_, x1, y, x2, y);
}

int UiRenderer::DrawCircleGlyph(int x, int cy, const std::string& ch,
                                uint32_t border_rgb, uint32_t text_rgb, int radius) {
  int d = radius * 2;
  gfx_.DrawCircle(x + radius, cy, static_cast<float>(radius), kBgModal, 220,
                  1.6f, border_rgb, 235);
  int th = TTF_FontHeight(font_badge_);
  DrawText(font_badge_, ch, x + radius, cy - th / 2, text_rgb, 255, 0, true);
  return d;
}

int UiRenderer::DrawKeycapGlyph(int x, int cy, const std::string& label, int h,
                                uint32_t fill_rgb, uint8_t fill_a, uint32_t border_rgb,
                                uint32_t text_rgb, TTF_Font* font) {
  TTF_Font* f = font ? font : font_badge_;
  int tw = MeasureTextWidth(f, label);
  int pad_x = (label.size() == 1) ? 9 : 8;
  int w = std::max(h, tw + pad_x * 2);
  gfx_.DrawRoundedBox(x, cy - h / 2, w, h, 6.0f, fill_rgb, fill_a, 1.5f, border_rgb, 235);
  int th = TTF_FontHeight(f);
  DrawText(f, label, x + w / 2, cy - th / 2, text_rgb, 255, 0, true);
  return w;
}

void UiRenderer::RenderFallbackCover(int x, int y, int w, int h, float r,
                                     const GameEntry& g, float dim) {
  uint32_t hash = HashString(g.title + g.server_id);
  uint32_t palettes[][2] = {
      {0x1A2E47, 0x0B121E},
      {0x311C3B, 0x110C18},
      {0x143330, 0x091619},
      {0x3A2416, 0x130D09},
      {0x1E2642, 0x0C101C},
      {0x2D1D2C, 0x110C12},
  };
  auto& pal = palettes[hash % 6];
  gfx_.DrawGradientBox(x, y, w, h, r, pal[0], pal[1], 255);

  if (dim < 0.99f) {
    uint8_t da = static_cast<uint8_t>(std::lround((1.0f - dim) * 255.0f));
    gfx_.DrawRoundedBox(x, y, w, h, r, 0x000000, da);
  }

  // Refined typographic poster title centered in lower half (no clunky circle)
  DrawWrappedText(font_h2_, g.title, x + 14, y + h / 2 - 14, w - 28, 26, 3,
                  kTextWhite, static_cast<uint8_t>(std::lround(235 * dim)), true);
}

void UiRenderer::RenderTopBar(const SystemSnapshot& snap, const DownloadSnapshot& downloads,
                              const AppConfig& cfg, const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int bar_h = wide ? 60 : 54;
  int cy = bar_h / 2;

  // Full-width subtle bottom divider matching wide-home.jpg & compact-home.jpg
  DrawHairline(0, bar_h - 1, width_, kHairline, 255);

  // Compact Wi-Fi step 2 (full-width password keyboard) uses a dedicated compact header
  if (!wide && ui.active_tab == Tab::Settings && ui.settings_view == SettingsView::Wifi &&
      ui.wifi_kbd_open) {
    gfx_.DrawWifiIcon(20, cy - 10, 20, snap.wifi.signal_pct, true, kTextWhite);
    std::string hdr = "Wi-Fi Password: " + ui.wifi_target_ssid;
    DrawText(font_h2_, hdr, 48, cy - TTF_FontHeight(font_h2_) / 2, kTextWhite, 255, width_ - 170);
    int rx = width_ - 18;
    int batt_pct = snap.battery.present ? snap.battery.capacity_pct : 84;
    std::string pct_txt = std::to_string(batt_pct) + "%";
    int pct_w = MeasureTextWidth(font_bold_, pct_txt);
    rx -= pct_w;
    DrawText(font_bold_, pct_txt, rx, cy - TTF_FontHeight(font_bold_) / 2, kTextWhite);
    rx -= 36;
    gfx_.DrawBatteryIcon(rx, cy - 7, 28, 14, batt_pct, snap.battery.charging, kTextWhite);
    return;
  }

  // Left brand emblem + title on Wide 16:9
  if (wide) {
    int lx = 26;
    if (!brand_icon_path_.empty()) {
      gfx_.DrawIconImage(brand_icon_path_, lx, cy - 16, 32, 32, 255);
      lx += 40;
    }
    int th = TTF_FontHeight(font_h2_);
    std::string title_upper = ToUpperAscii(cfg.app_title.empty() ? "KK GAME BOX" : cfg.app_title);
    DrawText(font_h2_, title_upper, lx, cy - th / 2, kTextWhite);
  }

  // Dynamic top navigation: Retro -> [↓N icon] -> [Streaming] -> Settings -> Help
  bool show_dl_tab = (downloads.active_count > 0 || ui.active_tab == Tab::Downloads);
  std::vector<Tab> tabs = VisibleTabs(cfg, snap, show_dl_tab);
  int gap = wide ? ((width_ < 900 && tabs.size() >= 5) ? 18
                    : (tabs.size() >= 5 ? 24 : ((width_ < 900 && tabs.size() >= 4) ? 22 : 34)))
                 : ((tabs.size() >= 5) ? 15 : ((tabs.size() >= 4) ? 20 : 26));
  std::vector<int> tab_ws(tabs.size(), 0);
  int total_w = 0;
  for (size_t i = 0; i < tabs.size(); ++i) {
    bool act = (ui.active_tab == tabs[i]);
    if (tabs[i] == Tab::Downloads) {
      tab_ws[i] = 36;
    } else {
      tab_ws[i] = MeasureTextWidth(act ? font_tab_bold_ : font_tab_reg_, TabLabel(tabs[i]));
    }
    total_w += tab_ws[i] + (i > 0 ? gap : 0);
  }

  int tx = wide ? ((width_ - total_w) / 2 + (width_ < 900 && tabs.size() >= 5 ? 14 : -4)) : 20;
  int th_tab = TTF_FontHeight(font_tab_bold_);
  for (size_t i = 0; i < tabs.size(); ++i) {
    bool act = (ui.active_tab == tabs[i]);
    if (tabs[i] == Tab::Downloads) {
      int icx = tx + tab_ws[i] / 2 - 2;
      int ring_r = 12;
      bool has_err = downloads.any_failed && !downloads.any_active;
      uint32_t arc_col = has_err ? kRed : (act ? kGold : kSky);
      gfx_.DrawGlowBox(icx - ring_r, cy - ring_r, ring_r * 2, ring_r * 2,
                       static_cast<float>(ring_r), 7, arc_col, act ? 65 : 42);
      float prog = downloads.any_active ? std::max(0.08f, downloads.active_progress) : 1.0f;
      gfx_.DrawProgressRing(icx, cy, ring_r, prog, kBgModal, kBorderMuted, arc_col);
      int bob = downloads.any_active
                    ? static_cast<int>(std::lround(std::sin(ui.anim_tick_ms * 0.006f) * 1.5f))
                    : 0;
      gfx_.DrawDownArrowIcon(icx, cy + bob, 13, act ? kTextWhite : (has_err ? kRed : kSkySoft));
      if (downloads.active_count > 0) {
        std::string cnt = std::to_string(downloads.active_count);
        int bw = std::max(16, MeasureTextWidth(font_badge_, cnt) + 8);
        int bh = 16;
        int bx = icx + 6;
        int by = cy - 15;
        gfx_.DrawRoundedBox(bx, by, bw, bh, 8.0f, arc_col, 255, 1.4f, kBgCanvas, 255);
        DrawText(font_badge_, cnt, bx + bw / 2, by + (bh - TTF_FontHeight(font_badge_)) / 2,
                 kTextDark, 255, 0, true);
      }
      if (act) {
        gfx_.DrawRoundedBox(tx - 4, bar_h - 4, tab_ws[i] + 8, 4, 2.0f, kGold, 255);
      }
    } else {
      DrawText(act ? font_tab_bold_ : font_tab_reg_, TabLabel(tabs[i]), tx, cy - th_tab / 2,
               act ? kTextWhite : kTextSecondary);
      if (act) {
        int ul_pad = 6;
        gfx_.DrawRoundedBox(tx - ul_pad, bar_h - 4, tab_ws[i] + ul_pad * 2, 4, 2.0f, kGold, 255);
      }
    }
    tx += tab_ws[i] + gap;
  }

  // Right clean vector status cluster: [Syncing...] [Wi-Fi] + Battery + %
  bool show_wifi_icon =
      snap.wifi.connected || (cfg.streaming_tab_mode != StreamingTabMode::AlwaysHide);
  uint32_t wifi_col = snap.wifi.connected ? kTextWhite : kTextDim;
  bool show_sync_pill = snap.syncing && IsStreamingTabVisible(cfg, snap) &&
                        !(width_ < 900 && tabs.size() >= 5);

  int rx = width_ - (wide ? 24 : 18);
  int batt_pct = snap.battery.present ? snap.battery.capacity_pct : 84;
  std::string pct_txt = std::to_string(batt_pct) + "%";
  int pct_w = MeasureTextWidth(font_bold_, pct_txt);
  int pct_h = TTF_FontHeight(font_bold_);

  if (wide) {
    int bw = 28, bh = 14;
    rx -= bw;
    gfx_.DrawBatteryIcon(rx, cy - bh / 2, bw, bh, batt_pct, snap.battery.charging, kTextWhite);
    rx -= (pct_w + 10);
    DrawText(font_bold_, pct_txt, rx, cy - pct_h / 2, kTextWhite);
    if (show_wifi_icon) {
      rx -= 34;
      gfx_.DrawWifiIcon(rx, cy - 11, 22, snap.wifi.signal_pct, snap.wifi.connected, wifi_col);
    }
    if (show_sync_pill) {
      int sw = MeasureTextWidth(font_badge_, "Syncing...") + 16;
      rx -= (sw + 10);
      gfx_.DrawRoundedBox(rx, cy - 12, sw, 24, 12.0f, kAmberPillBg, 255, 1.2f, kGoldBorderDim, 240);
      DrawText(font_badge_, "Syncing...", rx + sw / 2,
               cy - TTF_FontHeight(font_badge_) / 2, kGoldSoft, 255, 0, true);
    }
  } else {
    rx -= pct_w;
    DrawText(font_bold_, pct_txt, rx, cy - pct_h / 2, kTextWhite);
    rx -= 36;
    gfx_.DrawBatteryIcon(rx, cy - 7, 28, 14, batt_pct, snap.battery.charging, kTextWhite);
    if (show_wifi_icon) {
      rx -= 30;
      gfx_.DrawWifiIcon(rx, cy - 10, 20, snap.wifi.signal_pct, snap.wifi.connected, wifi_col);
    }
  }
}

void UiRenderer::RenderBottomBar(const SystemSnapshot& snap, const RetroLibrary& retro,
                                 const DownloadSnapshot& downloads, const DeviceProfile& device,
                                 const AppConfig& cfg, const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int bar_h = wide ? 46 : 44;
  int by = height_ - bar_h;
  int cy = by + bar_h / 2;

  DrawHairline(0, by, width_, kHairline, 255);

  int th = TTF_FontHeight(font_small_);

  struct FootItem {
    bool is_circle;
    std::string key;
    std::string label;
    uint32_t key_border;
    uint32_t key_text;
    uint32_t lbl_text;
  };
  auto draw_centered_footer = [&](const std::vector<FootItem>& items) {
    int gap = wide ? 26 : 16;
    int total_w = 0;
    std::vector<int> kws;
    kws.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
      int kw = items[i].is_circle
                   ? 22
                   : std::max(26, MeasureTextWidth(font_badge_, items[i].key) + 16);
      kws.push_back(kw);
      total_w += kw + 7 + MeasureTextWidth(font_small_, items[i].label);
      if (i > 0) total_w += gap;
    }
    int x = (width_ - total_w) / 2;
    for (size_t i = 0; i < items.size(); ++i) {
      const auto& it = items[i];
      if (it.is_circle) {
        x += DrawCircleGlyph(x, cy, it.key, it.key_border, it.key_text, 11) + 7;
      } else {
        x += DrawKeycapGlyph(x, cy, it.key, 21, kBgModal, 220, it.key_border, it.key_text) + 7;
      }
      DrawText(font_small_, it.label, x, cy - th / 2, it.lbl_text);
      x += MeasureTextWidth(font_small_, it.label) + gap;
    }
  };

  if (ui.modal == ModalType::InUseWarning || ui.modal == ModalType::AdvancedModeConfirm ||
      ui.modal == ModalType::RetroDeleteConfirm || ui.modal == ModalType::CancelAllDownloadsConfirm ||
      ui.modal == ModalType::LeaveServerConfirm) {
    draw_centered_footer({
        {true, "A", "Confirm", kGold, kGold, kTextSecondary},
        {true, "B", "Cancel", kTextSecondary, kTextSecondary, kTextSecondary},
    });
    return;
  }

  if (ui.modal == ModalType::EnrollCode) {
    draw_centered_footer({
        {true, "B", "Cancel", kTextSecondary, kTextWhite, kTextSecondary},
    });
    return;
  }

  if (ui.modal == ModalType::StoreSearch || ui.modal == ModalType::EnrollUrl) {
    bool is_enroll = (ui.modal == ModalType::EnrollUrl);
    draw_centered_footer({
        {true, "A", "Type", kGold, kGold, kTextSecondary},
        {true, "X", "Delete", kTextSecondary, kTextWhite, kTextSecondary},
        {false, "START", is_enroll ? "Connect" : "Search", kSky, kSkySoft, kSkySoft},
        {true, "B", "Cancel", kTextSecondary, kTextWhite, kTextSecondary},
    });
    return;
  }

  if (ui.modal == ModalType::RetroInfo) {
    std::vector<FootItem> items;
    if (ui.store_open) {
      items.push_back({true, "A", "Queue / Open", kGold, kGold, kTextSecondary});
    } else {
      items.push_back({true, "A", "Play", kGold, kGold, kTextSecondary});
      items.push_back({true, "X", wide ? "Delete Game" : "Delete", kRed, kRed, kTextSecondary});
    }
    items.push_back({false, "D-PAD", "Scroll", kBorderMuted, kTextWhite, kTextSecondary});
    items.push_back({true, "B", "Close", kTextSecondary, kTextWhite, kTextSecondary});
    draw_centered_footer(items);
    return;
  }

  if (ui.modal == ModalType::WelcomeBack) {
    draw_centered_footer({
        {true, "A", "Select", kGold, kGold, kTextSecondary},
        {true, "B", "Library", kTextSecondary, kTextWhite, kTextSecondary},
    });
    return;
  }

  if (ui.modal == ModalType::GameMenu) {
    if (wide) return;
    draw_centered_footer({
        {true, "A", "Select", kGold, kGold, kGoldSoft},
        {true, "B", "Back to Game", kGold, kGold, kGoldSoft},
    });
    return;
  }

  if (ui.modal == ModalType::LaunchWake) {
    draw_centered_footer({
        {true, "B", "Cancel", kGold, kGold, kTextWhite},
    });
    return;
  }

  if (ui.active_tab == Tab::Streaming) {
    if (snap.games.empty()) {
      StreamingIssue issue = ResolveStreamingIssue(cfg, snap);
      std::vector<FootItem> items;
      if (issue == StreamingIssue::NoWifi) {
        items.push_back({true, "A", wide ? "Open Wi-Fi" : "Wi-Fi", kGold, kGold, kTextSecondary});
      } else if (issue == StreamingIssue::NoServers) {
        items.push_back({true, "A", wide ? "Streaming Settings" : "Settings", kGold, kGold, kTextSecondary});
      } else if (issue == StreamingIssue::HostSleeping) {
        items.push_back({true, "A", wide ? "Wake Server" : "Wake", kGold, kGold, kTextSecondary});
      }
      items.push_back({false, "L1/R1", wide ? "Switch Tab" : "Tabs", kBorderMuted, kTextWhite, kTextSecondary});
      if (snap.wifi.connected && !cfg.servers.empty()) {
        items.push_back({true, "Y", "Retry", kGold, kGold, kTextSecondary});
      }
      draw_centered_footer(items);
      return;
    }

    bool sel_running = false;
    int si = std::clamp(ui.selected_game, 0, static_cast<int>(snap.games.size()) - 1);
    sel_running = IsGameCurrentlyRunning(snap.games[si],
                                         FindServerState(snap, snap.games[si].server_id));
    std::string a_lbl = sel_running ? "Resume" : "Play";

    if (wide) {
      std::vector<FootItem> items;
      items.push_back({true, "A", a_lbl, sel_running ? kGreen : kGold,
                       sel_running ? kGreen : kGold, sel_running ? kGreen : kTextSecondary});
      if (sel_running) {
        items.push_back({true, "X", "Quit Game", kRed, kRed, kTextSecondary});
      }
      items.push_back({false, "L1/R1", "Switch Tab", kGoldBorderDim, kGoldSoft, kTextSecondary});
      items.push_back({true, "Y", "Refresh", kGold, kGold, kTextSecondary});
      draw_centered_footer(items);
    } else {
      std::string hk = device.has_f_button ? "F" : "SEL+START";
      std::vector<FootItem> items;
      items.push_back({true, "A", a_lbl, sel_running ? kGreen : kGold,
                       sel_running ? kGreen : kGold, sel_running ? kGreen : kTextSecondary});
      items.push_back({false, "L1/R1", "Tabs", kBorderMuted, kTextWhite, kTextSecondary});
      items.push_back({true, "Y", "Refresh", kGold, kGold, kTextSecondary});
      items.push_back({false, hk, "Menu", kBorderMuted, kTextWhite, kTextSecondary});
      draw_centered_footer(items);
    }
    return;
  }

  if (ui.active_tab == Tab::Downloads) {
    std::vector<FootItem> items;
    bool sel_failed = false;
    bool sel_downloading = false;
    if (!downloads.items.empty()) {
      int di = std::clamp(ui.dl_selected, 0, static_cast<int>(downloads.items.size()) - 1);
      sel_failed = (downloads.items[di].status == DownloadStatus::Failed);
      sel_downloading = (downloads.items[di].status == DownloadStatus::Downloading ||
                         downloads.items[di].status == DownloadStatus::Paused);
    }
    if (sel_failed) {
      items.push_back({true, "A", "Retry", kGold, kGold, kTextSecondary});
    }
    if (!downloads.items.empty()) {
      items.push_back({true, "X",
                       sel_downloading ? (wide ? "Cancel Download" : "Cancel") : "Remove",
                       kRed, kRed, kTextWhite});
      if (downloads.items.size() > 1) {
        items.push_back({true, "Y", "Cancel All", kGold, kGold, kTextSecondary});
      }
    }
    items.push_back({false, "L1/R1", wide ? "Switch Tab" : "Tabs", kBorderMuted, kTextWhite, kTextSecondary});
    draw_centered_footer(items);
    return;
  }

  if (ui.active_tab == Tab::Retro) {
    if (ui.store_open) {
      if (!ui.store_error_title.empty()) {
        draw_centered_footer({
            {true, "Y", "Retry", kGold, kGold, kTextSecondary},
            {true, "B", "Back to Retro", kTextSecondary, kTextWhite, kTextSecondary},
        });
        return;
      }
      if (!ui.store_in_games) {
        std::vector<FootItem> items = {
            {true, "A", wide ? "Browse System" : "Browse", kGold, kGold, kTextSecondary},
            {true, "B", wide ? "Back to Retro" : "Retro", kTextSecondary, kTextWhite, kTextSecondary},
            {false, "SELECT", "Search", kSky, kSkySoft, kSkySoft},
            {true, "Y", "Refresh", kSky, kSkySoft, kTextSecondary},
        };
        draw_centered_footer(items);
      } else {
        std::string a_lbl = "Queue";
        if (ui.store_game_selected >= 0 &&
            ui.store_game_selected < static_cast<int>(ui.store_games.size())) {
          const auto& sg = ui.store_games[ui.store_game_selected];
          bool is_inst = retro.HasLocalFile(sg.system_id, sg.filename);
          DownloadStatus dst = DownloadStatus::Queued;
          bool in_dl = false;
          for (const auto& di : downloads.items) {
            if (di.system_id == sg.system_id && di.game_id == sg.game_id) {
              in_dl = true;
              dst = di.status;
              break;
            }
          }
          if (is_inst) a_lbl = "Play";
          else if (in_dl && (dst == DownloadStatus::Downloading || dst == DownloadStatus::Paused))
            a_lbl = "Downloads";
          else if (in_dl && dst == DownloadStatus::Queued) a_lbl = "Unqueue";
        }
        std::vector<FootItem> items;
        items.push_back({true, "A", a_lbl, kGold, kGold, kTextSecondary});
        items.push_back({true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary});
        if (!ui.store_preview_video_path.empty() && cfg.retro_video_previews) {
          items.push_back({true, "X", cfg.retro_video_muted ? "Unmute" : "Mute",
                           kTextSecondary, kTextWhite, kTextSecondary});
        }
        items.push_back({true, "Y",
                         wide ? (ui.store_hide_installed ? "Filter: New" : "Filter: All") : "Filter",
                         kSky, kSkySoft, kTextSecondary});
        items.push_back({false, "SELECT", "Search", kBorderMuted, kTextWhite, kTextSecondary});
        if (wide) {
          items.push_back({false, "START", "Info", kBorderMuted, kTextWhite, kTextSecondary});
        }
        draw_centered_footer(items);
      }
      return;
    }

    if (!ui.retro_in_games) {
      std::vector<FootItem> items;
      items.push_back({true, "A", wide ? "Open System" : "Open", kGold, kGold, kTextSecondary});
      if (IsRetroStoreAvailable(cfg, snap)) {
        items.push_back({true, "X", wide ? "Game Store" : "Store", kSky, kSkySoft, kSkySoft});
      } else if (!IsDeviceEnrolled(cfg)) {
        items.push_back({true, "X", wide ? "Connect Server" : "Connect", kSky, kSkySoft, kSkySoft});
      }
      items.push_back({false, "L1/R1", wide ? "Switch Tab" : "Tabs", kBorderMuted, kTextWhite, kTextSecondary});
      items.push_back({true, "Y", wide ? "Rescan SD" : "Rescan", kGold, kGold, kTextSecondary});
      draw_centered_footer(items);
    } else {
      bool has_video = false;
      bool can_store = false;
      auto sys_list = retro.DisplaySystemsWithDownloads(downloads);
      if (ui.retro_sys_selected >= 0 &&
          ui.retro_sys_selected < static_cast<int>(sys_list.size())) {
        const auto& sys = sys_list[ui.retro_sys_selected];
        can_store = (!sys.is_virtual && IsRetroStoreAvailable(cfg, snap));
        int n_inc = 0;
        if (!sys.is_virtual) {
          for (const auto& di : downloads.items) {
            if (RetroLibrary::SystemIdsMatch(di.system_id, sys.id) &&
                (di.status == DownloadStatus::Downloading || di.status == DownloadStatus::Queued ||
                 di.status == DownloadStatus::Paused)) {
              ++n_inc;
            }
          }
        }
        int loc_idx = ui.retro_game_selected - n_inc;
        const auto& gs = sys.games;
        if (loc_idx >= 0 && loc_idx < static_cast<int>(gs.size())) {
          has_video = !gs[loc_idx].video_path.empty() && cfg.retro_video_previews;
        }
      }
      std::vector<FootItem> items;
      items.push_back({true, "A", "Play", kGold, kGold, kTextSecondary});
      items.push_back({true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary});
      if (has_video) {
        items.push_back({true, "X", cfg.retro_video_muted ? "Unmute" : "Mute",
                         kTextSecondary, kTextWhite, kTextSecondary});
      }
      items.push_back({true, "Y", wide ? "Favorite" : "Fav", kGold, kGold, kTextSecondary});
      if (can_store) {
        items.push_back({false, "SELECT", "Store", kSky, kSkySoft, kSkySoft});
      }
      items.push_back({false, "START", "Info", kBorderMuted, kTextWhite, kTextSecondary});
      if (wide && !can_store) {
        items.push_back({false, "L2/R2", "A-Z", kBorderMuted, kTextWhite, kTextSecondary});
      }
      draw_centered_footer(items);
    }
    return;
  }

  if (ui.active_tab == Tab::Help) {
    draw_centered_footer({
        {false, "L1/R1", wide ? "Switch Tab" : "Tabs", kBorderMuted, kTextWhite, kTextSecondary},
    });
    return;
  }

  // Settings tab (Menu, Subpages, and Wi-Fi)
  if (ui.settings_view == SettingsView::Menu) {
    draw_centered_footer({
        {true, "A", "Open", kGold, kGold, kTextSecondary},
        {false, "L1/R1", wide ? "Switch Tab" : "Tabs", kBorderMuted, kTextWhite, kTextSecondary},
    });
    return;
  }

  if (ui.settings_view == SettingsView::ManageStorage) {
    std::vector<FootItem> items;
    items.push_back({true, "X",
                     wide ? "Delete Game (Keep Saves)" : (ui.storage.dual_card ? "Delete" : "Delete (Keep Saves)"),
                     kRed, kRed, kTextWhite});
    if (ui.storage.dual_card) {
      items.push_back({true, "Y",
                       wide ? ("Target: " + DownloadStorageModeShortLabel(cfg.download_storage_mode))
                            : DownloadStorageModeShortLabel(cfg.download_storage_mode),
                       kSky, kSkySoft, kSkySoft});
    }
    items.push_back({true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary});
    draw_centered_footer(items);
    return;
  }

  if (ui.settings_view != SettingsView::Wifi) {
    std::vector<FootItem> items;
    if (ui.settings_view == SettingsView::Server) {
      items.push_back({true, "A", "Select", kGold, kGold, kTextSecondary});
    } else if (ui.settings_view == SettingsView::Streaming) {
      items.push_back({true, "A", "Change / Toggle", kGold, kGold, kTextSecondary});
    } else if (ui.settings_view == SettingsView::DisplayAudio ||
               ui.settings_view == SettingsView::RetroLib) {
      items.push_back({true, "A", "Select / Toggle", kGold, kGold, kTextSecondary});
    } else {
      items.push_back({true, "A", "Confirm", kGold, kGold, kTextSecondary});
    }
    items.push_back({true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary});
    draw_centered_footer(items);
    return;
  }

  // Wi-Fi sub-screen footer
  if (wide) {
    draw_centered_footer({
        {true, "A", "Select / Type", kTextSecondary, kTextWhite, kTextSecondary},
        {true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary},
        {true, "X", "Forget / Del", kTextSecondary, kTextWhite, kTextSecondary},
        {true, "Y", "Rescan / Show", kTextSecondary, kTextWhite, kTextSecondary},
        {false, "START", "Connect", kBorderMuted, kTextWhite, kTextSecondary},
    });
  } else if (ui.wifi_kbd_open) {
    draw_centered_footer({
        {true, "A", "Type", kTextWhite, kTextWhite, kGoldSoft},
        {true, "X", "Delete", kTextWhite, kTextWhite, kGoldSoft},
        {false, "START", "Connect", kTextWhite, kTextWhite, kGoldSoft},
        {true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary},
    });
  } else {
    draw_centered_footer({
        {true, "A", "Connect", kGold, kGold, kTextSecondary},
        {true, "X", "Forget", kTextSecondary, kTextWhite, kTextSecondary},
        {true, "Y", "Rescan", kGold, kGold, kTextSecondary},
        {true, "B", "Back", kTextSecondary, kTextWhite, kTextSecondary},
    });
  }
}

void UiRenderer::RenderStreamingTab(const SystemSnapshot& snap, const DeviceProfile& device,
                                    const AppConfig& cfg, const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = wide ? 60 : 54;
  int bot_y = height_ - (wide ? 46 : 44);
  int info_h = wide ? 56 : 52;
  int cards_area_h = (bot_y - info_h) - top_y;
  StreamingIssue issue = ResolveStreamingIssue(cfg, snap);

  if (snap.games.empty()) {
    StreamingStatusCopy sc = BuildStreamingStatusCopy(issue, snap, cfg);
    int pw = std::min(width_ - 48, wide ? 580 : 548);
    int ph = sc.action_label.empty() ? 236 : 272;
    int px = (width_ - pw) / 2;
    int py = top_y + (bot_y - top_y - ph) / 2;

    gfx_.DrawGlowBox(px, py, pw, ph, 16.0f, 14, sc.glow_col, sc.glow_alpha);
    gfx_.DrawRoundedBox(px, py, pw, ph, 16.0f, kBgModal, 255, 1.8f, sc.border_col, 240);

    int bw_pill = MeasureTextWidth(font_badge_, sc.badge) + 24;
    gfx_.DrawRoundedBox(width_ / 2 - bw_pill / 2, py + 24, bw_pill, 26, 13.0f,
                        sc.pill_bg, 255, 1.3f, sc.pill_bd, 255);
    DrawText(font_badge_, sc.badge, width_ / 2,
             py + 24 + (26 - TTF_FontHeight(font_badge_)) / 2, sc.pill_fg, 255, 0, true);

    DrawText(font_title_, sc.title, width_ / 2, py + 64, kTextWhite, 255, pw - 44, true);
    DrawWrappedText(font_body_, sc.body, px + 32, py + 106, pw - 64, 23, 4,
                    kTextSecondary, 255, true);

    if (!sc.action_label.empty()) {
      int bw = std::min(pw - 64, std::max(270, MeasureTextWidth(font_h2_, sc.action_label) + 48));
      int bh = 46;
      int bx = width_ / 2 - bw / 2;
      int by = py + ph - 66;
      gfx_.DrawRoundedBox(bx, by, bw, bh, 12.0f, kGold, 255);
      DrawText(font_h2_, sc.action_label, width_ / 2,
               by + (bh - TTF_FontHeight(font_h2_)) / 2, kTextDark, 255, bw - 20, true);
    }
    return;
  }

  int cols = Columns();
  int pad_x = wide ? 34 : 22;
  int gap = wide ? 24 : 20;
  int base_w = (width_ - pad_x * 2 - gap * (cols - 1)) / cols;
  int base_h = std::min(cards_area_h - (wide ? 42 : 44), static_cast<int>(base_w * 1.46f));
  int base_y = top_y + (cards_area_h - base_h) / 2 + 4;

  int total_rows = (static_cast<int>(snap.games.size()) + cols - 1) / cols;
  int vis_row = std::clamp(ui.scroll_row, 0, std::max(0, total_rows - 1));

  // Render unselected cards first, then selected card on top so its golden glow never clips!
  auto draw_card = [&](int c, bool is_selected) {
    int idx = vis_row * cols + c;
    if (idx >= static_cast<int>(snap.games.size())) return;

    const auto& g = snap.games[idx];
    const auto* srv = FindServerState(snap, g.server_id);
    bool is_this_running = IsGameCurrentlyRunning(g, srv);
    bool is_busy_other = srv && (srv->busy || srv->paused_app) && !is_this_running;

    int grow_x = is_selected ? (wide ? 6 : 6) : 0;
    int grow_y = is_selected ? (wide ? 12 : 14) : 0;
    int cx = pad_x + c * (base_w + gap) - grow_x;
    int cy = base_y - grow_y;
    int cw = base_w + grow_x * 2;
    int ch = base_h + grow_y * 2;
    float r = 13.0f;

    if (is_selected) {
      gfx_.DrawGlowBox(cx, cy, cw, ch, r, wide ? 14 : 15,
                       is_this_running ? kGreen : kGold, 115);
    }

    // Full-bleed portrait cover art clipped to smooth anti-aliased rounded corners
    float dim = is_busy_other ? 0.54f : (is_this_running ? 0.88f : 1.0f);
    bool has_art = gfx_.DrawRoundedImage(g.cover_path, cx, cy, cw, ch, r, dim);
    if (!has_art) {
      RenderFallbackCover(cx, cy, cw, ch, r, g, dim);
    }

    if (is_this_running) {
      // Vibrant emerald RUNNING ribbon -> clearly distinct from IN USE & invites instant Resume!
      std::string rtxt = "RUNNING  •  " + g.server_label;
      int band_h = wide ? 34 : 32;
      float tilt = wide ? 14.0f : 0.0f;
      gfx_.DrawCardRibbon(cx, cy, cw, ch, r, band_h, tilt, 0x1FB65C, 245);
      double angle_deg = wide ? (-std::atan2(tilt * 2.0, static_cast<double>(cw)) * 180.0 / M_PI) : 0.0;
      DrawTextRotated(font_badge_, rtxt, cx + cw / 2, cy + ch / 2, angle_deg, 0x061D0F);
    } else if (!is_busy_other) {
      int pill_h = 26;
      int pill_w = MeasureTextWidth(font_badge_, g.server_label) + 20;
      gfx_.DrawRoundedBox(cx + 10, cy + 10, pill_w, pill_h, 13.0f,
                          0x0B0F17, 210, 1.4f,
                          is_selected ? kGold : kBorderMuted, is_selected ? 230 : 210);
      int th = TTF_FontHeight(font_badge_);
      DrawText(font_badge_, g.server_label, cx + 10 + pill_w / 2, cy + 10 + (pill_h - th) / 2,
               is_selected ? kGoldSoft : kTextWhite, 255, 0, true);
    } else {
      // Bold amber IN USE • ARR X ribbon across other games on the busy server
      std::string rtxt = "IN USE  •  " + g.server_label;
      int band_h = wide ? 34 : 32;
      float tilt = wide ? 14.0f : 0.0f;
      gfx_.DrawCardRibbon(cx, cy, cw, ch, r, band_h, tilt, kAmberFill, 245);
      double angle_deg = wide ? (-std::atan2(tilt * 2.0, static_cast<double>(cw)) * 180.0 / M_PI) : 0.0;
      DrawTextRotated(font_badge_, rtxt, cx + cw / 2, cy + ch / 2, angle_deg, kTextDark);
    }

    // Crisp anti-aliased outer card border
    if (is_selected) {
      gfx_.DrawRoundedBox(cx - 1, cy - 1, cw + 2, ch + 2, r + 1.0f,
                          0x000000, 0, 2.5f, is_this_running ? kGreen : kGold, 255);
    } else {
      gfx_.DrawRoundedBox(cx, cy, cw, ch, r, 0x000000, 0, 1.4f,
                          is_this_running ? kGreen : kBorderMuted, 220);
    }
  };

  for (int c = 0; c < cols; ++c) {
    int idx = vis_row * cols + c;
    if (idx != ui.selected_game) draw_card(c, false);
  }
  for (int c = 0; c < cols; ++c) {
    int idx = vis_row * cols + c;
    if (idx == ui.selected_game) draw_card(c, true);
  }

  // Selected Game Info Strip directly below cards:
  // Clean bold game title only when Ready (card already shows the server pill);
  // only show a status pill for non-ready/exceptional states (Sleeping, Offline, In Use).
  int sel_idx = std::clamp(ui.selected_game, 0, static_cast<int>(snap.games.size()) - 1);
  const auto& sel = snap.games[sel_idx];
  const auto* sel_srv = FindServerState(snap, sel.server_id);

  int info_cy = bot_y - info_h / 2 - 2;
  int ix = wide ? 34 : 22;
  int title_h = TTF_FontHeight(font_title_);
  int max_title_w = wide ? 560 : 540;

  std::string status_txt;
  uint32_t pill_bg = kAmberPillBg;
  uint32_t pill_bd = kAmberPillBd;
  uint32_t dot_col = kGold;
  uint32_t txt_col = kGoldSoft;

  bool sel_running = IsGameCurrentlyRunning(sel, sel_srv);
  std::string host_lbl = cfg.host_label.empty() ? "Server" : cfg.host_label;
  if (issue == StreamingIssue::NoWifi) {
    status_txt = wide ? "Offline • Connect Wi-Fi to Play" : "Offline • Need Wi-Fi";
    pill_bg = kBgSurface;
    pill_bd = kBorderMuted;
    dot_col = kTextDim;
    txt_col = kTextSecondary;
  } else if (issue == StreamingIssue::Unauthorized) {
    status_txt = "Console Not Authorized";
    pill_bg = 0x32161A;
    pill_bd = kRed;
    dot_col = kRed;
    txt_col = kRed;
  } else if (issue == StreamingIssue::NotPaired) {
    status_txt = "Console Not Paired";
  } else if (issue == StreamingIssue::ServerDown) {
    status_txt = "Server Unavailable";
    pill_bg = 0x32161A;
    pill_bd = kRed;
    dot_col = kRed;
    txt_col = kRed;
  } else if (snap.host.state == "offline") {
    status_txt = host_lbl + " Sleeping • Auto-Wake";
  } else if (sel_srv && !sel_srv->ready && snap.host.state == "waking") {
    status_txt = "Waking " + host_lbl + "...";
  } else if (sel_running) {
    status_txt = "Running • Press A to Resume";
    pill_bg = kGreenPillBg;
    pill_bd = kGreenPillBd;
    dot_col = kGreen;
    txt_col = kGreen;
  } else if (sel_srv && (sel_srv->busy || sel_srv->paused_app)) {
    status_txt = sel_srv->active_app_name.empty()
                     ? "In Use"
                     : ("Playing: " + sel_srv->active_app_name);
  } else if (sel_srv && !sel_srv->ready && snap.host.api_ok) {
    status_txt = "Offline";
    pill_bg = 0x32161A;
    pill_bd = kRed;
    dot_col = kRed;
    txt_col = kRed;
  }

  if (!status_txt.empty()) {
    max_title_w = wide ? 360 : 290;
  }
  DrawText(font_title_, sel.title, ix, info_cy - title_h / 2, kTextWhite, 255, max_title_w);
  int actual_tw = std::min(max_title_w, MeasureTextWidth(font_title_, sel.title));

  if (!status_txt.empty()) {
    int px = ix + actual_tw + 16;
    int pill_h = 28;
    int pill_w = 24 + MeasureTextWidth(font_bold_, status_txt) + 14;
    gfx_.DrawRoundedBox(px, info_cy - pill_h / 2, pill_w, pill_h, 14.0f,
                        pill_bg, 255, 1.3f, pill_bd, 255);
    gfx_.DrawCircle(px + 14, info_cy, 4.0f, dot_col, 255);
    DrawText(font_bold_, status_txt, px + 24, info_cy - TTF_FontHeight(font_bold_) / 2, txt_col);
  }

  // Right side of info strip on Wide 16:9: dynamic hotkey pill ([F] or Hold SEL+START)
  if (wide) {
    std::string prefix = device.has_f_button ? "In game:" : "Hold";
    std::string hk = device.has_f_button ? "F" : "SEL+START";
    int ig_w = MeasureTextWidth(font_small_, prefix);
    int hk_w = std::max(24, MeasureTextWidth(font_badge_, hk) + 16);
    int mn_w = MeasureTextWidth(font_small_, "Menu");
    int box_w = 14 + ig_w + 8 + hk_w + 8 + mn_w + 14;
    int box_h = 32;
    int bx = width_ - 34 - box_w;
    gfx_.DrawRoundedBox(bx, info_cy - box_h / 2, box_w, box_h, 10.0f,
                        kBgModal, 240, 1.2f, kBorderMuted, 220);
    int cur_x = bx + 14;
    int sh = TTF_FontHeight(font_small_);
    DrawText(font_small_, prefix, cur_x, info_cy - sh / 2, kTextSecondary);
    cur_x += ig_w + 8;
    cur_x += DrawKeycapGlyph(cur_x, info_cy, hk, 22, kBgSurface, 255, kBorderMuted, kTextWhite) + 8;
    DrawText(font_small_, "Menu", cur_x, info_cy - sh / 2, kTextSecondary);
  }
}

void UiRenderer::RenderWifiKeyboard(int x, int y, int w, int h, const UiState& ui,
                                    bool compact_full) {
  static const std::vector<std::vector<std::string>> kRowsWide = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L", ";"},
      {"Z", "X", "C", "V", "B", "N", "M", ",", ".", "/"},
  };
  static const std::vector<std::vector<std::string>> kRowsCompact = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L"},
      {"Z", "X", "C", "V", "B", "N", "M"},
  };

  const auto& rows = compact_full ? kRowsCompact : kRowsWide;
  int pad = compact_full ? 0 : 20;
  int cur_y = y + pad;
  int inner_x = x + pad;
  int inner_w = w - pad * 2;

  if (!compact_full) {
    gfx_.DrawRoundedBox(x, y, w, h, 14.0f, kBgModal, 255, 1.4f, kBorderMuted, 220);
    DrawText(font_h2_, "Enter Password for " + ui.wifi_target_ssid, inner_x, cur_y, kTextWhite,
             255, inner_w);
    cur_y += 38;
  }

  // Password field
  int pw_h = compact_full ? 56 : 44;
  gfx_.DrawRoundedBox(inner_x, cur_y, inner_w, pw_h, 10.0f, kBgCanvas, 255, 1.4f,
                      (compact_full || ui.wifi_focus_kbd) ? kGoldBorderDim : kBorderMuted, 255);
  if (ui.wifi_show_pw) {
    DrawText(font_h2_, ui.wifi_password, inner_x + 16,
             cur_y + (pw_h - TTF_FontHeight(font_h2_)) / 2, kTextWhite, 255, inner_w - 96);
  } else {
    int dots = std::min<int>(static_cast<int>(ui.wifi_password.size()), compact_full ? 26 : 22);
    int dot_r = compact_full ? 5 : 4;
    int dot_gap = compact_full ? 16 : 12;
    for (int i = 0; i < dots; ++i) {
      gfx_.DrawCircle(inner_x + 22 + i * dot_gap, cur_y + pw_h / 2,
                      static_cast<float>(dot_r), kTextWhite, 240);
    }
    if (dots == 0) {
      DrawText(font_body_, "Enter password...", inner_x + 16,
               cur_y + (pw_h - TTF_FontHeight(font_body_)) / 2, kTextDim);
    }
  }
  if (compact_full) {
    std::string sh_lbl = ui.wifi_show_pw ? "Hide" : "Show";
    int sw = MeasureTextWidth(font_bold_, sh_lbl);
    DrawText(font_bold_, sh_lbl, inner_x + inner_w - 18 - sw,
             cur_y + (pw_h - TTF_FontHeight(font_bold_)) / 2, kTextWhite);
  }

  cur_y += pw_h + (compact_full ? 20 : 18);

  // Key grid (4 character rows + 1 bottom action row)
  int gap = compact_full ? 7 : 6;
  int key_h = compact_full ? 44 : 40;
  int base_cols = 10;
  int key_w = (inner_w - gap * (base_cols - 1)) / base_cols;
  TTF_Font* kfont = compact_full ? font_h2_ : font_bold_;
  bool kbd_active = compact_full || ui.wifi_focus_kbd;

  for (size_t r = 0; r < rows.size(); ++r) {
    int cols = static_cast<int>(rows[r].size());
    int row_total_w = cols * key_w + (cols - 1) * gap;
    int rx = inner_x + (inner_w - row_total_w) / 2;
    for (int c = 0; c < cols; ++c) {
      bool sel = kbd_active && (static_cast<int>(r) == ui.osk_row && c == ui.osk_col);
      std::string lbl = rows[r][c];
      if (!ui.osk_shift && lbl.size() == 1 && lbl[0] >= 'A' && lbl[0] <= 'Z') {
        lbl[0] = static_cast<char>(lbl[0] - 'A' + 'a');
      }
      int kx = rx + c * (key_w + gap);
      if (sel) {
        gfx_.DrawGlowBox(kx, cur_y, key_w, key_h, 8.0f, 6, kGold, 80);
      }
      gfx_.DrawRoundedBox(kx, cur_y, key_w, key_h, 8.0f,
                          sel ? kGold : kBgSurface, 255,
                          sel ? 0.0f : 1.0f, kBorderMuted, 170);
      DrawText(kfont, lbl, kx + key_w / 2,
               cur_y + (key_h - TTF_FontHeight(kfont)) / 2,
               sel ? kTextDark : kTextWhite, 255, 0, true);
    }
    cur_y += key_h + gap;
  }

  // Bottom action row (row 4): Shift (0) | Space (1) | Del (2) | Connect (3)
  int bot_h = compact_full ? 44 : 40;
  int shift_w = compact_full ? 126 : 56;
  int del_w = compact_full ? 66 : 56;
  int conn_w = compact_full ? 148 : 138;
  int space_w = inner_w - shift_w - del_w - conn_w - gap * 3;

  auto draw_action_key = [&](int kx, int kw, int col_idx, const std::string& label, bool primary) {
    bool sel = kbd_active && (ui.osk_row == 4 && ui.osk_col == col_idx);
    if (sel) gfx_.DrawGlowBox(kx, cur_y, kw, bot_h, 8.0f, 6, kGold, 80);
    uint32_t bg = (primary || sel) ? kGold : kBgSurface;
    uint32_t fg = (primary || sel) ? kTextDark : kTextWhite;
    gfx_.DrawRoundedBox(kx, cur_y, kw, bot_h, 8.0f, bg, 255,
                        (primary || sel) ? 0.0f : 1.0f, kBorderMuted, 170);
    DrawText(font_bold_, label, kx + kw / 2,
             cur_y + (bot_h - TTF_FontHeight(font_bold_)) / 2, fg, 255, 0, true);
  };

  int bx = inner_x;
  draw_action_key(bx, shift_w, 0, compact_full ? (ui.osk_shift ? "SHIFT" : "shift") : (ui.osk_shift ? "AA" : "aa"), false);
  bx += shift_w + gap;
  draw_action_key(bx, space_w, 1, "Space", false);
  bx += space_w + gap;
  draw_action_key(bx, del_w, 2, "Del", false);
  bx += del_w + gap;
  draw_action_key(bx, conn_w, 3, compact_full ? "CONNECT" : "Connect", true);

  if (!ui.wifi_status_banner.empty()) {
    int by = cur_y + bot_h + (compact_full ? 12 : 10);
    DrawText(font_bold_, ui.wifi_status_banner, inner_x, by, kGoldSoft, 255, inner_w);
  }
}

void UiRenderer::RenderWifiTab(const SystemSnapshot& snap, const DeviceProfile& device,
                               const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = (wide ? 60 : 54) + 18;
  int bot_y = height_ - (wide ? 46 : 44) - 16;
  int avail_h = bot_y - top_y;

  // Compact 4:3 Step 2: full-width big-key password keyboard (matches compact-wifi-keyboard.jpg!)
  if (!wide && ui.wifi_kbd_open) {
    RenderWifiKeyboard(20, top_y, width_ - 40, avail_h, ui, true);
    return;
  }

  const auto& nets = snap.wifi_networks;

  if (wide) {
    // Wide 16:9 Split Pane (matches wide-wifi.jpg!)
    int left_x = 28;
    int left_w = 340;
    int right_x = left_x + left_w + 26;
    int right_w = width_ - right_x - 28;

    DrawText(font_bold_, "Available Networks", left_x + 2, top_y, kTextSecondary);
    if (!snap.wifi.ip_addr.empty()) {
      std::string ip_txt = "IP: " + snap.wifi.ip_addr;
      int ip_w = MeasureTextWidth(font_small_, ip_txt);
      DrawText(font_small_, ip_txt, left_x + left_w - ip_w - 2, top_y + 2, kGoldSoft);
    }
    int list_y = top_y + 30;
    int row_h = 66;
    int row_gap = 12;

    for (size_t i = 0; i < nets.size() && i < 5; ++i) {
      const auto& n = nets[i];
      bool sel = (static_cast<int>(i) == ui.wifi_selected);
      int ry = list_y + static_cast<int>(i) * (row_h + row_gap);
      if (ry + row_h > bot_y) break;

      if (sel) {
        gfx_.DrawGlowBox(left_x, ry, left_w, row_h, 12.0f, 8, kGold, 50);
      }
      gfx_.DrawRoundedBox(left_x, ry, left_w, row_h, 12.0f,
                          sel ? kBgSurfaceWarm : kBgModal, 255,
                          sel ? 1.8f : 1.3f, sel ? kGold : kBorderMuted, 240);

      gfx_.DrawWifiIcon(left_x + 16, ry + (row_h - 22) / 2, 22, n.signal_pct, true,
                        sel ? kTextWhite : kTextSecondary);

      int tx = left_x + 48;
      int max_nw = left_w - 92;
      if (n.connected || n.saved) {
        DrawText(font_bold_, n.ssid, tx, ry + 12, kTextWhite, 255, max_nw);
        std::string tag = n.connected ? "Connected" : "Saved";
        uint32_t bg = n.connected ? kGreenPillBg : kBgSurface;
        uint32_t bd = n.connected ? kGreenPillBd : kBorderMuted;
        uint32_t fg = n.connected ? kGreen : kTextSecondary;
        int tw = MeasureTextWidth(font_badge_, tag) + 16;
        gfx_.DrawRoundedBox(tx, ry + 36, tw, 20, 10.0f, bg, 255, 1.0f, bd, 230);
        DrawText(font_badge_, tag, tx + tw / 2, ry + 36 + (20 - TTF_FontHeight(font_badge_)) / 2,
                 fg, 255, 0, true);
      } else {
        DrawText(font_bold_, n.ssid, tx, ry + (row_h - TTF_FontHeight(font_bold_)) / 2,
                 kTextWhite, 255, max_nw);
      }

      if (n.secured) {
        gfx_.DrawLockIcon(left_x + left_w - 32, ry + (row_h - 18) / 2, 18, kTextSecondary, 210);
      }
    }

    // Right panel: Enter Password + QWERTY OSK
    RenderWifiKeyboard(right_x, top_y, right_w, avail_h, ui, false);
  } else {
    // Compact 4:3 Step 1: Spacious full-width network list with IP header
    int px = 20;
    int pw = width_ - 40;
    DrawText(font_bold_, "Available Networks", px + 4, top_y - 4, kTextSecondary);
    if (!snap.wifi.ip_addr.empty()) {
      std::string ip_txt = "IP: " + snap.wifi.ip_addr;
      int ip_w = MeasureTextWidth(font_bold_, ip_txt);
      DrawText(font_bold_, ip_txt, px + pw - ip_w - 4, top_y - 4, kGoldSoft);
    }
    int list_top = top_y + 26;
    int row_h = 68;
    int row_gap = 10;

    for (size_t i = 0; i < nets.size() && i < 4; ++i) {
      const auto& n = nets[i];
      bool sel = (static_cast<int>(i) == ui.wifi_selected);
      int ry = list_top + static_cast<int>(i) * (row_h + row_gap);
      if (ry + row_h > bot_y) break;

      if (sel) {
        gfx_.DrawGlowBox(px, ry, pw, row_h, 14.0f, 10, kGold, 55);
      }
      gfx_.DrawRoundedBox(px, ry, pw, row_h, 14.0f,
                          sel ? kBgSurfaceWarm : kBgModal, 255,
                          sel ? 2.2f : 1.4f, sel ? kGold : kBorderMuted, 245);

      int cy = ry + row_h / 2;
      int max_sw = pw - 190;
      DrawText(font_title_, n.ssid, px + 22, cy - TTF_FontHeight(font_title_) / 2,
               kTextWhite, 255, max_sw);

      int ssid_w = std::min(max_sw, MeasureTextWidth(font_title_, n.ssid));
      if (n.connected || n.saved) {
        std::string badge = n.connected ? "Connected" : "Saved";
        int bw = MeasureTextWidth(font_bold_, badge) + 24;
        uint32_t bg = n.connected ? 0x1FB65C : kBgSurface;
        uint32_t fg = n.connected ? kTextWhite : kTextSecondary;
        gfx_.DrawRoundedBox(px + 22 + ssid_w + 14, cy - 15, bw, 30, 15.0f, bg, 255,
                            n.connected ? 0.0f : 1.2f, kBorderMuted, 230);
        DrawText(font_bold_, badge, px + 22 + ssid_w + 14 + bw / 2,
                 cy - TTF_FontHeight(font_bold_) / 2, fg, 255, 0, true);
      }

      if (n.secured) {
        gfx_.DrawLockIcon(px + pw - 42, cy - 11, 22, kTextWhite, 235);
      }
      gfx_.DrawWifiIcon(px + pw - 78, cy - 12, 24, n.signal_pct, true,
                        sel ? kTextWhite : kTextSecondary);
    }

    if (!ui.wifi_status_banner.empty()) {
      int by = bot_y - 30;
      gfx_.DrawRoundedBox(px, by, pw, 28, 10.0f, kAmberPillBg, 245, 1.2f, kGoldBorderDim, 230);
      DrawText(font_bold_, ui.wifi_status_banner, width_ / 2,
               by + (28 - TTF_FontHeight(font_bold_)) / 2, kGoldSoft, 255, pw - 20, true);
    }
  }
}

void UiRenderer::RenderRetroFallbackArt(int x, int y, int w, int h, float r, const RetroGame& g) {
  uint32_t hash = HashString(g.title + g.system_id);
  uint32_t palettes[][2] = {
      {0x1A2E47, 0x0B121E},
      {0x311C3B, 0x110C18},
      {0x143330, 0x091619},
      {0x3A2416, 0x130D09},
      {0x1E2642, 0x0C101C},
      {0x2D1D2C, 0x110C12},
  };
  auto& pal = palettes[hash % 6];
  gfx_.DrawGradientBox(x, y, w, h, r, pal[0], pal[1], 255);
  TTF_Font* tf = (w < 160) ? font_badge_ : font_h2_;
  int lh = (w < 160) ? 16 : 24;
  DrawText(font_badge_, ToUpperAscii(g.system_name), x + w / 2,
           y + h / 2 - (w < 160 ? 22 : 26), kGold, 255, w - 16, true);
  DrawWrappedText(tf, g.title, x + 10, y + h / 2 - (w < 160 ? 4 : 4), w - 20, lh, 2,
                  kTextWhite, 235, true);
}

void UiRenderer::RenderRetroSystemsGrid(const SystemSnapshot& snap, const RetroLibrary& retro,
                                        const DownloadSnapshot& downloads, const AppConfig& cfg,
                                        const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = wide ? 60 : 54;
  int bot_y = height_ - (wide ? 46 : 44);
  int pad_x = wide ? 28 : 20;
  bool store_avail = IsRetroStoreAvailable(cfg, snap);

  auto systems = retro.DisplaySystemsWithDownloads(downloads);
  if (systems.empty()) {
    bool mention_streaming =
        (!cfg.servers.empty() && !snap.wifi.connected &&
         cfg.streaming_tab_mode != StreamingTabMode::AlwaysHide);
    bool show_connect_hint = (!store_avail && !IsDeviceEnrolled(cfg));
    int pw = std::min(width_ - 48, 560);
    int ph = (mention_streaming || store_avail || show_connect_hint) ? 246 : 216;
    int px = (width_ - pw) / 2;
    int py = top_y + (bot_y - top_y - ph) / 2;
    gfx_.DrawGlowBox(px, py, pw, ph, 16.0f, 12, kGold, 35);
    gfx_.DrawRoundedBox(px, py, pw, ph, 16.0f, kBgModal, 255, 1.6f, kBorderMuted, 240);
    DrawText(font_title_, ui.retro_scanning ? "Scanning Retro Library..." : "No Local Retro Games Yet",
             width_ / 2, py + 38, kTextWhite, 255, pw - 40, true);
    std::string msg = ui.retro_scanning
                          ? "Reading ROM folders and scraped artwork from SD storage..."
                          : "Copy ROMs into /storage/roms/ (TF2 games card) or "
                            "/storage/games-internal/roms/ (internal card), then press (Y) to Rescan.";
    DrawWrappedText(font_body_, msg, px + 32, py + 86, pw - 64, 24, 4, kTextSecondary, 255, true);
    if (store_avail && !ui.retro_scanning) {
      DrawHairline(px + 48, py + ph - 62, px + pw - 48, kHairline, 220);
      DrawText(font_bold_, "Press (X) to browse & download games from Game Store.",
               width_ / 2, py + ph - 44, kSkySoft, 255, pw - 40, true);
    } else if (show_connect_hint && !ui.retro_scanning) {
      DrawHairline(px + 48, py + ph - 62, px + pw - 48, kHairline, 220);
      DrawText(font_bold_,
               snap.wifi.connected
                   ? "Press (X) to connect a Server (Game Store & PC Streaming)."
                   : "Press (X) to set up Wi-Fi and connect a Server.",
               width_ / 2, py + ph - 44, kSkySoft, 255, pw - 40, true);
    } else if (mention_streaming && !ui.retro_scanning) {
      DrawHairline(px + 48, py + ph - 62, px + pw - 48, kHairline, 220);
      DrawText(font_small_, "Want PC game streaming? Connect to Wi-Fi in Settings (R1).",
               width_ / 2, py + ph - 44, kGoldSoft, 255, pw - 40, true);
    }
    return;
  }

  int cols = RetroSystemCols();
  int rows = RetroSystemRows();
  int per_page = cols * rows;
  int total = static_cast<int>(systems.size());
  int total_rows = (total + cols - 1) / cols;
  int cur_page = (std::clamp(ui.retro_sys_selected, 0, total - 1) / per_page) + 1;
  int total_pages = std::max(1, (total + per_page - 1) / per_page);

  int sub_y = top_y + 17;
  std::string count_str = std::to_string(retro.TotalSystemCount()) + " Systems  •  " +
                          std::to_string(retro.TotalGameCount()) + " Local Games";
  if (ui.retro_scanning) {
    count_str = "Rescanning SD card...";
  } else if (!ui.retro_status_banner.empty() && ui.anim_tick_ms < ui.retro_status_until_ms) {
    count_str = ui.retro_status_banner;
  }
  DrawText(font_bold_, count_str, pad_x, sub_y - TTF_FontHeight(font_bold_) / 2,
           ui.retro_scanning ? kGoldSoft : kTextSecondary);

  int right_x = width_ - pad_x;
  if (store_avail) {
    std::string slbl = wide ? "Game Store" : "Store";
    int spw = 26 + MeasureTextWidth(font_badge_, slbl) + 14;
    int sph = 25;
    int spx = right_x - spw;
    gfx_.DrawRoundedBox(spx, sub_y - sph / 2, spw, sph, 12.5f, kSkyPillBg, 255, 1.3f, kSkyPillBd, 255);
    DrawCircleGlyph(spx + 4, sub_y, "X", kSky, kSkySoft, 9);
    DrawText(font_badge_, slbl, spx + 26, sub_y - TTF_FontHeight(font_badge_) / 2, kSkySoft);
    right_x = spx - 14;
  }

  if (total_pages > 1 && wide) {
    std::string pg = "Page " + std::to_string(cur_page) + " / " + std::to_string(total_pages);
    int pgw = MeasureTextWidth(font_small_, pg);
    DrawText(font_small_, pg, right_x - pgw, sub_y - TTF_FontHeight(font_small_) / 2, kTextDim);
  }

  int grid_y0 = top_y + 36;
  int grid_y1 = bot_y - 14;
  int gap_x = wide ? 18 : 14;
  int gap_y = wide ? 18 : 14;
  int gx_r = width_ - pad_x - (total_rows > rows ? 12 : 0);
  int card_w = (gx_r - pad_x - gap_x * (cols - 1)) / cols;
  int card_h = (grid_y1 - grid_y0 - gap_y * (rows - 1)) / rows;

  int vis_row0 = std::clamp(ui.retro_sys_scroll_row, 0, std::max(0, total_rows - rows));

  auto draw_sys_card = [&](int r, int c, bool want_sel) {
    int idx = (vis_row0 + r) * cols + c;
    if (idx >= total) return;
    bool sel = (idx == ui.retro_sys_selected);
    if (sel != want_sel) return;

    const auto& sys = systems[idx];
    int grow = sel ? 3 : 0;
    int x0 = pad_x + c * (card_w + gap_x) - grow;
    int y0 = grid_y0 + r * (card_h + gap_y) - grow;
    int cw = card_w + grow * 2;
    int ch = card_h + grow * 2;
    float rad = 14.0f;

    if (sel) {
      gfx_.DrawGlowBox(x0, y0, cw, ch, rad, 11, kGold, 115);
    }

    bool has_bg = gfx_.DrawSystemCardBackdrop(sys.art_path, x0, y0, cw, ch, rad, sel);
    if (!has_bg) {
      gfx_.DrawRoundedBox(x0, y0, cw, ch, rad, sel ? kBgSurfaceWarm : kBgModal, 255);
    }

    int pad_in = 14;
    int logo_max_w = cw - pad_in * 2;
    int logo_max_h = static_cast<int>(ch * (wide ? 0.30f : 0.38f));
    int logo_cy = y0 + ch - (wide ? 35 : 30);
    bool has_logo = gfx_.DrawSvgLogo(sys.logo_svg_path, x0 + cw / 2, logo_cy, logo_max_w, logo_max_h);
    if (!has_logo) {
      TTF_Font* tf = wide ? font_title_ : font_h2_;
      DrawText(tf, sys.name, x0 + cw / 2, logo_cy - TTF_FontHeight(tf) / 2, kTextWhite, 255, logo_max_w, true);
    }

    // Count any active/queued downloads for this system (Story 2 live progress in local Retro)
    int sys_dl_cnt = 0;
    bool sys_dl_active = false;
    if (!sys.is_virtual) {
      for (const auto& di : downloads.items) {
        if (RetroLibrary::SystemIdsMatch(di.system_id, sys.id) &&
            (di.status == DownloadStatus::Downloading || di.status == DownloadStatus::Queued ||
             di.status == DownloadStatus::Paused)) {
          ++sys_dl_cnt;
          if (di.status == DownloadStatus::Downloading) sys_dl_active = true;
        }
      }
    }
    if (sys_dl_cnt > 0) {
      std::string dl_s = std::to_string(sys_dl_cnt);
      int dw = 18 + MeasureTextWidth(font_badge_, dl_s) + 10;
      int dh = 20;
      gfx_.DrawRoundedBox(x0 + 10, y0 + 10, dw, dh, 10.0f,
                          sys_dl_active ? kSkyPillBg : kAmberPillBg, 235,
                          1.1f, sys_dl_active ? kSky : kAmberPillBd, 255);
      gfx_.DrawDownArrowIcon(x0 + 19, y0 + 10 + dh / 2, 11, sys_dl_active ? kSkySoft : kGoldSoft);
      DrawText(font_badge_, dl_s, x0 + 28, y0 + 10 + (dh - TTF_FontHeight(font_badge_)) / 2,
               sys_dl_active ? kSkySoft : kGoldSoft);
    }

    std::string sub;
    if (sys.id == "__recent__") sub = std::to_string(sys.games.size()) + " played";
    else if (sys.id == "__favorites__") sub = std::to_string(sys.games.size()) + " saved";
    else sub = std::to_string(sys.games.size()) + (sys.games.size() == 1 ? " game" : " games");

    int pill_h = wide ? 22 : 20;
    int pill_w = MeasureTextWidth(font_badge_, sub) + 18;
    int px = x0 + cw - 10 - pill_w;
    int py = y0 + 10;
    gfx_.DrawRoundedBox(px, py, pill_w, pill_h, pill_h * 0.5f,
                        sel ? kGold : 0x0B0F17, sel ? 255 : 225,
                        sel ? 0.0f : 1.2f, kBorderMuted, 220);
    DrawText(font_badge_, sub, px + pill_w / 2, py + (pill_h - TTF_FontHeight(font_badge_)) / 2,
             sel ? kTextDark : kTextWhite, 255, 0, true);

    gfx_.DrawRoundedBox(x0, y0, cw, ch, rad, 0x000000, 0,
                        sel ? 2.5f : 1.2f, sel ? kGold : kBorderMuted, sel ? 255 : 210);
  };

  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) draw_sys_card(r, c, false);
  }
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) draw_sys_card(r, c, true);
  }

  if (total_rows > rows) {
    float tf = static_cast<float>(rows) / static_cast<float>(total_rows);
    float pf = static_cast<float>(vis_row0) / static_cast<float>(std::max(1, total_rows - rows));
    DrawScrollbar(width_ - pad_x + 2, grid_y0 + 4, (grid_y1 - grid_y0) - 8, tf, pf);
  }
}

void UiRenderer::RenderRetroGamesBrowser(const SystemSnapshot& snap, const RetroLibrary& retro,
                                         const DownloadSnapshot& downloads,
                                         VideoPreviewPlayer* video_preview, const AppConfig& cfg,
                                         const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = wide ? 60 : 54;
  int bot_y = height_ - (wide ? 46 : 44);
  int pad_x = wide ? 26 : 16;

  auto systems = retro.DisplaySystemsWithDownloads(downloads);
  if (systems.empty() || ui.retro_sys_selected < 0 ||
      ui.retro_sys_selected >= static_cast<int>(systems.size())) {
    return;
  }
  const auto& sys = systems[ui.retro_sys_selected];
  const auto& games = sys.games;

  // Collect any active/queued downloads for this system so they appear live in local Retro!
  std::vector<const DownloadItem*> incoming;
  if (!sys.is_virtual) {
    for (const auto& di : downloads.items) {
      if (RetroLibrary::SystemIdsMatch(di.system_id, sys.id) &&
          (di.status == DownloadStatus::Downloading || di.status == DownloadStatus::Queued ||
           di.status == DownloadStatus::Paused)) {
        incoming.push_back(&di);
      }
    }
  }

  int n_inc = static_cast<int>(incoming.size());
  int n_loc = static_cast<int>(games.size());
  int total = n_inc + n_loc;
  int sel_idx = (total > 0) ? std::clamp(ui.retro_game_selected, 0, total - 1) : 0;

  int list_w = wide ? 506 : 314;
  int list_x0 = pad_x;
  int list_x1 = list_x0 + list_w;
  int pane_x0 = list_x1 + (wide ? 20 : 14);
  int pane_x1 = width_ - pad_x;

  // Subheader: < SystemName   3 / 135   [SELECT] Store
  int sub_cy = top_y + 18;
  gfx_.DrawChevronIcon(list_x0 + 6, sub_cy, 14, true, kGold);
  DrawText(font_h2_, sys.name, list_x0 + 18, sub_cy - TTF_FontHeight(font_h2_) / 2,
           kGold, 255, list_w - 110);

  if (total > 0) {
    std::string pos_str = std::to_string(sel_idx + 1) + " / " + std::to_string(total);
    int pw = MeasureTextWidth(font_small_, pos_str);
    DrawText(font_small_, pos_str, list_x1 - 10 - pw, sub_cy - TTF_FontHeight(font_small_) / 2,
             kTextSecondary);
  }

  if (!sys.is_virtual && IsRetroStoreAvailable(cfg, snap)) {
    std::string slbl = wide ? "SELECT  Game Store" : "SEL  Store";
    int spw = MeasureTextWidth(font_badge_, slbl) + 20;
    int sph = 22;
    int spx = pane_x1 - spw;
    gfx_.DrawRoundedBox(spx, sub_cy - sph / 2, spw, sph, 11.0f, kSkyPillBg, 255, 1.2f, kSkyPillBd, 255);
    DrawText(font_badge_, slbl, spx + spw / 2, sub_cy - TTF_FontHeight(font_badge_) / 2,
             kSkySoft, 255, 0, true);
  }

  int content_y0 = top_y + 36;
  int content_y1 = bot_y - 12;
  int vis_rows = RetroGameVisibleRows();
  int row_gap = 5;
  int row_h = ((content_y1 - content_y0) - row_gap * (vis_rows - 1)) / vis_rows;
  int list_inner_w = list_w - 10;

  int scroll_top = std::clamp(ui.retro_game_scroll_top, 0, std::max(0, total - vis_rows));

  for (int i = 0; i < vis_rows; ++i) {
    int idx = scroll_top + i;
    if (idx >= total) break;
    bool sel = (idx == sel_idx);
    int ry0 = content_y0 + i * (row_h + row_gap);
    int rcy = ry0 + row_h / 2;

    gfx_.DrawRoundedBox(list_x0, ry0, list_inner_w, row_h, 8.0f,
                        sel ? kBgSurfaceWarm : kBgModal, 255,
                        sel ? 1.8f : 1.0f, sel ? kGold : kHairline, 240);
    if (sel) {
      gfx_.DrawRoundedBox(list_x0 + 4, ry0 + 5, 4, row_h - 10, 2.0f, kGold, 255);
    }

    int tx = list_x0 + (sel ? 16 : 14);
    TTF_Font* rf = sel ? font_bold_ : font_body_;

    if (idx < n_inc) {
      const auto* di = incoming[idx];
      bool is_dl = (di->status == DownloadStatus::Downloading);
      int right_w = 24;
      if (is_dl) {
        std::string pct = std::to_string(static_cast<int>(std::lround(di->progress_0_1 * 100.0f))) + "%";
        int bw = 18 + MeasureTextWidth(font_badge_, pct) + 12;
        int bh = 20;
        int bx = list_x0 + list_inner_w - 10 - bw;
        gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kSkyPillBg, 255, 1.2f, kSky, 255);
        gfx_.DrawDownArrowIcon(bx + 11, rcy, 11, kSkySoft);
        DrawText(font_badge_, pct, bx + 20, rcy - TTF_FontHeight(font_badge_) / 2, kSkySoft);
        right_w = bw + 20;
      } else {
        std::string tag = (di->status == DownloadStatus::Paused) ? "PAUSED" : "QUEUED";
        int bw = MeasureTextWidth(font_badge_, tag) + 14;
        int bh = 20;
        int bx = list_x0 + list_inner_w - 10 - bw;
        gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kAmberPillBg, 255, 1.1f, kAmberPillBd, 255);
        DrawText(font_badge_, tag, bx + bw / 2, rcy - TTF_FontHeight(font_badge_) / 2, kGoldSoft, 255, 0, true);
        right_w = bw + 20;
      }
      DrawText(rf, di->title, tx, rcy - TTF_FontHeight(rf) / 2,
               sel ? kTextWhite : kSkySoft, 255, list_inner_w - right_w - (tx - list_x0));
    } else {
      const auto& g = games[idx - n_inc];
      int right_edge = list_x0 + list_inner_w - (g.favorite ? 32 : 10);
      if (!g.duplicate_paths.empty()) {
        int copies = 1 + static_cast<int>(g.duplicate_paths.size());
        std::string dup_tag = std::to_string(copies) + "×";
        int bw = MeasureTextWidth(font_badge_, dup_tag) + 12;
        int bh = 18;
        int bx = right_edge - bw;
        gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 9.0f, kAmberPillBg, 235, 1.1f,
                            sel ? kGold : kAmberPillBd, 255);
        DrawText(font_badge_, dup_tag, bx + bw / 2, rcy - TTF_FontHeight(font_badge_) / 2,
                 sel ? kGold : kGoldSoft, 255, 0, true);
        right_edge = bx - 8;
      }
      int max_tw = std::max(24, right_edge - tx);
      DrawText(rf, g.title, tx, rcy - TTF_FontHeight(rf) / 2,
               sel ? kTextWhite : 0xDAE0EA, 255, max_tw);
      if (g.favorite) {
        gfx_.DrawStarIcon(list_x0 + list_inner_w - 16, rcy,
                          wide ? 14 : 13, sel ? kGold : kGoldBorderDim, 255);
      }
    }
  }

  if (total > vis_rows) {
    float tf = static_cast<float>(vis_rows) / static_cast<float>(total);
    float pf = static_cast<float>(scroll_top) / static_cast<float>(std::max(1, total - vis_rows));
    DrawScrollbar(list_x1 - 4, content_y0 + 2, (content_y1 - content_y0) - 4, tf, pf);
  }

  if (!ui.retro_jump_letter.empty() && ui.anim_tick_ms < ui.retro_jump_until_ms) {
    int bx = list_x0 + list_inner_w / 2 - 28;
    int by = content_y0 + (content_y1 - content_y0) / 2 - 28;
    gfx_.DrawGlowBox(bx, by, 56, 56, 14.0f, 10, kGold, 80);
    gfx_.DrawRoundedBox(bx, by, 56, 56, 14.0f, 0x0E131D, 245, 2.0f, kGold, 255);
    DrawText(font_hero_, ui.retro_jump_letter, bx + 28,
             by + (56 - TTF_FontHeight(font_hero_)) / 2, kGold, 255, 0, true);
  }

  // Right detail + box art / video preview card
  int pane_w = pane_x1 - pane_x0;
  int pane_h = content_y1 - content_y0;
  gfx_.DrawRoundedBox(pane_x0, content_y0, pane_w, pane_h, 14.0f, kBgModal, 255, 1.2f, kBorderMuted, 220);

  if (total <= 0) return;

  RetroGame sel_game;
  bool sel_is_incoming = (sel_idx < n_inc);
  if (sel_is_incoming) {
    const auto* di = incoming[sel_idx];
    sel_game.title = di->title;
    sel_game.system_id = di->system_id;
    sel_game.system_name = di->system_name;
    sel_game.image_path = di->boxart_path;
    sel_game.year = di->year;
    sel_game.genre = di->genre;
    sel_game.players = di->players;
    sel_game.size_bytes = di->total_bytes;
    sel_game.desc = di->description.empty()
                        ? "Downloading in background. Press (A) to view progress in Downloads — this game will become playable right here as soon as it finishes."
                        : di->description;
  } else {
    sel_game = games[sel_idx - n_inc];
  }

  int in_pad = wide ? 14 : 12;
  int ax = pane_x0 + in_pad;
  int ay = content_y0 + in_pad;
  int aw = pane_w - in_pad * 2;
  int ah = wide ? 204 : 158;

  SDL_Texture* vtex = nullptr;
  int vw = 0, vh = 0;
  if (!sel_is_incoming && video_preview && video_preview->IsActive() &&
      video_preview->ActivePath() == sel_game.video_path &&
      video_preview->HasFrame()) {
    vtex = video_preview->GetTexture(ren_, &vw, &vh);
  }

  if (vtex && vw > 0 && vh > 0) {
    gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x080B12, 255);
    float s = std::min(static_cast<float>(aw - 4) / vw, static_cast<float>(ah - 4) / vh);
    int dw = std::max(16, static_cast<int>(std::lround(vw * s)));
    int dh = std::max(16, static_cast<int>(std::lround(vh * s)));
    SDL_Rect vdst{ax + (aw - dw) / 2, ay + (ah - dh) / 2, dw, dh};
    SDL_RenderCopy(ren_, vtex, nullptr, &vdst);

    int pill_w = wide ? 112 : 104;
    int pill_h = 24;
    int px = ax + aw - pill_w - 8;
    int py = ay + 8;
    gfx_.DrawRoundedBox(px, py, pill_w, pill_h, 12.0f, 0x0E121C, 225, 1.2f, kGoldBorderDim, 240);
    gfx_.DrawPlayIcon(px + 13, py + pill_h / 2, 10, kGold);
    DrawText(font_badge_, "PREVIEW", px + 22, py + (pill_h - TTF_FontHeight(font_badge_)) / 2, kGold);
    gfx_.DrawSpeakerIcon(px + pill_w - 22, py + pill_h / 2, 14, cfg.retro_video_muted,
                         cfg.retro_video_muted ? kTextSecondary : kGreen);

    int bar_x = ax + 10;
    int bar_w = aw - 20;
    int bar_y = ay + ah - 9;
    gfx_.DrawRoundedBox(bar_x, bar_y, bar_w, 4, 2.0f, 0xCBD5E1, 180);
    int fw = std::max(6, static_cast<int>(std::lround(bar_w * video_preview->Progress())));
    gfx_.DrawRoundedBox(bar_x, bar_y, fw, 4, 2.0f, kGold, 255);

    gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x000000, 0, 2.0f, kGold, 255);
  } else {
    bool has_art = gfx_.DrawRoundedImage(sel_game.image_path, ax, ay, aw, ah, 10.0f, 1.0f, /*contain=*/true);
    if (!has_art) {
      RenderRetroFallbackArt(ax, ay, aw, ah, 10.0f, sel_game);
    }
    gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x000000, 0, 1.2f, kBorderMuted, 220);
  }

  if (!sel_is_incoming && !sel_game.duplicate_paths.empty()) {
    std::vector<std::string> card_tags;
    auto add_tag = [&](const std::string& p) {
      std::string t = StorageCardTagForPath(p, cfg);
      if (!t.empty() && std::find(card_tags.begin(), card_tags.end(), t) == card_tags.end()) {
        card_tags.push_back(std::move(t));
      }
    };
    add_tag(sel_game.rom_path);
    for (const auto& dp : sel_game.duplicate_paths) add_tag(dp);
    std::string dup_lbl;
    for (size_t ti = 0; ti < card_tags.size(); ++ti) {
      if (ti > 0) dup_lbl += " + ";
      dup_lbl += card_tags[ti];
    }
    if (dup_lbl.empty()) {
      dup_lbl = std::to_string(1 + sel_game.duplicate_paths.size()) + "× COPIES";
    }
    int dpw = MeasureTextWidth(font_badge_, dup_lbl) + 16;
    int dph = 22;
    int dpx = ax + 8;
    int dpy = ay + 8;
    gfx_.DrawRoundedBox(dpx, dpy, dpw, dph, 11.0f, 0x0E121C, 225, 1.2f, kGoldBorderDim, 240);
    DrawText(font_badge_, dup_lbl, dpx + dpw / 2, dpy + (dph - TTF_FontHeight(font_badge_)) / 2,
             kGold, 255, 0, true);
  }

  int ty = ay + ah + (wide ? 12 : 10);
  DrawText(font_h2_, sel_game.title, ax, ty, kTextWhite, 255, aw);

  int my = ty + TTF_FontHeight(font_h2_) + 4;
  std::string meta;
  auto append_meta = [&](const std::string& part) {
    if (part.empty()) return;
    if (!meta.empty()) meta += "  •  ";
    meta += part;
  };
  if (sys.is_virtual) append_meta(sel_game.system_name);
  append_meta(sel_game.year);
  append_meta(sel_game.genre);
  if (!sel_game.players.empty()) {
    append_meta(sel_game.players + (wide ? " Players" : "P"));
  }
  if (sel_game.size_bytes > 0) {
    append_meta(FormatBytes(sel_game.size_bytes));
  }
  if (!meta.empty()) {
    DrawText(font_badge_, meta, ax, my, sel_is_incoming ? kSkySoft : kGold, 255, aw);
  }

  int dy = my + (meta.empty() ? 4 : (TTF_FontHeight(font_badge_) + 8));
  int desc_h = (content_y1 - in_pad) - dy;
  if (desc_h >= 20 && !sel_game.desc.empty()) {
    TTF_Font* df = font_small_;
    int line_h = TTF_FontHeight(df) + 2;
    auto lines = WrapLines(df, sel_game.desc, aw);
    int total_text_h = static_cast<int>(lines.size()) * line_h;

    int scroll_px = 0;
    if (total_text_h > desc_h) {
      uint32_t dwell_ms = (ui.anim_tick_ms >= ui.retro_sel_changed_ms)
                              ? (ui.anim_tick_ms - ui.retro_sel_changed_ms)
                              : 0;
      constexpr uint32_t kPauseStartMs = 2500;
      constexpr uint32_t kPauseEndMs = 2000;
      int max_scroll = total_text_h - desc_h;
      uint32_t scroll_dur_ms = static_cast<uint32_t>(std::max(1200, max_scroll * 42));
      uint32_t cycle_ms = kPauseStartMs + scroll_dur_ms + kPauseEndMs;
      uint32_t t = dwell_ms % cycle_ms;
      if (t > kPauseStartMs) {
        uint32_t st = std::min(t - kPauseStartMs, scroll_dur_ms);
        scroll_px = static_cast<int>((static_cast<int64_t>(st) * max_scroll) / scroll_dur_ms);
      }
    }

    SDL_Rect clip{ax, dy, aw, desc_h};
    SDL_RenderSetClipRect(ren_, &clip);
    for (size_t i = 0; i < lines.size(); ++i) {
      int ly = dy + static_cast<int>(i) * line_h - scroll_px;
      if (ly + line_h < dy || ly > dy + desc_h) continue;
      if (!lines[i].empty()) {
        DrawText(df, lines[i], ax, ly, kTextSecondary, 255, aw);
      }
    }
    SDL_RenderSetClipRect(ren_, nullptr);
  }
}

void UiRenderer::RenderStorageBar(int x, int y, int w, int h, const StorageInfo& st, bool force_low) {
  uint64_t total_b = st.valid ? st.total_bytes : (64ULL * 1024ULL * 1024ULL * 1024ULL);
  uint64_t free_b = st.valid ? st.free_bytes : (14ULL * 1024ULL * 1024ULL * 1024ULL);
  uint64_t used_b = (total_b > free_b) ? (total_b - free_b) : 0;
  float frac = (total_b > 0) ? std::clamp(static_cast<float>(used_b) / static_cast<float>(total_b), 0.02f, 1.0f) : 0.0f;
  bool low = force_low || (free_b < (2ULL * 1024ULL * 1024ULL * 1024ULL));

  gfx_.DrawRoundedBox(x, y, w, h, 10.0f, kBgModal, 255, 1.3f, low ? kRed : kBorderMuted, 240);
  std::string lbl = st.label.empty() ? "SD Storage" : st.label;
  DrawText(font_bold_, lbl, x + 14, y + 6, low ? kRed : kTextWhite);
  std::string val;
  if (st.dual_card && !st.detail_line.empty() && w >= 540) {
    val = st.detail_line;
  } else {
    val = FormatBytes(free_b) + " free" +
          (w >= 580 ? ("  (" + FormatBytes(used_b) + " / " + FormatBytes(total_b) + ")")
                    : (" / " + FormatBytes(total_b)));
  }
  int vw = MeasureTextWidth(font_bold_, val);
  DrawText(font_bold_, val, x + w - 14 - vw, y + 6, low ? kRed : kSkySoft);

  int bx = x + 14, by = y + h - 13, bw = w - 28, bh = 6;
  gfx_.DrawRoundedBox(bx, by, bw, bh, 3.0f, kBgSurface, 255);
  uint32_t fill_col = low ? kRed : (frac > 0.85f ? kGold : kSky);
  gfx_.DrawRoundedBox(bx, by, std::max(8, static_cast<int>(bw * frac)), bh, 3.0f, fill_col, 255);
}

void UiRenderer::RenderStoreSystemsGrid(const RetroLibrary& retro, const DeviceProfile& device,
                                        const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = wide ? 60 : 54;
  int bot_y = height_ - (wide ? 46 : 44);
  int pad_x = wide ? 28 : 20;

  if (!ui.store_error_title.empty()) {
    int pw = std::min(width_ - 48, 560);
    int ph = 246;
    int px = (width_ - pw) / 2;
    int py = top_y + (bot_y - top_y - ph) / 2;
    gfx_.DrawGlowBox(px, py, pw, ph, 16.0f, 14, kRed, 35);
    gfx_.DrawRoundedBox(px, py, pw, ph, 16.0f, kBgModal, 255, 1.8f, kBorderMuted, 240);
    std::string badge = ui.store_error_badge.empty() ? "STORE OFFLINE" : ui.store_error_badge;
    int bw = MeasureTextWidth(font_badge_, badge) + 24;
    gfx_.DrawRoundedBox(width_ / 2 - bw / 2, py + 28, bw, 26, 13.0f, kRedPillBg, 255, 1.3f, kRed, 255);
    DrawText(font_badge_, badge, width_ / 2, py + 28 + (26 - TTF_FontHeight(font_badge_)) / 2,
             kRed, 255, 0, true);
    DrawText(font_title_, ui.store_error_title, width_ / 2, py + 70, kTextWhite, 255, pw - 44, true);
    DrawWrappedText(font_body_, ui.store_error_body, px + 34, py + 112, pw - 68, 24, 4,
                    kTextSecondary, 255, true);
    return;
  }

  if (ui.store_systems.empty()) {
    int pw = std::min(width_ - 48, 520);
    int ph = 188;
    int px = (width_ - pw) / 2;
    int py = top_y + (bot_y - top_y - ph) / 2;
    gfx_.DrawGlowBox(px, py, pw, ph, 16.0f, 12, kSky, 35);
    gfx_.DrawRoundedBox(px, py, pw, ph, 16.0f, kBgModal, 255, 1.6f, kSkyPillBd, 240);
    DrawText(font_title_, ui.store_loading ? "Loading Game Store..." : "No Compatible Systems",
             width_ / 2, py + 48, kTextWhite, 255, pw - 40, true);
    DrawWrappedText(font_body_,
                    ui.store_loading
                        ? "Fetching hardware-compatible ROM systems for " + device.display_name + "..."
                        : "Press (Y) to refresh the catalog or (B) to return to Retro.",
                    px + 32, py + 96, pw - 64, 24, 3, kTextSecondary, 255, true);
    return;
  }

  int sub_y = top_y + 18;
  int spw = MeasureTextWidth(font_badge_, "STORE") + 18;
  gfx_.DrawRoundedBox(pad_x, sub_y - 12, spw, 24, 12.0f, kSkyPillBg, 255, 1.4f, kSky, 255);
  DrawText(font_badge_, "STORE", pad_x + spw / 2, sub_y - TTF_FontHeight(font_badge_) / 2,
           kSkySoft, 255, 0, true);

  std::string hdr = wide ? ("Game Store  •  " + std::to_string(ui.store_systems.size()) +
                            " Compatible Systems (" + HardwareTierTag(device) + ")")
                         : ("Game Store  •  " + HardwareTierTag(device));
  DrawText(font_bold_, hdr, pad_x + spw + 12, sub_y - TTF_FontHeight(font_bold_) / 2, kTextWhite);

  if (ui.storage.valid) {
    std::string ftxt = FormatBytes(ui.storage.free_bytes) + " free";
    int fw = MeasureTextWidth(font_badge_, ftxt) + 20;
    bool low = (ui.storage.free_bytes < 1073741824ULL);
    gfx_.DrawRoundedBox(width_ - pad_x - fw, sub_y - 12, fw, 24, 12.0f,
                        low ? kRedPillBg : kBgSurface, 255, 1.2f, low ? kRed : kBorderMuted, 240);
    DrawText(font_badge_, ftxt, width_ - pad_x - fw / 2, sub_y - TTF_FontHeight(font_badge_) / 2,
             low ? kRed : kSkySoft, 255, 0, true);
  }

  int cols = RetroSystemCols();
  int rows = RetroSystemRows();
  int total = static_cast<int>(ui.store_systems.size());
  int total_rows = (total + cols - 1) / cols;
  int grid_y0 = top_y + 38;
  int grid_y1 = bot_y - 14;
  int gap_x = wide ? 18 : 14;
  int gap_y = wide ? 16 : 12;
  int gx_r = width_ - pad_x - (total_rows > rows ? 12 : 0);
  int card_w = (gx_r - pad_x - gap_x * (cols - 1)) / cols;
  int card_h = (grid_y1 - grid_y0 - gap_y * (rows - 1)) / rows;
  int vis_row0 = std::clamp(ui.store_sys_scroll_row, 0, std::max(0, total_rows - rows));

  auto local_count_for = [&](const std::string& sys_id) -> int {
    for (const auto& ls : retro.Systems()) {
      if (!ls.is_virtual && RetroLibrary::SystemIdsMatch(ls.id, sys_id)) {
        return static_cast<int>(ls.games.size());
      }
    }
    return 0;
  };

  auto draw_card = [&](int r, int c, bool want_sel) {
    int idx = (vis_row0 + r) * cols + c;
    if (idx >= total) return;
    bool sel = (idx == ui.store_sys_selected);
    if (sel != want_sel) return;

    const auto& sys = ui.store_systems[idx];
    int grow = sel ? 3 : 0;
    int x0 = pad_x + c * (card_w + gap_x) - grow;
    int y0 = grid_y0 + r * (card_h + gap_y) - grow;
    int cw = card_w + grow * 2;
    int ch = card_h + grow * 2;
    float rad = 14.0f;

    if (sel) gfx_.DrawGlowBox(x0, y0, cw, ch, rad, 11, kGold, 115);
    bool has_bg = gfx_.DrawSystemCardBackdrop(sys.art_path, x0, y0, cw, ch, rad, sel);
    if (!has_bg) gfx_.DrawRoundedBox(x0, y0, cw, ch, rad, sel ? kBgSurfaceWarm : kBgModal, 255);

    int pad_in = 14;
    int logo_max_w = cw - pad_in * 2;
    int logo_max_h = static_cast<int>(ch * (wide ? 0.30f : 0.38f));
    int logo_cy = y0 + ch - (wide ? 35 : 30);
    bool has_logo = gfx_.DrawSvgLogo(sys.logo_svg_path, x0 + cw / 2, logo_cy, logo_max_w, logo_max_h);
    if (!has_logo) {
      TTF_Font* tf = wide ? font_title_ : font_h2_;
      DrawText(tf, sys.display_name, x0 + cw / 2, logo_cy - TTF_FontHeight(tf) / 2, kTextWhite, 255, logo_max_w, true);
    }

    int loc_cnt = local_count_for(sys.system_id);
    if (loc_cnt > 0) {
      std::string lt = std::to_string(loc_cnt) + " local";
      int lw = MeasureTextWidth(font_badge_, lt) + 14;
      int lh = 20;
      gfx_.DrawRoundedBox(x0 + 10, y0 + 10, lw, lh, 10.0f, kGreenPillBg, 230, 1.0f, kGreenPillBd, 240);
      DrawText(font_badge_, lt, x0 + 10 + lw / 2, y0 + 10 + (lh - TTF_FontHeight(font_badge_)) / 2,
               kGreen, 255, 0, true);
    }

    std::string sub = std::to_string(sys.game_count) + " online";
    int pill_h = wide ? 22 : 20;
    int pill_w = MeasureTextWidth(font_badge_, sub) + 18;
    int px = x0 + cw - 10 - pill_w;
    int py = y0 + 10;
    gfx_.DrawRoundedBox(px, py, pill_w, pill_h, pill_h * 0.5f,
                        sel ? kGold : kSkyPillBg, sel ? 255 : 230,
                        sel ? 0.0f : 1.2f, kSkyPillBd, 230);
    DrawText(font_badge_, sub, px + pill_w / 2, py + (pill_h - TTF_FontHeight(font_badge_)) / 2,
             sel ? kTextDark : kSkySoft, 255, 0, true);

    gfx_.DrawRoundedBox(x0, y0, cw, ch, rad, 0x000000, 0,
                        sel ? 2.5f : 1.2f, sel ? kGold : kSkyPillBd, sel ? 255 : 210);
  };

  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c) draw_card(r, c, false);
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c) draw_card(r, c, true);

  if (total_rows > rows) {
    float tf = static_cast<float>(rows) / static_cast<float>(total_rows);
    float pf = static_cast<float>(vis_row0) / static_cast<float>(std::max(1, total_rows - rows));
    DrawScrollbar(width_ - pad_x + 2, grid_y0 + 4, (grid_y1 - grid_y0) - 8, tf, pf);
  }
}

void UiRenderer::RenderStoreGamesBrowser(const RetroLibrary& retro, const DownloadSnapshot& downloads,
                                         VideoPreviewPlayer* video_preview, const AppConfig& cfg,
                                         const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = wide ? 60 : 54;
  int bot_y = height_ - (wide ? 46 : 44);
  int pad_x = wide ? 26 : 16;

  int list_w = wide ? static_cast<int>(width_ * 0.525f) : 326;
  int list_x0 = pad_x;
  int list_x1 = list_x0 + list_w;
  int pane_x0 = list_x1 + (wide ? 18 : 12);
  int pane_x1 = width_ - pad_x;

  int sub_cy = top_y + 18;
  std::string heading = ui.store_active_sys_name;
  if (!ui.store_search_query.empty()) {
    heading = (ui.store_active_sys_id == "-")
                  ? ("Search: \"" + ui.store_search_query + "\"")
                  : (ui.store_active_sys_name + "  •  \"" + ui.store_search_query + "\"");
  }
  gfx_.DrawChevronIcon(list_x0 + 6, sub_cy, 14, true, kSkySoft);
  int max_hw = list_w - 140;
  DrawText(font_h2_, heading, list_x0 + 18, sub_cy - TTF_FontHeight(font_h2_) / 2, kSkySoft, 255, max_hw);
  int hw = std::min(max_hw, MeasureTextWidth(font_h2_, heading));
  int spx = list_x0 + 18 + hw + 10;
  if (spx + 54 < list_x1 - 68) {
    gfx_.DrawRoundedBox(spx, sub_cy - 10, 52, 20, 10.0f, kSkyPillBg, 255, 1.0f, kSkyPillBd, 255);
    DrawText(font_badge_, "STORE", spx + 26, sub_cy - TTF_FontHeight(font_badge_) / 2, kSkySoft, 255, 0, true);
  }

  int total_all = std::max(ui.store_games_total, static_cast<int>(ui.store_games.size()));
  int cur_loaded = static_cast<int>(ui.store_games.size());
  int sel_idx = (cur_loaded > 0) ? std::clamp(ui.store_game_selected, 0, cur_loaded - 1) : 0;
  if (total_all > 0) {
    int abs_pos = std::min(total_all, ui.store_games_skip + sel_idx + 1);
    std::string pos_str = std::to_string(abs_pos) + " / " + std::to_string(total_all);
    int pw = MeasureTextWidth(font_small_, pos_str);
    DrawText(font_small_, pos_str, list_x1 - 8 - pw, sub_cy - TTF_FontHeight(font_small_) / 2, kTextSecondary);
  }

  // Right subheader: Filter badge + SD free space
  std::string f_lbl = wide ? (ui.store_hide_installed ? "Filter: Not Installed" : "Filter: All")
                           : (ui.store_hide_installed ? "New" : "All");
  int fw = MeasureTextWidth(font_badge_, f_lbl) + 18;
  gfx_.DrawRoundedBox(pane_x0, sub_cy - 11, fw, 22, 11.0f,
                      ui.store_hide_installed ? kSkyPillBg : kBgSurface, 255,
                      1.0f, ui.store_hide_installed ? kSky : kBorderMuted, 240);
  DrawText(font_badge_, f_lbl, pane_x0 + fw / 2, sub_cy - TTF_FontHeight(font_badge_) / 2,
           ui.store_hide_installed ? kSkySoft : kTextWhite, 255, 0, true);

  if (ui.storage.valid) {
    std::string free_s = FormatBytes(ui.storage.free_bytes) + " free";
    int frw = MeasureTextWidth(font_small_, free_s);
    bool low = (ui.storage.free_bytes < 1073741824ULL);
    DrawText(font_small_, free_s, pane_x1 - frw, sub_cy - TTF_FontHeight(font_small_) / 2,
             low ? kRed : kSkySoft);
  }

  int content_y0 = top_y + 38;
  int content_y1 = bot_y - 12;
  int vis_rows = StoreGameVisibleRows();
  int row_gap = 5;
  int row_h = ((content_y1 - content_y0) - row_gap * (vis_rows - 1)) / vis_rows;
  int list_inner_w = list_w - 8;

  if (cur_loaded == 0) {
    gfx_.DrawRoundedBox(list_x0, content_y0, list_inner_w, content_y1 - content_y0, 12.0f,
                        kBgModal, 255, 1.2f, kBorderMuted, 220);
    DrawText(font_h2_, ui.store_loading ? "Loading games..." : "No matching games",
             list_x0 + list_inner_w / 2, (content_y0 + content_y1) / 2 - 12,
             ui.store_loading ? kSkySoft : kTextSecondary, 255, list_inner_w - 24, true);
  } else {
    int scroll_top = std::clamp(ui.store_game_scroll_top, 0, std::max(0, cur_loaded - vis_rows));
    for (int i = 0; i < vis_rows; ++i) {
      int idx = scroll_top + i;
      if (idx >= cur_loaded) break;
      const auto& g = ui.store_games[idx];
      bool sel = (idx == sel_idx);
      int ry0 = content_y0 + i * (row_h + row_gap);
      int rcy = ry0 + row_h / 2;

      gfx_.DrawRoundedBox(list_x0, ry0, list_inner_w, row_h, 8.0f,
                          sel ? kBgSurfaceWarm : kBgModal, 255,
                          sel ? 1.8f : 1.0f, sel ? kGold : kHairline, 240);
      if (sel) gfx_.DrawRoundedBox(list_x0 + 4, ry0 + 5, 4, row_h - 10, 2.0f, kGold, 255);

      bool is_inst = retro.HasLocalFile(g.system_id, g.filename);
      DownloadStatus dstat = DownloadStatus::Queued;
      float dprog = 0.0f;
      bool in_dl = false;
      for (const auto& di : downloads.items) {
        if (di.system_id == g.system_id && di.game_id == g.game_id) {
          in_dl = true;
          dstat = di.status;
          dprog = di.progress_0_1;
          break;
        }
      }

      int right_reserved = 16;
      if (in_dl && (dstat == DownloadStatus::Downloading || dstat == DownloadStatus::Paused)) {
        std::string pct = std::to_string(static_cast<int>(std::lround(dprog * 100.0f))) + "%";
        int bw = 18 + MeasureTextWidth(font_badge_, pct) + 12;
        int bh = 20;
        int bx = list_x0 + list_inner_w - 10 - bw;
        gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kSkyPillBg, 255, 1.2f, kSky, 255);
        gfx_.DrawDownArrowIcon(bx + 11, rcy, 11, kSkySoft);
        DrawText(font_badge_, pct, bx + 20, rcy - TTF_FontHeight(font_badge_) / 2, kSkySoft);
        right_reserved = bw + 20;
      } else if (in_dl && dstat == DownloadStatus::Queued) {
        int bw = MeasureTextWidth(font_badge_, "QUEUED") + 14;
        int bh = 20;
        int bx = list_x0 + list_inner_w - 10 - bw;
        gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kAmberPillBg, 255, 1.2f, kAmberPillBd, 255);
        DrawText(font_badge_, "QUEUED", bx + bw / 2, rcy - TTF_FontHeight(font_badge_) / 2,
                 kGoldSoft, 255, 0, true);
        right_reserved = bw + 20;
      } else if (is_inst) {
        if (wide) {
          int bw = 18 + MeasureTextWidth(font_badge_, "Installed") + 12;
          int bh = 20;
          int bx = list_x0 + list_inner_w - 10 - bw;
          gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kGreenPillBg, 255, 1.0f, kGreenPillBd, 255);
          gfx_.DrawCheckIcon(bx + 11, rcy, 11, kGreen);
          DrawText(font_badge_, "Installed", bx + 20, rcy - TTF_FontHeight(font_badge_) / 2, kGreen);
          right_reserved = bw + 20;
        } else {
          int bw = 22, bh = 20;
          int bx = list_x0 + list_inner_w - 10 - bw;
          gfx_.DrawRoundedBox(bx, rcy - bh / 2, bw, bh, 10.0f, kGreenPillBg, 255, 1.0f, kGreenPillBd, 255);
          gfx_.DrawCheckIcon(bx + bw / 2, rcy, 12, kGreen);
          right_reserved = bw + 20;
        }
      } else {
        std::string sz_s = FormatBytes(g.size_bytes);
        int sw = MeasureTextWidth(font_small_, sz_s);
        DrawText(font_small_, sz_s, list_x0 + list_inner_w - 12 - sw,
                 rcy - TTF_FontHeight(font_small_) / 2, sel ? kGoldSoft : kTextDim);
        right_reserved = sw + 22;
      }

      int tx = list_x0 + (sel ? 16 : 13);
      TTF_Font* rf = sel ? font_bold_ : font_body_;
      uint32_t tcol = sel ? kTextWhite : (is_inst ? kTextSecondary : 0xDAE0EA);
      std::string display_t = (ui.store_active_sys_id == "-")
                                  ? ("[" + ToUpperAscii(g.system_id) + "] " + g.title)
                                  : g.title;
      DrawText(rf, display_t, tx, rcy - TTF_FontHeight(rf) / 2, tcol, 255,
               list_inner_w - right_reserved - (tx - list_x0));
    }

    if (total_all > vis_rows) {
      float tf = static_cast<float>(vis_rows) / static_cast<float>(total_all);
      float pf = static_cast<float>(ui.store_games_skip + scroll_top) /
                 static_cast<float>(std::max(1, total_all - vis_rows));
      DrawScrollbar(list_x1 - 3, content_y0 + 2, (content_y1 - content_y0) - 4, tf, pf);
    }
  }

  // Right detail pane
  int pane_w = pane_x1 - pane_x0;
  int pane_h = content_y1 - content_y0;
  gfx_.DrawRoundedBox(pane_x0, content_y0, pane_w, pane_h, 14.0f, kBgModal, 255, 1.2f, kBorderMuted, 220);

  if (cur_loaded > 0) {
    const auto& sg = ui.store_games[sel_idx];
    int in_pad = wide ? 14 : 11;
    int ax = pane_x0 + in_pad;
    int ay = content_y0 + in_pad;
    int aw = pane_w - in_pad * 2;
    int ah = wide ? (height_ >= 520 ? 186 : 156) : 148;

    SDL_Texture* vtex = nullptr;
    int vw = 0, vh = 0;
    if (video_preview && video_preview->IsActive() &&
        !ui.store_preview_video_path.empty() &&
        video_preview->ActivePath() == ui.store_preview_video_path &&
        video_preview->HasFrame()) {
      vtex = video_preview->GetTexture(ren_, &vw, &vh);
    }

    if (vtex && vw > 0 && vh > 0) {
      gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x080B12, 255);
      float s = std::min(static_cast<float>(aw - 4) / vw, static_cast<float>(ah - 4) / vh);
      int dw = std::max(16, static_cast<int>(std::lround(vw * s)));
      int dh = std::max(16, static_cast<int>(std::lround(vh * s)));
      SDL_Rect vdst{ax + (aw - dw) / 2, ay + (ah - dh) / 2, dw, dh};
      SDL_RenderCopy(ren_, vtex, nullptr, &vdst);
      int pill_w = wide ? 112 : 100;
      int pill_h = 22;
      int px = ax + aw - pill_w - 8;
      int py = ay + 8;
      gfx_.DrawRoundedBox(px, py, pill_w, pill_h, 11.0f, 0x0E121C, 225, 1.2f, kGoldBorderDim, 240);
      gfx_.DrawPlayIcon(px + 13, py + pill_h / 2, 10, kGold);
      DrawText(font_badge_, "PREVIEW", px + 22, py + (pill_h - TTF_FontHeight(font_badge_)) / 2, kGold);
      gfx_.DrawSpeakerIcon(px + pill_w - 22, py + pill_h / 2, 14, cfg.retro_video_muted,
                           cfg.retro_video_muted ? kTextSecondary : kGreen);
      gfx_.DrawRoundedBox(ax + 10, ay + ah - 8, aw - 20, 4, 2.0f, 0xCBD5E1, 180);
      int pfw = std::max(6, static_cast<int>(std::lround((aw - 20) * video_preview->Progress())));
      gfx_.DrawRoundedBox(ax + 10, ay + ah - 8, pfw, 4, 2.0f, kGold, 255);
      gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x000000, 0, 2.0f, kGold, 255);
    } else {
      bool has_art = !ui.store_preview_art_path.empty() &&
                     gfx_.DrawRoundedImage(ui.store_preview_art_path, ax, ay, aw, ah, 10.0f, 1.0f, true);
      if (!has_art) {
        RetroGame fb;
        fb.title = sg.title;
        fb.system_id = sg.system_id;
        fb.system_name = sg.system_name.empty() ? sg.system_id : sg.system_name;
        RenderRetroFallbackArt(ax, ay, aw, ah, 10.0f, fb);
      }
      if (ui.store_video_loading && cfg.retro_video_previews) {
        std::string lbl = "VIDEO...";
        int pw = MeasureTextWidth(font_badge_, lbl) + 24;
        int ph = 22;
        int px = ax + aw - pw - 8;
        int py = ay + 8;
        gfx_.DrawRoundedBox(px, py, pw, ph, 11.0f, 0x0E121C, 220, 1.1f, kSky, 240);
        gfx_.DrawPlayIcon(px + 12, py + ph / 2, 9, kSkySoft);
        DrawText(font_badge_, lbl, px + 20, py + (ph - TTF_FontHeight(font_badge_)) / 2, kSkySoft);
      }
      gfx_.DrawRoundedBox(ax, ay, aw, ah, 10.0f, 0x000000, 0, 1.2f, kBorderMuted, 220);
    }

    int ty = ay + ah + (wide ? 12 : 9);
    DrawText(font_h2_, sg.title, ax, ty, kTextWhite, 255, aw);

    int my = ty + TTF_FontHeight(font_h2_) + 4;
    std::string meta;
    auto app_m = [&](const std::string& s) {
      if (s.empty()) return;
      if (!meta.empty()) meta += "  •  ";
      meta += s;
    };
    if (ui.store_active_sys_id == "-") app_m(sg.system_name);
    if (sg.release_year > 0) app_m(std::to_string(sg.release_year));
    app_m(sg.genre);
    if (!sg.players.empty()) app_m(sg.players + "P");
    if (sg.size_bytes > 0) app_m(FormatBytes(sg.size_bytes));
    if (!meta.empty()) DrawText(font_badge_, meta, ax, my, kSkySoft, 255, aw);

    int dy = my + (meta.empty() ? 4 : (TTF_FontHeight(font_badge_) + 8));
    int desc_h = (content_y1 - in_pad) - dy;
    std::string desc = sg.description;
    if (desc.empty() && !sg.detail_loaded) desc = "Loading game details...";
    if (desc_h >= 20 && !desc.empty()) {
      int line_h = TTF_FontHeight(font_small_) + 2;
      auto lines = WrapLines(font_small_, desc, aw);
      int total_text_h = static_cast<int>(lines.size()) * line_h;
      int scroll_px = 0;
      if (total_text_h > desc_h) {
        uint32_t dwell_ms = (ui.anim_tick_ms >= ui.store_sel_changed_ms)
                                ? (ui.anim_tick_ms - ui.store_sel_changed_ms)
                                : 0;
        constexpr uint32_t kP1 = 2500, kP2 = 2000;
        int max_sc = total_text_h - desc_h;
        uint32_t dur = static_cast<uint32_t>(std::max(1200, max_sc * 42));
        uint32_t t = dwell_ms % (kP1 + dur + kP2);
        if (t > kP1) {
          uint32_t st = std::min(t - kP1, dur);
          scroll_px = static_cast<int>((static_cast<int64_t>(st) * max_sc) / dur);
        }
      }
      SDL_Rect clip{ax, dy, aw, desc_h};
      SDL_RenderSetClipRect(ren_, &clip);
      for (size_t i = 0; i < lines.size(); ++i) {
        int ly = dy + static_cast<int>(i) * line_h - scroll_px;
        if (ly + line_h < dy || ly > dy + desc_h) continue;
        if (!lines[i].empty()) DrawText(font_small_, lines[i], ax, ly, kTextSecondary, 255, aw);
      }
      SDL_RenderSetClipRect(ren_, nullptr);
    }
  }

  // Optional inline low-space or status toast banner
  if (!ui.store_toast_msg.empty() && ui.anim_tick_ms < ui.store_toast_until_ms) {
    int tw = std::min(width_ - 48, 636);
    int th = 44;
    int tx = (width_ - tw) / 2;
    int ty = bot_y - th - 16;
    uint32_t col = ui.store_toast_error ? kRed : kSky;
    gfx_.DrawGlowBox(tx, ty, tw, th, 12.0f, 10, col, 80);
    gfx_.DrawRoundedBox(tx, ty, tw, th, 12.0f, ui.store_toast_error ? kRedPillBg : kSkyPillBg, 250,
                        1.8f, col, 255);
    DrawText(font_bold_, ui.store_toast_msg, width_ / 2, ty + (th - TTF_FontHeight(font_bold_)) / 2,
             kTextWhite, 255, tw - 24, true);
  }
}

void UiRenderer::RenderDownloadsTab(const DownloadSnapshot& downloads, const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = (wide ? 60 : 54) + 14;
  int bot_y = height_ - (wide ? 46 : 44) - 12;
  int pad_x = wide ? 28 : 18;
  int inner_w = width_ - pad_x * 2;

  int sbar_h = (wide && height_ >= 520) ? 46 : 42;
  RenderStorageBar(pad_x, top_y, inner_w, sbar_h, ui.storage, false);

  if (downloads.items.empty()) {
    int pw = std::min(width_ - 48, 520);
    int ph = 180;
    int px = (width_ - pw) / 2;
    int py = top_y + sbar_h + (bot_y - (top_y + sbar_h) - ph) / 2;
    gfx_.DrawRoundedBox(px, py, pw, ph, 16.0f, kBgModal, 255, 1.5f, kBorderMuted, 240);
    DrawText(font_title_, "No Active Downloads", width_ / 2, py + 48, kTextWhite, 255, pw - 40, true);
    DrawText(font_body_, "All downloads complete! Your games are ready to play in Retro.",
             width_ / 2, py + 98, kTextSecondary, 255, pw - 48, true);
    return;
  }

  int n_items = static_cast<int>(downloads.items.size());
  int sel_idx = std::clamp(ui.dl_selected, 0, n_items - 1);

  // Pin item 0 (active download or top item) as the large hero progress card
  const auto& top_it = downloads.items[0];
  int cur_y = top_y + sbar_h + (height_ >= 520 ? 12 : 9);
  int act_h = (wide && height_ >= 520) ? 110 : 94;
  bool top_sel = (sel_idx == 0);

  if (top_sel) gfx_.DrawGlowBox(pad_x, cur_y, inner_w, act_h, 14.0f, 10, kGold, 65);
  gfx_.DrawRoundedBox(pad_x, cur_y, inner_w, act_h, 14.0f,
                      top_sel ? kBgSurfaceWarm : kBgModal, 255,
                      top_sel ? 2.0f : 1.3f,
                      top_sel ? kGold : (top_it.status == DownloadStatus::Failed ? kRed : kBorderMuted), 255);

  int art_w = (wide && height_ >= 520) ? 108 : 82;
  int art_h = act_h - 20;
  bool has_art = !top_it.boxart_path.empty() &&
                 gfx_.DrawRoundedImage(top_it.boxart_path, pad_x + 14, cur_y + 10, art_w, art_h, 8.0f, 1.0f, true);
  if (!has_art) {
    RetroGame fb;
    fb.title = top_it.title;
    fb.system_id = top_it.system_id;
    fb.system_name = top_it.system_name;
    RenderRetroFallbackArt(pad_x + 14, cur_y + 10, art_w, art_h, 8.0f, fb);
  }
  gfx_.DrawRoundedBox(pad_x + 14, cur_y + 10, art_w, art_h, 8.0f, 0x000000, 0, 1.1f, kBorderMuted, 220);

  int ix = pad_x + 14 + art_w + (wide ? 16 : 12);
  int iw = (pad_x + inner_w - 16) - ix;

  std::string badge_txt = "DOWNLOADING";
  uint32_t b_bg = kSkyPillBg, b_bd = kSky, b_fg = kSkySoft;
  if (top_it.status == DownloadStatus::Paused) {
    badge_txt = "PAUSED"; b_bg = kAmberPillBg; b_bd = kAmberPillBd; b_fg = kGoldSoft;
  } else if (top_it.status == DownloadStatus::Queued) {
    badge_txt = "QUEUED"; b_bg = kAmberPillBg; b_bd = kAmberPillBd; b_fg = kGoldSoft;
  } else if (top_it.status == DownloadStatus::Failed) {
    badge_txt = "FAILED"; b_bg = kRedPillBg; b_bd = kRed; b_fg = kRed;
  } else if (!wide) {
    badge_txt = "ACTIVE";
  }

  int stw = MeasureTextWidth(font_badge_, badge_txt) + 16;
  gfx_.DrawRoundedBox(pad_x + inner_w - 16 - stw, cur_y + 12, stw, 22, 11.0f, b_bg, 255, 1.2f, b_bd, 255);
  DrawText(font_badge_, badge_txt, pad_x + inner_w - 16 - stw / 2,
           cur_y + 12 + (22 - TTF_FontHeight(font_badge_)) / 2, b_fg, 255, 0, true);

  DrawText(font_h2_, top_it.title, ix, cur_y + 11, kTextWhite, 255, iw - stw - 12);

  std::string sub = top_it.system_name + "  •  " + FormatBytes(top_it.downloaded_bytes) + " / " +
                    FormatBytes(top_it.total_bytes);
  if (top_it.status == DownloadStatus::Failed && !top_it.error_msg.empty()) {
    sub = top_it.system_name + "  •  " + top_it.error_msg;
  } else if (top_it.speed_bps > 1024.0) {
    char spd[48];
    std::snprintf(spd, sizeof(spd), "  •  %.1f MB/s", top_it.speed_bps / (1024.0 * 1024.0));
    sub += spd;
    if (wide && top_it.eta_secs > 0) {
      sub += "  •  ~" + std::to_string(top_it.eta_secs) + "s left";
    }
  }
  DrawText(font_small_, sub, ix, cur_y + (height_ >= 520 ? 40 : 36),
           top_it.status == DownloadStatus::Failed ? kRed : kTextSecondary, 255, iw);

  int pbar_y = cur_y + act_h - (height_ >= 520 ? 26 : 22);
  std::string pct_s = std::to_string(static_cast<int>(std::lround(top_it.progress_0_1 * 100.0f))) + "%";
  int pct_w = MeasureTextWidth(font_bold_, pct_s);
  int pbar_w = iw - pct_w - 14;
  gfx_.DrawRoundedBox(ix, pbar_y, pbar_w, 10, 5.0f, kBgCanvas, 255, 1.0f, kBorderMuted, 220);
  int fill_w = std::max(6, static_cast<int>((pbar_w - 2) * top_it.progress_0_1));
  gfx_.DrawRoundedBox(ix + 1, pbar_y + 1, fill_w, 8, 4.0f,
                      top_it.status == DownloadStatus::Failed ? kRed : kSky, 255);
  DrawText(font_bold_, pct_s, ix + pbar_w + 12, pbar_y + 5 - TTF_FontHeight(font_bold_) / 2,
           top_it.status == DownloadStatus::Failed ? kRed : kSkySoft);

  // Remaining queued / failed items
  if (n_items <= 1) return;
  int q_hdr_y = cur_y + act_h + (height_ >= 520 ? 14 : 10);
  int q_cnt = n_items - 1;
  DrawText(font_bold_,
           "Queued (" + std::to_string(q_cnt) + ")  •  Downloads pause automatically during gameplay",
           pad_x + 4, q_hdr_y, kTextSecondary, 255, inner_w);

  int q_y0 = q_hdr_y + (height_ >= 520 ? 24 : 21);
  int row_h = (wide && height_ >= 520) ? 50 : 44;
  int row_gap = (height_ >= 520) ? 8 : 6;
  int max_vis = std::max(1, (bot_y - q_y0 + row_gap) / (row_h + row_gap));
  int start_q = std::clamp(ui.dl_scroll_top, 0, std::max(0, q_cnt - max_vis));

  for (int i = 0; i < max_vis && (start_q + i) < q_cnt; ++i) {
    int item_idx = 1 + start_q + i;
    const auto& it = downloads.items[item_idx];
    bool sel = (item_idx == sel_idx);
    bool is_fail = (it.status == DownloadStatus::Failed);
    int ry = q_y0 + i * (row_h + row_gap);
    int rcy = ry + row_h / 2;

    if (sel) gfx_.DrawGlowBox(pad_x, ry, inner_w, row_h, 10.0f, 6, kGold, 45);
    gfx_.DrawRoundedBox(pad_x, ry, inner_w, row_h, 10.0f,
                        sel ? kBgSurfaceWarm : kBgModal, 255,
                        sel ? 1.8f : 1.2f, sel ? kGold : (is_fail ? kRed : kBorderMuted), 245);

    std::string num_s = is_fail ? "!" : std::to_string(start_q + i + 1);
    DrawText(font_bold_, num_s, pad_x + 18, rcy - TTF_FontHeight(font_bold_) / 2,
             is_fail ? kRed : kTextDim, 255, 0, true);

    std::string tag = is_fail ? (wide ? "FAILED — Press (A) to Retry" : "FAILED") : "QUEUED";
    int bw = MeasureTextWidth(font_badge_, tag) + 18;
    std::string sz_s = FormatBytes(it.total_bytes);
    int szw = MeasureTextWidth(font_small_, sz_s);
    int bx = pad_x + inner_w - 14 - bw;

    gfx_.DrawRoundedBox(bx, rcy - 11, bw, 22, 11.0f,
                        is_fail ? kRedPillBg : kAmberPillBg, 255,
                        1.1f, is_fail ? kRed : kAmberPillBd, 255);
    DrawText(font_badge_, tag, bx + bw / 2, rcy - TTF_FontHeight(font_badge_) / 2,
             is_fail ? kRed : kGoldSoft, 255, 0, true);
    DrawText(font_small_, sz_s, bx - 14 - szw, rcy - TTF_FontHeight(font_small_) / 2, kTextSecondary);

    int tx = pad_x + 38;
    int max_tw = (bx - 14 - szw - 14) - tx;
    DrawText(font_bold_, it.title, tx, rcy - TTF_FontHeight(font_bold_) + 1, kTextWhite, 255, max_tw);
    DrawText(font_small_, it.system_name, tx, rcy + 2, kTextDim, 255, max_tw);
  }
}

void UiRenderer::RenderManageStoragePage(const RetroLibrary& retro, const AppConfig& cfg,
                                         const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = (wide ? 60 : 54) + 12;
  int bot_y = height_ - (wide ? 46 : 44) - 12;
  int pad_x = wide ? 28 : 18;
  int inner_w = width_ - pad_x * 2;

  int sub_cy = top_y + 12;
  gfx_.DrawChevronIcon(pad_x + 6, sub_cy, 14, true, kGold);
  DrawText(font_h2_, "Manage Storage", pad_x + 20, sub_cy - TTF_FontHeight(font_h2_) / 2, kGold);

  if (ui.storage.dual_card) {
    // Right-side active download target pill (cycles via Y!) — shown only when two cards are active
    std::string tlbl = (wide ? "Download: " : "Target: ") + DownloadStorageModeLabel(cfg.download_storage_mode);
    int tpw = 24 + MeasureTextWidth(font_badge_, tlbl) + 12;
    int tph = 23;
    int tpx = pad_x + inner_w - tpw;
    gfx_.DrawRoundedBox(tpx, sub_cy - tph / 2, tpw, tph, 11.5f, kSkyPillBg, 255, 1.2f, kSkyPillBd, 255);
    DrawCircleGlyph(tpx + 4, sub_cy, "Y", kSky, kSkySoft, 8);
    DrawText(font_badge_, tlbl, tpx + 23, sub_cy - TTF_FontHeight(font_badge_) / 2, kSkySoft);
  } else {
    std::string sort_s = wide ? "Largest First  •  Saves Always Kept" : "Largest First";
    int sw = MeasureTextWidth(font_small_, sort_s);
    DrawText(font_small_, sort_s, pad_x + inner_w - sw, sub_cy - TTF_FontHeight(font_small_) / 2, kTextSecondary);
  }

  int sbar_y = top_y + 30;
  int sbar_h = 44;
  RenderStorageBar(pad_x, sbar_y, inner_w, sbar_h, ui.storage, false);

  int list_y0 = sbar_y + sbar_h + 12;
  int total = static_cast<int>(ui.storage_games.size());
  if (total == 0) {
    DrawText(font_h2_, "No local games on SD card", width_ / 2, (list_y0 + bot_y) / 2 - 12,
             kTextSecondary, 255, inner_w, true);
    return;
  }

  int vis = 5;
  int row_gap = 7;
  int row_h = std::min(50, ((bot_y - list_y0) - row_gap * (vis - 1)) / vis);
  int sel_idx = std::clamp(ui.storage_selected, 0, total - 1);
  int scroll_top = std::clamp(ui.storage_scroll_top, 0, std::max(0, total - vis));

  for (int i = 0; i < vis && (scroll_top + i) < total; ++i) {
    int idx = scroll_top + i;
    const auto& g = ui.storage_games[idx];
    bool sel = (idx == sel_idx);
    int ry = list_y0 + i * (row_h + row_gap);
    int rcy = ry + row_h / 2;

    if (sel) gfx_.DrawGlowBox(pad_x, ry, inner_w, row_h, 10.0f, 6, kGold, 45);
    gfx_.DrawRoundedBox(pad_x, ry, inner_w, row_h, 10.0f,
                        sel ? kBgSurfaceWarm : kBgModal, 255,
                        sel ? 1.8f : 1.1f, sel ? kGold : kBorderMuted, 245);

    std::string sz_s = FormatBytes(g.size_bytes);
    int szw = MeasureTextWidth(font_bold_, sz_s) + 20;
    int sx = pad_x + inner_w - 14 - szw;
    gfx_.DrawRoundedBox(sx, rcy - 13, szw, 26, 13.0f,
                        sel ? kAmberPillBg : kBgSurface, 255, 1.1f,
                        sel ? kGold : kBorderMuted, 255);
    DrawText(font_bold_, sz_s, sx + szw / 2, rcy - TTF_FontHeight(font_bold_) / 2,
             sel ? kGold : kGoldSoft, 255, 0, true);

    int right_limit = sx - 14;
    if (retro.IsDuplicatePath(g.rom_path)) {
      std::string dlbl = wide ? "DUPLICATE" : "DUP";
      int dw = MeasureTextWidth(font_badge_, dlbl) + 16;
      int dh = 22;
      int dx = sx - 10 - dw;
      gfx_.DrawRoundedBox(dx, rcy - dh / 2, dw, dh, 11.0f, kAmberPillBg, 240, 1.1f,
                          sel ? kGold : kAmberPillBd, 255);
      DrawText(font_badge_, dlbl, dx + dw / 2, rcy - TTF_FontHeight(font_badge_) / 2,
               sel ? kGold : kGoldSoft, 255, 0, true);
      right_limit = dx - 12;
    }

    int max_tw = std::max(40, right_limit - (pad_x + 16));
    DrawText(font_bold_, g.title, pad_x + 16, rcy - TTF_FontHeight(font_bold_) + 1, kTextWhite, 255, max_tw);
    std::string sub_line = g.system_name;
    std::string card_tag = StorageCardTagForPath(g.rom_path, cfg);
    if (!card_tag.empty()) sub_line += "  •  " + card_tag;
    DrawText(font_small_, sub_line, pad_x + 16, rcy + 2, kTextDim, 255, max_tw);
  }
}

void UiRenderer::RenderStoreSearchModal(const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int mw = std::min(width_ - 40, wide ? 640 : 596);
  int mh = wide ? 378 : 356;
  int mx = (width_ - mw) / 2;
  int my = (height_ - (wide ? 46 : 44) - mh) / 2;

  gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kSky, 55);
  gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kSky, 255);

  int pad = 20;
  int ix = mx + pad;
  int iw = mw - pad * 2;
  std::string scope = (ui.store_active_sys_id == "-" || !ui.store_in_games)
                          ? "Search All Store Games"
                          : ("Search " + ui.store_active_sys_name);
  DrawText(font_h2_, scope, ix, my + 16, kSkySoft, 255, iw);

  int bx = ix, by = my + 48, bh = 42;
  gfx_.DrawRoundedBox(bx, by, iw, bh, 10.0f, kBgCanvas, 255, 1.5f, kSky, 255);
  if (ui.store_search_draft.empty()) {
    DrawText(font_body_, "Type game title (e.g. Metroid, Zelda, Mario)...",
             bx + 14, by + (bh - TTF_FontHeight(font_body_)) / 2, kTextDim, 255, iw - 28);
  } else {
    DrawText(font_h2_, ui.store_search_draft + "_",
             bx + 14, by + (bh - TTF_FontHeight(font_h2_)) / 2, kTextWhite, 255, iw - 28);
  }

  static const std::vector<std::vector<std::string>> kRows = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"},
      {"A", "S", "D", "F", "G", "H", "J", "K", "L"},
      {"Z", "X", "C", "V", "B", "N", "M"},
  };

  int cur_y = by + bh + 14;
  int gap = 6;
  int kh = wide ? 38 : 35;
  int kw = (iw - gap * 9) / 10;

  for (size_t r = 0; r < kRows.size(); ++r) {
    int cols = static_cast<int>(kRows[r].size());
    int row_w = cols * kw + (cols - 1) * gap;
    int rx = ix + (iw - row_w) / 2;
    for (int c = 0; c < cols; ++c) {
      bool sel = (ui.osk_row == static_cast<int>(r) && ui.osk_col == c);
      int kx = rx + c * (kw + gap);
      if (sel) gfx_.DrawGlowBox(kx, cur_y, kw, kh, 8.0f, 6, kGold, 80);
      gfx_.DrawRoundedBox(kx, cur_y, kw, kh, 8.0f, sel ? kGold : kBgSurface, 255,
                          sel ? 0.0f : 1.0f, kBorderMuted, 170);
      DrawText(font_bold_, kRows[r][c], kx + kw / 2, cur_y + (kh - TTF_FontHeight(font_bold_)) / 2,
               sel ? kTextDark : kTextWhite, 255, 0, true);
    }
    cur_y += kh + gap;
  }

  // Row 4: Clear (0) | Space (1) | Del (2) | Search (3)
  int cw0 = 84, cw2 = 72, cw3 = 128;
  int cw1 = iw - cw0 - cw2 - cw3 - gap * 3;
  auto draw_act = [&](int kx, int w, int col_idx, const char* lbl, bool primary) {
    bool sel = (ui.osk_row == 4 && ui.osk_col == col_idx);
    if (sel) gfx_.DrawGlowBox(kx, cur_y, w, kh, 8.0f, 6, primary ? kSky : kGold, 80);
    uint32_t bg = sel ? kGold : (primary ? kSky : kBgSurface);
    uint32_t fg = (sel || primary) ? kTextDark : kTextWhite;
    gfx_.DrawRoundedBox(kx, cur_y, w, kh, 8.0f, bg, 255, (sel || primary) ? 0.0f : 1.0f, kBorderMuted, 170);
    DrawText(font_bold_, lbl, kx + w / 2, cur_y + (kh - TTF_FontHeight(font_bold_)) / 2, fg, 255, 0, true);
  };
  int bx4 = ix;
  draw_act(bx4, cw0, 0, "Clear", false); bx4 += cw0 + gap;
  draw_act(bx4, cw1, 1, "Space", false); bx4 += cw1 + gap;
  draw_act(bx4, cw2, 2, "Del", false);   bx4 += cw2 + gap;
  draw_act(bx4, cw3, 3, "Search", true);
}

void UiRenderer::RenderEnrollUrlModal(const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int mw = std::min(width_ - 40, wide ? 656 : 604);
  int mh = wide ? 386 : 362;
  int mx = (width_ - mw) / 2;
  int my = (height_ - (wide ? 46 : 44) - mh) / 2;

  gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kSky, 55);
  gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kSky, 255);

  int pad = 20;
  int ix = mx + pad;
  int iw = mw - pad * 2;
  DrawText(font_h2_, "Connect to KK Game Server", ix, my + 16, kSkySoft, 255, iw);

  int bx = ix, by = my + 48, bh = 42;
  gfx_.DrawRoundedBox(bx, by, iw, bh, 10.0f, kBgCanvas, 255, 1.5f, kSky, 255);
  if (ui.enroll_url_draft.empty()) {
    DrawText(font_body_, "https://play.example.com",
             bx + 14, by + (bh - TTF_FontHeight(font_body_)) / 2, kTextDim, 255, iw - 28);
  } else {
    DrawText(font_h2_, ui.enroll_url_draft + "_",
             bx + 14, by + (bh - TTF_FontHeight(font_h2_)) / 2, kTextWhite, 255, iw - 28);
  }

  static const std::vector<std::vector<std::string>> kRows = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
      {"a", "s", "d", "f", "g", "h", "j", "k", "l", ":"},
      {"z", "x", "c", "v", "b", "n", "m", ".", "-", "/"},
  };

  int cur_y = by + bh + 14;
  int gap = 6;
  int kh = wide ? 38 : 35;
  int kw = (iw - gap * 9) / 10;

  for (size_t r = 0; r < kRows.size(); ++r) {
    int cols = static_cast<int>(kRows[r].size());
    int row_w = cols * kw + (cols - 1) * gap;
    int rx = ix + (iw - row_w) / 2;
    for (int c = 0; c < cols; ++c) {
      bool sel = (ui.osk_row == static_cast<int>(r) && ui.osk_col == c);
      int kx = rx + c * (kw + gap);
      if (sel) gfx_.DrawGlowBox(kx, cur_y, kw, kh, 8.0f, 6, kGold, 80);
      gfx_.DrawRoundedBox(kx, cur_y, kw, kh, 8.0f, sel ? kGold : kBgSurface, 255,
                          sel ? 0.0f : 1.0f, kBorderMuted, 170);
      DrawText(font_bold_, kRows[r][c], kx + kw / 2, cur_y + (kh - TTF_FontHeight(font_bold_)) / 2,
               sel ? kTextDark : kTextWhite, 255, 0, true);
    }
    cur_y += kh + gap;
  }

  // Row 4: Clear (0) | https:// (1) | Del (2) | Connect (3)
  int cw0 = 84, cw2 = 72, cw3 = 136;
  int cw1 = iw - cw0 - cw2 - cw3 - gap * 3;
  auto draw_act = [&](int kx, int w, int col_idx, const char* lbl, bool primary) {
    bool sel = (ui.osk_row == 4 && ui.osk_col == col_idx);
    if (sel) gfx_.DrawGlowBox(kx, cur_y, w, kh, 8.0f, 6, primary ? kSky : kGold, 80);
    uint32_t bg = sel ? kGold : (primary ? kSky : kBgSurface);
    uint32_t fg = (sel || primary) ? kTextDark : kTextWhite;
    gfx_.DrawRoundedBox(kx, cur_y, w, kh, 8.0f, bg, 255, (sel || primary) ? 0.0f : 1.0f, kBorderMuted, 170);
    DrawText(font_bold_, lbl, kx + w / 2, cur_y + (kh - TTF_FontHeight(font_bold_)) / 2, fg, 255, 0, true);
  };
  draw_act(ix, cw0, 0, "Clear", false);
  draw_act(ix + cw0 + gap, cw1, 1, "https://", false);
  draw_act(ix + cw0 + cw1 + gap * 2, cw2, 2, "Del", false);
  draw_act(ix + cw0 + cw1 + cw2 + gap * 3, cw3, 3, "Connect", true);
}

void UiRenderer::RenderEnrollCodeModal(const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int mw = std::min(width_ - 44, wide ? 670 : 580);
  int mh = wide ? 336 : 326;
  int mx = (width_ - mw) / 2;
  int my = (height_ - (wide ? 46 : 44) - mh) / 2;

  uint32_t accent = ui.enroll_failed ? kRed : kSky;
  gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, accent, 55);
  gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, accent, 255);

  std::string badge = ui.enroll_failed ? "ENROLLMENT FAILED"
                                       : (ui.enroll_starting ? "CONNECTING..." : "DEVICE ENROLLMENT");
  int pw = MeasureTextWidth(font_badge_, badge) + 24;
  gfx_.DrawRoundedBox(width_ / 2 - pw / 2, my + 18, pw, 24, 12.0f,
                      ui.enroll_failed ? kRedPillBg : kSkyPillBg, 255, 1.2f,
                      ui.enroll_failed ? kRed : kSkyPillBd, 255);
  DrawText(font_badge_, badge, width_ / 2, my + 18 + (24 - TTF_FontHeight(font_badge_)) / 2,
           ui.enroll_failed ? kRed : kSkySoft, 255, 0, true);

  if (ui.enroll_starting || ui.enroll_user_code.empty()) {
    DrawText(font_title_, ui.enroll_failed ? "Could Not Start Enrollment" : "Requesting Device Code...",
             width_ / 2, my + 96, kTextWhite, 255, mw - 48, true);
    DrawWrappedText(font_body_,
                    ui.enroll_status_line.empty() ? "Contacting server..." : ui.enroll_status_line,
                    mx + 36, my + 146, mw - 72, 24, 4, kTextSecondary, 255, true);
    return;
  }

  std::string qr_url = !ui.enroll_verification_uri_complete.empty()
                           ? ui.enroll_verification_uri_complete
                           : ui.enroll_verification_uri;
  QrMatrix qr = EncodeQrCode(qr_url);
  bool has_qr = (qr.size > 0);

  int content_y = my + 56;
  int info_x = mx + 26;
  int info_w = mw - 52;

  if (has_qr) {
    int qr_box = wide ? 210 : 176;
    int qx = mx + 26;
    int qy = content_y + ((my + mh - 24 - content_y) - qr_box) / 2;
    gfx_.DrawRoundedBox(qx, qy, qr_box, qr_box, 12.0f, 0xFFFFFF, 255);

    int quiet = 3;
    int total_mod = qr.size + quiet * 2;
    int mod_px = std::max(2, (qr_box - 12) / total_mod);
    int draw_sz = mod_px * qr.size;
    int ox = qx + (qr_box - draw_sz) / 2;
    int oy = qy + (qr_box - draw_sz) / 2;

    SDL_SetRenderDrawColor(ren_, 12, 16, 24, 255);
    for (int y = 0; y < qr.size; ++y) {
      for (int x = 0; x < qr.size; ++x) {
        if (qr.At(x, y)) {
          SDL_Rect rc{ox + x * mod_px, oy + y * mod_px, mod_px, mod_px};
          SDL_RenderFillRect(ren_, &rc);
        }
      }
    }

    info_x = qx + qr_box + 24;
    info_w = (mx + mw - 24) - info_x;
  }

  DrawText(font_body_, "Scan QR or visit:", info_x, content_y + 4, kTextSecondary, 255, info_w);
  std::string visit_uri = !ui.enroll_verification_uri.empty() ? ui.enroll_verification_uri : qr_url;
  DrawText(font_bold_, visit_uri, info_x, content_y + 28, kSkySoft, 255, info_w);

  int code_y = content_y + 66;
  int code_h = 62;
  gfx_.DrawRoundedBox(info_x, code_y, info_w, code_h, 12.0f, kBgCanvas, 255, 1.8f, kGold, 255);
  DrawText(font_hero_, ui.enroll_user_code, info_x + info_w / 2,
           code_y + (code_h - TTF_FontHeight(font_hero_)) / 2, kGold, 255, info_w - 16, true);

  std::string exp_line;
  if (ui.enroll_expires_remaining > 0 && !ui.enroll_failed) {
    int mins = ui.enroll_expires_remaining / 60;
    int secs = ui.enroll_expires_remaining % 60;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "Code expires in %d:%02d", mins, secs);
    exp_line = buf;
  }
  int st_y = code_y + code_h + 16;
  DrawWrappedText(font_body_,
                  ui.enroll_status_line.empty() ? "Waiting for approval in Web Admin..."
                                                : ui.enroll_status_line,
                  info_x, st_y, info_w, 22, 3, ui.enroll_failed ? kRed : kTextWhite);
  if (!exp_line.empty()) {
    DrawText(font_small_, exp_line, info_x, my + mh - 36, kTextDim, 255, info_w);
  }
}

void UiRenderer::RenderRetroTab(const SystemSnapshot& snap, const RetroLibrary& retro,
                                const DownloadSnapshot& downloads,
                                VideoPreviewPlayer* video_preview, const DeviceProfile& device,
                                const AppConfig& cfg, const UiState& ui) {
  if (ui.store_open) {
    if (ui.store_in_games && ui.store_error_title.empty()) {
      RenderStoreGamesBrowser(retro, downloads, video_preview, cfg, ui);
    } else {
      RenderStoreSystemsGrid(retro, device, ui);
    }
    return;
  }
  auto systems = retro.DisplaySystemsWithDownloads(downloads);
  if (ui.retro_in_games && !systems.empty()) {
    RenderRetroGamesBrowser(snap, retro, downloads, video_preview, cfg, ui);
  } else {
    RenderRetroSystemsGrid(snap, retro, downloads, cfg, ui);
  }
}

void UiRenderer::RenderRetroInfoModal(const RetroLibrary& retro, const DownloadSnapshot& downloads,
                                      const AppConfig& cfg, const UiState& ui) {
  RetroGame g;
  bool is_store = ui.store_open;
  if (is_store) {
    if (ui.store_game_selected < 0 ||
        ui.store_game_selected >= static_cast<int>(ui.store_games.size())) return;
    const auto& sg = ui.store_games[ui.store_game_selected];
    g.title = sg.title;
    g.system_id = sg.system_id;
    g.system_name = sg.system_name.empty() ? sg.system_id : sg.system_name;
    g.image_path = ui.store_preview_art_path;
    g.year = sg.release_year > 0 ? std::to_string(sg.release_year) : "";
    g.genre = sg.genre;
    g.players = sg.players;
    g.size_bytes = sg.size_bytes;
    g.desc = sg.description;
  } else {
    auto systems = retro.DisplaySystemsWithDownloads(downloads);
    if (ui.retro_sys_selected < 0 || ui.retro_sys_selected >= static_cast<int>(systems.size())) return;
    const auto& sys = systems[ui.retro_sys_selected];
    int n_inc = 0;
    if (!sys.is_virtual) {
      for (const auto& di : downloads.items) {
        if (RetroLibrary::SystemIdsMatch(di.system_id, sys.id) &&
            (di.status == DownloadStatus::Downloading || di.status == DownloadStatus::Queued ||
             di.status == DownloadStatus::Paused)) {
          ++n_inc;
        }
      }
    }
    const auto& games = sys.games;
    int idx = ui.retro_game_selected - n_inc;
    if (games.empty() || idx < 0 || idx >= static_cast<int>(games.size())) return;
    g = games[idx];
  }

  bool wide = (mode_ == LayoutMode::Wide16x9);
  int mx = wide ? 96 : 36;
  int my = wide ? 44 : 42;
  int mw = width_ - mx * 2;
  int mh = height_ - (wide ? 46 : 44) - my - 12;

  gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, is_store ? kSky : kGold, 55);
  gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, is_store ? kSky : kGold, 255);

  int tw = wide ? 128 : 110;
  int th = wide ? 86 : 74;
  int tx = mx + 20;
  int ty = my + 20;
  if (!gfx_.DrawRoundedImage(g.image_path, tx, ty, tw, th, 8.0f, 1.0f, /*contain=*/true)) {
    RenderRetroFallbackArt(tx, ty, tw, th, 8.0f, g);
  }
  gfx_.DrawRoundedBox(tx, ty, tw, th, 8.0f, 0x000000, 0, 1.2f, kBorderMuted, 220);

  int hx = tx + tw + 16;
  int hmax = (mx + mw - 22) - hx;
  DrawText(font_title_, g.title, hx, ty + 4, kTextWhite, 255, hmax);

  std::string m1 = g.system_name;
  if (!g.year.empty()) m1 += "  •  " + g.year;
  if (!g.genre.empty()) m1 += "  •  " + g.genre;
  DrawText(font_bold_, m1, hx, ty + 36, is_store ? kSkySoft : kGold, 255, hmax);

  std::string m2;
  if (!g.players.empty()) m2 += g.players + " Players";
  if (!is_store && g.favorite) m2 += (m2.empty() ? "Favorite" : "  •  Favorite");
  if (g.size_bytes > 0) {
    std::string card_tag = is_store ? "" : StorageCardTagForPath(g.rom_path, cfg);
    std::string loc_lbl = is_store ? " • Online Store"
                                   : (card_tag.empty() ? " on SD" : (" on " + card_tag));
    std::string sz_lbl = FormatBytes(g.size_bytes) + loc_lbl;
    m2 += (m2.empty() ? sz_lbl : ("  •  " + sz_lbl));
  }
  if (!is_store && !g.duplicate_paths.empty()) {
    std::vector<std::string> dup_tags;
    for (const auto& dp : g.duplicate_paths) {
      std::string t = StorageCardTagForPath(dp, cfg);
      if (!t.empty() && std::find(dup_tags.begin(), dup_tags.end(), t) == dup_tags.end()) {
        dup_tags.push_back(std::move(t));
      }
    }
    std::string dup_s;
    for (size_t i = 0; i < dup_tags.size(); ++i) {
      if (i > 0) dup_s += "/";
      dup_s += dup_tags[i];
    }
    std::string dpart = dup_s.empty() ? "Duplicate copy" : ("Duplicate on " + dup_s);
    m2 += (m2.empty() ? dpart : ("  •  " + dpart));
  }
  if (!m2.empty()) DrawText(font_small_, m2, hx, ty + 58, kTextSecondary, 255, hmax);

  int div_y = ty + th + 16;
  DrawHairline(mx + 20, div_y, mx + mw - 20, kBorderMuted, 200);

  int bx = mx + 22;
  int by = div_y + 14;
  int bw = mw - 56;
  int bh = (my + mh - 18) - by;
  std::string body = g.desc.empty() ? "No description available for this game." : g.desc;
  int line_h = TTF_FontHeight(font_body_) + 5;
  auto lines = WrapLines(font_body_, body, bw);
  int vis_lines = std::max(1, bh / line_h);
  int max_scroll = std::max(0, static_cast<int>(lines.size()) - vis_lines);
  int start_line = std::clamp(ui.retro_info_scroll, 0, max_scroll);

  for (int i = 0; i < vis_lines && (start_line + i) < static_cast<int>(lines.size()); ++i) {
    if (!lines[start_line + i].empty()) {
      DrawText(font_body_, lines[start_line + i], bx, by + i * line_h, 0xE2E8F0, 255, bw);
    }
  }

  if (max_scroll > 0) {
    float tf = static_cast<float>(vis_lines) / static_cast<float>(lines.size());
    float pf = static_cast<float>(start_line) / static_cast<float>(max_scroll);
    DrawScrollbar(mx + mw - 18, by, bh, tf, pf);
  }
}

void UiRenderer::RenderSettingsMenu(const SystemSnapshot& snap, const RetroLibrary& retro,
                                    const DeviceProfile& device, const AppConfig& cfg,
                                    const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = (wide ? 60 : 54) + 16;
  int bot_y = height_ - (wide ? 46 : 44) - 16;
  int pad_x = wide ? 28 : 20;

  int kbps = device.presets.empty() ? 12000 : device.presets[0].bitrate_kbps;
  for (const auto& p : device.presets) {
    if (p.name == cfg.quality_preset) kbps = p.bitrate_kbps;
  }

  std::string wifi_sub = snap.wifi.connected
                             ? (snap.wifi.ssid + (snap.wifi.ip_addr.empty() ? "" : (" • " + snap.wifi.ip_addr)))
                             : "Offline";

  bool enrolled = IsDeviceEnrolled(cfg);
  std::string srv_url = EffectiveServerUrl(cfg);
  std::string short_srv = srv_url;
  if (short_srv.rfind("https://", 0) == 0) short_srv = short_srv.substr(8);
  else if (short_srv.rfind("http://", 0) == 0) short_srv = short_srv.substr(7);

  std::string server_sub;
  uint32_t server_sub_col = kTextSecondary;
  if (snap.host.token_revoked) {
    server_sub = "Access Revoked • Re-Enroll";
    server_sub_col = kRed;
  } else if (enrolled) {
    server_sub = (!cfg.enrolled_device_name.empty() ? (cfg.enrolled_device_name + " • ") : "") +
                 (short_srv.empty() ? "Connected" : short_srv);
    server_sub_col = kGreen;
  } else {
    server_sub = "Not Connected • Enroll";
    server_sub_col = kGoldSoft;
  }

  std::string stream_sub;
  uint32_t stream_sub_col = kTextSecondary;
  if (cfg.streaming_tab_mode == StreamingTabMode::AlwaysHide) {
    stream_sub = "Hidden (Offline Mode)";
  } else if (!cfg.scope_streaming || snap.host.streaming_forbidden) {
    stream_sub = "Disabled (Retro-Only)";
  } else if (cfg.streaming_tab_mode == StreamingTabMode::Auto && cfg.servers.empty()) {
    stream_sub = "Auto • No servers";
  } else if (cfg.streaming_tab_mode == StreamingTabMode::Auto && !snap.wifi.connected) {
    stream_sub = "Auto (Hidden Offline)";
  } else {
    stream_sub = StreamingTabModeLabel(cfg.streaming_tab_mode) + " • " + cfg.quality_preset +
                 " (" + std::to_string(kbps / 1000) + " Mbps)";
    StreamingIssue issue = ResolveStreamingIssue(cfg, snap);
    if (issue == StreamingIssue::Unauthorized) {
      stream_sub = "Access Revoked";
      stream_sub_col = kRed;
    }
  }

  std::string da_sub = "Bright " + std::to_string(ui.brightness_pct) + "% • Vol " +
                       std::to_string(ui.volume_pct) + "%";
  std::string retro_sub = std::to_string(retro.TotalGameCount()) + " games • Clips " +
                          (cfg.retro_video_previews ? (cfg.retro_video_muted ? "Muted" : "On (Low)") : "Off");
  std::string sys_sub = ShortDeviceTag(device) + " • Sleep / Reboot / Off";

  struct SettingItem {
    std::string title;
    std::string sub;
    uint32_t sub_col;
  };
  std::vector<SettingItem> items = {
      {"Wi-Fi & Network", wifi_sub, snap.wifi.connected ? kGreen : kTextSecondary},
      {"Server & Account", server_sub, server_sub_col},
      {"Streaming", stream_sub, stream_sub_col},
      {"Display & Audio", da_sub, kTextSecondary},
      {"Retro Library", retro_sub, kTextSecondary},
      {"Advanced Mode", "EmulationStation", kGoldSoft},
      {"System", sys_sub, kTextSecondary},
  };

  int n = static_cast<int>(items.size());
  int gap = (n >= 7) ? 8 : 10;
  int row_h = ((bot_y - top_y) - gap * (n - 1)) / n;

  if (!wide) {
    int rw = width_ - pad_x * 2;
    for (int i = 0; i < n; ++i) {
      bool sel = (i == ui.settings_selected);
      int ry = top_y + i * (row_h + gap);
      if (sel) gfx_.DrawGlowBox(pad_x, ry, rw, row_h, 12.0f, 6, kGold, 45);
      gfx_.DrawRoundedBox(pad_x, ry, rw, row_h, 12.0f,
                          sel ? kBgSurfaceWarm : kBgModal, 255,
                          sel ? 2.0f : 1.2f, sel ? kGold : kBorderMuted, 240);
      int cy = ry + row_h / 2;
      DrawText(font_bold_, items[i].title, pad_x + 18, cy - TTF_FontHeight(font_bold_) / 2, kTextWhite);
      int max_sw = rw - 230;
      int sw = std::min(max_sw, MeasureTextWidth(font_small_, items[i].sub));
      DrawText(font_small_, items[i].sub, pad_x + rw - 32 - sw,
               cy - TTF_FontHeight(font_small_) / 2, items[i].sub_col, 255, max_sw);
      gfx_.DrawChevronIcon(pad_x + rw - 16, cy, 12, false, sel ? kGold : kTextSecondary);
    }
    return;
  }

  // Wide 16:9 split-pane: Left selectable list + Right read-only status summary preview
  int left_w = 340;
  int rx = pad_x + left_w + 22;
  int rw = width_ - rx - pad_x;

  for (int i = 0; i < n; ++i) {
    bool sel = (i == ui.settings_selected);
    int ry = top_y + i * (row_h + gap);
    if (sel) gfx_.DrawGlowBox(pad_x, ry, left_w, row_h, 12.0f, 6, kGold, 45);
    gfx_.DrawRoundedBox(pad_x, ry, left_w, row_h, 12.0f,
                        sel ? kBgSurfaceWarm : kBgModal, 255,
                        sel ? 2.0f : 1.2f, sel ? kGold : kBorderMuted, 240);
    int th = TTF_FontHeight(font_bold_);
    int sh = TTF_FontHeight(font_small_);
    int text_gap = (row_h < 56) ? 2 : 4;
    int ty = ry + std::max(4, (row_h - (th + text_gap + sh)) / 2);
    DrawText(font_bold_, items[i].title, pad_x + 18, ty, kTextWhite, 255, left_w - 46);
    DrawText(font_small_, items[i].sub, pad_x + 18, ty + th + text_gap, items[i].sub_col, 255, left_w - 46);
    gfx_.DrawChevronIcon(pad_x + left_w - 18, ry + row_h / 2, 12, false, sel ? kGold : kTextSecondary);
  }

  // Right read-only summary card (always matches highlighted left item!)
  gfx_.DrawRoundedBox(rx, top_y, rw, bot_y - top_y, 14.0f, kBgModal, 255, 1.2f, kBorderMuted, 220);
  int px = rx + 24;
  int pw = rw - 48;
  int sel = std::clamp(ui.settings_selected, 0, n - 1);
  DrawText(font_h2_, items[sel].title, px, top_y + 22, kTextWhite);
  DrawHairline(px, top_y + 58, px + pw, kHairline, 255);

  auto draw_kv_rows = [&](const std::vector<std::tuple<std::string, std::string, uint32_t>>& kvs) {
    int y = top_y + 76;
    for (const auto& kv : kvs) {
      gfx_.DrawRoundedBox(px, y, pw, 52, 10.0f, kBgSurface, 255, 1.0f, kHairline, 220);
      DrawText(font_body_, std::get<0>(kv), px + 16, y + (52 - TTF_FontHeight(font_body_)) / 2,
               kTextSecondary);
      std::string v = std::get<1>(kv);
      int vw = std::min(pw / 2 + 40, MeasureTextWidth(font_bold_, v));
      DrawText(font_bold_, v, px + pw - 16 - vw, y + (52 - TTF_FontHeight(font_bold_)) / 2,
               std::get<2>(kv), 255, pw / 2 + 40);
      y += 64;
    }
  };

  if (sel == 0) {
    std::string badge = snap.wifi.connected ? "Connected" : "Offline";
    int bw = MeasureTextWidth(font_badge_, badge) + 24;
    gfx_.DrawRoundedBox(px + pw - bw, top_y + 18, bw, 28, 14.0f,
                        snap.wifi.connected ? kGreenPillBg : kBgSurface, 255, 1.2f,
                        snap.wifi.connected ? kGreenPillBd : kBorderMuted, 255);
    DrawText(font_badge_, badge, px + pw - bw / 2,
             top_y + 18 + (28 - TTF_FontHeight(font_badge_)) / 2,
             snap.wifi.connected ? kGreen : kTextSecondary, 255, 0, true);
    draw_kv_rows({
        {"Active Network", snap.wifi.connected ? (snap.wifi.ssid + " (" + std::to_string(snap.wifi.signal_pct) + "%)") : "Not Connected", kTextWhite},
        {"IP Address", snap.wifi.ip_addr.empty() ? "None" : snap.wifi.ip_addr, kGoldSoft},
        {"Saved Networks", std::to_string(snap.wifi.saved_count) + " saved", kTextWhite},
    });
  } else if (sel == 1) {
    std::string badge = snap.host.token_revoked ? "Revoked" : (enrolled ? "Enrolled" : "Not Connected");
    uint32_t bbg = snap.host.token_revoked ? kRedPillBg : (enrolled ? kGreenPillBg : kAmberPillBg);
    uint32_t bbd = snap.host.token_revoked ? kRed : (enrolled ? kGreenPillBd : kAmberPillBd);
    uint32_t bfg = snap.host.token_revoked ? kRed : (enrolled ? kGreen : kGoldSoft);
    int bw = MeasureTextWidth(font_badge_, badge) + 24;
    gfx_.DrawRoundedBox(px + pw - bw, top_y + 18, bw, 28, 14.0f, bbg, 255, 1.2f, bbd, 255);
    DrawText(font_badge_, badge, px + pw - bw / 2,
             top_y + 18 + (28 - TTF_FontHeight(font_badge_)) / 2, bfg, 255, 0, true);
    if (enrolled) {
      std::string scopes_lbl;
      if (cfg.scope_retro && cfg.scope_streaming && !snap.host.streaming_forbidden) {
        scopes_lbl = "Retro Store + Streaming";
      } else if (cfg.scope_retro) {
        scopes_lbl = "Retro Store Only";
      } else if (cfg.scope_streaming && !snap.host.streaming_forbidden) {
        scopes_lbl = "PC Streaming Only";
      } else {
        scopes_lbl = "None";
      }
      draw_kv_rows({
          {"Server", short_srv.empty() ? "Configured" : short_srv, kSkySoft},
          {"Device Name", cfg.enrolled_device_name.empty() ? ShortDeviceTag(device) : cfg.enrolled_device_name, kTextWhite},
          {"Permissions", scopes_lbl, kGoldSoft},
          {"Streaming Hosts", std::to_string(cfg.servers.size()) + (cfg.servers.size() == 1 ? " host" : " hosts"), kTextSecondary},
      });
    } else {
      DrawWrappedText(font_body_,
                      "Connect this handheld to your KK Game Server with zero manual config files.\n\n"
                      "Press (A) to enter your server URL and display an enrollment code & QR code "
                      "for one-click approval.",
                      px, top_y + 80, pw, 24, 6, kTextSecondary);
    }
  } else if (sel == 2) {
    if (cfg.streaming_tab_mode == StreamingTabMode::AlwaysHide) {
      draw_kv_rows({
          {"Streaming Tab", "Always Hide", kGoldSoft},
          {"Background Sync", "Disabled", kTextSecondary},
      });
      DrawWrappedText(font_body_,
                      "Pure offline retro mode is active. The Streaming tab is hidden "
                      "and background server checks are turned off.\n\n"
                      "Press (A) to change visibility anytime.",
                      px, top_y + 214, pw, 23, 5, kTextSecondary);
    } else {
      StreamingIssue issue = ResolveStreamingIssue(cfg, snap);
      std::string st_lbl = "Ready";
      uint32_t st_col = kGreen;
      if (issue == StreamingIssue::NoWifi) { st_lbl = "Hidden (Offline)"; st_col = kTextSecondary; }
      else if (issue == StreamingIssue::StreamingDisabledByScope) { st_lbl = "Retro-Only Scope"; st_col = kTextSecondary; }
      else if (issue == StreamingIssue::NoServers) { st_lbl = "No Servers"; st_col = kTextSecondary; }
      else if (issue == StreamingIssue::Unauthorized) { st_lbl = "Access Revoked"; st_col = kRed; }
      else if (issue == StreamingIssue::NotPaired) { st_lbl = "Auto-Pairing"; st_col = kGoldSoft; }
      else if (issue == StreamingIssue::HostSleeping) { st_lbl = "Server Sleeping"; st_col = kGoldSoft; }
      else if (issue == StreamingIssue::ServerDown) { st_lbl = "Unavailable"; st_col = kRed; }
      draw_kv_rows({
          {"Streaming Tab", StreamingTabModeLabel(cfg.streaming_tab_mode), kGoldSoft},
          {"Connection", st_lbl, st_col},
          {"Quality Preset", cfg.quality_preset + " (" + std::to_string(kbps / 1000) + " Mbps • " + std::to_string(cfg.target_fps) + " FPS)", kTextWhite},
          {"Launch Tip / HUD", std::string(cfg.show_launch_osd ? "Tip On" : "Tip Off") + " • " + (cfg.show_stats_hud ? "HUD On" : "HUD Off"), kTextSecondary},
      });
    }
  } else if (sel == 3) {
    draw_kv_rows({
        {"Screen Brightness", std::to_string(ui.brightness_pct) + "%", kGoldSoft},
        {"Speaker Volume", std::to_string(ui.volume_pct) + "%", kGoldSoft},
    });
  } else if (sel == 4) {
    if (ui.storage.dual_card) {
      draw_kv_rows({
          {"Indexed Library", std::to_string(retro.TotalSystemCount()) + " systems • " + std::to_string(retro.TotalGameCount()) + " games", kGoldSoft},
          {"Download Storage", DownloadStorageModeLabel(cfg.download_storage_mode), kSkySoft},
          {"Video Previews", cfg.retro_video_previews ? "On (~1.2s hold)" : "Off", cfg.retro_video_previews ? kGreen : kTextSecondary},
          {"Preview Audio", cfg.retro_video_muted ? "Muted" : "Low Volume", kTextWhite},
      });
    } else {
      draw_kv_rows({
          {"Indexed Systems", std::to_string(retro.TotalSystemCount()) + " systems", kTextWhite},
          {"Total Retro Games", std::to_string(retro.TotalGameCount()) + " games", kGoldSoft},
          {"Video Previews", cfg.retro_video_previews ? "On (~1.2s hold)" : "Off", cfg.retro_video_previews ? kGreen : kTextSecondary},
          {"Preview Audio", cfg.retro_video_muted ? "Muted" : "Low Volume", kTextWhite},
      });
    }
  } else if (sel == 5) {
    int bw = MeasureTextWidth(font_badge_, "EmulationStation") + 24;
    gfx_.DrawRoundedBox(px + pw - bw, top_y + 18, bw, 28, 14.0f, kAmberPillBg, 255, 1.2f, kGoldBorderDim, 255);
    DrawText(font_badge_, "EmulationStation", px + pw - bw / 2,
             top_y + 18 + (28 - TTF_FontHeight(font_badge_)) / 2, kGoldSoft, 255, 0, true);
    DrawWrappedText(font_body_,
                    "Switches to the full ROCKNIX EmulationStation frontend for scraping "
                    "artwork, tweaking shaders, and changing per-game emulator cores.\n\n"
                    "Exit EmulationStation anytime to return directly to " + cfg.app_title + ".",
                    px, top_y + 80, pw, 24, 6, kTextSecondary);
  } else {
    draw_kv_rows({
        {"Handheld Model", device.display_name, kTextWhite},
        {"Resolution", std::to_string(width_) + "x" + std::to_string(height_), kTextWhite},
        {"IP Address", snap.wifi.ip_addr.empty() ? "Offline" : snap.wifi.ip_addr, kGoldSoft},
        {"Power Actions", "Sleep / Reboot / Power Off", kTextSecondary},
    });
  }
}

void UiRenderer::RenderSettingsSubpage(const SystemSnapshot& snap, const RetroLibrary& retro,
                                       const DeviceProfile& device, const AppConfig& cfg,
                                       const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int top_y = (wide ? 60 : 54) + 16;
  int bot_y = height_ - (wide ? 46 : 44) - 16;
  int mw = std::min(width_ - (wide ? 96 : 36), wide ? 680 : 600);
  int mx = (width_ - mw) / 2;

  std::string hdr_title;
  if (ui.settings_view == SettingsView::Server) hdr_title = "Server & Account";
  else if (ui.settings_view == SettingsView::Streaming) hdr_title = "Streaming";
  else if (ui.settings_view == SettingsView::DisplayAudio) hdr_title = "Display & Audio";
  else if (ui.settings_view == SettingsView::RetroLib) hdr_title = "Retro Library";
  else if (ui.settings_view == SettingsView::System) hdr_title = "System";

  int sub_cy = top_y + 14;
  gfx_.DrawChevronIcon(mx + 6, sub_cy, 14, true, kGold);
  DrawText(font_h2_, hdr_title, mx + 20, sub_cy - TTF_FontHeight(font_h2_) / 2, kGold);

  bool retro_dual = (ui.settings_view == SettingsView::RetroLib && ui.storage.dual_card);
  int y = top_y + (retro_dual && height_ < 520 ? 36 : 42);
  int rh = retro_dual ? (height_ >= 520 ? 50 : 45) : 54;
  int gap = retro_dual ? (height_ >= 520 ? 9 : 7) : 10;

  auto draw_row = [&](int idx, const std::string& label, const std::string& val, uint32_t vcol,
                      bool slider = false, float slider_val = 0.0f) {
    bool sel = (idx == ui.settings_sub_focus);
    int ry = y + idx * (rh + gap);
    if (ry + rh > bot_y) return;
    if (sel) gfx_.DrawGlowBox(mx, ry, mw, rh, 12.0f, 6, kGold, 45);
    gfx_.DrawRoundedBox(mx, ry, mw, rh, 12.0f,
                        sel ? kBgSurfaceWarm : kBgModal, 255,
                        sel ? 2.0f : 1.2f, sel ? kGold : kBorderMuted, 240);
    int cy = ry + rh / 2;
    DrawText(font_bold_, label, mx + 20, cy - TTF_FontHeight(font_bold_) / 2, kTextWhite);
    if (slider) {
      int sw = wide ? 180 : 140;
      gfx_.DrawSlider(mx + mw - 86 - sw, cy, sw, slider_val, kGold);
      int vw = MeasureTextWidth(font_bold_, val);
      DrawText(font_bold_, val, mx + mw - 20 - vw, cy - TTF_FontHeight(font_bold_) / 2, vcol);
    } else if (!val.empty()) {
      int vw = MeasureTextWidth(font_bold_, val);
      DrawText(font_bold_, val, mx + mw - 20 - vw, cy - TTF_FontHeight(font_bold_) / 2, vcol);
    }
  };

  if (ui.settings_view == SettingsView::Server) {
    bool enrolled = IsDeviceEnrolled(cfg);
    std::string srv_url = EffectiveServerUrl(cfg);
    if (!enrolled) {
      draw_row(0, "Connect to Server (Enroll)", snap.wifi.connected ? "Enter URL" : "Connect Wi-Fi First",
               snap.wifi.connected ? kGoldSoft : kTextDim);
      int note_y = y + (rh + gap) + 14;
      DrawWrappedText(font_body_,
                      "Enter your KK Game Server URL (e.g. https://play.example.com) to enroll "
                      "this console with a one-time code and QR code. No manual config or keys needed.",
                      mx + 8, note_y, mw - 16, 22, 4, kTextSecondary);
      if (!ui.server_status_banner.empty()) {
        DrawText(font_small_, ui.server_status_banner, mx + 8, note_y + 92, kGoldSoft, 255, mw - 16);
      }
    } else {
      int r = 0;
      draw_row(r++, snap.host.token_revoked ? "Re-Enroll This Console" : "Re-Enroll / Change Server",
               snap.host.token_revoked ? "Token Revoked" : "Enter URL",
               snap.host.token_revoked ? kRed : kGoldSoft);
      if (cfg.scope_streaming && !snap.host.streaming_forbidden && !cfg.servers.empty()) {
        draw_row(r++, "Auto-Pair Streaming Hosts",
                 std::to_string(cfg.servers.size()) + (cfg.servers.size() == 1 ? " host" : " hosts"),
                 kSkySoft);
      }
      draw_row(r++, "Leave Server", "Revoke & Sign Out", kRed);

      int info_y = y + r * (rh + gap) + 10;
      std::string scopes_s = (cfg.scope_retro && cfg.scope_streaming && !snap.host.streaming_forbidden)
                                 ? "Retro Store + Streaming"
                                 : (cfg.scope_retro ? "Retro Store Only" : "PC Streaming");
      std::string line1 = (cfg.enrolled_device_name.empty() ? ShortDeviceTag(device) : cfg.enrolled_device_name) +
                          "  •  " + srv_url + "  •  " + scopes_s;
      if (info_y + 20 <= bot_y) {
        DrawText(font_small_, line1, mx + 8, info_y, kTextDim, 255, mw - 16);
      }
      if (!ui.server_status_banner.empty() && info_y + 44 <= bot_y) {
        DrawText(font_small_, ui.server_status_banner, mx + 8, info_y + 24, kGoldSoft, 255, mw - 16);
      }
    }
  } else if (ui.settings_view == SettingsView::Streaming) {
    std::string mode_val = "<  " + StreamingTabModeLabel(cfg.streaming_tab_mode) + "  >";
    draw_row(0, "Streaming Tab", mode_val, kGoldSoft);

    int note_y = y + (rh + gap) + 12;
    if (cfg.streaming_tab_mode != StreamingTabMode::AlwaysHide) {
      int kbps = device.presets.empty() ? 12000 : device.presets[0].bitrate_kbps;
      for (const auto& p : device.presets) {
        if (p.name == cfg.quality_preset) kbps = p.bitrate_kbps;
      }
      std::string q_val = "<  " + cfg.quality_preset + " (" + std::to_string(kbps / 1000) +
                          " Mbps • " + std::to_string(cfg.target_fps) + " FPS)  >";
      draw_row(1, "Quality Preset", q_val, kGoldSoft);
      draw_row(2, "4s Launch Menu Tip", cfg.show_launch_osd ? "ON" : "OFF",
               cfg.show_launch_osd ? kGreen : kTextSecondary);
      draw_row(3, "Performance HUD", cfg.show_stats_hud ? "ON" : "OFF",
               cfg.show_stats_hud ? kGreen : kTextSecondary);
      note_y = y + 4 * (rh + gap) + 8;
    }

    std::string mode_hint;
    if (cfg.streaming_tab_mode == StreamingTabMode::Auto) {
      mode_hint = "Auto: shows the Streaming tab only when Wi-Fi is connected and streaming servers are configured.";
    } else if (cfg.streaming_tab_mode == StreamingTabMode::AlwaysShow) {
      mode_hint = "Always Show: keeps the Streaming tab visible at all times, even while offline.";
    } else {
      mode_hint = "Always Hide: pure offline retro mode — hides the Streaming tab and turns off background server sync.";
    }
    if (note_y + 36 <= bot_y) {
      DrawWrappedText(font_small_, mode_hint, mx + 8, note_y, mw - 16, 20, 2, kTextDim);
    }
  } else if (ui.settings_view == SettingsView::DisplayAudio) {
    draw_row(0, "Brightness", std::to_string(ui.brightness_pct) + "%", kGoldSoft,
             true, ui.brightness_pct / 100.0f);
    draw_row(1, "Volume", std::to_string(ui.volume_pct) + "%", kGoldSoft,
             true, ui.volume_pct / 100.0f);
  } else if (ui.settings_view == SettingsView::RetroLib) {
    std::string cnt = ui.retro_scanning
                          ? "Scanning..."
                          : (std::to_string(retro.TotalSystemCount()) + " systems • " +
                             std::to_string(retro.TotalGameCount()) + " games");
    std::string free_lbl = ui.storage.valid ? (FormatBytes(ui.storage.free_bytes) + " free") : "Manage ROMs";
    draw_row(0, "Rescan Retro Library", cnt, kGoldSoft);
    draw_row(1, "Manage Storage", free_lbl, kSkySoft);
    int r_idx = 2;
    if (ui.storage.dual_card) {
      std::string st_mode = "<  " + DownloadStorageModeLabel(cfg.download_storage_mode) + "  >";
      draw_row(r_idx++, "Download Storage", st_mode, kSkySoft);
    }
    draw_row(r_idx++, "Video Previews", cfg.retro_video_previews ? "ON" : "OFF",
             cfg.retro_video_previews ? kGreen : kTextSecondary);
    draw_row(r_idx++, "Preview Audio", cfg.retro_video_muted ? "Muted" : "Low Volume",
             cfg.retro_video_muted ? kTextSecondary : kGreen);

    if (ui.storage.dual_card) {
      int note_y = y + r_idx * (rh + gap) + 4;
      std::string st_hint;
      if (cfg.download_storage_mode == DownloadStorageMode::Auto) {
        st_hint = "Auto: downloads to External TF2 first, and spills automatically to Internal TF1 if TF2 is full.";
      } else if (cfg.download_storage_mode == DownloadStorageMode::ExternalTf2) {
        st_hint = "External (TF2): saves downloads strictly to the TF2 games card (/storage/roms).";
      } else {
        st_hint = "Internal (TF1): saves downloads strictly to internal boot-card storage (/storage/games-internal/roms).";
      }
      if (note_y + 20 <= bot_y) {
        DrawWrappedText(font_small_, st_hint, mx + 8, note_y, mw - 16, 19, 2, kTextDim);
      }
    }
  } else if (ui.settings_view == SettingsView::System) {
    draw_row(0, "Sleep Console", "Suspend to RAM", kTextSecondary);
    draw_row(1, "Reboot Console", "Restart ROCKNIX", kTextSecondary);
    draw_row(2, "Power Off", "Shut down safely", kRed);
    int info_y = y + 3 * (rh + gap) + 8;
    std::string info = device.display_name + "  •  " +
                       std::to_string(width_) + "x" + std::to_string(height_) +
                       (snap.wifi.ip_addr.empty() ? "" : ("  •  IP " + snap.wifi.ip_addr));
    DrawText(font_small_, info, width_ / 2, info_y, kTextDim, 255, mw, true);
  }
}

void UiRenderer::RenderSettingsTab(const SystemSnapshot& snap, const RetroLibrary& retro,
                                   const DeviceProfile& device, const AppConfig& cfg,
                                   const UiState& ui) {
  if (ui.settings_view == SettingsView::Menu) {
    RenderSettingsMenu(snap, retro, device, cfg, ui);
  } else if (ui.settings_view == SettingsView::Wifi) {
    RenderWifiTab(snap, device, ui);
  } else if (ui.settings_view == SettingsView::ManageStorage) {
    RenderManageStoragePage(retro, cfg, ui);
  } else {
    RenderSettingsSubpage(snap, retro, device, cfg, ui);
  }
}

void UiRenderer::RenderHelpTab(const SystemSnapshot& snap, const DeviceProfile& device,
                               const AppConfig& cfg, const UiState& ui) {
  (void)ui;
  bool wide = (mode_ == LayoutMode::Wide16x9);
  bool streaming_visible = IsStreamingTabVisible(cfg, snap);
  int top_y = (wide ? 60 : 54) + 16;
  int bot_y = height_ - (wide ? 46 : 44) - 16;
  int cw = std::min(width_ - (wide ? 88 : 36), wide ? 860 : 600);
  int ch = bot_y - top_y;
  int cx = (width_ - cw) / 2;
  int cy = top_y;

  gfx_.DrawGlowBox(cx, cy, cw, ch, 16.0f, 12, kGold, 45);
  gfx_.DrawRoundedBox(cx, cy, cw, ch, 16.0f, kBgModal, 255, 2.0f, kGold, 240);

  int x = cx + 22;
  int y = cy + 16;
  DrawText(font_title_, "CONTROLS & HELP", x, y, kTextWhite);

  std::string dev_tag = ShortDeviceTag(device);
  if (!snap.wifi.ip_addr.empty()) {
    dev_tag += "  •  " + snap.wifi.ip_addr;
  } else if (!streaming_visible) {
    dev_tag += "  •  Offline Mode";
  }
  int dw = MeasureTextWidth(font_bold_, dev_tag) + 26;
  gfx_.DrawRoundedBox(cx + cw - 22 - dw, y + 1, dw, 30, 15.0f,
                      kAmberPillBg, 255, 1.4f, kGoldBorderDim, 255);
  DrawText(font_bold_, dev_tag, cx + cw - 22 - dw / 2,
           y + 1 + (30 - TTF_FontHeight(font_bold_)) / 2, kGoldSoft, 255, 0, true);

  y += 40;
  DrawHairline(x, y, cx + cw - 22, kGoldBorderDim, 140);
  y += 14;

  struct HelpRow {
    std::vector<std::pair<std::string, bool>> keys;  // (label, is_primary_gold)
    std::string desc;
  };
  std::string hk = device.has_f_button ? "F" : "SELECT";
  std::vector<HelpRow> rows;
  if (streaming_visible) {
    if (device.has_f_button) {
      rows.push_back({{{"F", true}}, "Open Game Menu (while streaming)"});
    } else {
      rows.push_back({{{"HOLD", true}, {"SEL+START", false}}, "Open Game Menu (while streaming)"});
    }
    rows.push_back({{{"SELECT", !device.has_f_button}, {"START", false}}, "Quit Retro game & return here"});
    rows.push_back({{{hk, true}, {"R1 / L1", false}}, "Quick Save / Load State in Retro"});
    rows.push_back({{{"POWER", true}, {"Tap", false}}, "Sleep console (resumes stream <5m)"});
    rows.push_back({{{"POWER", true}, {"Hold", false}}, "Power Off console"});
  } else {
    rows.push_back({{{"SELECT", true}, {"START", false}}, "Quit Retro game & return here"});
    rows.push_back({{{hk, true}, {"R1 / L1", false}}, "Quick Save / Load State in Retro"});
    rows.push_back({{{"START", true}, {"X", false}}, "Game Info  /  Mute Video Preview"});
    rows.push_back({{{"POWER", true}, {"Tap", false}}, "Sleep console (instant resume)"});
    rows.push_back({{{"POWER", true}, {"Hold", false}}, "Power Off console"});
  }

  int row_w = cw - 44;
  int row_gap = 10;
  int avail_h = (cy + ch - 18) - y;
  int rh = (avail_h - row_gap * (static_cast<int>(rows.size()) - 1)) / static_cast<int>(rows.size());
  int desc_x = x + (wide ? 226 : 186);

  for (size_t i = 0; i < rows.size(); ++i) {
    int ry = y + static_cast<int>(i) * (rh + row_gap);
    int rcy = ry + rh / 2;
    gfx_.DrawRoundedBox(x, ry, row_w, rh, 10.0f, kBgSurface, 255, 1.0f, kHairline, 220);

    int kx = x + 14;
    for (const auto& k : rows[i].keys) {
      if (k.second) {
        kx += DrawKeycapGlyph(kx, rcy, k.first, 26, kGold, 255, kGold, kTextDark, font_badge_) + 8;
      } else {
        kx += DrawKeycapGlyph(kx, rcy, k.first, 26, kAmberPillBg, 255, kGoldBorderDim, kGoldSoft, font_badge_) + 8;
      }
    }
    TTF_Font* df = wide ? font_h2_ : font_bold_;
    DrawText(df, rows[i].desc, desc_x, rcy - TTF_FontHeight(df) / 2, kTextWhite,
             255, (x + row_w - 14) - desc_x);
  }
}

void UiRenderer::RenderGameMenuModal(const SystemSnapshot& snap, const DeviceProfile& device,
                                     const AppConfig& cfg, const UiState& ui) {
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int kbps = device.presets.empty() ? 15000 : device.presets[0].bitrate_kbps;
  for (const auto& p : device.presets) {
    if (p.name == cfg.quality_preset) kbps = p.bitrate_kbps;
  }
  std::string q_val = cfg.quality_preset + " (" + std::to_string(kbps / 1000) + " Mbps)";

  if (wide) {
    // Wide 16:9 Right-Side Drawer (matches wide-game-menu.jpg!)
    // Dimmed left game viewport + live stats pill top-left
    int drawer_w = 396;
    int dx = width_ - drawer_w;

    std::string hud = ToUpperAscii(cfg.app_title.empty() ? "KK GAME BOX" : cfg.app_title) +
                      "  •  " + std::to_string(ui.live_fps) + " FPS  •  " +
                      std::to_string(ui.live_ms) + " ms";
    int hw = MeasureTextWidth(font_small_, hud) + 28;
    gfx_.DrawRoundedBox(22, 22, hw, 32, 10.0f, 0x0B0F17, 210, 1.2f, kBorderMuted, 220);
    DrawText(font_small_, hud, 36, 22 + (32 - TTF_FontHeight(font_small_)) / 2, kTextWhite);

    // Drawer panel + vertical gold accent line
    gfx_.DrawRoundedBox(dx, 0, drawer_w, height_, 0.0f, 0x0E131C, 248);
    SDL_SetRenderDrawColor(ren_, 245, 166, 35, 255);
    SDL_Rect gold_bar{dx - 2, 0, 2, height_};
    SDL_RenderFillRect(ren_, &gold_bar);

    bool tight = (height_ <= 500);
    int x = dx + 26;
    int rw = drawer_w - 52;
    int y = tight ? 16 : 24;
    if (!brand_icon_path_.empty()) {
      gfx_.DrawIconImage(brand_icon_path_, x, y - 2, 26, 26, 255);
    }
    DrawText(font_title_, "GAME MENU", x + 36, y - 2, kTextWhite);
    y += tight ? 36 : 44;
    DrawHairline(dx, y, width_, kHairline, 255);
    y += tight ? 12 : 18;

    std::string resume_lbl = ui.game_menu_quality_dirty ? "Apply & Resume" : "Resume Game";
    auto draw_row_bg = [&](int idx, int ry, int rh) {
      if (ui.game_menu_focus == idx) {
        gfx_.DrawRoundedBox(x, ry, rw, rh, 10.0f, kBgSurfaceWarm, 255, 1.8f, kGold, 255);
      }
    };

    // 0: Resume / Apply & Resume
    {
      int rh = tight ? 40 : 44;
      draw_row_bg(0, y, rh);
      gfx_.DrawPlayIcon(x + 22, y + rh / 2, 15, kTextWhite);
      DrawText(font_h2_, resume_lbl, x + 44, y + (rh - TTF_FontHeight(font_h2_)) / 2, kTextWhite);
      y += rh + (tight ? 6 : 8);
    }

    // 1: Quit Game
    {
      int rh = tight ? 38 : 40;
      draw_row_bg(1, y, rh);
      gfx_.DrawStopIcon(x + 22, y + rh / 2, 14, kTextSecondary);
      DrawText(font_h2_, "Quit Game", x + 44, y + (rh - TTF_FontHeight(font_h2_)) / 2, kTextWhite);
      y += rh + (tight ? 10 : 14);
    }

    DrawHairline(x, y, x + rw, kHairline, 255);
    y += tight ? 12 : 18;

    // 2: Stream Quality
    {
      int rh = tight ? 36 : 38;
      draw_row_bg(2, y, rh);
      DrawText(font_body_, "Stream Quality", x + 10, y + (rh - TTF_FontHeight(font_body_)) / 2, kTextWhite);
      std::string val = "<  " + q_val + "  >";
      int vw = MeasureTextWidth(font_bold_, val);
      DrawText(font_bold_, val, x + rw - vw - 8, y + (rh - TTF_FontHeight(font_bold_)) / 2, kGoldSoft);
      y += rh + (tight ? 4 : 6);
    }

    // 3: Brightness slider
    {
      int rh = tight ? 36 : 38;
      draw_row_bg(3, y, rh);
      DrawText(font_body_, "Brightness", x + 10, y + (rh - TTF_FontHeight(font_body_)) / 2, kTextWhite);
      gfx_.DrawSlider(x + rw - 160, y + rh / 2, 150, ui.brightness_pct / 100.0f, kGold);
      y += rh + (tight ? 4 : 6);
    }

    // 4: Volume slider
    {
      int rh = tight ? 36 : 38;
      draw_row_bg(4, y, rh);
      DrawText(font_body_, "Volume", x + 10, y + (rh - TTF_FontHeight(font_body_)) / 2, kTextWhite);
      gfx_.DrawSlider(x + rw - 160, y + rh / 2, 150, ui.volume_pct / 100.0f, kGold);
      y += rh + (tight ? 10 : 14);
    }

    DrawHairline(x, y, x + rw, kHairline, 255);
    y += tight ? 10 : 14;

    // Wi-Fi / 5: Sleep / 6: Power Off
    {
      int prh = tight ? 34 : 36;
      gfx_.DrawWifiIcon(x + 12, y + 6, 18, snap.wifi.signal_pct, snap.wifi.connected, kTextSecondary);
      DrawText(font_body_, "Wi-Fi: " + (snap.wifi.ssid.empty() ? "Disconnected" : snap.wifi.ssid),
               x + 40, y + 4, kTextSecondary, 255, rw - 44);
      y += tight ? 34 : 36;
      draw_row_bg(5, y, prh);
      DrawText(font_body_, "Sleep Console", x + 40, y + (prh - TTF_FontHeight(font_body_)) / 2, kTextWhite);
      y += prh + 2;
      draw_row_bg(6, y, prh);
      DrawText(font_body_, "Power Off", x + 40, y + (prh - TTF_FontHeight(font_body_)) / 2, kTextWhite);
    }

    // Drawer footer
    int fy = height_ - 44;
    DrawHairline(dx, fy, width_, kHairline, 255);
    int fcy = fy + 22;
    int fx = x;
    fx += DrawCircleGlyph(fx, fcy, "A", kTextSecondary, kTextWhite, 10) + 8;
    DrawText(font_small_, "Select", fx, fcy - TTF_FontHeight(font_small_) / 2, kTextSecondary);
    fx += MeasureTextWidth(font_small_, "Select") + 24;
    fx += DrawCircleGlyph(fx, fcy, "B", kTextSecondary, kTextWhite, 10) + 8;
    DrawText(font_small_, "Back to Game", fx, fcy - TTF_FontHeight(font_small_) / 2, kTextSecondary);
  } else {
    // Compact 4:3 Centered Modal (matches compact-game-menu.jpg!)
    int mw = 524;
    int mh = 356;
    int mx = (width_ - mw) / 2;
    int my = (height_ - 44 - mh) / 2 + 6;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kGold, 60);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.2f, kGold, 255);

    int x = mx + 24;
    int rw = mw - 48;
    int y = my + 20;
    DrawText(font_title_, "GAME MENU", x, y, kTextWhite);

    std::string tag = ui.modal_game.title + "  •  " + ui.modal_game.server_label;
    int tw = std::min(210, MeasureTextWidth(font_badge_, tag) + 22);
    gfx_.DrawRoundedBox(mx + mw - 24 - tw, y + 1, tw, 28, 14.0f,
                        kAmberPillBg, 255, 1.3f, kGoldBorderDim, 255);
    DrawText(font_badge_, tag, mx + mw - 24 - tw / 2,
             y + 1 + (28 - TTF_FontHeight(font_badge_)) / 2, kGoldSoft, 255, tw - 16, true);

    y += 46;
    int rh = 44;
    int rg = 10;

    // Compact rows: 0=Resume, 1=Quit, 2=Quality, 3=Brightness, 4=Sleep, 5=Power Off
    std::string resume_lbl = ui.game_menu_quality_dirty ? "Apply & Resume" : "Resume Game";
    auto draw_c_bg = [&](int idx, int ry) {
      bool sel = (ui.game_menu_focus == idx);
      gfx_.DrawRoundedBox(x, ry, rw, rh, 10.0f,
                          sel ? kGold : kBgSurface, 255);
    };

    // 0: Resume Game
    draw_c_bg(0, y);
    gfx_.DrawPlayIcon(x + 24, y + rh / 2, 15, ui.game_menu_focus == 0 ? kTextDark : kTextWhite);
    DrawText(font_h2_, resume_lbl, x + 46, y + (rh - TTF_FontHeight(font_h2_)) / 2,
             ui.game_menu_focus == 0 ? kTextDark : kTextWhite);
    y += rh + rg;

    // 1: Quit Game
    draw_c_bg(1, y);
    gfx_.DrawStopIcon(x + 24, y + rh / 2, 14, ui.game_menu_focus == 1 ? kTextDark : kTextWhite);
    DrawText(font_h2_, "Quit Game", x + 46, y + (rh - TTF_FontHeight(font_h2_)) / 2,
             ui.game_menu_focus == 1 ? kTextDark : kTextWhite);
    y += rh + rg;

    // 2: Quality + Bitrate/FPS
    draw_c_bg(2, y);
    DrawText(font_h2_, "Quality:", x + 18, y + (rh - TTF_FontHeight(font_h2_)) / 2,
             ui.game_menu_focus == 2 ? kTextDark : kTextWhite);
    std::string qstr = "<  " + q_val + "  >";
    int qw = MeasureTextWidth(font_bold_, qstr);
    DrawText(font_bold_, qstr, x + rw - 18 - qw, y + (rh - TTF_FontHeight(font_bold_)) / 2,
             ui.game_menu_focus == 2 ? kTextDark : kGoldSoft);
    y += rh + rg;

    // 3: Brightness / Volume slider
    draw_c_bg(3, y);
    DrawText(font_h2_, "Brightness / Vol", x + 18, y + (rh - TTF_FontHeight(font_h2_)) / 2,
             ui.game_menu_focus == 3 ? kTextDark : kTextWhite);
    gfx_.DrawSlider(x + rw - 178, y + rh / 2, 160, ui.brightness_pct / 100.0f,
                    ui.game_menu_focus == 3 ? kTextDark : kGold);
    y += rh + rg;

    // 4/5: Sleep Console | Power Off split row
    int hw2 = (rw - 10) / 2;
    bool s4 = (ui.game_menu_focus == 4);
    bool s5 = (ui.game_menu_focus == 5);
    gfx_.DrawRoundedBox(x, y, hw2, rh, 10.0f, s4 ? kGold : kBgSurface, 255);
    DrawText(font_bold_, "Sleep Console", x + hw2 / 2, y + (rh - TTF_FontHeight(font_bold_)) / 2,
             s4 ? kTextDark : kTextWhite, 255, 0, true);
    gfx_.DrawRoundedBox(x + hw2 + 10, y, hw2, rh, 10.0f, s5 ? kGold : kBgSurface, 255);
    DrawText(font_bold_, "Power Off", x + hw2 + 10 + hw2 / 2, y + (rh - TTF_FontHeight(font_bold_)) / 2,
             s5 ? kTextDark : kTextWhite, 255, 0, true);
  }
}

void UiRenderer::RenderWelcomeBackModal(const UiState& ui) {
  // Styled 1:1 after approved resume-modal.jpg!
  bool wide = (mode_ == LayoutMode::Wide16x9);
  int mw = std::min(width_ - 56, wide ? 560 : 520);
  int mh = 336;
  int mx = (width_ - mw) / 2;
  int my = (height_ - (wide ? 46 : 44) - mh) / 2;

  gfx_.DrawGlowBox(mx, my, mw, mh, 18.0f, 16, kGold, 50);
  gfx_.DrawRoundedBox(mx, my, mw, mh, 18.0f, kBgModal, 255, 1.8f, kGoldBorderDim, 240);

  int x = mx + 28;
  int y = my + 24;

  // Game cover thumbnail
  int tw = 66, th = 92;
  if (!gfx_.DrawRoundedImage(ui.modal_game.cover_path, x, y, tw, th, 9.0f, 1.0f)) {
    RenderFallbackCover(x, y, tw, th, 9.0f, ui.modal_game, 1.0f);
  }
  gfx_.DrawRoundedBox(x, y, tw, th, 9.0f, 0x000000, 0, 1.2f, kBorderMuted, 220);

  // Header & countdown (or live Reconnecting Wi-Fi status)
  int tx = x + tw + 20;
  DrawText(font_hero_, "Welcome Back", tx, y + 10, kTextWhite);
  if (!ui.modal_status_line.empty()) {
    DrawWrappedText(font_bold_, ui.modal_status_line, tx, y + 50,
                    mw - (tx - mx) - 24, 21, 2, kGoldSoft);
  } else {
    int mins = ui.resume_remaining_secs / 60;
    int secs = ui.resume_remaining_secs % 60;
    char rem[32];
    std::snprintf(rem, sizeof(rem), "%d:%02d remaining", mins, secs);
    std::string sub = ui.modal_game.title + " is still paused on the server  •  " + rem;
    DrawWrappedText(font_body_, sub, tx, y + 50, mw - (tx - mx) - 24, 21, 2, kTextSecondary);
  }

  // 3 stacked full-width action buttons
  int bw = mw - 56;
  int bh = 48;
  int bgap = 12;
  int by = y + th + 24;

  // 0: Resume <Game>
  bool wb0 = (ui.modal_focus == 0);
  gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, wb0 ? kGold : kBgSurface, 255,
                      wb0 ? 0.0f : 1.5f, kBorderMuted, 220);
  std::string r_lbl = "Resume " + ui.modal_game.title;
  int rw = MeasureTextWidth(font_h2_, r_lbl);
  int rcx = width_ / 2 - (16 + 10 + rw) / 2;
  gfx_.DrawPlayIcon(rcx + 7, by + bh / 2, 15, wb0 ? kTextDark : kTextWhite);
  DrawText(font_h2_, r_lbl, rcx + 24, by + (bh - TTF_FontHeight(font_h2_)) / 2,
           wb0 ? kTextDark : kTextWhite);
  by += bh + bgap;

  // 1: Quit Game & Return to Library
  bool wb1 = (ui.modal_focus == 1);
  gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, wb1 ? kGold : kBgSurface, 255,
                      wb1 ? 0.0f : 1.8f, kTextWhite, 225);
  std::string q_lbl = "Quit Game & Return to Library";
  int qw = MeasureTextWidth(font_bold_, q_lbl);
  int qcx = width_ / 2 - (14 + 10 + qw) / 2;
  gfx_.DrawStopIcon(qcx + 6, by + bh / 2, 14, wb1 ? kTextDark : kTextWhite);
  DrawText(font_bold_, q_lbl, qcx + 22, by + (bh - TTF_FontHeight(font_bold_)) / 2,
           wb1 ? kTextDark : kTextWhite);
  by += bh + bgap;

  // 2: Library (Keep Running)
  bool wb2 = (ui.modal_focus == 2);
  gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, wb2 ? kGold : kBgCanvas, wb2 ? 255 : 180,
                      wb2 ? 0.0f : 1.2f, kBorderMuted, 210);
  DrawText(font_bold_, "Library (Keep Running)", width_ / 2,
           by + (bh - TTF_FontHeight(font_bold_)) / 2,
           wb2 ? kTextDark : kTextSecondary, 255, 0, true);
}

void UiRenderer::RenderModal(const SystemSnapshot& snap, const RetroLibrary& retro,
                             const DownloadSnapshot& downloads, const DeviceProfile& device,
                             const AppConfig& cfg, const UiState& ui) {
  if (ui.modal == ModalType::None) return;

  // Deep cinema backdrop dim
  SDL_SetRenderDrawColor(ren_, 4, 6, 10, ui.modal == ModalType::GameMenu ? 175 : 205);
  SDL_Rect full{0, 0, width_, height_};
  SDL_RenderFillRect(ren_, &full);

  if (ui.modal == ModalType::GameMenu) {
    RenderGameMenuModal(snap, device, cfg, ui);
    return;
  }
  if (ui.modal == ModalType::WelcomeBack) {
    RenderWelcomeBackModal(ui);
    return;
  }
  if (ui.modal == ModalType::RetroInfo) {
    RenderRetroInfoModal(retro, downloads, cfg, ui);
    return;
  }
  if (ui.modal == ModalType::StoreSearch) {
    RenderStoreSearchModal(ui);
    return;
  }
  if (ui.modal == ModalType::EnrollUrl) {
    RenderEnrollUrlModal(ui);
    return;
  }
  if (ui.modal == ModalType::EnrollCode) {
    RenderEnrollCodeModal(ui);
    return;
  }

  bool wide = (mode_ == LayoutMode::Wide16x9);

  if (ui.modal == ModalType::LeaveServerConfirm) {
    int mw = std::min(width_ - 56, 520);
    int mh = 250;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kRed, 60);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kRed, 255);

    int pw = MeasureTextWidth(font_badge_, "LEAVE SERVER") + 24;
    gfx_.DrawRoundedBox(width_ / 2 - pw / 2, my + 22, pw, 24, 12.0f, kRedPillBg, 255, 1.2f, kRed, 255);
    DrawText(font_badge_, "LEAVE SERVER", width_ / 2, my + 22 + (24 - TTF_FontHeight(font_badge_)) / 2,
             kRed, 255, 0, true);

    DrawText(font_title_, "Disconnect From Server?", width_ / 2, my + 60,
             kTextWhite, 255, mw - 40, true);
    DrawWrappedText(font_body_,
                    "Revokes this handheld's access token on the server and clears online server "
                    "settings. Your local Retro games and save files will stay completely untouched.",
                    mx + 32, my + 98, mw - 64, 23, 3, kTextSecondary, 255, true);

    int bw = (mw - 76) / 2;
    int bh = 42;
    int by = my + mh - 62;
    bool f0 = (ui.modal_focus == 0);
    bool f1 = (ui.modal_focus == 1);

    gfx_.DrawRoundedBox(mx + 28, by, bw, bh, 10.0f, f0 ? kGold : kBgSurface, 255,
                        f0 ? 0.0f : 1.3f, kBorderMuted, 220);
    DrawText(font_bold_, "Cancel", mx + 28 + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             f0 ? kTextDark : kTextWhite, 255, bw - 12, true);

    int dx = mx + 28 + bw + 20;
    if (f1) gfx_.DrawGlowBox(dx, by, bw, bh, 10.0f, 6, kRed, 75);
    gfx_.DrawRoundedBox(dx, by, bw, bh, 10.0f, f1 ? kRed : kBgSurface, 255,
                        f1 ? 0.0f : 1.3f, kRed, 220);
    DrawText(font_bold_, "Leave Server", dx + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             kTextWhite, 255, bw - 12, true);
    return;
  }

  if (ui.modal == ModalType::RetroDeleteConfirm) {
    int mw = std::min(width_ - 56, 520);
    int mh = 256;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kRed, 60);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kRed, 255);

    std::string card_tag = StorageCardTagForPath(ui.delete_target_game.rom_path, cfg);
    std::vector<std::string> siblings = retro.DuplicateSiblingPaths(ui.delete_target_game.rom_path);
    std::vector<std::string> other_tags;
    for (const auto& sp : siblings) {
      std::string t = StorageCardTagForPath(sp, cfg);
      if (!t.empty() && std::find(other_tags.begin(), other_tags.end(), t) == other_tags.end()) {
        other_tags.push_back(std::move(t));
      }
    }
    std::string other_lbl;
    for (size_t i = 0; i < other_tags.size(); ++i) {
      if (i > 0) other_lbl += "/";
      other_lbl += other_tags[i];
    }

    std::string badge = "FREE " + FormatBytes(ui.delete_target_game.size_bytes);
    if (!card_tag.empty()) badge += "  •  " + card_tag;
    int pw = MeasureTextWidth(font_badge_, badge) + 24;
    gfx_.DrawRoundedBox(width_ / 2 - pw / 2, my + 22, pw, 24, 12.0f, kRedPillBg, 255, 1.2f, kRed, 255);
    DrawText(font_badge_, badge, width_ / 2, my + 22 + (24 - TTF_FontHeight(font_badge_)) / 2,
             kRed, 255, 0, true);

    DrawText(font_title_, "Delete " + ui.delete_target_game.title + "?", width_ / 2, my + 60,
             kTextWhite, 255, mw - 40, true);

    std::string body_msg;
    if (!siblings.empty()) {
      std::string this_lbl = card_tag.empty() ? "this" : card_tag;
      std::string keep_lbl = other_lbl.empty() ? "The other card's copy" : ("Your " + other_lbl + " copy");
      body_msg = "Removes only the " + this_lbl + " copy (" +
                 FormatBytes(ui.delete_target_game.size_bytes) + ") to free up space. " +
                 keep_lbl + " and save files will remain untouched.";
    } else if (!card_tag.empty()) {
      body_msg = "Removes the ROM file (" + FormatBytes(ui.delete_target_game.size_bytes) +
                 ") from " + card_tag +
                 " to free up space. Your save files and savestates will be kept safely.";
    } else {
      body_msg = "Removes the ROM file (" + FormatBytes(ui.delete_target_game.size_bytes) +
                 ") from your SD card to free up space. Your save files and savestates will be kept safely.";
    }
    DrawWrappedText(font_body_, body_msg, mx + 32, my + 98, mw - 64, 23, 3, kTextSecondary, 255, true);

    int bw = (mw - 76) / 2;
    int bh = 42;
    int by = my + mh - 62;
    bool f0 = (ui.modal_focus == 0);  // Cancel (safe default)
    bool f1 = (ui.modal_focus == 1);  // Delete ROM

    gfx_.DrawRoundedBox(mx + 28, by, bw, bh, 10.0f, f0 ? kGold : kBgSurface, 255,
                        f0 ? 0.0f : 1.3f, kBorderMuted, 220);
    DrawText(font_bold_, "Cancel", mx + 28 + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             f0 ? kTextDark : kTextWhite, 255, bw - 12, true);

    int dx = mx + 28 + bw + 20;
    if (f1) gfx_.DrawGlowBox(dx, by, bw, bh, 10.0f, 6, kRed, 75);
    gfx_.DrawRoundedBox(dx, by, bw, bh, 10.0f, f1 ? kRed : kBgSurface, 255,
                        f1 ? 0.0f : 1.3f, kRed, 220);
    std::string del_btn = (!card_tag.empty() && !siblings.empty()) ? ("Delete " + card_tag) : "Delete ROM";
    DrawText(font_bold_, del_btn, dx + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             kTextWhite, 255, bw - 12, true);
    return;
  }

  if (ui.modal == ModalType::CancelAllDownloadsConfirm) {
    int mw = std::min(width_ - 56, 480);
    int mh = 224;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 14, kRed, 55);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kRed, 255);
    DrawText(font_title_, "Cancel All Downloads?", width_ / 2, my + 34, kTextWhite, 255, mw - 40, true);
    DrawWrappedText(font_body_,
                    "Stops the active download, removes any partial files, and clears all queued items.",
                    mx + 32, my + 78, mw - 64, 23, 3, kTextSecondary, 255, true);

    int bw = (mw - 76) / 2;
    int bh = 42;
    int by = my + mh - 62;
    bool f0 = (ui.modal_focus == 0);
    bool f1 = (ui.modal_focus == 1);
    gfx_.DrawRoundedBox(mx + 28, by, bw, bh, 10.0f, f0 ? kGold : kBgSurface, 255,
                        f0 ? 0.0f : 1.2f, kBorderMuted, 220);
    DrawText(font_bold_, "Keep Queue", mx + 28 + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             f0 ? kTextDark : kTextWhite, 255, bw - 12, true);
    int dx = mx + 28 + bw + 20;
    gfx_.DrawRoundedBox(dx, by, bw, bh, 10.0f, f1 ? kRed : kBgSurface, 255,
                        f1 ? 0.0f : 1.2f, kRed, 220);
    DrawText(font_bold_, "Cancel All", dx + bw / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             kTextWhite, 255, bw - 12, true);
    return;
  }

  if (ui.modal == ModalType::AdvancedModeConfirm) {
    int mw = std::min(width_ - 56, 520);
    int mh = 262;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 16, kGold, 60);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kGold, 255);

    int pw = MeasureTextWidth(font_badge_, "ADVANCED MODE") + 24;
    gfx_.DrawRoundedBox(width_ / 2 - pw / 2, my + 22, pw, 26, 13.0f,
                        kAmberPillBg, 255, 1.2f, kGoldBorderDim, 255);
    DrawText(font_badge_, "ADVANCED MODE", width_ / 2,
             my + 22 + (26 - TTF_FontHeight(font_badge_)) / 2, kGoldSoft, 255, 0, true);

    DrawText(font_title_, "Switch to EmulationStation?", width_ / 2, my + 62, kTextWhite, 255, mw - 40, true);
    DrawWrappedText(font_body_,
                    "Opens the full EmulationStation interface for scrapers, shaders, "
                    "and per-game core overrides. Exit EmulationStation anytime to return here.",
                    mx + 32, my + 102, mw - 64, 22, 3, kTextSecondary, 255, true);

    int bw = (mw - 76) / 2;
    int bh = 44;
    int by = my + mh - 64;
    bool f0 = (ui.modal_focus == 0);
    bool f1 = (ui.modal_focus == 1);

    gfx_.DrawRoundedBox(mx + 28, by, bw, bh, 10.0f, f0 ? kGold : kBgSurface, 255,
                        f0 ? 0.0f : 1.2f, kBorderMuted, 220);
    DrawText(font_bold_, "Open Advanced Mode", mx + 28 + bw / 2,
             by + (bh - TTF_FontHeight(font_bold_)) / 2, f0 ? kTextDark : kTextWhite, 255, bw - 12, true);

    gfx_.DrawRoundedBox(mx + 28 + bw + 20, by, bw, bh, 10.0f, f1 ? kGold : kBgSurface, 255,
                        f1 ? 0.0f : 1.2f, kBorderMuted, 220);
    DrawText(font_bold_, "Cancel", mx + 28 + bw + 20 + bw / 2,
             by + (bh - TTF_FontHeight(font_bold_)) / 2, f1 ? kTextDark : kTextWhite, 255, bw - 12, true);
    return;
  }

  if (ui.modal == ModalType::LaunchWake) {
    // Styled 1:1 after approved launch-wake.jpg!
    int mw = std::min(width_ - 64, wide ? 600 : 530);
    int mh = wide ? 344 : 332;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 18.0f, 18, kGold, 65);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 18.0f, kBgModal, 255, 2.5f, kGold, 255);

    // Centered: [Pirate Ship Icon] Starting <Game>
    std::string heading = "Starting " + ui.modal_game.title;
    int icon_sz = 38;
    int max_hw = mw - 96;
    int hw = std::min(max_hw, MeasureTextWidth(font_hero_, heading));
    int hx = width_ / 2 - (icon_sz + 14 + hw) / 2;
    int hy = my + 28;
    if (!brand_icon_path_.empty()) {
      gfx_.DrawIconImage(brand_icon_path_, hx, hy, icon_sz, icon_sz, 255);
    }
    DrawText(font_hero_, heading, hx + icon_sz + 14,
             hy + (icon_sz - TTF_FontHeight(font_hero_)) / 2, kTextWhite, 255, max_hw);

    // Centered warm-amber status pill
    int py = hy + 52;
    std::string host_lbl = cfg.host_label.empty() ? "Server" : cfg.host_label;
    std::string st = ui.modal_status_line.empty()
                         ? (ui.modal_game.server_label + "  •  Waking " + host_lbl + "...")
                         : ui.modal_status_line;
    int sw = std::min(mw - 60, MeasureTextWidth(font_bold_, st) + 36);
    gfx_.DrawRoundedBox(width_ / 2 - sw / 2, py, sw, 36, 18.0f,
                        ui.wake_failed ? 0x33161B : kAmberPillBg, 255, 1.5f,
                        ui.wake_failed ? kRed : kGoldBorderDim, 255);
    DrawText(font_bold_, st, width_ / 2, py + (36 - TTF_FontHeight(font_bold_)) / 2,
             ui.wake_failed ? kRed : kGoldSoft, 255, sw - 20, true);

    // Wide smooth progress bar
    int bar_y = py + 54;
    int bar_w = mw - 64;
    int bar_x = mx + 32;
    int bar_h = 12;
    gfx_.DrawRoundedBox(bar_x, bar_y, bar_w, bar_h, 6.0f, 0x222B3B, 255);
    float eta = static_cast<float>(std::max(15, cfg.wake_eta_secs));
    float frac = ui.wake_failed
                     ? 1.0f
                     : std::clamp(static_cast<float>(ui.wake_elapsed_secs) / eta, 0.10f, 0.96f);
    int fw = std::max(24, static_cast<int>(bar_w * frac));
    gfx_.DrawGradientBox(bar_x, bar_y, fw, bar_h, 6.0f, kGoldSoft, kAmberFill, 255);

    // Subtle hairline divider
    DrawHairline(mx + 32, bar_y + 30, mx + mw - 32, kHairline, 255);

    // Inner QUICK TIP card (exact match to launch-wake.jpg!)
    int tip_x = mx + 32;
    int tip_y = bar_y + 48;
    int tip_w = mw - 64;
    int tip_h = 114;
    gfx_.DrawRoundedBox(tip_x, tip_y, tip_w, tip_h, 12.0f,
                        kBgSurfaceWarm, 245, 1.3f, kGoldBorderDim, 210);
    DrawText(font_badge_, "QUICK TIP", width_ / 2, tip_y + 14, kGold, 255, 0, true);

    // Centered: Press [F] anytime for Game Menu
    std::string p_pre = device.has_f_button ? "Press" : "Hold";
    std::string p_key = device.has_f_button ? "F" : "SEL+START";
    std::string p_post = "anytime for Game Menu";
    int w_pre = MeasureTextWidth(font_h2_, p_pre);
    int w_key = std::max(34, MeasureTextWidth(font_h2_, p_key) + 18);
    int w_post = MeasureTextWidth(font_h2_, p_post);
    int row_cx = width_ / 2 - (w_pre + 10 + w_key + 10 + w_post) / 2;
    int row_cy = tip_y + 56;
    DrawText(font_h2_, p_pre, row_cx, row_cy - TTF_FontHeight(font_h2_) / 2, kTextWhite);
    row_cx += w_pre + 10;
    row_cx += DrawKeycapGlyph(row_cx, row_cy, p_key, 32, kBgModal, 255, kGold, kTextWhite, font_bold_) + 10;
    DrawText(font_h2_, p_post, row_cx, row_cy - TTF_FontHeight(font_h2_) / 2, kTextWhite);

    DrawText(font_small_, "(Resume  •  Quit  •  Quality  •  Sleep)",
             width_ / 2, tip_y + 84, kTextSecondary, 255, 0, true);
    return;
  }

  if (ui.modal == ModalType::InUseWarning) {
    int mw = std::min(width_ - 56, wide ? 560 : 520);
    int mh = 352;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawGlowBox(mx, my, mw, mh, 16.0f, 16, kGold, 55);
    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kGold, 240);

    int x = mx + 28;
    int y = my + 22;
    int pw = MeasureTextWidth(font_badge_, "SERVER IN USE") + 24;
    gfx_.DrawRoundedBox(x, y, pw, 26, 13.0f, kAmberFill, 255);
    DrawText(font_badge_, "SERVER IN USE", x + pw / 2,
             y + (26 - TTF_FontHeight(font_badge_)) / 2, kTextDark, 255, 0, true);

    y += 36;
    DrawText(font_hero_, ui.modal_game.title, x, y, kTextWhite, 255, mw - 56);
    y += 36;
    std::string active = ui.modal_active_app.empty() ? "another game" : ui.modal_active_app;
    std::string msg = ui.modal_game.server_label + " is currently running " + active +
                      ". Switch games, or join the active session.";
    DrawWrappedText(font_body_, msg, x, y, mw - 56, 22, 2, kTextSecondary);

    int bw = mw - 56;
    int bh = 46;
    int bgap = 10;
    int by = y + 54;

    // 0: Switch to <Picked Game> (stops active game & launches picked game!)
    bool f0 = (ui.modal_focus == 0);
    gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, f0 ? kGold : kBgSurface, 255,
                        f0 ? 0.0f : 1.5f, kBorderMuted, 220);
    std::string sw_lbl = "Switch to " + ui.modal_game.title;
    DrawText(font_h2_, sw_lbl, width_ / 2, by + (bh - TTF_FontHeight(font_h2_)) / 2,
             f0 ? kTextDark : kTextWhite, 255, bw - 24, true);
    by += bh + bgap;

    // 1: Join <Active App> (Vibepollo multi-player connect)
    bool f1 = (ui.modal_focus == 1);
    gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, f1 ? kAmberFill : kBgSurface, 255,
                        f1 ? 0.0f : 1.6f, kGold, 225);
    std::string jn_lbl = "Join " + active;
    DrawText(font_bold_, jn_lbl, width_ / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             f1 ? kTextDark : kGoldSoft, 255, bw - 24, true);
    by += bh + bgap;

    // 2: Cancel
    bool f2 = (ui.modal_focus == 2);
    gfx_.DrawRoundedBox(x, by, bw, bh, 11.0f, f2 ? kGold : kBgCanvas, f2 ? 255 : 180,
                        f2 ? 0.0f : 1.2f, kBorderMuted, 210);
    DrawText(font_bold_, "Cancel", width_ / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             f2 ? kTextDark : kTextSecondary, 255, 0, true);
    return;
  }

  if (ui.modal == ModalType::ErrorNotice) {
    int mw = std::min(width_ - 64, 500);
    int mh = 230;
    int mx = (width_ - mw) / 2;
    int my = (height_ - (wide ? 46 : 44) - mh) / 2;

    gfx_.DrawRoundedBox(mx, my, mw, mh, 16.0f, kBgModal, 255, 2.0f, kRed, 235);
    int x = mx + 28;
    int y = my + 24;
    DrawText(font_title_, ui.error_title, x, y, kTextWhite, 255, mw - 56);
    y += 40;
    DrawWrappedText(font_body_, ui.error_body, x, y, mw - 56, 23, 3, kTextSecondary);

    int bw = 180, bh = 44;
    int bx = width_ / 2 - bw / 2;
    int by = my + mh - 64;
    gfx_.DrawRoundedBox(bx, by, bw, bh, 11.0f, kGold, 255);
    DrawText(font_bold_, "OK", width_ / 2, by + (bh - TTF_FontHeight(font_bold_)) / 2,
             kTextDark, 255, 0, true);
  }
}

void UiRenderer::Render(const SystemSnapshot& snap,
                        const RetroLibrary& retro,
                        const DownloadSnapshot& downloads,
                        VideoPreviewPlayer* video_preview,
                        const DeviceProfile& device,
                        const AppConfig& cfg,
                        const UiState& ui) {
  SDL_SetRenderDrawColor(ren_,
                         static_cast<uint8_t>((kBgCanvas >> 16) & 0xFF),
                         static_cast<uint8_t>((kBgCanvas >> 8) & 0xFF),
                         static_cast<uint8_t>(kBgCanvas & 0xFF),
                         255);
  SDL_RenderClear(ren_);

  RenderTopBar(snap, downloads, cfg, ui);

  switch (ui.active_tab) {
    case Tab::Retro: RenderRetroTab(snap, retro, downloads, video_preview, device, cfg, ui); break;
    case Tab::Downloads: RenderDownloadsTab(downloads, ui); break;
    case Tab::Streaming: RenderStreamingTab(snap, device, cfg, ui); break;
    case Tab::Settings: RenderSettingsTab(snap, retro, device, cfg, ui); break;
    case Tab::Help: RenderHelpTab(snap, device, cfg, ui); break;
  }

  RenderModal(snap, retro, downloads, device, cfg, ui);
  RenderBottomBar(snap, retro, downloads, device, cfg, ui);

  SDL_RenderPresent(ren_);
}

bool UiRenderer::SaveScreenshotPng(const std::string& path) {
  SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, width_, height_, 32, SDL_PIXELFORMAT_ARGB8888);
  if (!surf) return false;
  bool ok = (SDL_RenderReadPixels(ren_, nullptr, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch) == 0);
  if (ok) {
    ok = (IMG_SavePNG(surf, path.c_str()) == 0);
  }
  SDL_FreeSurface(surf);
  return ok;
}

}  // namespace kk
