#include "features/support_call/support_call_manager.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_camera.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "rd_log.h"

namespace crossdesk {
namespace {

constexpr int kCallSampleRate = 16000;
constexpr int kAudioFrameSamples = 320;  // 20 ms at 16 kHz
constexpr int kCamOutWidth = 192;
constexpr int kCamOutHeight = 144;

// G.711 u-law encode/decode (ITU-T G.711 standard, zero dependencies).
uint8_t LinearToULaw(int16_t sample) {
  constexpr int kBias = 0x84;
  constexpr int kClip = 32635;
  int sign = (sample >> 8) & 0x80;
  int mag = sign ? -static_cast<int>(sample) : static_cast<int>(sample);
  if (mag > kClip) mag = kClip;
  mag += kBias;
  int exponent = 7;
  for (int mask = 0x4000; (mag & mask) == 0 && exponent > 0; --exponent, mask >>= 1) {}
  int mantissa = (mag >> (exponent + 3)) & 0x0F;
  return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

int16_t ULawToLinear(uint8_t uval) {
  uval = static_cast<uint8_t>(~uval);
  int t = ((uval & 0x0F) << 3) + 0x84;
  t <<= (static_cast<unsigned>(uval & 0x70) >> 4);
  return static_cast<int16_t>((uval & 0x80) ? (0x84 - t) : (t - 0x84));
}

// Standard Base64 encode/decode.
constexpr char kB64Table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64Encode(const uint8_t* data, size_t len) {
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
    if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
    out.push_back(kB64Table[(v >> 18) & 0x3F]);
    out.push_back(kB64Table[(v >> 12) & 0x3F]);
    out.push_back(i + 1 < len ? kB64Table[(v >> 6) & 0x3F] : '=');
    out.push_back(i + 2 < len ? kB64Table[v & 0x3F] : '=');
  }
  return out;
}

std::vector<uint8_t> Base64Decode(const std::string& input) {
  static const std::array<int8_t, 256> kDec = []() {
    std::array<int8_t, 256> t{};
    t.fill(-1);
    for (int i = 0; i < 64; ++i) t[static_cast<uint8_t>(kB64Table[i])] = static_cast<int8_t>(i);
    return t;
  }();
  std::vector<uint8_t> out;
  out.reserve((input.size() * 3) / 4);
  uint32_t buf = 0;
  int bits = 0;
  for (unsigned char c : input) {
    const int8_t val = kDec[c];
    if (val < 0) continue;
    buf = (buf << 6) | static_cast<uint32_t>(val);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFF));
    }
  }
  return out;
}

// Fast 5-bit quantized QOI-lite codec for tiny webcam frames (~5-12 KB for 192x144).
std::vector<uint8_t> CompressRgbFrame(const uint8_t* rgb, int width, int height) {
  const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
  std::vector<uint8_t> out;
  out.reserve(pixels);
  std::array<uint32_t, 64> index{};
  uint8_t pr = 0, pg = 0, pb = 0;
  size_t run = 0;
  for (size_t i = 0; i < pixels; ++i) {
    // Quantize slightly to 6-bit (mask 0xFC) to boost run-length & hash hits dramatically.
    const uint8_t r = static_cast<uint8_t>(rgb[i * 3 + 0] & 0xFC);
    const uint8_t g = static_cast<uint8_t>(rgb[i * 3 + 1] & 0xFC);
    const uint8_t b = static_cast<uint8_t>(rgb[i * 3 + 2] & 0xFC);
    if (r == pr && g == pg && b == pb) {
      ++run;
      if (run == 62 || i + 1 == pixels) {
        out.push_back(static_cast<uint8_t>(0xC0 | (run - 1)));
        run = 0;
      }
      continue;
    }
    if (run > 0) {
      out.push_back(static_cast<uint8_t>(0xC0 | (run - 1)));
      run = 0;
    }
    const uint32_t key = (static_cast<uint32_t>(r) << 16) |
                         (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
    const size_t h = (static_cast<size_t>(r) * 3 + static_cast<size_t>(g) * 5 +
                      static_cast<size_t>(b) * 7) & 63;
    if (index[h] == key) {
      out.push_back(static_cast<uint8_t>(h));
    } else {
      index[h] = key;
      const int dr = (static_cast<int>(r) - static_cast<int>(pr)) >> 2;
      const int dg = (static_cast<int>(g) - static_cast<int>(pg)) >> 2;
      const int db = (static_cast<int>(b) - static_cast<int>(pb)) >> 2;
      if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
        out.push_back(static_cast<uint8_t>(
            0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2)));
      } else {
        out.push_back(0xFE);
        out.push_back(r);
        out.push_back(g);
        out.push_back(b);
      }
    }
    pr = r;
    pg = g;
    pb = b;
  }
  return out;
}

bool DecompressRgbFrame(const std::vector<uint8_t>& in, int width, int height,
                        std::vector<uint8_t>& out_rgb) {
  if (width <= 0 || height <= 0 || width > 640 || height > 480) return false;
  const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
  out_rgb.resize(pixels * 3);
  std::array<uint32_t, 64> index{};
  uint8_t r = 0, g = 0, b = 0;
  size_t pos = 0;
  size_t px = 0;
  while (px < pixels && pos < in.size()) {
    const uint8_t tag = in[pos++];
    if (tag == 0xFE) {
      if (pos + 3 > in.size()) break;
      r = in[pos++];
      g = in[pos++];
      b = in[pos++];
      const size_t h = (static_cast<size_t>(r) * 3 + static_cast<size_t>(g) * 5 +
                        static_cast<size_t>(b) * 7) & 63;
      index[h] = (static_cast<uint32_t>(r) << 16) |
                 (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
      out_rgb[px * 3 + 0] = r;
      out_rgb[px * 3 + 1] = g;
      out_rgb[px * 3 + 2] = b;
      ++px;
    } else if ((tag & 0xC0) == 0xC0) {
      const size_t run = static_cast<size_t>(tag & 0x3F) + 1;
      for (size_t k = 0; k < run && px < pixels; ++k, ++px) {
        out_rgb[px * 3 + 0] = r;
        out_rgb[px * 3 + 1] = g;
        out_rgb[px * 3 + 2] = b;
      }
    } else if ((tag & 0xC0) == 0x40) {
      const int dr = ((tag >> 4) & 0x03) - 2;
      const int dg = ((tag >> 2) & 0x03) - 2;
      const int db = (tag & 0x03) - 2;
      r = static_cast<uint8_t>((static_cast<int>(r) + (dr << 2)) & 0xFF);
      g = static_cast<uint8_t>((static_cast<int>(g) + (dg << 2)) & 0xFF);
      b = static_cast<uint8_t>((static_cast<int>(b) + (db << 2)) & 0xFF);
      const size_t h = (static_cast<size_t>(r) * 3 + static_cast<size_t>(g) * 5 +
                        static_cast<size_t>(b) * 7) & 63;
      index[h] = (static_cast<uint32_t>(r) << 16) |
                 (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
      out_rgb[px * 3 + 0] = r;
      out_rgb[px * 3 + 1] = g;
      out_rgb[px * 3 + 2] = b;
      ++px;
    } else {
      const uint32_t key = index[tag & 0x3F];
      r = static_cast<uint8_t>((key >> 16) & 0xFF);
      g = static_cast<uint8_t>((key >> 8) & 0xFF);
      b = static_cast<uint8_t>(key & 0xFF);
      out_rgb[px * 3 + 0] = r;
      out_rgb[px * 3 + 1] = g;
      out_rgb[px * 3 + 2] = b;
      ++px;
    }
  }
  return px == pixels;
}

void DownscaleRgb24(const uint8_t* src, int src_w, int src_h, int src_pitch,
                    uint8_t* dst, int dst_w, int dst_h) {
  for (int y = 0; y < dst_h; ++y) {
    const int sy = (y * src_h) / dst_h;
    const uint8_t* row = src + static_cast<size_t>(sy) * static_cast<size_t>(src_pitch);
    uint8_t* drow = dst + static_cast<size_t>(y) * static_cast<size_t>(dst_w) * 3;
    for (int x = 0; x < dst_w; ++x) {
      const int sx = (x * src_w) / dst_w;
      drow[x * 3 + 0] = row[sx * 3 + 0];
      drow[x * 3 + 1] = row[sx * 3 + 1];
      drow[x * 3 + 2] = row[sx * 3 + 2];
    }
  }
}

}  // namespace

SupportCallManager::~SupportCallManager() { Stop(); }

bool SupportCallManager::OpenAudio() {
  if (!SDL_WasInit(SDL_INIT_AUDIO)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      std::lock_guard lock(frame_mutex_);
      last_error_ = std::string("No se pudo iniciar el audio: ") + SDL_GetError();
      LOG_WARN("SupportCall: {}", last_error_);
      return false;
    }
  }
  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_S16;
  spec.channels = 1;
  spec.freq = kCallSampleRate;

  if (!playback_stream_) {
    playback_stream_ = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (playback_stream_) {
      SDL_ResumeAudioStreamDevice(playback_stream_);
    } else {
      LOG_WARN("SupportCall: playback audio unavailable: {}", SDL_GetError());
    }
  }
  if (!capture_stream_) {
    capture_stream_ = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, nullptr, nullptr);
    if (capture_stream_) {
      SDL_ResumeAudioStreamDevice(capture_stream_);
    } else {
      LOG_WARN("SupportCall: microphone capture unavailable: {}", SDL_GetError());
    }
  }
  return playback_stream_ != nullptr || capture_stream_ != nullptr;
}

void SupportCallManager::CloseAudio() {
  if (capture_stream_) {
    SDL_DestroyAudioStream(capture_stream_);
    capture_stream_ = nullptr;
  }
  if (playback_stream_) {
    SDL_DestroyAudioStream(playback_stream_);
    playback_stream_ = nullptr;
  }
}

bool SupportCallManager::OpenCamera() {
  if (camera_) return true;
  if (!SDL_WasInit(SDL_INIT_CAMERA)) {
    if (!SDL_InitSubSystem(SDL_INIT_CAMERA)) {
      std::lock_guard lock(frame_mutex_);
      last_error_ = std::string("No se pudo iniciar el subsistema de cámara: ") + SDL_GetError();
      LOG_WARN("SupportCall: {}", last_error_);
      return false;
    }
  }
  int count = 0;
  SDL_CameraID* ids = SDL_GetCameras(&count);
  if (!ids || count <= 0) {
    if (ids) SDL_free(ids);
    std::lock_guard lock(frame_mutex_);
    last_error_ = "No se detectó ninguna cámara web en este equipo.";
    LOG_WARN("SupportCall: {}", last_error_);
    return false;
  }
  SDL_CameraSpec desired{};
  desired.width = 320;
  desired.height = 240;
  desired.framerate_numerator = 15;
  desired.framerate_denominator = 1;
  camera_ = SDL_OpenCamera(ids[0], &desired);
  if (!camera_) {
    camera_ = SDL_OpenCamera(ids[0], nullptr);
  }
  SDL_free(ids);
  if (!camera_) {
    std::lock_guard lock(frame_mutex_);
    last_error_ = std::string("No se pudo abrir la cámara web: ") + SDL_GetError();
    LOG_WARN("SupportCall: {}", last_error_);
    return false;
  }
  LOG_INFO("SupportCall: webcam opened successfully");
  return true;
}

void SupportCallManager::CloseCamera() {
  if (camera_) {
    SDL_CloseCamera(camera_);
    camera_ = nullptr;
  }
  std::lock_guard lock(frame_mutex_);
  local_frame_ = {};
}

bool SupportCallManager::Start(bool enable_mic, bool enable_cam) {
  {
    std::lock_guard lock(frame_mutex_);
    last_error_.clear();
  }
  mic_enabled_.store(enable_mic);
  OpenAudio();
  if (enable_cam) {
    cam_enabled_.store(OpenCamera());
  } else {
    cam_enabled_.store(false);
    CloseCamera();
  }
  active_.store(true);
  last_video_send_ = {};
  LOG_INFO("SupportCall: started (mic={}, cam={})", mic_enabled_.load(), cam_enabled_.load());
  return true;
}

void SupportCallManager::Stop() {
  if (!active_.exchange(false)) return;
  mic_enabled_.store(false);
  cam_enabled_.store(false);
  CloseCamera();
  CloseAudio();
  std::lock_guard lock(frame_mutex_);
  local_frame_ = {};
  remote_frame_ = {};
  LOG_INFO("SupportCall: stopped");
}

void SupportCallManager::SetMicEnabled(bool enabled) {
  mic_enabled_.store(enabled);
}

bool SupportCallManager::SetCamEnabled(bool enabled) {
  if (!active_.load()) {
    cam_enabled_.store(false);
    return false;
  }
  if (enabled) {
    const bool ok = OpenCamera();
    cam_enabled_.store(ok);
    return ok;
  }
  cam_enabled_.store(false);
  CloseCamera();
  return true;
}

void SupportCallManager::Poll(const SendPacketFn& send_packet) {
  if (!active_.load()) return;

  // 1. Drain captured microphone audio in 20 ms chunks (320 samples -> 320 bytes u-law).
  if (capture_stream_) {
    std::array<int16_t, kAudioFrameSamples> pcm{};
    const int chunk_bytes = kAudioFrameSamples * static_cast<int>(sizeof(int16_t));
    int sent_chunks = 0;
    while (SDL_GetAudioStreamAvailable(capture_stream_) >= chunk_bytes && sent_chunks < 4) {
      const int got = SDL_GetAudioStreamData(capture_stream_, pcm.data(), chunk_bytes);
      if (got < chunk_bytes) break;
      ++sent_chunks;
      if (!mic_enabled_.load()) continue;
      std::array<uint8_t, kAudioFrameSamples> ulaw{};
      for (int i = 0; i < kAudioFrameSamples; ++i) {
        ulaw[static_cast<size_t>(i)] = LinearToULaw(pcm[static_cast<size_t>(i)]);
      }
      nlohmann::json pkt{
          {"type", "torobyte_call_audio"},
          {"d", Base64Encode(ulaw.data(), ulaw.size())},
      };
      send_packet(pkt.dump());
    }
  }

  // 2. Capture & send webcam frame at ~10 fps if camera is active.
  if (camera_ && cam_enabled_.load()) {
    Uint64 ts = 0;
    SDL_Surface* raw = SDL_AcquireCameraFrame(camera_, &ts);
    if (raw) {
      SDL_Surface* rgb = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGB24);
      SDL_ReleaseCameraFrame(camera_, raw);
      if (rgb) {
        std::vector<uint8_t> scaled(static_cast<size_t>(kCamOutWidth) *
                                    static_cast<size_t>(kCamOutHeight) * 3);
        DownscaleRgb24(static_cast<const uint8_t*>(rgb->pixels), rgb->w, rgb->h,
                       rgb->pitch, scaled.data(), kCamOutWidth, kCamOutHeight);
        SDL_DestroySurface(rgb);

        {
          std::lock_guard lock(frame_mutex_);
          local_frame_.width = kCamOutWidth;
          local_frame_.height = kCamOutHeight;
          local_frame_.rgb = scaled;
          ++local_frame_.sequence;
        }

        const auto now = std::chrono::steady_clock::now();
        if (last_video_send_.time_since_epoch().count() == 0 ||
            now - last_video_send_ >= std::chrono::milliseconds(100)) {
          last_video_send_ = now;
          const auto compressed = CompressRgbFrame(scaled.data(), kCamOutWidth, kCamOutHeight);
          nlohmann::json pkt{
              {"type", "torobyte_call_video"},
              {"w", kCamOutWidth},
              {"h", kCamOutHeight},
              {"d", Base64Encode(compressed.data(), compressed.size())},
          };
          send_packet(pkt.dump());
        }
      }
    }
  }
}

void SupportCallManager::OnRemoteAudioPacket(const std::string& b64_ulaw) {
  if (!active_.load() || !playback_stream_ || b64_ulaw.empty()) return;
  const auto ulaw = Base64Decode(b64_ulaw);
  if (ulaw.empty()) return;
  std::vector<int16_t> pcm(ulaw.size());
  for (size_t i = 0; i < ulaw.size(); ++i) {
    pcm[i] = ULawToLinear(ulaw[i]);
  }
  // Cap playback buffer to ~200 ms to avoid drift/latency buildup.
  if (SDL_GetAudioStreamAvailable(playback_stream_) > kCallSampleRate * 2 / 5) {
    SDL_ClearAudioStream(playback_stream_);
  }
  SDL_PutAudioStreamData(playback_stream_, pcm.data(),
                         static_cast<int>(pcm.size() * sizeof(int16_t)));
}

void SupportCallManager::OnRemoteVideoPacket(int width, int height,
                                             const std::string& b64_qoi) {
  if (!active_.load() || b64_qoi.empty()) return;
  const auto compressed = Base64Decode(b64_qoi);
  std::vector<uint8_t> rgb;
  if (!DecompressRgbFrame(compressed, width, height, rgb)) return;
  std::lock_guard lock(frame_mutex_);
  remote_frame_.width = width;
  remote_frame_.height = height;
  remote_frame_.rgb = std::move(rgb);
  ++remote_frame_.sequence;
}

bool SupportCallManager::CopyLatestLocalFrame(WebcamFrameRgb& out,
                                              uint64_t& last_seq) const {
  std::lock_guard lock(frame_mutex_);
  if (local_frame_.sequence == 0 || local_frame_.sequence == last_seq ||
      local_frame_.rgb.empty()) {
    return false;
  }
  out = local_frame_;
  last_seq = local_frame_.sequence;
  return true;
}

bool SupportCallManager::CopyLatestRemoteFrame(WebcamFrameRgb& out,
                                               uint64_t& last_seq) const {
  std::lock_guard lock(frame_mutex_);
  if (remote_frame_.sequence == 0 || remote_frame_.sequence == last_seq ||
      remote_frame_.rgb.empty()) {
    return false;
  }
  out = remote_frame_;
  last_seq = remote_frame_.sequence;
  return true;
}

void SupportCallManager::ClearRemoteFrame() {
  std::lock_guard lock(frame_mutex_);
  remote_frame_ = {};
}

std::string SupportCallManager::LastError() const {
  std::lock_guard lock(frame_mutex_);
  return last_error_;
}

}  // namespace crossdesk
