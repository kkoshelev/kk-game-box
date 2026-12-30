#include "video_preview.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef KK_HAVE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#endif

namespace kk {

VideoPreviewPlayer::~VideoPreviewPlayer() {
  Stop();
  DestroyTexture();
}

void VideoPreviewPlayer::DestroyTexture() {
  if (tex_) {
    SDL_DestroyTexture(tex_);
    tex_ = nullptr;
    tex_w_ = 0;
    tex_h_ = 0;
  }
}

void VideoPreviewPlayer::SetMuted(bool muted) {
  muted_.store(muted);
}

bool VideoPreviewPlayer::Start(const std::string& video_path, int max_w, int max_h, bool muted) {
  Stop();
#ifndef KK_HAVE_FFMPEG
  (void)video_path;
  (void)max_w;
  (void)max_h;
  muted_.store(muted);
  return false;
#else
  if (video_path.empty()) return false;
  muted_.store(muted);
  stop_requested_.store(false);
  has_frame_.store(false);
  progress_.store(0.0f);
  active_path_ = video_path;
  {
    std::lock_guard<std::mutex> lk(frame_mu_);
    frame_dirty_ = false;
    frame_w_ = 0;
    frame_h_ = 0;
  }
  active_.store(true);
  worker_ = std::thread(&VideoPreviewPlayer::DecodeLoop, this, video_path, max_w, max_h);
  return true;
#endif
}

void VideoPreviewPlayer::Stop() {
  stop_requested_.store(true);
  if (worker_.joinable()) {
    worker_.join();
  }
  active_.store(false);
  has_frame_.store(false);
  progress_.store(0.0f);
  active_path_.clear();
}

SDL_Texture* VideoPreviewPlayer::GetTexture(SDL_Renderer* ren, int* out_w, int* out_h) {
  if (!ren || !has_frame_.load()) return nullptr;
  std::lock_guard<std::mutex> lk(frame_mu_);
  if (frame_w_ <= 0 || frame_h_ <= 0 || frame_rgba_.empty()) return nullptr;
  if (!tex_ || tex_w_ != frame_w_ || tex_h_ != frame_h_) {
    DestroyTexture();
    tex_ = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                             frame_w_, frame_h_);
    if (tex_) {
      SDL_SetTextureBlendMode(tex_, SDL_BLENDMODE_NONE);
      SDL_SetTextureScaleMode(tex_, SDL_ScaleModeLinear);
      tex_w_ = frame_w_;
      tex_h_ = frame_h_;
    }
  }
  if (tex_ && frame_dirty_) {
    SDL_UpdateTexture(tex_, nullptr, frame_rgba_.data(), frame_w_ * 4);
    frame_dirty_ = false;
  }
  if (out_w) *out_w = tex_w_;
  if (out_h) *out_h = tex_h_;
  return tex_;
}

void VideoPreviewPlayer::DecodeLoop(std::string path, int max_w, int max_h) {
#ifndef KK_HAVE_FFMPEG
  (void)path;
  (void)max_w;
  (void)max_h;
  active_.store(false);
#else
  AVFormatContext* fmt = nullptr;
  if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) {
    active_.store(false);
    return;
  }
  if (avformat_find_stream_info(fmt, nullptr) < 0) {
    avformat_close_input(&fmt);
    active_.store(false);
    return;
  }

  int v_idx = -1;
  int a_idx = -1;
  for (unsigned i = 0; i < fmt->nb_streams; ++i) {
    auto t = fmt->streams[i]->codecpar->codec_type;
    if (t == AVMEDIA_TYPE_VIDEO && v_idx < 0) v_idx = static_cast<int>(i);
    if (t == AVMEDIA_TYPE_AUDIO && a_idx < 0) a_idx = static_cast<int>(i);
  }
  if (v_idx < 0) {
    avformat_close_input(&fmt);
    active_.store(false);
    return;
  }

  const AVCodec* v_codec = avcodec_find_decoder(fmt->streams[v_idx]->codecpar->codec_id);
  AVCodecContext* v_ctx = v_codec ? avcodec_alloc_context3(v_codec) : nullptr;
  if (!v_ctx || avcodec_parameters_to_context(v_ctx, fmt->streams[v_idx]->codecpar) < 0 ||
      avcodec_open2(v_ctx, v_codec, nullptr) < 0) {
    if (v_ctx) avcodec_free_context(&v_ctx);
    avformat_close_input(&fmt);
    active_.store(false);
    return;
  }

  // Fit target size within max_w x max_h preserving aspect ratio (even dimensions)
  int src_w = std::max(16, v_ctx->width);
  int src_h = std::max(16, v_ctx->height);
  float scale = std::min(static_cast<float>(std::max(64, max_w)) / src_w,
                         static_cast<float>(std::max(64, max_h)) / src_h);
  if (scale > 1.0f) scale = 1.0f;
  int dst_w = std::max(16, (static_cast<int>(std::lround(src_w * scale)) & ~1));
  int dst_h = std::max(16, (static_cast<int>(std::lround(src_h * scale)) & ~1));

  SwsContext* sws = sws_getContext(src_w, src_h, v_ctx->pix_fmt,
                                   dst_w, dst_h, AV_PIX_FMT_RGBA,
                                   SWS_BILINEAR, nullptr, nullptr, nullptr);

  // Optional audio stream setup (low volume ~30% by default, instant mute via atomic)
  AVCodecContext* a_ctx = nullptr;
  SwrContext* swr = nullptr;
  SDL_AudioDeviceID audio_dev = 0;
  constexpr int kOutSampleRate = 44100;
  if (a_idx >= 0) {
    const AVCodec* a_codec = avcodec_find_decoder(fmt->streams[a_idx]->codecpar->codec_id);
    if (a_codec) {
      a_ctx = avcodec_alloc_context3(a_codec);
      if (a_ctx &&
          avcodec_parameters_to_context(a_ctx, fmt->streams[a_idx]->codecpar) >= 0 &&
          avcodec_open2(a_ctx, a_codec, nullptr) >= 0) {
        AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&swr, &out_layout, AV_SAMPLE_FMT_S16, kOutSampleRate,
                                &a_ctx->ch_layout, a_ctx->sample_fmt, a_ctx->sample_rate,
                                0, nullptr) >= 0 &&
            swr_init(swr) >= 0) {
          if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
            SDL_InitSubSystem(SDL_INIT_AUDIO);
          }
          SDL_AudioSpec want{}, have{};
          want.freq = kOutSampleRate;
          want.format = AUDIO_S16SYS;
          want.channels = 2;
          want.samples = 1024;
          audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
          if (audio_dev > 0) {
            SDL_PauseAudioDevice(audio_dev, 0);
          }
        }
      }
    }
  }

  AVPacket* pkt = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  std::vector<uint8_t> tmp_rgba(static_cast<size_t>(dst_w) * dst_h * 4);
  std::vector<int16_t> pcm_buf(8192);

  double duration_sec = (fmt->duration > 0) ? (static_cast<double>(fmt->duration) / AV_TIME_BASE) : 0.0;
  AVRational v_tb = fmt->streams[v_idx]->time_base;
  double fps = av_q2d(fmt->streams[v_idx]->avg_frame_rate);
  if (fps < 5.0 || fps > 120.0) fps = 30.0;
  double frame_period = 1.0 / fps;

  auto clock_start = std::chrono::steady_clock::now();
  double base_pts = -1.0;
  double last_pts = 0.0;

  while (!stop_requested_.load()) {
    int r = av_read_frame(fmt, pkt);
    if (r < 0) {
      // Seamless loop back to start of clip
      if (av_seek_frame(fmt, v_idx, 0, AVSEEK_FLAG_BACKWARD) >= 0) {
        avcodec_flush_buffers(v_ctx);
        if (a_ctx) avcodec_flush_buffers(a_ctx);
        if (audio_dev > 0) SDL_ClearQueuedAudio(audio_dev);
        clock_start = std::chrono::steady_clock::now();
        base_pts = -1.0;
        last_pts = 0.0;
        progress_.store(0.0f);
        continue;
      }
      break;
    }

    if (pkt->stream_index == v_idx && sws) {
      if (avcodec_send_packet(v_ctx, pkt) >= 0) {
        while (!stop_requested_.load() && avcodec_receive_frame(v_ctx, frame) >= 0) {
          double pts = (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                           ? (frame->best_effort_timestamp * av_q2d(v_tb))
                           : (last_pts + frame_period);
          if (base_pts < 0.0) {
            base_pts = pts;
            clock_start = std::chrono::steady_clock::now();
          }
          last_pts = pts;

          uint8_t* dst_slices[1] = {tmp_rgba.data()};
          int dst_stride[1] = {dst_w * 4};
          sws_scale(sws, frame->data, frame->linesize, 0, src_h, dst_slices, dst_stride);

          // Pace frame accurately against wall clock (interruptible in 5ms slices for snappy Stop)
          double target_sec = std::max(0.0, pts - base_pts);
          while (!stop_requested_.load()) {
            double elapsed = std::chrono::duration<double>(
                                 std::chrono::steady_clock::now() - clock_start)
                                 .count();
            double rem = target_sec - elapsed;
            if (rem <= 0.002) break;
            int sleep_ms = std::min(10, std::max(1, static_cast<int>(rem * 1000.0)));
            std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
          }
          if (stop_requested_.load()) break;

          {
            std::lock_guard<std::mutex> lk(frame_mu_);
            frame_rgba_ = tmp_rgba;
            frame_w_ = dst_w;
            frame_h_ = dst_h;
            frame_dirty_ = true;
          }
          has_frame_.store(true);
          if (duration_sec > 0.1) {
            progress_.store(std::clamp(static_cast<float>(pts / duration_sec), 0.0f, 1.0f));
          }
        }
      }
    } else if (pkt->stream_index == a_idx && a_ctx && swr && audio_dev > 0) {
      if (avcodec_send_packet(a_ctx, pkt) >= 0) {
        while (!stop_requested_.load() && avcodec_receive_frame(a_ctx, frame) >= 0) {
          if (muted_.load()) {
            if (SDL_GetQueuedAudioSize(audio_dev) > 0) SDL_ClearQueuedAudio(audio_dev);
            continue;
          }
          // Cap queued audio to ~0.4s so audio never drifts ahead of video
          if (SDL_GetQueuedAudioSize(audio_dev) > static_cast<uint32_t>(kOutSampleRate * 4 * 0.45)) {
            continue;
          }
          int max_out = swr_get_out_samples(swr, frame->nb_samples) + 64;
          if (static_cast<size_t>(max_out * 2) > pcm_buf.size()) {
            pcm_buf.resize(static_cast<size_t>(max_out * 2));
          }
          uint8_t* out_planes[1] = {reinterpret_cast<uint8_t*>(pcm_buf.data())};
          int out_samples = swr_convert(swr, out_planes, max_out,
                                        const_cast<const uint8_t**>(frame->extended_data),
                                        frame->nb_samples);
          if (out_samples > 0) {
            // Low-volume preview attenuation (~30% amplitude so clips feel gentle and non-intrusive)
            int total_s16 = out_samples * 2;
            for (int i = 0; i < total_s16; ++i) {
              pcm_buf[i] = static_cast<int16_t>((static_cast<int32_t>(pcm_buf[i]) * 30) / 100);
            }
            SDL_QueueAudio(audio_dev, pcm_buf.data(), static_cast<uint32_t>(total_s16 * 2));
          }
        }
      }
    }

    av_packet_unref(pkt);
  }

  if (audio_dev > 0) {
    SDL_ClearQueuedAudio(audio_dev);
    SDL_CloseAudioDevice(audio_dev);
  }
  av_frame_free(&frame);
  av_packet_free(&pkt);
  if (swr) swr_free(&swr);
  if (a_ctx) avcodec_free_context(&a_ctx);
  if (sws) sws_freeContext(sws);
  avcodec_free_context(&v_ctx);
  avformat_close_input(&fmt);
  active_.store(false);
#endif
}

}  // namespace kk
