#include "retro_library.h"
#include "config.h"
#include "retro_runner.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <sys/stat.h>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace kk {

namespace {

std::string ToLowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// Resolves bind-mounted directories (e.g., single-SD ROCKNIX bind-mounting
// /storage/games-internal/roms onto /storage/roms) and hardlinks by (st_dev, st_ino).
std::string PathInodeKey(const fs::path& p) {
  struct stat st {};
  if (::stat(p.c_str(), &st) == 0) {
    return std::to_string(static_cast<unsigned long long>(st.st_dev)) + ":" +
           std::to_string(static_cast<unsigned long long>(st.st_ino));
  }
  std::error_code ec;
  fs::path canon = fs::weakly_canonical(p, ec);
  return canon.empty() ? p.lexically_normal().string() : canon.string();
}

std::string Trim(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string StripTrailingSlash(std::string p) {
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  return p;
}

int RootOrderForPath(const std::string& rom_path, const std::vector<std::string>& roots,
                     std::string* out_root_id) {
  int best_idx = INT_MAX;
  size_t best_len = 0;
  for (size_t i = 0; i < roots.size(); ++i) {
    const std::string& r = roots[i];
    if (r.empty()) continue;
    bool match = (rom_path == r) ||
                 (rom_path.size() > r.size() &&
                  rom_path.compare(0, r.size(), r) == 0 &&
                  rom_path[r.size()] == '/');
    if (match && r.size() > best_len) {
      best_len = r.size();
      best_idx = static_cast<int>(i);
    }
  }
  if (best_idx != INT_MAX) {
    if (out_root_id) *out_root_id = "r:" + std::to_string(best_idx);
    return best_idx;
  }
  if (out_root_id) {
    *out_root_id = "p:" + fs::path(rom_path).parent_path().parent_path().lexically_normal().string();
  }
  return INT_MAX;
}

// Strict filename/stem key (case-insensitive) for cross-root deduplication (e.g. TF2 vs TF1).
std::string CrossRootDedupKey(const std::string& rom_path) {
  fs::path p(rom_path);
  std::string stem = ToLowerAscii(p.stem().string());
  if (!stem.empty()) return stem;
  return ToLowerAscii(p.filename().string());
}

std::string XmlUnescape(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '&') {
      auto semi = in.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 10) {
        std::string ent = in.substr(i + 1, semi - i - 1);
        if (ent == "amp") { out.push_back('&'); i = semi; continue; }
        if (ent == "lt") { out.push_back('<'); i = semi; continue; }
        if (ent == "gt") { out.push_back('>'); i = semi; continue; }
        if (ent == "quot") { out.push_back('"'); i = semi; continue; }
        if (ent == "apos") { out.push_back('\''); i = semi; continue; }
        if (!ent.empty() && ent[0] == '#') {
          try {
            int code = (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                           ? std::stoi(ent.substr(2), nullptr, 16)
                           : std::stoi(ent.substr(1));
            if (code >= 32 && code < 127) {
              out.push_back(static_cast<char>(code));
              i = semi;
              continue;
            }
          } catch (...) {
          }
        }
      }
    }
    out.push_back(in[i]);
  }
  return out;
}

std::string ExtractXmlTag(const std::string& block, const char* tag) {
  std::string open = std::string("<") + tag + ">";
  std::string close = std::string("</") + tag + ">";
  auto p1 = block.find(open);
  if (p1 == std::string::npos) return "";
  p1 += open.size();
  auto p2 = block.find(close, p1);
  if (p2 == std::string::npos) return "";
  return Trim(XmlUnescape(block.substr(p1, p2 - p1)));
}

std::string CleanRomFilename(const std::string& stem) {
  std::string s = stem;
  // Strip trailing region/revision tags like " (USA)" or " [!]"
  for (;;) {
    size_t pos = s.find_last_of("([");
    if (pos == std::string::npos || pos == 0) break;
    char close = (s[pos] == '(') ? ')' : ']';
    if (s.back() == close) {
      s = Trim(s.substr(0, pos));
    } else {
      break;
    }
  }
  std::replace(s.begin(), s.end(), '_', ' ');
  return s.empty() ? stem : s;
}

std::string FriendlySystemName(const std::string& id, const std::string& fullname) {
  static const std::unordered_map<std::string, std::string> kMap = {
      {"snes", "SNES"},
      {"sfc", "Super Famicom"},
      {"nes", "NES"},
      {"famicom", "Famicom"},
      {"gb", "Game Boy"},
      {"gbc", "GBC"},
      {"gba", "GBA"},
      {"n64", "N64"},
      {"nds", "NDS"},
      {"psx", "PS1"},
      {"psp", "PSP"},
      {"pspminis", "PSP Minis"},
      {"genesis", "Genesis"},
      {"megadrive", "Mega Drive"},
      {"mastersystem", "Master System"},
      {"gamegear", "Game Gear"},
      {"segacd", "Sega CD"},
      {"sega32x", "Sega 32X"},
      {"saturn", "Saturn"},
      {"dreamcast", "Dreamcast"},
      {"fbneo", "FBNeo"},
      {"mame", "MAME"},
      {"neogeo", "Neo Geo"},
      {"ngpc", "Neo Geo Pocket"},
      {"pcengine", "PC Engine"},
      {"pcenginecd", "PC Engine CD"},
      {"tg16", "TurboGrafx-16"},
      {"atari2600", "Atari 2600"},
      {"atari5200", "Atari 5200"},
      {"atari7800", "Atari 7800"},
      {"atarilynx", "Atari Lynx"},
      {"wonderswan", "WonderSwan"},
      {"wonderswancolor", "WonderSwan Color"},
      {"pico-8", "PICO-8"},
      {"scummvm", "ScummVM"},
      {"dos", "DOS"},
      {"ports", "Ports"},
      {"openbor", "OpenBOR"},
      {"3do", "3DO"},
      {"colecovision", "ColecoVision"},
      {"intellivision", "Intellivision"},
      {"msx", "MSX"},
      {"msx2", "MSX2"},
      {"zxspectrum", "ZX Spectrum"},
      {"c64", "Commodore 64"},
      {"amiga", "Amiga"},
      {"virtualboy", "Virtual Boy"},
      {"naomi", "NAOMI"},
      {"atomiswave", "Atomiswave"},
  };
  auto it = kMap.find(id);
  if (it != kMap.end()) return it->second;
  if (!fullname.empty()) return fullname;
  return id;
}

uint32_t SystemAccentColor(const std::string& id) {
  static const uint32_t kPalette[] = {
      0xF5A623,  // gold
      0x38B6F0,  // sky
      0xE84A58,  // crimson
      0x4E80F5,  // cobalt
      0x2CC8DA,  // cyan
      0x38CC76,  // emerald
      0xEC7826,  // orange
      0xA855F7,  // violet
      0xE84A94,  // rose
  };
  uint32_t h = 2166136261u;
  for (unsigned char c : id) {
    h ^= c;
    h *= 16777619u;
  }
  return kPalette[h % (sizeof(kPalette) / sizeof(kPalette[0]))];
}

std::string ResolveRelativeMedia(const fs::path& sys_dir, const std::string& raw) {
  if (raw.empty()) return "";
  fs::path p(raw);
  if (p.is_relative()) p = sys_dir / p;
  std::error_code ec;
  if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
    return p.lexically_normal().string();
  }
  return "";
}

std::string ExtractYear(const std::string& releasedate) {
  if (releasedate.size() >= 4 &&
      std::isdigit(static_cast<unsigned char>(releasedate[0])) &&
      std::isdigit(static_cast<unsigned char>(releasedate[1])) &&
      std::isdigit(static_cast<unsigned char>(releasedate[2])) &&
      std::isdigit(static_cast<unsigned char>(releasedate[3]))) {
    return releasedate.substr(0, 4);
  }
  return "";
}

struct GamelistMeta {
  std::string name;
  std::string image;
  std::string thumbnail;
  std::string video;
  std::string desc;
  std::string year;
  std::string genre;
  std::string players;
};

void ParseGamelistXml(const fs::path& sys_dir,
                      std::unordered_map<std::string, GamelistMeta>* out_by_filename) {
  fs::path xml_path = sys_dir / "gamelist.xml";
  std::ifstream f(xml_path, std::ios::binary);
  if (!f) return;
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string xml = ss.str();

  size_t pos = 0;
  while (true) {
    auto g1 = xml.find("<game", pos);
    if (g1 == std::string::npos) break;
    auto gt = xml.find('>', g1);
    if (gt == std::string::npos) break;
    auto g2 = xml.find("</game>", gt);
    if (g2 == std::string::npos) break;
    std::string block = xml.substr(gt + 1, g2 - (gt + 1));
    pos = g2 + 7;

    std::string raw_path = ExtractXmlTag(block, "path");
    if (raw_path.empty()) continue;
    fs::path rp(raw_path);
    std::string fname = rp.filename().string();
    if (fname.empty()) continue;

    GamelistMeta m;
    m.name = ExtractXmlTag(block, "name");
    m.image = ExtractXmlTag(block, "image");
    m.thumbnail = ExtractXmlTag(block, "thumbnail");
    m.video = ExtractXmlTag(block, "video");
    m.desc = ExtractXmlTag(block, "desc");
    m.year = ExtractYear(ExtractXmlTag(block, "releasedate"));
    m.genre = ExtractXmlTag(block, "genre");
    m.players = ExtractXmlTag(block, "players");
    (*out_by_filename)[fname] = std::move(m);
  }
}

bool ShouldSkipSystemId(const std::string& id) {
  static const std::unordered_set<std::string> kSkip = {
      "moonlight", "tools", "setup", "shell", "mplayer", "music",
      "screenshots", "savestates", "themes", "bios", "windows", "imageviewer",
  };
  return kSkip.count(id) > 0;
}

bool IsDirectoryGameSystem(const std::string& id) {
  return id == "scummvm";
}

bool IsIgnoredGameSubdir(const std::string& low_name) {
  return low_name == "images" || low_name == "videos" || low_name == "media" ||
         low_name == "manuals" || low_name == ".discs";
}

// Purely visual hardware backdrop/logo fallback for unrendered sub-platforms.
// NEVER used for system identity matching or es_systems.cfg lookup!
std::string HardwareArtFallbackAlias(const std::string& id) {
  static const std::unordered_map<std::string, std::string> kAlias = {
      {"__recent__", "recent"},
      {"__favorites__", "favorites"},
      {"gbh", "gb"},
      {"gbch", "gbc"},
      {"gbah", "gba"},
      {"gbav", "gba"},
      {"snesh", "snes"},
      {"snesmsu1", "snes"},
      {"nesh", "nes"},
      {"genh", "megadrive"},
      {"genesis", "megadrive"},
      {"megadriveh", "megadrive"},
      {"ggh", "gamegear"},
      {"tg16", "pcengine"},
      {"tg16cd", "pcenginecd"},
      {"megacd", "segacd"},
      {"wiiware", "wii"},
      {"fbn", "fbneo"},
      {"arcade", "fbneo"},
      {"pc", "dos"},
      {"pc-8800", "pc88"},
      {"pc-9800", "pc98"},
      {"supergrafx", "sgfx"},
      {"tic80", "tic-80"},
      {"neocd", "neogeocd"},
      {"coleco", "colecovision"},
      {"odyssey", "odyssey2"},
      {"ndsiware", "nds"},
      {"gc", "gamecube"},
      {"lynx", "atarilynx"},
  };
  auto it = kAlias.find(id);
  return (it != kAlias.end()) ? it->second : id;
}

// Strict 1-to-1 Store <-> ROCKNIX system ID synonyms (same platform, different naming convention).
// Distinct platforms (e.g. psp vs pspminis, fbneo vs arcade, snes vs snesmsu1) MUST NOT be merged.
std::string CanonicalSystemSynonym(const std::string& id) {
  static const std::unordered_map<std::string, std::string> kSyn = {
      {"fbn", "fbneo"},
      {"pc-9800", "pc98"},
      {"pc-8800", "pc88"},
      {"tic80", "tic-80"},
      {"neogeocd", "neocd"},
      {"coleco", "colecovision"},
      {"odyssey", "odyssey2"},
      {"sgfx", "supergrafx"},
      {"dos", "pc"},
      {"genesis", "megadrive"},
      {"megacd", "segacd"},
      {"tg16", "pcengine"},
      {"tg16cd", "pcenginecd"},
  };
  auto it = kSyn.find(id);
  return (it != kSyn.end()) ? it->second : id;
}

std::string ResolveSystemArtPath(const std::string& id, const std::string& theme_id) {
  std::string alias = HardwareArtFallbackAlias(id);
  std::vector<std::string> names = {id, alias};
  if (!theme_id.empty()) names.push_back(theme_id);

  // Secondary hardware-family visual fallback (only used if bespoke <id>.jpg isn't present yet)
  static const std::unordered_map<std::string, std::string> kFamilyFallback = {
      {"pspminis", "psp"},
      {"wonderswan", "wonderswancolor"},
      {"ngp", "ngpc"},
      {"neocd", "neogeo"},
      {"neogeocd", "neogeo"},
      {"megadrive-japan", "megadrive"},
      {"n64dd", "n64"},
      {"satellaview", "sfc"},
      {"sufami", "sfc"},
      {"naomi", "cps3"},
      {"st-v", "cps3"},
      {"sg-1000", "mastersystem"},
      {"vic20", "c64"},
      {"pet", "c128"},
      {"msx", "amstradcpc"},
      {"msx2", "amstradcpc"},
      {"zxspectrum", "atarist"},
      {"zx81", "c16"},
      {"macintosh", "amiga"},
      {"pc88", "dos"},
      {"pc98", "dos"},
      {"x1", "dos"},
      {"x68000", "dos"},
      {"scummvm", "dos"},
      {"idtech", "doom"},
      {"zmachine", "dos"},
      {"intellivision", "atari2600"},
      {"odyssey2", "atari5200"},
      {"videopac", "atari5200"},
      {"scv", "atari7800"},
      {"vectrex", "colecovision"},
      {"pcfx", "pcenginecd"},
      {"gameandwatch", "gb"},
      {"megaduck", "gb"},
      {"supervision", "gb"},
      {"pokemini", "gbc"},
      {"gp32", "gba"},
      {"palm", "nds"},
      {"ios", "psp"},
      {"j2me", "nds"},
      {"wasm4", "pico-8"},
      {"vircon32", "tic-80"},
      {"uzebox", "nes"},
      {"ports", "recent"},
      {"moto", "bbcmicro"},
  };
  auto fit = kFamilyFallback.find(alias);
  if (fit != kFamilyFallback.end()) names.push_back(fit->second);

  for (const auto& n : names) {
    if (n.empty()) continue;
    for (const char* ext : {".jpg", ".png"}) {
      std::string p = FindAssetPath("systems/" + n + ext);
      if (!p.empty()) return p;
    }
  }
  return "";
}

std::string ResolveSystemLogoSvg(const std::string& id, const std::string& theme_id) {
  std::vector<std::string> logo_dirs;
  if (const char* env_dir = std::getenv("KK_RETRO_LOGOS_DIR"); env_dir && env_dir[0] != '\0') {
    logo_dirs.emplace_back(env_dir);
  }
  logo_dirs.push_back("/usr/share/themes/es-theme-art-book-next/_inc/systems/logos");
  logo_dirs.push_back("/storage/.config/emulationstation/themes/system-theme/_inc/systems/logos");
  logo_dirs.push_back("/usr/share/kk-game-box/assets/logos");
  logo_dirs.push_back("/storage/.config/kk-game-box/assets/logos");

  std::vector<std::string> cands;
  if (!theme_id.empty()) cands.push_back(theme_id);
  cands.push_back(id);
  std::string alias = HardwareArtFallbackAlias(id);
  if (alias != id) cands.push_back(alias);
  // Known ROCKNIX es-theme-art-book-next SVG filenames that differ from Store/folder IDs
  static const std::unordered_map<std::string, std::string> kSvgAlias = {
      {"pcenginecd", "pce-cd"},
      {"tic80", "tic-80"},
      {"tic-80", "tic80"},
      {"fbn", "fbneo"},
      {"fbneo", "fbn"},
      {"coleco", "colecovision"},
      {"odyssey", "odyssey2"},
      {"sgfx", "supergrafx"},
      {"dos", "pc"},
  };
  auto sait = kSvgAlias.find(id);
  if (sait != kSvgAlias.end()) cands.push_back(sait->second);
  if (id == "__recent__") cands.push_back("auto-lastplayed");
  if (id == "__favorites__") cands.push_back("auto-favorites");

  std::error_code ec;
  for (const auto& dir : logo_dirs) {
    for (const auto& c : cands) {
      if (c.empty()) continue;
      std::string full = dir + "/" + c + ".svg";
      if (fs::exists(full, ec)) return full;
    }
  }
  return "";
}

}  // namespace

void RetroLibrary::ParseEsSystemsCfg(const std::string& path,
                                     std::vector<SystemSpec>* out_specs) const {
  out_specs->clear();
  std::ifstream f(path, std::ios::binary);
  if (!f) return;
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string xml = ss.str();

  // Collect installed libretro cores once (only enforce core presence when libretro dir exists on OS)
  std::unordered_set<std::string> installed_cores;
  bool check_cores_on_disk = false;
  std::error_code ec;
  for (const char* cdir : {"/usr/lib/libretro", "/storage/.config/retroarch/cores"}) {
    if (fs::exists(cdir, ec) && fs::is_directory(cdir, ec)) {
      check_cores_on_disk = true;
      for (const auto& entry : fs::directory_iterator(cdir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string fn = ToLowerAscii(entry.path().filename().string());
        static const std::string kSuffix = "_libretro.so";
        if (fn.size() > kSuffix.size() &&
            fn.compare(fn.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) {
          installed_cores.insert(fn.substr(0, fn.size() - kSuffix.size()));
        }
      }
    }
  }

  size_t pos = 0;
  while (true) {
    auto s1 = xml.find("<system>", pos);
    if (s1 == std::string::npos) break;
    auto s2 = xml.find("</system>", s1);
    if (s2 == std::string::npos) break;
    std::string block = xml.substr(s1 + 8, s2 - (s1 + 8));
    pos = s2 + 9;

    SystemSpec spec;
    spec.id = ToLowerAscii(ExtractXmlTag(block, "name"));
    if (spec.id.empty() || ShouldSkipSystemId(spec.id)) continue;
    std::string raw_path = ExtractXmlTag(block, "path");
    while (!raw_path.empty() && raw_path.back() == '/') raw_path.pop_back();
    // Only derive rom_folder from <path> when it lives under a standard ROM root (e.g.
    // /storage/roms/coleco -> "coleco"); systems whose es_systems.cfg <path> points to a config
    // stub dir (e.g. /storage/.config/scummvm/games) store game folders under <rom_root>/<id>.
    if (raw_path.find("/roms/") != std::string::npos) {
      spec.rom_folder = ToLowerAscii(fs::path(raw_path).filename().string());
    } else {
      spec.rom_folder = spec.id;
    }
    if (spec.rom_folder.empty()) spec.rom_folder = spec.id;
    spec.theme_id = ToLowerAscii(ExtractXmlTag(block, "theme"));
    if (spec.theme_id.empty()) spec.theme_id = spec.id;
    spec.fullname = ExtractXmlTag(block, "fullname");
    spec.name = FriendlySystemName(spec.id, spec.fullname);
    spec.accent_rgb = SystemAccentColor(spec.id);
    std::string cmd = ExtractXmlTag(block, "command");

    // Extensions: space-separated list e.g. ".sfc .smc .zip .7z"
    std::istringstream eiss(ExtractXmlTag(block, "extension"));
    std::string ext;
    while (eiss >> ext) {
      ext = ToLowerAscii(ext);
      if (!ext.empty() && ext[0] == '.') spec.extensions.push_back(ext);
    }

    // Parse <emulators> -> find core with default="true" (or first emulator/core)
    // and verify at least one listed core/emulator is actually installed on this handheld.
    bool any_playable = false;
    bool saw_any_emulator = false;
    auto emu_start = block.find("<emulators>");
    auto emu_end = block.find("</emulators>");
    if (emu_start != std::string::npos && emu_end != std::string::npos && emu_end > emu_start) {
      std::string emus = block.substr(emu_start, emu_end - emu_start);
      std::string first_emu, first_core;
      std::string def_emu, def_core;

      size_t ep = 0;
      while (true) {
        auto e1 = emus.find("<emulator", ep);
        if (e1 == std::string::npos) break;
        // Skip <emulators> wrapper tag (only match <emulator> or <emulator ...>)
        char enext = (e1 + 9 < emus.size()) ? emus[e1 + 9] : '\0';
        if (enext != '>' && enext != ' ' && enext != '\t') {
          ep = e1 + 9;
          continue;
        }
        auto e_gt = emus.find('>', e1);
        auto e2 = emus.find("</emulator>", e_gt);
        if (e_gt == std::string::npos || e2 == std::string::npos) break;
        std::string hdr = emus.substr(e1, e_gt - e1);
        std::string emu_name;
        auto np = hdr.find("name=\"");
        if (np != std::string::npos) {
          np += 6;
          auto nq = hdr.find('"', np);
          if (nq != std::string::npos) emu_name = hdr.substr(np, nq - np);
        }
        std::string emu_low = ToLowerAscii(emu_name);
        if (!emu_low.empty()) saw_any_emulator = true;
        std::string ebody = emus.substr(e_gt + 1, e2 - (e_gt + 1));
        ep = e2 + 11;

        size_t cp = 0;
        while (true) {
          auto c1 = ebody.find("<core", cp);
          if (c1 == std::string::npos) break;
          // Skip <cores> wrapper tag (only match <core> or <core ...>)
          char next_ch = (c1 + 5 < ebody.size()) ? ebody[c1 + 5] : '\0';
          if (next_ch != '>' && next_ch != ' ' && next_ch != '\t') {
            cp = c1 + 5;
            continue;
          }
          auto c_gt = ebody.find('>', c1);
          auto c2 = ebody.find("</core>", c_gt);
          if (c_gt == std::string::npos || c2 == std::string::npos) break;
          std::string chdr = ebody.substr(c1, c_gt - c1);
          std::string core_name = Trim(ebody.substr(c_gt + 1, c2 - (c_gt + 1)));
          cp = c2 + 7;
          if (core_name.empty()) continue;

          bool core_ok = true;
          if (check_cores_on_disk && emu_low == "retroarch") {
            core_ok = (installed_cores.count(ToLowerAscii(core_name)) > 0);
          }
          if (core_ok) any_playable = true;

          if (first_core.empty()) {
            first_emu = emu_name;
            first_core = core_name;
          }
          if (chdr.find("default=\"true\"") != std::string::npos && def_core.empty()) {
            def_emu = emu_name;
            def_core = core_name;
          }
        }
        // Standalone emulator (non-retroarch) listed in ROCKNIX's device-specific es_systems.cfg
        if (!emu_low.empty() && emu_low != "retroarch") {
          any_playable = true;
        }
      }
      spec.default_emulator = !def_emu.empty() ? def_emu : first_emu;
      spec.default_core = !def_core.empty() ? def_core : first_core;
    }

    if (spec.default_emulator.empty()) spec.default_emulator = "retroarch";
    spec.has_playable_emulator = saw_any_emulator ? any_playable : !cmd.empty();
    out_specs->push_back(std::move(spec));
  }
}

void RetroLibrary::LoadState() {
  favorites_.clear();
  recent_epochs_.clear();
  if (config_dir_.empty()) return;
  std::ifstream f(config_dir_ + "/retro_state.json");
  if (!f) return;
  try {
    json j;
    f >> j;
    if (j.contains("favorites") && j["favorites"].is_array()) {
      for (const auto& v : j["favorites"]) {
        if (v.is_string()) favorites_.insert(v.get<std::string>());
      }
    }
    if (j.contains("recent") && j["recent"].is_object()) {
      for (auto it = j["recent"].begin(); it != j["recent"].end(); ++it) {
        if (it.value().is_number_integer()) {
          recent_epochs_[it.key()] = it.value().get<int64_t>();
        }
      }
    }
  } catch (...) {
  }
}

void RetroLibrary::SaveState() const {
  if (demo_mode_ || config_dir_.empty()) return;
  try {
    fs::create_directories(config_dir_);
    json j;
    json favs = json::array();
    for (const auto& p : favorites_) favs.push_back(p);
    j["favorites"] = favs;
    json rec = json::object();
    for (const auto& kv : recent_epochs_) rec[kv.first] = kv.second;
    j["recent"] = rec;
    std::string path = config_dir_ + "/retro_state.json";
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return;
      out << j.dump(2) << "\n";
    }
    fs::rename(tmp, path);
  } catch (...) {
  }
}

bool RetroLibrary::TryLoadIndexCache(const std::string& signature) {
  if (cache_dir_.empty()) return false;
  std::ifstream f(cache_dir_ + "/retro_index.json");
  if (!f) return false;
  try {
    json j;
    f >> j;
    if (j.value("version", 0) != 6) return false;
    if (j.value("signature", std::string()) != signature) return false;
    if (!j.contains("systems") || !j["systems"].is_array()) return false;

    physical_systems_.clear();
    for (const auto& sj : j["systems"]) {
      RetroSystem sys;
      sys.id = sj.value("id", "");
      sys.theme_id = sj.value("theme_id", sys.id);
      sys.name = sj.value("name", "");
      sys.fullname = sj.value("fullname", "");
      sys.default_emulator = sj.value("emulator", "retroarch");
      sys.default_core = sj.value("core", "");
      sys.accent_rgb = sj.value("accent_rgb", 0xF5A623u);
      if (sj.contains("games") && sj["games"].is_array()) {
        sys.games.reserve(sj["games"].size());
        for (const auto& gj : sj["games"]) {
          RetroGame g;
          g.rom_path = gj.value("rom_path", "");
          g.system_id = sys.id;
          g.system_name = sys.name;
          g.title = gj.value("title", "");
          g.image_path = gj.value("image_path", "");
          g.video_path = gj.value("video_path", "");
          g.desc = gj.value("desc", "");
          g.year = gj.value("year", "");
          g.genre = gj.value("genre", "");
          g.players = gj.value("players", "");
          g.size_bytes = gj.value("size_bytes", uint64_t{0});
          if (!g.rom_path.empty() && !g.title.empty()) {
            sys.games.push_back(std::move(g));
          }
        }
      }
      if (!sys.id.empty() && !sys.games.empty()) {
        physical_systems_.push_back(std::move(sys));
      }
    }
    return true;
  } catch (...) {
    return false;
  }
}

void RetroLibrary::SaveIndexCache(const std::string& signature) const {
  if (cache_dir_.empty()) return;
  try {
    fs::create_directories(cache_dir_);
    json j;
    j["version"] = 6;
    j["signature"] = signature;
    json sarr = json::array();
    for (const auto& sys : physical_systems_) {
      json sj;
      sj["id"] = sys.id;
      sj["theme_id"] = sys.theme_id;
      sj["name"] = sys.name;
      sj["fullname"] = sys.fullname;
      sj["emulator"] = sys.default_emulator;
      sj["core"] = sys.default_core;
      sj["accent_rgb"] = sys.accent_rgb;
      json garr = json::array();
      for (const auto& g : sys.games) {
        garr.push_back({
            {"rom_path", g.rom_path},
            {"title", g.title},
            {"image_path", g.image_path},
            {"video_path", g.video_path},
            {"desc", g.desc},
            {"year", g.year},
            {"genre", g.genre},
            {"players", g.players},
            {"size_bytes", g.size_bytes},
        });
      }
      sj["games"] = garr;
      sarr.push_back(std::move(sj));
    }
    j["systems"] = std::move(sarr);

    std::string path = cache_dir_ + "/retro_index.json";
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return;
      out << j.dump() << "\n";
    }
    fs::rename(tmp, path);
  } catch (...) {
  }
}

void RetroLibrary::RebuildDisplaySystems() {
  // Apply favorite & recent metadata onto physical games, then build deduplicated display systems.
  std::vector<RetroGame> recents;
  std::vector<RetroGame> favs;
  std::vector<RetroSystem> dedup_systems;
  duplicate_path_set_.clear();
  dup_group_by_path_.clear();
  total_game_count_ = 0;

  std::sort(physical_systems_.begin(), physical_systems_.end(),
            [](const RetroSystem& a, const RetroSystem& b) {
              return ToLowerAscii(a.name) < ToLowerAscii(b.name);
            });
  physical_system_count_ = static_cast<int>(physical_systems_.size());

  dedup_systems.reserve(physical_systems_.size());
  for (auto& sys : physical_systems_) {
    if (sys.theme_id.empty()) sys.theme_id = sys.id;
    sys.art_path = ResolveSystemArtPath(sys.id, sys.theme_id);
    sys.logo_svg_path = ResolveSystemLogoSvg(sys.id, sys.theme_id);

    for (auto& g : sys.games) {
      g.favorite = (favorites_.count(g.rom_path) > 0);
      auto rit = recent_epochs_.find(g.rom_path);
      g.last_played_epoch = (rit != recent_epochs_.end()) ? rit->second : 0;
      g.duplicate_paths.clear();
    }

    // Group games within this system by lowercase filename stem, collapsing ONLY across distinct
    // ROM roots (e.g., TF2 vs TF1) while never hiding two files stored on the same card.
    struct Cand {
      size_t idx = 0;
      int root_order = INT_MAX;
      std::string root_id;
      std::string filename_low;
    };
    std::unordered_map<std::string, std::vector<Cand>> buckets;
    buckets.reserve(sys.games.size());
    for (size_t i = 0; i < sys.games.size(); ++i) {
      Cand c;
      c.idx = i;
      c.root_order = RootOrderForPath(sys.games[i].rom_path, rom_roots_, &c.root_id);
      c.filename_low = ToLowerAscii(fs::path(sys.games[i].rom_path).filename().string());
      buckets[CrossRootDedupKey(sys.games[i].rom_path)].push_back(std::move(c));
    }

    RetroSystem disp_sys = sys;
    disp_sys.games.clear();
    disp_sys.games.reserve(sys.games.size());

    for (auto& kv : buckets) {
      auto& vec = kv.second;
      std::sort(vec.begin(), vec.end(), [&](const Cand& a, const Cand& b) {
        if (a.root_order != b.root_order) return a.root_order < b.root_order;
        if (a.root_id != b.root_id) return a.root_id < b.root_id;
        if (a.filename_low != b.filename_low) return a.filename_low < b.filename_low;
        return sys.games[a.idx].rom_path < sys.games[b.idx].rom_path;
      });

      const std::string primary_root_id = vec.front().root_id;
      std::vector<RetroGame> winners;
      std::vector<std::string> winner_fn_low;

      for (const auto& c : vec) {
        if (c.root_id == primary_root_id) {
          winners.push_back(sys.games[c.idx]);
          winner_fn_low.push_back(c.filename_low);
        } else {
          // Cross-root duplicate: fold into exact-filename match on primary root if present, else first.
          size_t target_wi = 0;
          for (size_t wi = 0; wi < winner_fn_low.size(); ++wi) {
            if (winner_fn_low[wi] == c.filename_low) {
              target_wi = wi;
              break;
            }
          }
          RetroGame& w = winners[target_wi];
          const RetroGame& d = sys.games[c.idx];
          if (w.title.empty() && !d.title.empty()) w.title = d.title;
          if (w.image_path.empty() && !d.image_path.empty()) w.image_path = d.image_path;
          if (w.video_path.empty() && !d.video_path.empty()) w.video_path = d.video_path;
          if (w.desc.empty() && !d.desc.empty()) w.desc = d.desc;
          if (w.year.empty() && !d.year.empty()) w.year = d.year;
          if (w.genre.empty() && !d.genre.empty()) w.genre = d.genre;
          if (w.players.empty() && !d.players.empty()) w.players = d.players;
          w.favorite = w.favorite || d.favorite;
          w.last_played_epoch = std::max(w.last_played_epoch, d.last_played_epoch);
          w.duplicate_paths.push_back(d.rom_path);
        }
      }

      for (auto& w : winners) {
        if (!w.duplicate_paths.empty()) {
          std::vector<std::string> group;
          group.reserve(1 + w.duplicate_paths.size());
          group.push_back(w.rom_path);
          for (const auto& dp : w.duplicate_paths) group.push_back(dp);
          for (const auto& p : group) {
            duplicate_path_set_.insert(p);
            dup_group_by_path_[p] = group;
          }
        }
        disp_sys.games.push_back(std::move(w));
      }
    }

    std::sort(disp_sys.games.begin(), disp_sys.games.end(), [](const RetroGame& a, const RetroGame& b) {
      std::string ta = ToLowerAscii(a.title);
      std::string tb = ToLowerAscii(b.title);
      if (ta != tb) return ta < tb;
      return a.rom_path < b.rom_path;
    });

    for (const auto& g : disp_sys.games) {
      if (g.favorite) favs.push_back(g);
      if (g.last_played_epoch > 0) recents.push_back(g);
      ++total_game_count_;
    }

    dedup_systems.push_back(std::move(disp_sys));
  }

  std::sort(recents.begin(), recents.end(), [](const RetroGame& a, const RetroGame& b) {
    return a.last_played_epoch > b.last_played_epoch;
  });
  if (recents.size() > 30) recents.resize(30);

  std::sort(favs.begin(), favs.end(), [](const RetroGame& a, const RetroGame& b) {
    return ToLowerAscii(a.title) < ToLowerAscii(b.title);
  });

  display_systems_.clear();
  if (!recents.empty()) {
    RetroSystem rsys;
    rsys.id = "__recent__";
    rsys.theme_id = "auto-lastplayed";
    rsys.name = "Last Played";
    rsys.fullname = "Last Played";
    rsys.art_path = ResolveSystemArtPath("__recent__", "auto-lastplayed");
    rsys.logo_svg_path = ResolveSystemLogoSvg("__recent__", "auto-lastplayed");
    rsys.accent_rgb = 0xF5A623;
    rsys.is_virtual = true;
    rsys.games = std::move(recents);
    display_systems_.push_back(std::move(rsys));
  }
  if (!favs.empty()) {
    RetroSystem fsys;
    fsys.id = "__favorites__";
    fsys.theme_id = "auto-favorites";
    fsys.name = "Favorites";
    fsys.fullname = "Favorite Games";
    fsys.art_path = ResolveSystemArtPath("__favorites__", "auto-favorites");
    fsys.logo_svg_path = ResolveSystemLogoSvg("__favorites__", "auto-favorites");
    fsys.accent_rgb = 0xE84A94;
    fsys.is_virtual = true;
    fsys.games = std::move(favs);
    display_systems_.push_back(std::move(fsys));
  }
  for (auto& s : dedup_systems) {
    display_systems_.push_back(std::move(s));
  }
}

void RetroLibrary::Load(const std::vector<std::string>& rom_roots,
                        const std::string& es_systems_cfg_path,
                        const std::string& config_dir,
                        const std::string& cache_dir,
                        bool force_rescan) {
  demo_mode_ = false;
  config_dir_ = config_dir;
  cache_dir_ = cache_dir;
  LoadState();

  std::vector<SystemSpec> specs;
  std::string cfg_path = es_systems_cfg_path;
  if (cfg_path.empty() || !fs::exists(cfg_path)) {
    if (fs::exists("/storage/.config/emulationstation/es_systems.cfg")) {
      cfg_path = "/storage/.config/emulationstation/es_systems.cfg";
    } else if (fs::exists("/usr/config/emulationstation/es_systems.cfg")) {
      cfg_path = "/usr/config/emulationstation/es_systems.cfg";
    }
  }
  if (!cfg_path.empty()) ParseEsSystemsCfg(cfg_path, &specs);

  specs_by_id_.clear();
  folder_to_spec_id_.clear();
  theme_to_spec_id_.clear();
  for (const auto& s : specs) {
    specs_by_id_[s.id] = s;
    if (!s.rom_folder.empty() && folder_to_spec_id_.find(s.rom_folder) == folder_to_spec_id_.end()) {
      folder_to_spec_id_[s.rom_folder] = s.id;
    }
    if (!s.theme_id.empty() && theme_to_spec_id_.find(s.theme_id) == theme_to_spec_id_.end()) {
      theme_to_spec_id_[s.theme_id] = s.id;
    }
  }

  // Deduplicate existing ROM root directories by (st_dev, st_ino) so bind-mounted
  // single-SD roots (/storage/roms <-> /storage/games-internal/roms) are scanned once.
  std::vector<fs::path> unique_roots;
  std::unordered_set<std::string> seen_roots;
  rom_roots_.clear();
  for (const auto& r : rom_roots) {
    std::error_code ec;
    if (!fs::exists(r, ec) || !fs::is_directory(r, ec)) continue;
    fs::path canon = fs::weakly_canonical(r, ec);
    fs::path resolved = canon.empty() ? fs::path(r) : canon;
    if (seen_roots.insert(PathInodeKey(resolved)).second) {
      unique_roots.push_back(resolved);
      rom_roots_.push_back(StripTrailingSlash(resolved.lexically_normal().string()));
    }
  }

  // Build quick cache signature from root paths + system directory mtimes & gamelist.xml mtimes
  std::ostringstream sig;
  for (const auto& root : unique_roots) {
    sig << root.string() << ";";
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
      if (!entry.is_directory(ec)) continue;
      std::string id = ToLowerAscii(entry.path().filename().string());
      if (ShouldSkipSystemId(id)) continue;
      auto mt = fs::last_write_time(entry.path(), ec).time_since_epoch().count();
      sig << id << ":" << mt;
      fs::path gl = entry.path() / "gamelist.xml";
      if (fs::exists(gl, ec)) {
        auto gmt = fs::last_write_time(gl, ec).time_since_epoch().count();
        sig << ":" << gmt;
      }
      sig << "|";
    }
  }
  std::string signature = sig.str();

  if (!force_rescan && TryLoadIndexCache(signature)) {
    RebuildDisplaySystems();
    std::fprintf(stderr, "[retro] loaded cache: %d systems, %d games\n",
                 physical_system_count_, total_game_count_);
    std::fflush(stderr);
    return;
  }

  // Full scan across all deduplicated ROM roots
  std::unordered_map<std::string, RetroSystem> by_sys_id;
  std::unordered_set<std::string> seen_rom_paths;

  for (const auto& root : unique_roots) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
      if (!entry.is_directory(ec)) continue;
      std::string dir_id = ToLowerAscii(entry.path().filename().string());
      if (ShouldSkipSystemId(dir_id)) continue;
      const SystemSpec* spec_ptr = FindSpec(dir_id);
      if (!spec_ptr) continue;
      const SystemSpec& spec = *spec_ptr;
      const std::string& id = spec.id;

      std::unordered_set<std::string> ext_set(spec.extensions.begin(), spec.extensions.end());
      std::unordered_map<std::string, GamelistMeta> meta_map;
      ParseGamelistXml(entry.path(), &meta_map);

      // Scan top-level ROM files (or top-level game directories for directory-based systems like ScummVM)
      std::vector<fs::path> rom_files;
      bool dir_mode = IsDirectoryGameSystem(id);
      for (const auto& f : fs::directory_iterator(entry.path(), ec)) {
        std::string fn = f.path().filename().string();
        if (fn.empty() || fn[0] == '.') continue;
        if (dir_mode && f.is_directory(ec)) {
          if (IsIgnoredGameSubdir(ToLowerAscii(fn))) continue;
          rom_files.push_back(f.path());
          continue;
        }
        if (f.is_regular_file(ec)) {
          if (fn == "gamelist.xml" || fn == "systeminfo.txt" || fn == "miyoogamelist.xml") continue;
          std::string ext = ToLowerAscii(f.path().extension().string());
          if (ext_set.empty() || ext_set.count(ext) > 0) {
            rom_files.push_back(f.path());
          }
        }
      }

      if (rom_files.empty()) continue;

      auto& sys = by_sys_id[id];
      if (sys.id.empty()) {
        sys.id = spec.id;
        sys.theme_id = spec.theme_id;
        sys.name = spec.name;
        sys.fullname = spec.fullname;
        sys.default_emulator = spec.default_emulator;
        sys.default_core = spec.default_core;
        sys.accent_rgb = spec.accent_rgb;
      }

      for (const auto& rf : rom_files) {
        std::string rp = rf.lexically_normal().string();
        if (!seen_rom_paths.insert(PathInodeKey(rf)).second) continue;

        bool is_dir_game = fs::is_directory(rf, ec);
        uint64_t fsz = 0;
        if (is_dir_game) {
          size_t file_cnt = 0;
          for (const auto& sub : fs::recursive_directory_iterator(rf, ec)) {
            if (sub.is_regular_file(ec)) {
              fsz += sub.file_size(ec);
              ++file_cnt;
            }
          }
          if (file_cnt == 0) continue;
        } else {
          fsz = fs::file_size(rf, ec);
          if (ToLowerAscii(rf.extension().string()) == ".m3u") {
            std::ifstream mf(rf);
            std::string line;
            while (std::getline(mf, line)) {
              line = Trim(line);
              if (line.empty() || line[0] == '#') continue;
              fs::path dp = rf.parent_path() / line;
              if (fs::exists(dp, ec) && fs::is_regular_file(dp, ec)) {
                fsz += fs::file_size(dp, ec);
              }
            }
          }
        }

        RetroGame g;
        g.rom_path = rp;
        g.system_id = spec.id;
        g.system_name = spec.name;
        std::string fn = rf.filename().string();
        std::string fallback_stem =
            (is_dir_game && ToLowerAscii(rf.extension().string()) != ".scummvm")
                ? fn
                : rf.stem().string();
        g.size_bytes = fsz;

        auto mit = meta_map.find(fn);
        if (mit != meta_map.end()) {
          const auto& m = mit->second;
          g.title = !m.name.empty() ? m.name : CleanRomFilename(fallback_stem);
          g.image_path = ResolveRelativeMedia(entry.path(), m.image);
          if (g.image_path.empty()) {
            g.image_path = ResolveRelativeMedia(entry.path(), m.thumbnail);
          }
          g.video_path = ResolveRelativeMedia(entry.path(), m.video);
          g.desc = m.desc;
          g.year = m.year;
          g.genre = m.genre;
          g.players = m.players;
        } else {
          g.title = CleanRomFilename(fallback_stem);
        }
        sys.games.push_back(std::move(g));
      }
    }
  }

  physical_systems_.clear();
  for (auto& kv : by_sys_id) {
    auto& sys = kv.second;
    if (sys.games.empty()) continue;
    std::sort(sys.games.begin(), sys.games.end(), [](const RetroGame& a, const RetroGame& b) {
      return ToLowerAscii(a.title) < ToLowerAscii(b.title);
    });
    physical_systems_.push_back(std::move(sys));
  }

  SaveIndexCache(signature);
  RebuildDisplaySystems();
  std::fprintf(stderr, "[retro] scanned %d systems, %d games\n",
               physical_system_count_, total_game_count_);
  std::fflush(stderr);
}

void RetroLibrary::PopulateDemo(const std::string& demo_covers_dir) {
  demo_mode_ = true;
  physical_systems_.clear();
  favorites_.clear();
  recent_epochs_.clear();

  auto make_game = [](const std::string& sys_id, const std::string& sys_name,
                      const std::string& title, const std::string& year,
                      const std::string& genre, const std::string& players,
                      const std::string& desc, bool fav, int64_t recent_ep,
                      uint64_t size_mb = 4) {
    RetroGame g;
    g.rom_path = "/demo/" + sys_id + "/" + title + ".rom";
    g.system_id = sys_id;
    g.system_name = sys_name;
    g.title = title;
    g.year = year;
    g.genre = genre;
    g.players = players;
    g.desc = desc;
    g.size_bytes = size_mb * 1024ULL * 1024ULL;
    g.favorite = fav;
    g.last_played_epoch = recent_ep;
    return g;
  };

  RetroSystem snes{"snes", "snes", "SNES", "Super Nintendo", "retroarch", "snes9x", "", "", 0xA855F7, false, {}};
  snes.games = {
      make_game("snes", "SNES", "Aether Citadel", "1991", "Platform", "1",
                "Blend side-scrolling action combat with celestial town-building across six mythic realms.",
                false, 0),
      make_game("snes", "SNES", "Shadow Keep IV", "1991", "Action", "1",
                "Battle through a haunted gothic fortress with eight-directional chain-blade combat.",
                true, 1700000100),
      make_game("snes", "SNES", "Chrono Quest", "1995", "Action RPG", "1-2",
                "Travel across forgotten eras in a classic 16-bit adventure spanning prehistory, "
                "medieval kingdoms, and a ruined future. Features active turn-based battles, "
                "team combo techs, and multiple endings shaped by your choices.",
                true, 1700000500),
      make_game("snes", "SNES", "Vanguard Force III", "1992", "Run & Gun", "1-2",
                "Explosive 16-bit cooperative arcade action with dual-weapon loadouts and giant mechs.",
                true, 0),
      make_game("snes", "SNES", "Emerald Cavern", "1994", "Platform", "1-2",
                "Leap across lush jungle waterfalls, mine carts, and ancient temples to recover stolen relics.",
                true, 1700000400),
      make_game("snes", "SNES", "Suburban Starlight", "1994", "RPG", "1",
                "A quirky modern-day journey across quiet towns to uncover an interstellar mystery.",
                false, 0),
      make_game("snes", "SNES", "Hyper-Zero GP", "1990", "Racing", "1",
                "High-speed futuristic anti-gravity racing across boosted neon circuits.",
                false, 0),
      make_game("snes", "SNES", "Crystal Odyssey VI", "1994", "RPG", "1-2",
                "An ensemble cast rebels against an arcane empire in an unforgettable 16-bit epic.",
                true, 0),
      make_game("snes", "SNES", "Starblade Wing", "1993", "Action", "1",
                "Pilot an experimental delta starfighter through asteroid belts and orbital fortresses.",
                true, 1700000200),
      make_game("snes", "SNES", "Sanctuary of Mana", "1993", "Action RPG", "1-3",
                "Real-time ring-menu combat and vibrant elemental magic for up to three adventurers.",
                false, 0),
  };

  auto add_dummy_sys = [&](const std::string& id, const std::string& name, uint32_t col, int count) {
    RetroSystem s{id, id, name, name, "retroarch", "mgba", "", "", col, false, {}};
    for (int i = 1; i <= count; ++i) {
      s.games.push_back(make_game(id, name, name + " Classic " + std::to_string(i), "1996",
                                  "Action", "1", "Classic handheld or console adventure.", false, 0));
    }
    physical_systems_.push_back(std::move(s));
  };

  add_dummy_sys("atari2600", "Atari 2600", 0xEC7826, 8);
  add_dummy_sys("dreamcast", "Dreamcast", 0x38B6F0, 6);
  add_dummy_sys("fbneo", "FBNeo", 0xE84A58, 12);
  add_dummy_sys("gba", "GBA", 0x4E80F5, 14);
  add_dummy_sys("genesis", "Genesis", 0x2CC8DA, 10);
  add_dummy_sys("n64", "N64", 0x38CC76, 8);
  // Give a few demo games realistic CD sizes so Manage Storage looks authentic
  for (auto& s : physical_systems_) {
    if (s.id == "dreamcast" && !s.games.empty()) {
      s.games[0].title = "Velocity Adventure 2";
      s.games[0].size_bytes = 540ULL * 1024ULL * 1024ULL;
    } else if (s.id == "n64" && !s.games.empty()) {
      s.games[0].title = "Skyward 64";
      s.games[0].size_bytes = 64ULL * 1024ULL * 1024ULL;
    }
  }
  RetroSystem psx{"psx", "psx", "PlayStation", "PlayStation", "retroarch", "pcsx_rearmed", "", "", 0x38BDF8, false, {}};
  psx.games = {
      make_game("psx", "PlayStation", "Iron Gear Ops", "1998", "Stealth Action", "1",
                "Infiltrate a frozen arctic listening post solo to disable a rogue orbital weapons array.",
                true, 1700000600, 684),
      make_game("psx", "PlayStation", "Crystal Odyssey VII", "1997", "RPG", "1",
                "Lead a band of skyship rebels across sprawling industrial cities and ancient ruins.",
                false, 0, 518),
      make_game("psx", "PlayStation", "Shadow Keep: Nocturne", "1997", "Action RPG", "1",
                "Explore a sprawling inverted gothic citadel filled with secret chambers and relics.",
                true, 0, 384),
  };
  physical_systems_.push_back(std::move(psx));
  physical_systems_.push_back(std::move(snes));

  if (!demo_covers_dir.empty()) {
    auto try_art = [&](const char* fname) -> std::string {
      std::string p = demo_covers_dir + "/" + fname;
      return fs::exists(p) ? p : "";
    };
    for (auto& sys : physical_systems_) {
      for (auto& g : sys.games) {
        if (g.title == "Chrono Quest") g.image_path = try_art("chrono_quest.jpg");
        else if (g.title == "Emerald Cavern") g.image_path = try_art("emerald_cavern.jpg");
        else if (g.title == "Starblade Wing") g.image_path = try_art("starblade_wing.jpg");
        else if (g.title == "Iron Gear Ops") g.image_path = try_art("frostline_zero.jpg");
      }
    }
  }

  for (const auto& sys : physical_systems_) {
    for (const auto& g : sys.games) {
      if (g.favorite) favorites_.insert(g.rom_path);
      if (g.last_played_epoch > 0) recent_epochs_[g.rom_path] = g.last_played_epoch;
    }
  }
  RebuildDisplaySystems();
}

const RetroLibrary::SystemSpec* RetroLibrary::FindSpec(const std::string& system_id) const {
  if (system_id.empty()) return nullptr;
  std::string lid = ToLowerAscii(system_id);
  auto it = specs_by_id_.find(lid);
  if (it != specs_by_id_.end()) return &it->second;
  auto fit = folder_to_spec_id_.find(lid);
  if (fit != folder_to_spec_id_.end()) {
    auto s2 = specs_by_id_.find(fit->second);
    if (s2 != specs_by_id_.end()) return &s2->second;
  }
  auto tit = theme_to_spec_id_.find(lid);
  if (tit != theme_to_spec_id_.end()) {
    auto s2 = specs_by_id_.find(tit->second);
    if (s2 != specs_by_id_.end()) return &s2->second;
  }
  std::string al = CanonicalSystemSynonym(lid);
  if (al != lid) {
    auto s3 = specs_by_id_.find(al);
    if (s3 != specs_by_id_.end()) return &s3->second;
    auto f3 = folder_to_spec_id_.find(al);
    if (f3 != folder_to_spec_id_.end()) {
      auto s4 = specs_by_id_.find(f3->second);
      if (s4 != specs_by_id_.end()) return &s4->second;
    }
  }
  return nullptr;
}

bool RetroLibrary::IsSystemSupported(const std::string& system_id) const {
  if (specs_by_id_.empty()) return true;  // No es_systems.cfg (e.g. demo/desktop)
  const SystemSpec* sp = FindSpec(system_id);
  return sp != nullptr && sp->has_playable_emulator;
}

std::string RetroLibrary::ResolveLocalSystemId(const std::string& system_id) const {
  std::string lid = ToLowerAscii(system_id);
  if (const SystemSpec* sp = FindSpec(lid)) return sp->id;
  return lid;
}

std::string RetroLibrary::ResolveRomFolder(const std::string& system_id) const {
  std::string lid = ToLowerAscii(system_id);
  if (const SystemSpec* sp = FindSpec(lid)) return sp->rom_folder;
  return lid;
}

std::string RetroLibrary::ToStoreSystemId(const std::string& local_system_id) {
  std::string lid = ToLowerAscii(local_system_id);
  static const std::unordered_map<std::string, std::string> kLocalToStore = {
      {"fbn", "fbneo"},
      {"pc-9800", "pc98"},
      {"pc-8800", "pc88"},
      {"coleco", "colecovision"},
      {"odyssey", "odyssey2"},
      {"sgfx", "supergrafx"},
      {"dos", "pc"},
      {"genesis", "megadrive"},
  };
  auto it = kLocalToStore.find(lid);
  return (it != kLocalToStore.end()) ? it->second : lid;
}

bool RetroLibrary::SystemIdsMatch(const std::string& a, const std::string& b) {
  std::string la = ToLowerAscii(a);
  std::string lb = ToLowerAscii(b);
  if (la == lb) return true;
  if (ToStoreSystemId(la) == ToStoreSystemId(lb)) return true;
  return CanonicalSystemSynonym(la) == CanonicalSystemSynonym(lb);
}

std::vector<RetroSystem> RetroLibrary::DisplaySystemsWithDownloads(
    const DownloadSnapshot& downloads) const {
  std::vector<RetroSystem> out = display_systems_;
  if (downloads.items.empty()) return out;

  std::vector<RetroSystem> extras;
  for (const auto& di : downloads.items) {
    if (di.status != DownloadStatus::Downloading && di.status != DownloadStatus::Queued &&
        di.status != DownloadStatus::Paused) {
      continue;
    }
    bool exists = false;
    for (const auto& s : out) {
      if (!s.is_virtual && SystemIdsMatch(s.id, di.system_id)) {
        exists = true;
        break;
      }
    }
    if (!exists) {
      for (const auto& s : extras) {
        if (SystemIdsMatch(s.id, di.system_id)) {
          exists = true;
          break;
        }
      }
    }
    if (exists) continue;

    RetroSystem ns;
    if (const SystemSpec* sp = FindSpec(di.system_id)) {
      ns.id = sp->id;
      ns.theme_id = sp->theme_id;
      ns.name = sp->name;
      ns.fullname = sp->fullname;
      ns.default_emulator = sp->default_emulator;
      ns.default_core = sp->default_core;
      ns.accent_rgb = sp->accent_rgb;
    } else {
      ns.id = ToLowerAscii(di.system_id);
      ns.theme_id = ns.id;
      ns.name = FriendlySystemName(ns.id, di.system_name);
      ns.fullname = di.system_name.empty() ? ns.name : di.system_name;
      ns.default_emulator = "retroarch";
      ns.accent_rgb = SystemAccentColor(ns.id);
    }
    ns.art_path = ResolveSystemArtPath(ns.id, ns.theme_id);
    ns.logo_svg_path = ResolveSystemLogoSvg(ns.id, ns.theme_id);
    ns.is_virtual = false;
    extras.push_back(std::move(ns));
  }

  if (extras.empty()) return out;

  // Split virtual systems (Recent / Favorites) from physical systems, merge extras sorted by name
  std::vector<RetroSystem> merged;
  merged.reserve(out.size() + extras.size());
  std::vector<RetroSystem> phys;
  for (auto& s : out) {
    if (s.is_virtual) merged.push_back(std::move(s));
    else phys.push_back(std::move(s));
  }
  for (auto& e : extras) phys.push_back(std::move(e));
  std::sort(phys.begin(), phys.end(), [](const RetroSystem& a, const RetroSystem& b) {
    return ToLowerAscii(a.name) < ToLowerAscii(b.name);
  });
  for (auto& p : phys) merged.push_back(std::move(p));
  return merged;
}

bool RetroLibrary::LookupLaunchSpec(const std::string& system_id,
                                    std::string* out_emulator,
                                    std::string* out_core) const {
  if (const SystemSpec* sp = FindSpec(system_id)) {
    if (out_emulator) *out_emulator = sp->default_emulator;
    if (out_core) *out_core = sp->default_core;
    return true;
  }
  for (const auto& s : physical_systems_) {
    if (SystemIdsMatch(s.id, system_id)) {
      if (out_emulator) *out_emulator = s.default_emulator;
      if (out_core) *out_core = s.default_core;
      return true;
    }
  }
  return false;
}

bool RetroLibrary::ToggleFavorite(const std::string& rom_path) {
  if (rom_path.empty()) return false;
  std::vector<std::string> group = {rom_path};
  auto git = dup_group_by_path_.find(rom_path);
  if (git != dup_group_by_path_.end()) group = git->second;

  bool any_fav = false;
  for (const auto& p : group) {
    if (favorites_.count(p) > 0) {
      any_fav = true;
      break;
    }
  }

  bool now_fav = false;
  if (any_fav) {
    for (const auto& p : group) favorites_.erase(p);
    now_fav = false;
  } else {
    favorites_.insert(rom_path);
    now_fav = true;
  }
  SaveState();
  RebuildDisplaySystems();
  return now_fav;
}

void RetroLibrary::RecordPlayed(const std::string& rom_path) {
  if (rom_path.empty()) return;
  recent_epochs_[rom_path] = static_cast<int64_t>(std::time(nullptr));
  SaveState();
  RebuildDisplaySystems();
}

void RetroLibrary::ResolveSystemAssets(const std::string& id,
                                       std::string* out_art,
                                       std::string* out_svg,
                                       std::string* out_display_name,
                                       const std::string& theme_hint) {
  std::string lid = ToLowerAscii(id);
  std::string th = theme_hint.empty() ? lid : ToLowerAscii(theme_hint);
  if (out_art) *out_art = ResolveSystemArtPath(lid, th);
  if (out_svg) *out_svg = ResolveSystemLogoSvg(lid, th);
  if (out_display_name) *out_display_name = FriendlySystemName(lid, "");
}

bool RetroLibrary::HasLocalFile(const std::string& system_id, const std::string& filename) const {
  return FindLocalGame(system_id, filename) != nullptr;
}

const RetroGame* RetroLibrary::FindLocalGame(const std::string& system_id,
                                             const std::string& filename) const {
  if (system_id.empty() || filename.empty()) return nullptr;
  std::string target_fn = ToLowerAscii(fs::path(filename).filename().string());
  // Prefer deduplicated display_systems_ so Store launches match the primary (TF2) Retro copy.
  for (const auto& sys : display_systems_) {
    if (sys.is_virtual || !SystemIdsMatch(sys.id, system_id)) continue;
    for (const auto& g : sys.games) {
      if (ToLowerAscii(fs::path(g.rom_path).filename().string()) == target_fn) return &g;
      for (const auto& dp : g.duplicate_paths) {
        if (ToLowerAscii(fs::path(dp).filename().string()) == target_fn) return &g;
      }
    }
  }
  for (const auto& sys : physical_systems_) {
    if (!SystemIdsMatch(sys.id, system_id)) continue;
    for (const auto& g : sys.games) {
      std::string gfn = ToLowerAscii(fs::path(g.rom_path).filename().string());
      if (gfn == target_fn) return &g;
    }
  }
  return nullptr;
}

void RetroLibrary::AddInstalledGame(const RetroGame& game) {
  if (game.system_id.empty() || game.rom_path.empty()) return;
  std::string sid = ResolveLocalSystemId(game.system_id);
  RetroSystem* target = nullptr;
  for (auto& s : physical_systems_) {
    if (SystemIdsMatch(s.id, sid)) {
      target = &s;
      break;
    }
  }
  if (!target) {
    RetroSystem ns;
    if (const SystemSpec* sp = FindSpec(sid)) {
      ns.id = sp->id;
      ns.theme_id = sp->theme_id;
      ns.name = sp->name;
      ns.fullname = sp->fullname;
      ns.default_emulator = sp->default_emulator;
      ns.default_core = sp->default_core;
      ns.accent_rgb = sp->accent_rgb;
    } else {
      ns.id = sid;
      ns.theme_id = sid;
      ns.name = FriendlySystemName(sid, game.system_name);
      ns.fullname = ns.name;
      ns.default_emulator = "retroarch";
      ns.accent_rgb = SystemAccentColor(sid);
    }
    physical_systems_.push_back(std::move(ns));
    target = &physical_systems_.back();
  }

  // Replace if already present, else append
  bool updated = false;
  for (auto& g : target->games) {
    if (g.rom_path == game.rom_path) {
      g = game;
      g.system_id = target->id;
      g.system_name = target->name;
      updated = true;
      break;
    }
  }
  if (!updated) {
    RetroGame copy = game;
    copy.system_id = target->id;
    copy.system_name = target->name;
    target->games.push_back(std::move(copy));
    std::sort(target->games.begin(), target->games.end(), [](const RetroGame& a, const RetroGame& b) {
      return ToLowerAscii(a.title) < ToLowerAscii(b.title);
    });
  }
  RebuildDisplaySystems();
}

bool RetroLibrary::DeleteLocalGame(const std::string& rom_path, std::string* out_err) {
  if (rom_path.empty()) {
    if (out_err) *out_err = "Empty ROM path";
    return false;
  }

  // Never allow deleting save files or savestates!
  std::string ext = ToLowerAscii(fs::path(rom_path).extension().string());
  if (ext == ".srm" || ext == ".sav" || ext == ".mcr" || ext == ".rtc" ||
      ext == ".eep" || ext == ".fla" || ext == ".mpk" || ext.rfind(".state", 0) == 0) {
    if (out_err) *out_err = "Refusing to delete save file";
    return false;
  }

  if (!demo_mode_) {
    std::error_code ec;
    fs::path rp(rom_path);
    fs::path sys_dir = rp.parent_path();

    // If .m3u playlist, remove its referenced .discs/... files inside the same system dir first
    if (ext == ".m3u" && fs::exists(rp, ec)) {
      std::ifstream mf(rp);
      std::string line;
      while (std::getline(mf, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;
        fs::path rel(line);
        bool safe = !rel.is_absolute();
        for (const auto& part : rel) {
          if (part == "..") safe = false;
        }
        if (safe) {
          fs::path disc = sys_dir / rel;
          std::string dext = ToLowerAscii(disc.extension().string());
          if (dext != ".srm" && dext != ".sav" && dext != ".mcr" && dext.rfind(".state", 0) != 0) {
            fs::remove(disc, ec);
          }
        }
      }
    }

    if (fs::exists(rp, ec)) {
      if (fs::is_directory(rp, ec)) {
        std::string fn_low = ToLowerAscii(rp.filename().string());
        if (fn_low.empty() || IsIgnoredGameSubdir(fn_low) || fn_low == "bios") {
          if (out_err) *out_err = "Refusing to delete system media or BIOS folder";
          return false;
        }
        if (ToLowerAscii(sys_dir.filename().string()) == "scummvm") {
          RetroRunner::RemoveScummVmRegistration(rp.string());
        }
        fs::remove_all(rp, ec);
        if (ec) {
          if (out_err) *out_err = "Could not delete game folder: " + ec.message();
          return false;
        }
      } else {
        fs::remove(rp, ec);
        if (ec) {
          if (out_err) *out_err = "Could not delete ROM file: " + ec.message();
          return false;
        }
      }
    }

    // Remove matching <game> block from gamelist.xml (atomic rename)
    fs::path xml_path = sys_dir / "gamelist.xml";
    if (fs::exists(xml_path, ec)) {
      std::ifstream in(xml_path, std::ios::binary);
      if (in) {
        std::ostringstream ss;
        ss << in.rdbuf();
        std::string xml = ss.str();
        std::string fname = rp.filename().string();
        std::string fname_xml;
        fname_xml.reserve(fname.size() + 8);
        for (char c : fname) {
          switch (c) {
            case '&': fname_xml += "&amp;"; break;
            case '<': fname_xml += "&lt;"; break;
            case '>': fname_xml += "&gt;"; break;
            case '"': fname_xml += "&quot;"; break;
            case '\'': fname_xml += "&apos;"; break;
            default: fname_xml.push_back(c); break;
          }
        }
        auto pos = xml.find("<path>./" + fname + "</path>");
        if (pos == std::string::npos) pos = xml.find("<path>" + fname + "</path>");
        if (pos == std::string::npos) pos = xml.find("<path>./" + fname_xml + "</path>");
        if (pos == std::string::npos) pos = xml.find("<path>" + fname_xml + "</path>");
        if (pos != std::string::npos) {
          auto g1 = xml.rfind("<game", pos);
          auto g2 = xml.find("</game>", pos);
          if (g1 != std::string::npos && g2 != std::string::npos) {
            size_t end = g2 + 7;
            while (end < xml.size() && (xml[end] == '\r' || xml[end] == '\n')) ++end;
            xml.erase(g1, end - g1);
            std::string tmp = xml_path.string() + ".tmp";
            {
              std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
              if (out) out << xml;
            }
            fs::rename(tmp, xml_path, ec);
          }
        }
      }
    }

    // Remove stale index cache so next cold boot rescans cleanly
    if (!cache_dir_.empty()) {
      fs::remove(cache_dir_ + "/retro_index.json", ec);
    }
  }

  // If this ROM has a surviving cross-root sibling copy, preserve Favorite & Last Played on it.
  std::string surviving_sibling;
  if (auto git = dup_group_by_path_.find(rom_path); git != dup_group_by_path_.end()) {
    for (const auto& p : git->second) {
      if (p != rom_path) {
        surviving_sibling = p;
        break;
      }
    }
  }
  if (!surviving_sibling.empty()) {
    if (favorites_.count(rom_path) > 0) favorites_.insert(surviving_sibling);
    if (auto rit = recent_epochs_.find(rom_path); rit != recent_epochs_.end()) {
      auto& dst = recent_epochs_[surviving_sibling];
      if (rit->second > dst) dst = rit->second;
    }
  }

  favorites_.erase(rom_path);
  recent_epochs_.erase(rom_path);
  for (auto& sys : physical_systems_) {
    sys.games.erase(std::remove_if(sys.games.begin(), sys.games.end(),
                                   [&](const RetroGame& g) { return g.rom_path == rom_path; }),
                    sys.games.end());
  }
  physical_systems_.erase(
      std::remove_if(physical_systems_.begin(), physical_systems_.end(),
                     [](const RetroSystem& s) { return s.games.empty(); }),
      physical_systems_.end());

  SaveState();
  RebuildDisplaySystems();
  return true;
}

std::vector<RetroGame> RetroLibrary::ListGamesBySizeDesc() const {
  std::vector<RetroGame> out;
  for (const auto& sys : physical_systems_) {
    for (const auto& g : sys.games) {
      out.push_back(g);
    }
  }
  std::sort(out.begin(), out.end(), [](const RetroGame& a, const RetroGame& b) {
    if (a.size_bytes != b.size_bytes) return a.size_bytes > b.size_bytes;
    return ToLowerAscii(a.title) < ToLowerAscii(b.title);
  });
  return out;
}

bool RetroLibrary::IsDuplicatePath(const std::string& rom_path) const {
  return duplicate_path_set_.count(rom_path) > 0;
}

std::vector<std::string> RetroLibrary::DuplicateSiblingPaths(const std::string& rom_path) const {
  std::vector<std::string> out;
  auto it = dup_group_by_path_.find(rom_path);
  if (it == dup_group_by_path_.end()) return out;
  for (const auto& p : it->second) {
    if (p != rom_path) out.push_back(p);
  }
  return out;
}

}  // namespace kk
