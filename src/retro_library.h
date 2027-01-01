#pragma once

#include "models.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kk {

struct RetroGame {
  std::string rom_path;
  std::string system_id;
  std::string system_name;
  std::string title;
  std::string image_path;
  std::string video_path;
  std::string desc;
  std::string year;
  std::string genre;
  std::string players;
  uint64_t size_bytes = 0;
  bool favorite = false;
  int64_t last_played_epoch = 0;
  // Populated on deduplicated display entries when the same ROM also exists on another card/root.
  std::vector<std::string> duplicate_paths;
};

struct RetroSystem {
  std::string id;                // e.g. "snes", "gba", "__recent__", "__favorites__"
  std::string theme_id;          // <theme> from es_systems.cfg (e.g. "pce-cd", "pico8")
  std::string name;              // short clean card title: "SNES", "GBA", "Last Played", "Favorites"
  std::string fullname;          // full name from es_systems.cfg
  std::string default_emulator;  // e.g. "retroarch"
  std::string default_core;      // e.g. "snes9x"
  std::string art_path;          // 3D studio hardware render JPG (assets/systems/<id>.jpg)
  std::string logo_svg_path;     // ROCKNIX es-theme-art-book-next SVG logo
  uint32_t accent_rgb = 0xF5A623;
  bool is_virtual = false;       // true for Recent / Favorites
  std::vector<RetroGame> games;
};

class RetroLibrary {
 public:
  RetroLibrary() = default;

  // Scans es_systems.cfg + ROM roots (deduplicated by canonical path), loads/saves cache & state.
  void Load(const std::vector<std::string>& rom_roots,
            const std::string& es_systems_cfg_path,
            const std::string& config_dir,
            const std::string& cache_dir,
            bool force_rescan = false);

  // Populates realistic sample retro systems & games for --demo / --screenshot mode.
  void PopulateDemo(const std::string& demo_covers_dir = "");

  const std::vector<RetroSystem>& Systems() const { return display_systems_; }
  // Unified systems list for local Retro UI: includes physical systems plus synthetic
  // entries for any active/queued download whose platform has 0 local ROMs yet!
  std::vector<RetroSystem> DisplaySystemsWithDownloads(const DownloadSnapshot& downloads) const;
  int TotalSystemCount() const { return physical_system_count_; }
  int TotalGameCount() const { return total_game_count_; }

  // Checks if this handheld's es_systems.cfg defines a playable emulator/core for a system.
  bool HasEsConfig() const { return !specs_by_id_.empty(); }
  bool IsSystemSupported(const std::string& system_id) const;
  // Maps a Store or folder system_id (e.g. "tic80", "fbneo") to es_systems.cfg <name> ("tic-80", "fbn").
  std::string ResolveLocalSystemId(const std::string& system_id) const;
  // Maps a Store or local system_id to the exact ROM folder basename es_systems.cfg expects ("tic-80", "coleco", "sgfx", "fbneo").
  std::string ResolveRomFolder(const std::string& system_id) const;
  // Maps a local es_systems.cfg system_id back to the Store API systemId ("tic-80"->"tic80", "fbn"->"fbneo").
  static std::string ToStoreSystemId(const std::string& local_system_id);
  // Compares two system IDs accounting for Store <-> ROCKNIX aliases.
  static bool SystemIdsMatch(const std::string& a, const std::string& b);

  // Look up launch emulator/core for a given system_id (works even from Recent / Favorites!).
  bool LookupLaunchSpec(const std::string& system_id,
                        std::string* out_emulator,
                        std::string* out_core) const;

  // Toggles favorite state for a ROM path, persists retro_state.json, and rebuilds virtual lists.
  bool ToggleFavorite(const std::string& rom_path);

  // Records a ROM as played now, persists retro_state.json, and rebuilds virtual lists.
  void RecordPlayed(const std::string& rom_path);

  // Checks whether a given system+filename is already installed locally (for Store "Installed" badge).
  bool HasLocalFile(const std::string& system_id, const std::string& filename) const;
  const RetroGame* FindLocalGame(const std::string& system_id, const std::string& filename) const;

  // Promotes a newly downloaded game into the live local Retro library immediately.
  void AddInstalledGame(const RetroGame& game);

  // Safely deletes a local ROM (+ .m3u companion discs) & updates gamelist.xml.
  // NEVER touches save files (.srm, .sav, .mcr, .state*, etc.).
  bool DeleteLocalGame(const std::string& rom_path, std::string* out_err = nullptr);

  // Returns all local physical games sorted largest-first (for Settings -> Manage Storage).
  std::vector<RetroGame> ListGamesBySizeDesc() const;

  // Returns true if this physical ROM path has a cross-root duplicate (e.g., on both TF2 and TF1).
  bool IsDuplicatePath(const std::string& rom_path) const;

  // Returns the other card/root copy path(s) for a duplicated ROM path (empty if unique).
  std::vector<std::string> DuplicateSiblingPaths(const std::string& rom_path) const;

  // Shared asset lookup for both local Retro and Store system cards.
  static void ResolveSystemAssets(const std::string& id,
                                  std::string* out_art,
                                  std::string* out_svg,
                                  std::string* out_display_name,
                                  const std::string& theme_hint = "");

 private:
  struct SystemSpec {
    std::string id;
    std::string rom_folder;
    std::string theme_id;
    std::string name;
    std::string fullname;
    std::string default_emulator;
    std::string default_core;
    bool has_playable_emulator = true;
    std::vector<std::string> extensions;
    uint32_t accent_rgb = 0x60A5FA;
  };

  const SystemSpec* FindSpec(const std::string& system_id) const;
  void ParseEsSystemsCfg(const std::string& path, std::vector<SystemSpec>* out_specs) const;
  void LoadState();
  void SaveState() const;
  bool TryLoadIndexCache(const std::string& signature);
  void SaveIndexCache(const std::string& signature) const;
  void RebuildDisplaySystems();

  std::string config_dir_;
  std::string cache_dir_;
  std::vector<std::string> rom_roots_;
  bool demo_mode_ = false;

  std::unordered_map<std::string, SystemSpec> specs_by_id_;
  std::unordered_map<std::string, std::string> folder_to_spec_id_;
  std::unordered_map<std::string, std::string> theme_to_spec_id_;
  std::vector<RetroSystem> physical_systems_;
  std::vector<RetroSystem> display_systems_;
  std::unordered_set<std::string> duplicate_path_set_;
  std::unordered_map<std::string, std::vector<std::string>> dup_group_by_path_;
  int physical_system_count_ = 0;
  int total_game_count_ = 0;

  std::unordered_set<std::string> favorites_;
  std::unordered_map<std::string, int64_t> recent_epochs_;
};

}  // namespace kk
