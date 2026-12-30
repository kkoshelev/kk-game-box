#pragma once

#include "models.h"
#include "retro_library.h"
#include "retro_store.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kk {

class DownloadManager {
 public:
  DownloadManager(const AppConfig& cfg, RetroStoreClient* store, bool demo_mode = false);
  ~DownloadManager();

  void Start();
  void Stop();
  void UpdateConfig(const AppConfig& cfg);

  // Pause/resume active background downloading (e.g. while playing Retro or Moonlight!).
  void SetPaused(bool paused);

  // Enqueue a Store game for background download. Verifies free SD space (+ 256 MB safety floor).
  bool Enqueue(const StoreGame& game, const std::string& cached_art_path,
               const std::string& rom_folder, std::string* out_err);

  // Cancel active download (cleans up .part files) OR remove a queued/failed item.
  bool CancelOrRemove(const std::string& item_id);

  // Cancel active download and clear all queued/failed items.
  void CancelAll();

  // Retry a failed item.
  bool RetryFailed(const std::string& item_id);

  // Thread-safe snapshot for rendering the Downloads tab, top-bar icon, and local Retro rows.
  DownloadSnapshot GetSnapshot() const;

  // Quick status lookup for a specific Store game (system_id + game_id).
  bool FindState(const std::string& system_id, const std::string& game_id,
                 DownloadStatus* out_status, float* out_progress = nullptr) const;

  // Drain newly completed games so the main thread can promote them live into RetroLibrary.
  std::vector<RetroGame> TakeCompletedGames();

  // Populate realistic active + queued + failed items for --demo / --screenshot mode.
  void PopulateDemoQueue();

  static constexpr uint64_t kStorageSafetyReserveBytes = 256ULL * 1024ULL * 1024ULL;

 private:
  void WorkerLoop();
  std::string SelectWritableRomRoot(const AppConfig& cfg, uint64_t needed_bytes,
                                    std::string* out_err) const;
  bool DownloadSingleFile(const std::string& url,
                          const std::string& dest_part_path,
                          uint64_t base_offset_bytes,
                          uint64_t total_item_bytes,
                          const std::string& item_id,
                          std::string* out_err);
  bool UpsertGamelistEntry(const std::string& sys_dir,
                           const std::string& rom_filename,
                           const DownloadItem& item,
                           const std::string& rel_image,
                           const std::string& rel_video) const;

  AppConfig cfg_;
  RetroStoreClient* store_ = nullptr;
  bool demo_mode_ = false;

  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::vector<DownloadItem> items_;
  std::vector<RetroGame> completed_;
  uint64_t seq_ = 0;

  std::atomic<bool> running_{false};
  std::atomic<bool> paused_{false};
  std::atomic<bool> cancel_current_{false};
  std::string active_item_id_;
  std::thread worker_;
};

}  // namespace kk
