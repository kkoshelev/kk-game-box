#include "download_manager.h"
#include "config.h"
#include "retro_runner.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <curl/curl.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace kk {

namespace {

std::string XmlEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 16);
  for (char c : in) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out.push_back(c); break;
    }
  }
  return out;
}

bool IsSafeRelSubpath(const std::string& rel) {
  if (rel.empty() || rel[0] == '/' || rel[0] == '\\') return false;
  fs::path p(rel);
  for (const auto& part : p) {
    if (part == "..") return false;
  }
  return true;
}

std::string SafeFileStem(const std::string& filename) {
  fs::path p(filename);
  std::string s = p.stem().string();
  return s.empty() ? "game" : s;
}

std::string ExtractExtLower(const std::string& path, const std::string& fallback) {
  fs::path p(path);
  std::string e = p.extension().string();
  if (e.empty() || e.size() > 6) return fallback;
  std::transform(e.begin(), e.end(), e.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return e;
}

uint16_t ReadLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// Validates every entry in a ZIP archive's Central Directory against path traversal and symlinks
// before extracting with `unzip`.
bool ValidateZipEntriesSafe(const fs::path& zip_path, std::string* out_err) {
  std::ifstream in(zip_path, std::ios::binary | std::ios::ate);
  if (!in) {
    if (out_err) *out_err = "Could not open downloaded archive";
    return false;
  }
  std::streamoff fsize = in.tellg();
  if (fsize < 22) {
    if (out_err) *out_err = "Downloaded archive is truncated or corrupt";
    return false;
  }

  // Locate End of Central Directory (PK\x05\x06) within the trailing 64 KiB + 22 bytes
  std::streamoff search_len = std::min<std::streamoff>(fsize, 65557);
  std::vector<uint8_t> tail(static_cast<size_t>(search_len));
  in.seekg(fsize - search_len, std::ios::beg);
  in.read(reinterpret_cast<char*>(tail.data()), search_len);
  if (!in) {
    if (out_err) *out_err = "Failed reading archive footer";
    return false;
  }

  std::streamoff eocd_rel = -1;
  for (std::streamoff pos = search_len - 22; pos >= 0; --pos) {
    if (tail[static_cast<size_t>(pos)] == 0x50 &&
        tail[static_cast<size_t>(pos + 1)] == 0x4B &&
        tail[static_cast<size_t>(pos + 2)] == 0x05 &&
        tail[static_cast<size_t>(pos + 3)] == 0x06) {
      eocd_rel = pos;
      break;
    }
  }
  if (eocd_rel < 0) {
    if (out_err) *out_err = "Invalid ZIP archive (missing EOCD)";
    return false;
  }

  const uint8_t* ep = tail.data() + eocd_rel;
  uint16_t entry_count = ReadLe16(ep + 10);
  uint32_t cd_size = ReadLe32(ep + 12);
  uint32_t cd_offset = ReadLe32(ep + 16);
  if (entry_count == 0 || static_cast<std::streamoff>(cd_offset) + cd_size > fsize) {
    if (out_err) *out_err = "Invalid ZIP central directory";
    return false;
  }

  std::vector<uint8_t> cd(cd_size);
  in.seekg(static_cast<std::streamoff>(cd_offset), std::ios::beg);
  in.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cd_size));
  if (!in) {
    if (out_err) *out_err = "Failed reading ZIP central directory";
    return false;
  }

  size_t off = 0;
  for (uint16_t i = 0; i < entry_count; ++i) {
    if (off + 46 > cd.size()) {
      if (out_err) *out_err = "Truncated ZIP central directory entry";
      return false;
    }
    const uint8_t* p = cd.data() + off;
    if (ReadLe32(p) != 0x02014B50u) {
      if (out_err) *out_err = "Corrupt ZIP central directory header";
      return false;
    }
    uint16_t name_len = ReadLe16(p + 28);
    uint16_t extra_len = ReadLe16(p + 30);
    uint16_t comment_len = ReadLe16(p + 32);
    uint32_t ext_attr = ReadLe32(p + 38);
    if (off + 46 + name_len + extra_len + comment_len > cd.size()) {
      if (out_err) *out_err = "Truncated ZIP entry metadata";
      return false;
    }
    std::string name(reinterpret_cast<const char*>(p + 46), name_len);
    if (name.empty() || name.find('\0') != std::string::npos ||
        name.find('\\') != std::string::npos || !IsSafeRelSubpath(name)) {
      if (out_err) *out_err = "Blocked unsafe path inside ZIP archive";
      return false;
    }
    // Reject Unix symlinks inside ZIP archives (S_IFLNK == 0120000)
    uint32_t unix_mode = (ext_attr >> 16) & 0170000u;
    if (unix_mode == 0120000u) {
      if (out_err) *out_err = "Blocked symlink inside ZIP archive";
      return false;
    }
    off += 46 + name_len + extra_len + comment_len;
  }
  return true;
}

bool ExtractZipToDir(const fs::path& zip_path, const fs::path& dest_dir, std::string* out_err) {
  std::string zip_s = zip_path.string();
  std::string dest_s = dest_dir.string();
  char cmd[] = "unzip";
  char flags[] = "-oq";
  char dflag[] = "-d";
  char* argv[] = {cmd, flags, zip_s.data(), dflag, dest_s.data(), nullptr};

  pid_t pid = fork();
  if (pid < 0) {
    if (out_err) *out_err = "Failed to fork unzip";
    return false;
  }
  if (pid == 0) {
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    execvp(argv[0], argv);
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    if (out_err) *out_err = "unzip waitpid failed";
    return false;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    if (out_err) *out_err = "Failed to extract game archive (unzip error)";
    return false;
  }
  return true;
}

}  // namespace

DownloadManager::DownloadManager(const AppConfig& cfg, RetroStoreClient* store, bool demo_mode)
    : cfg_(cfg), store_(store), demo_mode_(demo_mode) {}

DownloadManager::~DownloadManager() {
  Stop();
}

void DownloadManager::Start() {
  if (demo_mode_ || running_.exchange(true)) return;
  worker_ = std::thread(&DownloadManager::WorkerLoop, this);
}

void DownloadManager::Stop() {
  if (!running_.exchange(false)) return;
  cancel_current_.store(true);
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void DownloadManager::SetPaused(bool paused) {
  paused_.store(paused);
  cv_.notify_all();
}

void DownloadManager::UpdateConfig(const AppConfig& cfg) {
  std::lock_guard<std::mutex> lk(mu_);
  cfg_ = cfg;
}

std::string DownloadManager::SelectWritableRomRoot(const AppConfig& cfg, uint64_t needed_bytes,
                                                   std::string* out_err) const {
  std::error_code ec;
  auto roots = OrderedDownloadRomRoots(cfg);
  bool any_writable = false;
  bool any_space_fail = false;

  for (const auto& root : roots) {
    if (root.empty()) continue;
    if (!fs::exists(root, ec)) {
      fs::create_directories(root, ec);
      if (ec) continue;
    }
    // Quick writability test
    fs::path probe = fs::path(root) / ".kk_write_probe";
    std::ofstream f(probe, std::ios::trunc);
    if (!f) continue;
    f.close();
    fs::remove(probe, ec);
    any_writable = true;

    StorageInfo st = QueryStorageInfo({root});
    if (st.valid && needed_bytes > 0 &&
        st.free_bytes < (needed_bytes + kStorageSafetyReserveBytes)) {
      any_space_fail = true;
      continue;  // In Auto mode, spill cleanly to the next distinct card (e.g. TF2 -> TF1)!
    }
    return root;
  }

  if (out_err) {
    if (any_space_fail) {
      if (cfg.download_storage_mode == DownloadStorageMode::ExternalTf2) {
        *out_err = "Not enough space on External (TF2)";
      } else if (cfg.download_storage_mode == DownloadStorageMode::InternalTf1) {
        *out_err = "Not enough space on Internal (TF1)";
      } else {
        *out_err = "Not enough SD storage space";
      }
    } else if (!any_writable) {
      *out_err = "Target storage card is not mounted or read-only";
    }
  }
  return "";
}

bool DownloadManager::Enqueue(const StoreGame& game, const std::string& cached_art_path,
                              const std::string& rom_folder, std::string* out_err) {
  std::string id = game.system_id + "/" + game.game_id;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& it : items_) {
      if (it.id == id) {
        if (out_err) *out_err = "Already in download queue";
        return false;
      }
    }

    // Per-card free-space simulation respecting download_storage_mode (supports TF2 -> TF1 spill!)
    if (game.size_bytes > 0) {
      auto roots = OrderedDownloadRomRoots(cfg_);
      std::vector<uint64_t> avail_per_root;
      bool any_valid_fs = false;
      for (const auto& r : roots) {
        StorageInfo st = QueryStorageInfo({r});
        if (st.valid) {
          any_valid_fs = true;
          uint64_t usable = (st.free_bytes > kStorageSafetyReserveBytes)
                                ? (st.free_bytes - kStorageSafetyReserveBytes)
                                : 0;
          avail_per_root.push_back(usable);
        }
      }
      if (any_valid_fs) {
        auto place_bytes = [&](uint64_t sz) -> bool {
          for (auto& avail : avail_per_root) {
            if (avail >= sz) {
              avail -= sz;
              return true;
            }
          }
          return false;
        };
        for (const auto& it : items_) {
          if (it.status == DownloadStatus::Queued || it.status == DownloadStatus::Downloading ||
              it.status == DownloadStatus::Paused) {
            uint64_t rem = (it.total_bytes > it.downloaded_bytes)
                               ? (it.total_bytes - it.downloaded_bytes)
                               : 0;
            if (rem > 0) (void)place_bytes(rem);
          }
        }
        if (!place_bytes(game.size_bytes)) {
          if (out_err) {
            std::string where =
                (cfg_.download_storage_mode == DownloadStorageMode::ExternalTf2)
                    ? "External (TF2)"
                    : ((cfg_.download_storage_mode == DownloadStorageMode::InternalTf1)
                           ? "Internal (TF1)"
                           : "SD storage");
            *out_err = "Not enough space on " + where + " (" + FormatBytes(game.size_bytes) +
                       " needed) — free up games in Retro or Settings";
          }
          return false;
        }
      }
    }

    DownloadItem item;
    item.id = id;
    item.system_id = game.system_id;
    item.rom_folder = rom_folder.empty() ? game.system_id : rom_folder;
    item.system_name = game.system_name.empty() ? game.system_id : game.system_name;
    item.game_id = game.game_id;
    item.title = game.title;
    item.filename = game.filename;
    item.boxart_path = cached_art_path;
    item.boxart_uri = game.boxart_uri;
    item.video_uri = game.video_uri;
    item.download_uri = game.download_uri;
    item.is_directory = game.is_directory;
    item.archive_format = game.archive_format;
    item.year = (game.release_year > 0) ? std::to_string(game.release_year) : "";
    item.genre = game.genre;
    item.players = game.players;
    item.description = game.description;
    item.files = game.files;
    item.total_bytes = game.size_bytes;
    item.status = DownloadStatus::Queued;
    items_.push_back(std::move(item));
    ++seq_;
  }
  cv_.notify_all();
  return true;
}

bool DownloadManager::CancelOrRemove(const std::string& item_id) {
  bool removed = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (active_item_id_ == item_id) {
      cancel_current_.store(true);
      removed = true;
    } else {
      auto it = std::remove_if(items_.begin(), items_.end(),
                               [&](const DownloadItem& d) { return d.id == item_id; });
      if (it != items_.end()) {
        items_.erase(it, items_.end());
        ++seq_;
        removed = true;
      }
    }
  }
  cv_.notify_all();
  return removed;
}

void DownloadManager::CancelAll() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!active_item_id_.empty()) {
      cancel_current_.store(true);
    }
    items_.erase(std::remove_if(items_.begin(), items_.end(),
                                [&](const DownloadItem& d) { return d.id != active_item_id_; }),
                 items_.end());
    ++seq_;
  }
  cv_.notify_all();
}

bool DownloadManager::RetryFailed(const std::string& item_id) {
  bool found = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& it : items_) {
      if (it.id == item_id && it.status == DownloadStatus::Failed) {
        it.status = DownloadStatus::Queued;
        it.error_msg.clear();
        it.downloaded_bytes = 0;
        it.progress_0_1 = 0.0f;
        it.speed_bps = 0.0;
        it.eta_secs = 0;
        ++seq_;
        found = true;
        break;
      }
    }
  }
  if (found) cv_.notify_all();
  return found;
}

DownloadSnapshot DownloadManager::GetSnapshot() const {
  std::lock_guard<std::mutex> lk(mu_);
  DownloadSnapshot snap;
  snap.items = items_;
  snap.seq = seq_;
  for (const auto& it : items_) {
    if (it.status == DownloadStatus::Downloading || it.status == DownloadStatus::Paused) {
      snap.any_active = true;
      snap.active_progress = it.progress_0_1;
      ++snap.active_count;
    } else if (it.status == DownloadStatus::Queued) {
      snap.any_active = true;
      ++snap.active_count;
    } else if (it.status == DownloadStatus::Failed) {
      snap.any_failed = true;
      ++snap.active_count;
    }
  }
  return snap;
}

bool DownloadManager::FindState(const std::string& system_id, const std::string& game_id,
                                DownloadStatus* out_status, float* out_progress) const {
  std::string id = system_id + "/" + game_id;
  std::lock_guard<std::mutex> lk(mu_);
  for (const auto& it : items_) {
    if (it.id == id) {
      if (out_status) *out_status = it.status;
      if (out_progress) *out_progress = it.progress_0_1;
      return true;
    }
  }
  return false;
}

std::vector<RetroGame> DownloadManager::TakeCompletedGames() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<RetroGame> out;
  out.swap(completed_);
  return out;
}

bool DownloadManager::DownloadSingleFile(const std::string& url,
                                         const std::string& dest_part_path,
                                         uint64_t base_offset_bytes,
                                         uint64_t total_item_bytes,
                                         const std::string& item_id,
                                         std::string* out_err) {
  std::error_code ec;
  fs::path p(dest_part_path);
  if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);

  FILE* fp = std::fopen(dest_part_path.c_str(), "wb");
  if (!fp) {
    if (out_err) *out_err = "Cannot open destination file for writing";
    return false;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    std::fclose(fp);
    fs::remove(dest_part_path, ec);
    if (out_err) *out_err = "Failed to initialize libcurl";
    return false;
  }

  struct DlCtx {
    FILE* fp = nullptr;
    DownloadManager* mgr = nullptr;
    std::string item_id;
    uint64_t base_bytes = 0;
    uint64_t total_bytes = 0;
    std::chrono::steady_clock::time_point last_ui = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_spd = std::chrono::steady_clock::now();
    uint64_t last_spd_bytes = 0;
    double ema_bps = 0.0;
    bool paused_abort = false;
    bool write_error = false;
  };

  DlCtx ctx;
  ctx.fp = fp;
  ctx.mgr = this;
  ctx.item_id = item_id;
  ctx.base_bytes = base_offset_bytes;
  ctx.total_bytes = total_item_bytes;

  auto write_cb = +[](char* ptr, size_t size, size_t nmemb, void* userdata) -> size_t {
    auto* c = static_cast<DlCtx*>(userdata);
    if (!c->mgr->running_.load() || c->mgr->cancel_current_.load()) return 0;
    if (c->mgr->paused_.load()) {
      c->paused_abort = true;
      return 0;
    }
    size_t w = std::fwrite(ptr, size, nmemb, c->fp);
    if (w != nmemb) {
      c->write_error = true;
      return 0;
    }
    return w * size;
  };

  auto prog_cb = +[](void* clientp, curl_off_t dltotal, curl_off_t dlnow,
                     curl_off_t, curl_off_t) -> int {
    auto* c = static_cast<DlCtx*>(clientp);
    if (!c->mgr->running_.load() || c->mgr->cancel_current_.load()) return 1;
    if (c->mgr->paused_.load()) {
      c->paused_abort = true;
      return 1;
    }
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - c->last_ui).count();
    if (ms < 250) return 0;
    c->last_ui = now;

    uint64_t cur_bytes = c->base_bytes + static_cast<uint64_t>(std::max<curl_off_t>(0, dlnow));
    uint64_t tot_bytes = c->total_bytes;
    if (tot_bytes == 0 && dltotal > 0) tot_bytes = c->base_bytes + static_cast<uint64_t>(dltotal);

    double spd_dt = std::chrono::duration<double>(now - c->last_spd).count();
    if (spd_dt >= 0.4) {
      double inst_bps = static_cast<double>(cur_bytes >= c->last_spd_bytes
                                                ? (cur_bytes - c->last_spd_bytes)
                                                : 0) /
                        spd_dt;
      c->ema_bps = (c->ema_bps <= 0.0) ? inst_bps : (0.7 * c->ema_bps + 0.3 * inst_bps);
      c->last_spd = now;
      c->last_spd_bytes = cur_bytes;
    }

    float prog = (tot_bytes > 0)
                     ? std::clamp(static_cast<float>(cur_bytes) / static_cast<float>(tot_bytes),
                                  0.0f, 0.99f)
                     : 0.0f;
    int eta = (c->ema_bps > 1024.0 && tot_bytes > cur_bytes)
                  ? static_cast<int>(static_cast<double>(tot_bytes - cur_bytes) / c->ema_bps)
                  : 0;

    std::lock_guard<std::mutex> lk(c->mgr->mu_);
    for (auto& it : c->mgr->items_) {
      if (it.id == c->item_id) {
        it.downloaded_bytes = cur_bytes;
        if (tot_bytes > 0) it.total_bytes = tot_bytes;
        it.progress_0_1 = prog;
        it.speed_bps = c->ema_bps;
        it.eta_secs = eta;
        ++c->mgr->seq_;
        break;
      }
    }
    return 0;
  };

  std::string tok = store_ ? store_->Token() : EffectiveRetroToken(cfg_);
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, "Connection: close");
  if (!tok.empty()) {
    std::string auth = "Authorization: Bearer " + tok;
    hdrs = curl_slist_append(hdrs, auth.c_str());
  }

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, prog_cb);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);

  CURLcode res = curl_easy_perform(curl);
  long http_code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(curl);
  std::fclose(fp);

  if (ctx.paused_abort) {
    fs::remove(dest_part_path, ec);
    if (out_err) *out_err = "__PAUSED__";
    return false;
  }
  if (!running_.load() || cancel_current_.load()) {
    fs::remove(dest_part_path, ec);
    if (out_err) *out_err = "__CANCELLED__";
    return false;
  }
  if (ctx.write_error) {
    fs::remove(dest_part_path, ec);
    if (out_err) *out_err = "SD card write failed (check free space)";
    return false;
  }
  if (res != CURLE_OK || http_code < 200 || http_code >= 300) {
    fs::remove(dest_part_path, ec);
    if (out_err) {
      if (http_code == 401 || http_code == 403) *out_err = "Not authorized";
      else if (http_code == 404) *out_err = "File missing on server";
      else *out_err = "Download interrupted — press (A) to retry";
    }
    return false;
  }
  return true;
}

bool DownloadManager::UpsertGamelistEntry(const std::string& sys_dir,
                                          const std::string& rom_filename,
                                          const DownloadItem& item,
                                          const std::string& rel_image,
                                          const std::string& rel_video) const {
  std::error_code ec;
  fs::path xml_path = fs::path(sys_dir) / "gamelist.xml";
  std::string content;
  if (fs::exists(xml_path, ec)) {
    std::ifstream in(xml_path, std::ios::binary);
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      content = ss.str();
    }
  }

  std::string rel_rom = "./" + rom_filename;
  std::string path_needle = "<path>" + XmlEscape(rel_rom) + "</path>";

  // Remove any existing <game> block matching this ROM path
  auto found = content.find(path_needle);
  if (found != std::string::npos) {
    auto g1 = content.rfind("<game", found);
    auto g2 = content.find("</game>", found);
    if (g1 != std::string::npos && g2 != std::string::npos) {
      size_t end = g2 + 7;
      while (end < content.size() && (content[end] == '\r' || content[end] == '\n')) ++end;
      content.erase(g1, end - g1);
    }
  }

  std::ostringstream entry;
  entry << "  <game>\n";
  entry << "    <path>" << XmlEscape(rel_rom) << "</path>\n";
  entry << "    <name>" << XmlEscape(item.title) << "</name>\n";
  if (!item.description.empty()) {
    entry << "    <desc>" << XmlEscape(item.description) << "</desc>\n";
  }
  if (!rel_image.empty()) {
    entry << "    <image>" << XmlEscape(rel_image) << "</image>\n";
  }
  if (!rel_video.empty()) {
    entry << "    <video>" << XmlEscape(rel_video) << "</video>\n";
  }
  if (!item.year.empty() && item.year.size() == 4) {
    entry << "    <releasedate>" << item.year << "0101T000000</releasedate>\n";
  }
  if (!item.genre.empty()) {
    entry << "    <genre>" << XmlEscape(item.genre) << "</genre>\n";
  }
  if (!item.players.empty()) {
    entry << "    <players>" << XmlEscape(item.players) << "</players>\n";
  }
  entry << "  </game>\n";

  auto close_pos = content.rfind("</gameList>");
  if (close_pos != std::string::npos) {
    content.insert(close_pos, entry.str());
  } else {
    content = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<gameList>\n" + entry.str() + "</gameList>\n";
  }

  std::string tmp = xml_path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << content;
  }
  fs::rename(tmp, xml_path, ec);
  return !ec;
}

void DownloadManager::WorkerLoop() {
  while (running_.load()) {
    DownloadItem cur;
    bool have_item = false;

    {
      std::unique_lock<std::mutex> lk(mu_);
      cv_.wait_for(lk, std::chrono::milliseconds(400), [&]() {
        if (!running_.load()) return true;
        if (paused_.load()) return false;
        for (const auto& it : items_) {
          if (it.status == DownloadStatus::Queued || it.status == DownloadStatus::Paused) return true;
        }
        return false;
      });
      if (!running_.load()) break;
      if (paused_.load()) continue;

      for (auto& it : items_) {
        if (it.status == DownloadStatus::Queued || it.status == DownloadStatus::Paused) {
          it.status = DownloadStatus::Downloading;
          it.error_msg.clear();
          active_item_id_ = it.id;
          cancel_current_.store(false);
          cur = it;
          ++seq_;
          have_item = true;
          break;
        }
      }
    }

    if (!have_item) continue;

    // Fetch full detail if download_uri / files[] aren't loaded yet
    if (store_ && (cur.download_uri.empty() && cur.files.empty())) {
      StoreGame detail;
      StoreError derr;
      if (store_->FetchGameDetail(cur.system_id, cur.game_id, &detail, &derr)) {
        cur.download_uri = detail.download_uri;
        cur.files = detail.files;
        cur.video_uri = detail.video_uri;
        cur.is_directory = cur.is_directory || detail.is_directory;
        if (cur.archive_format.empty()) cur.archive_format = detail.archive_format;
        if (cur.description.empty()) cur.description = detail.description;
        if (cur.total_bytes == 0) cur.total_bytes = detail.size_bytes;
        if (cur.filename.empty()) cur.filename = detail.filename;
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& it : items_) {
          if (it.id == cur.id) {
            it.download_uri = cur.download_uri;
            it.files = cur.files;
            it.video_uri = cur.video_uri;
            it.is_directory = cur.is_directory;
            it.archive_format = cur.archive_format;
            it.description = cur.description;
            it.total_bytes = cur.total_bytes;
            it.filename = cur.filename;
            break;
          }
        }
      }
    }

    AppConfig cfg_copy;
    {
      std::lock_guard<std::mutex> lk(mu_);
      cfg_copy = cfg_;
    }

    std::string root_err;
    // Directory bundles need ~2x free space transiently while extracting the downloaded .zip
    uint64_t space_needed = cur.is_directory ? (cur.total_bytes * 2) : cur.total_bytes;
    std::string rom_root = SelectWritableRomRoot(cfg_copy, space_needed, &root_err);
    if (rom_root.empty()) {
      std::lock_guard<std::mutex> lk(mu_);
      for (auto& it : items_) {
        if (it.id == cur.id) {
          it.status = DownloadStatus::Failed;
          it.error_msg = root_err.empty() ? "Not enough SD storage space" : root_err;
          ++seq_;
          break;
        }
      }
      active_item_id_.clear();
      continue;
    }

    std::string folder = cur.rom_folder.empty() ? cur.system_id : cur.rom_folder;
    std::string sys_dir = rom_root + "/" + folder;
    std::error_code ec;
    fs::create_directories(sys_dir, ec);

    std::string base_url = store_ ? store_->BaseUrl() : EffectiveRetroApiBase(cfg_);
    while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();

    // Build part list (single file or multi-disc .m3u + .discs/*.chd)
    std::vector<StoreFilePart> parts = cur.files;
    if (parts.empty()) {
      StoreFilePart single;
      single.filename = cur.filename;
      single.size_bytes = cur.total_bytes;
      single.download_uri = cur.download_uri.empty()
                                ? ("/api/retro/systems/" + RetroStoreClient::UrlEncode(cur.system_id) +
                                   "/games/" + RetroStoreClient::UrlEncode(cur.game_id) + ":download")
                                : cur.download_uri;
      parts.push_back(std::move(single));
    }

    std::vector<std::pair<std::string, std::string>> staged_renames;  // (part_path, final_path)
    uint64_t done_base = 0;
    bool ok = true;
    bool paused_mid = false;
    bool cancelled = false;
    std::string err_msg;

    if (cur.is_directory) {
      if (!IsSafeRelSubpath(cur.filename) || cur.filename.find('/') != std::string::npos) {
        ok = false;
        err_msg = "Invalid directory name from server";
      } else {
        std::string dl_uri = cur.download_uri.empty()
                                 ? ("/api/retro/systems/" + RetroStoreClient::UrlEncode(cur.system_id) +
                                    "/games/" + RetroStoreClient::UrlEncode(cur.game_id) + ":download")
                                 : cur.download_uri;
        std::string url = (dl_uri.rfind("http", 0) == 0) ? dl_uri : (base_url + dl_uri);
        fs::path zip_part = fs::path(sys_dir) / ("." + cur.filename + ".zip.part");
        if (!DownloadSingleFile(url, zip_part.string(), 0, cur.total_bytes, cur.id, &err_msg)) {
          ok = false;
          if (err_msg == "__PAUSED__") paused_mid = true;
          else if (err_msg == "__CANCELLED__") cancelled = true;
        } else {
          fs::path stage_dir = fs::path(sys_dir) / ("." + cur.filename + ".stage");
          fs::remove_all(stage_dir, ec);
          fs::create_directories(stage_dir, ec);

          if (!ValidateZipEntriesSafe(zip_part, &err_msg) ||
              !ExtractZipToDir(zip_part, stage_dir, &err_msg)) {
            ok = false;
          } else {
            fs::path extracted = stage_dir / cur.filename;
            fs::path src_dir = (fs::exists(extracted, ec) && fs::is_directory(extracted, ec))
                                   ? extracted
                                   : stage_dir;
            fs::path final_dir = fs::path(sys_dir) / cur.filename;
            if (fs::exists(final_dir, ec)) fs::remove_all(final_dir, ec);
            fs::rename(src_dir, final_dir, ec);
            if (ec) {
              ok = false;
              err_msg = "Failed to finalize extracted game folder";
            } else {
              // Compute true extracted size and register ScummVM target/stub automatically
              uint64_t total_sz = 0;
              for (const auto& entry : fs::recursive_directory_iterator(final_dir, ec)) {
                if (entry.is_regular_file(ec)) total_sz += entry.file_size(ec);
              }
              done_base = (total_sz > 0) ? total_sz : cur.total_bytes;
              if (cur.system_id == "scummvm") {
                std::string reg_err;
                if (!RetroRunner::EnsureScummVmStub(final_dir.string(), nullptr, &reg_err)) {
                  std::fprintf(stderr, "[store] ScummVM post-install registration note: %s\n",
                               reg_err.c_str());
                }
              }
            }
          }
          fs::remove_all(stage_dir, ec);
          fs::remove(zip_part, ec);
        }
        if (!ok && !paused_mid) {
          fs::remove(zip_part, ec);
        }
      }
    } else {
      for (const auto& part : parts) {
        if (!IsSafeRelSubpath(part.filename)) {
          ok = false;
          err_msg = "Invalid filename from server";
          break;
        }
        fs::path final_p = fs::path(sys_dir) / part.filename;
        fs::path part_p = final_p.parent_path() / ("." + final_p.filename().string() + ".part");
        std::string url = (part.download_uri.rfind("http", 0) == 0)
                              ? part.download_uri
                              : (base_url + part.download_uri);

        if (!DownloadSingleFile(url, part_p.string(), done_base, cur.total_bytes, cur.id, &err_msg)) {
          ok = false;
          if (err_msg == "__PAUSED__") paused_mid = true;
          else if (err_msg == "__CANCELLED__") cancelled = true;
          break;
        }
        staged_renames.emplace_back(part_p.string(), final_p.string());
        uint64_t fsz = fs::file_size(part_p, ec);
        done_base += (fsz > 0) ? fsz : part.size_bytes;
      }
    }

    if (!ok) {
      for (const auto& sr : staged_renames) fs::remove(sr.first, ec);
      std::lock_guard<std::mutex> lk(mu_);
      if (cancelled || !running_.load()) {
        items_.erase(std::remove_if(items_.begin(), items_.end(),
                                    [&](const DownloadItem& d) { return d.id == cur.id; }),
                     items_.end());
      } else if (paused_mid) {
        for (auto& it : items_) {
          if (it.id == cur.id) {
            it.status = DownloadStatus::Paused;
            it.speed_bps = 0.0;
            it.eta_secs = 0;
            break;
          }
        }
      } else {
        for (auto& it : items_) {
          if (it.id == cur.id) {
            it.status = DownloadStatus::Failed;
            it.speed_bps = 0.0;
            it.eta_secs = 0;
            it.error_msg = err_msg.empty() ? "Download failed" : err_msg;
            break;
          }
        }
      }
      active_item_id_.clear();
      ++seq_;
      continue;
    }

    // Atomic rename all staged ROM parts into place
    for (const auto& sr : staged_renames) {
      fs::rename(sr.first, sr.second, ec);
      if (ec) {
        ok = false;
        err_msg = "Failed to finalize ROM file";
        break;
      }
    }

    if (!ok) {
      for (const auto& sr : staged_renames) fs::remove(sr.first, ec);
      std::lock_guard<std::mutex> lk(mu_);
      for (auto& it : items_) {
        if (it.id == cur.id) {
          it.status = DownloadStatus::Failed;
          it.error_msg = err_msg;
          break;
        }
      }
      active_item_id_.clear();
      ++seq_;
      continue;
    }

    // Best-effort persist boxart + video alongside the ROM so it works 100% offline!
    std::string stem = SafeFileStem(cur.filename);
    std::string local_img_abs, local_img_rel;
    std::string local_vid_abs, local_vid_rel;

    if (store_ && !cur.boxart_uri.empty()) {
      std::string cached_art;
      if (store_->FetchMediaToCache(cur.boxart_uri, "images", &cached_art, &cancel_current_)) {
        std::string ext = ExtractExtLower(cached_art, ".png");
        fs::path img_dir = fs::path(sys_dir) / "images";
        fs::create_directories(img_dir, ec);
        fs::path dst_img = img_dir / (stem + "-thumb" + ext);
        fs::copy_file(cached_art, dst_img, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
          local_img_abs = dst_img.string();
          local_img_rel = "./images/" + dst_img.filename().string();
        }
      }
    }

    if (store_ && !cur.video_uri.empty() && cfg_.retro_video_previews) {
      std::string cached_vid;
      if (store_->FetchMediaToCache(cur.video_uri, "videos", &cached_vid, &cancel_current_)) {
        fs::path vid_dir = fs::path(sys_dir) / "videos";
        fs::create_directories(vid_dir, ec);
        fs::path dst_vid = vid_dir / (stem + ".mp4");
        fs::copy_file(cached_vid, dst_vid, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
          local_vid_abs = dst_vid.string();
          local_vid_rel = "./videos/" + dst_vid.filename().string();
        }
      }
    }

    UpsertGamelistEntry(sys_dir, cur.filename, cur, local_img_rel, local_vid_rel);

    RetroGame rg;
    rg.rom_path = (fs::path(sys_dir) / cur.filename).lexically_normal().string();
    rg.system_id = cur.system_id;
    rg.system_name = cur.system_name;
    rg.title = cur.title;
    rg.image_path = local_img_abs;
    rg.video_path = local_vid_abs;
    rg.desc = cur.description;
    rg.year = cur.year;
    rg.genre = cur.genre;
    rg.players = cur.players;
    rg.size_bytes = (done_base > 0) ? done_base : cur.total_bytes;

    {
      std::lock_guard<std::mutex> lk(mu_);
      items_.erase(std::remove_if(items_.begin(), items_.end(),
                                  [&](const DownloadItem& d) { return d.id == cur.id; }),
                   items_.end());
      completed_.push_back(std::move(rg));
      active_item_id_.clear();
      ++seq_;
    }
  }
}

void DownloadManager::PopulateDemoQueue() {
  std::lock_guard<std::mutex> lk(mu_);
  items_.clear();

  DownloadItem d1;
  d1.id = "psx/metal-gear-solid";
  d1.system_id = "psx";
  d1.system_name = "PlayStation";
  d1.game_id = "metal-gear-solid";
  d1.title = "Metal Gear Solid";
  d1.filename = "Metal Gear Solid.m3u";
  d1.total_bytes = 684ULL * 1024ULL * 1024ULL;
  d1.downloaded_bytes = 424ULL * 1024ULL * 1024ULL;
  d1.speed_bps = 4.8 * 1024.0 * 1024.0;
  d1.eta_secs = 54;
  d1.progress_0_1 = 0.62f;
  d1.status = DownloadStatus::Downloading;
  items_.push_back(std::move(d1));

  DownloadItem d2;
  d2.id = "psx/crash-warped";
  d2.system_id = "psx";
  d2.system_name = "PlayStation";
  d2.game_id = "crash-warped";
  d2.title = "Crash Bandicoot: Warped";
  d2.filename = "Crash Bandicoot - Warped.chd";
  d2.total_bytes = 212ULL * 1024ULL * 1024ULL;
  d2.status = DownloadStatus::Queued;
  items_.push_back(std::move(d2));

  DownloadItem d3;
  d3.id = "psx/oddworld-abes";
  d3.system_id = "psx";
  d3.system_name = "PlayStation";
  d3.game_id = "oddworld-abes";
  d3.title = "Oddworld: Abe's Oddysee";
  d3.filename = "Oddworld - Abes Oddysee.chd";
  d3.total_bytes = 445ULL * 1024ULL * 1024ULL;
  d3.status = DownloadStatus::Queued;
  items_.push_back(std::move(d3));

  DownloadItem d4;
  d4.id = "psx/chrono-cross";
  d4.system_id = "psx";
  d4.system_name = "PlayStation";
  d4.game_id = "chrono-cross";
  d4.title = "Chrono Cross (Disc 1)";
  d4.filename = "Chrono Cross.m3u";
  d4.total_bytes = 520ULL * 1024ULL * 1024ULL;
  d4.status = DownloadStatus::Failed;
  d4.error_msg = "Connection timed out";
  items_.push_back(std::move(d4));

  ++seq_;
}

}  // namespace kk
