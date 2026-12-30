#pragma once

#include <SDL.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kk {

// Lightweight in-app MP4 preview player using ROCKNIX's system FFmpeg + SDL2 audio.
// Decodes off the main UI thread, plays audio at low volume by default with instant
// mute/unmute, and releases audio + decode thread immediately on Stop().
class VideoPreviewPlayer {
 public:
  VideoPreviewPlayer() = default;
  ~VideoPreviewPlayer();

  bool Start(const std::string& video_path, int max_w, int max_h, bool muted);
  void Stop();

  void SetMuted(bool muted);
  bool IsMuted() const { return muted_.load(); }
  bool IsActive() const { return active_.load(); }
  bool HasFrame() const { return has_frame_.load(); }
  float Progress() const { return progress_.load(); }
  const std::string& ActivePath() const { return active_path_; }

  // Uploads any newly decoded frame to an SDL_Texture owned by this player and returns it.
  SDL_Texture* GetTexture(SDL_Renderer* ren, int* out_w = nullptr, int* out_h = nullptr);
  void DestroyTexture();

 private:
  void DecodeLoop(std::string path, int max_w, int max_h);

  std::atomic<bool> active_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> muted_{false};
  std::atomic<bool> has_frame_{false};
  std::atomic<float> progress_{0.0f};
  std::string active_path_;

  std::thread worker_;
  std::mutex frame_mu_;
  std::vector<uint8_t> frame_rgba_;
  int frame_w_ = 0;
  int frame_h_ = 0;
  bool frame_dirty_ = false;

  SDL_Texture* tex_ = nullptr;
  int tex_w_ = 0;
  int tex_h_ = 0;
};

}  // namespace kk
