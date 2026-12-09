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

void RgbToYCbCr(uint8_t r, uint8_t g, uint8_t b, float& y, float& cb, float& cr) {
  y = 0.299f * r + 0.587f * g + 0.114f * b;
  cb = 128.0f - 0.168736f * r - 0.331264f * g + 0.5f * b;
  cr = 128.0f + 0.5f * r - 0.418688f * g - 0.081312f * b;
}

void BoxBlurRgb(const std::vector<uint8_t>& src, std::vector<uint8_t>& dst,
                int w, int h, int radius) {
  const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
  std::vector<uint8_t> tmp(n);
  dst.resize(n);
  // Horizontal pass
  for (int y = 0; y < h; ++y) {
    int sr = 0, sg = 0, sb = 0, cnt = 0;
    const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
    for (int x = 0; x <= radius && x < w; ++x) {
      const size_t idx = (row + static_cast<size_t>(x)) * 3;
      sr += src[idx]; sg += src[idx + 1]; sb += src[idx + 2];
      ++cnt;
    }
    for (int x = 0; x < w; ++x) {
      const size_t out_idx = (row + static_cast<size_t>(x)) * 3;
      tmp[out_idx + 0] = static_cast<uint8_t>(sr / cnt);
      tmp[out_idx + 1] = static_cast<uint8_t>(sg / cnt);
      tmp[out_idx + 2] = static_cast<uint8_t>(sb / cnt);
      const int add_x = x + radius + 1;
      if (add_x < w) {
        const size_t idx = (row + static_cast<size_t>(add_x)) * 3;
        sr += src[idx]; sg += src[idx + 1]; sb += src[idx + 2];
        ++cnt;
      }
      const int rem_x = x - radius;
      if (rem_x >= 0) {
        const size_t idx = (row + static_cast<size_t>(rem_x)) * 3;
        sr -= src[idx]; sg -= src[idx + 1]; sb -= src[idx + 2];
        --cnt;
      }
    }
  }
  // Vertical pass
  for (int x = 0; x < w; ++x) {
    int sr = 0, sg = 0, sb = 0, cnt = 0;
    for (int y = 0; y <= radius && y < h; ++y) {
      const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
      sr += tmp[idx]; sg += tmp[idx + 1]; sb += tmp[idx + 2];
      ++cnt;
    }
    for (int y = 0; y < h; ++y) {
      const size_t out_idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
      dst[out_idx + 0] = static_cast<uint8_t>(sr / cnt);
      dst[out_idx + 1] = static_cast<uint8_t>(sg / cnt);
      dst[out_idx + 2] = static_cast<uint8_t>(sb / cnt);
      const int add_y = y + radius + 1;
      if (add_y < h) {
        const size_t idx = (static_cast<size_t>(add_y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
        sr += tmp[idx]; sg += tmp[idx + 1]; sb += tmp[idx + 2];
        ++cnt;
      }
      const int rem_y = y - radius;
      if (rem_y >= 0) {
        const size_t idx = (static_cast<size_t>(rem_y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
        sr -= tmp[idx]; sg -= tmp[idx + 1]; sb -= tmp[idx + 2];
        --cnt;
      }
    }
  }
}

void BoxBlurFloat(const std::vector<float>& src, std::vector<float>& dst,
                  int w, int h, int radius) {
  const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
  std::vector<float> tmp(n);
  dst.resize(n);
  for (int y = 0; y < h; ++y) {
    float s = 0.0f;
    int cnt = 0;
    const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
    for (int x = 0; x <= radius && x < w; ++x) { s += src[row + static_cast<size_t>(x)]; ++cnt; }
    for (int x = 0; x < w; ++x) {
      tmp[row + static_cast<size_t>(x)] = s / static_cast<float>(cnt);
      if (x + radius + 1 < w) { s += src[row + static_cast<size_t>(x + radius + 1)]; ++cnt; }
      if (x - radius >= 0) { s -= src[row + static_cast<size_t>(x - radius)]; --cnt; }
    }
  }
  for (int x = 0; x < w; ++x) {
    float s = 0.0f;
    int cnt = 0;
    for (int y = 0; y <= radius && y < h; ++y) {
      s += tmp[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
      ++cnt;
    }
    for (int y = 0; y < h; ++y) {
      dst[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
          s / static_cast<float>(cnt);
      if (y + radius + 1 < h) {
        s += tmp[static_cast<size_t>(y + radius + 1) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        ++cnt;
      }
      if (y - radius >= 0) {
        s -= tmp[static_cast<size_t>(y - radius) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        --cnt;
      }
    }
  }
}

std::vector<uint8_t> BuildDefaultStudioBg(int w, int h) {
  std::vector<uint8_t> bg(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
  for (int y = 0; y < h; ++y) {
    const float fy = static_cast<float>(y) / static_cast<float>(h);
    for (int x = 0; x < w; ++x) {
      const float fx = static_cast<float>(x) / static_cast<float>(w);
      const float dx = fx - 0.5f;
      const float dy = fy - 0.35f;
      const float glow = std::max(0.0f, 1.0f - std::sqrt(dx * dx + dy * dy) * 1.45f);
      const uint8_t r = static_cast<uint8_t>(std::clamp(10.0f + glow * 26.0f, 0.0f, 255.0f));
      const uint8_t g = static_cast<uint8_t>(std::clamp(28.0f + glow * 85.0f + fy * 14.0f, 0.0f, 255.0f));
      const uint8_t b = static_cast<uint8_t>(std::clamp(64.0f + glow * 135.0f + (1.0f - fy) * 18.0f, 0.0f, 255.0f));
      const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
      bg[idx + 0] = r;
      bg[idx + 1] = g;
      bg[idx + 2] = b;
    }
  }
  return bg;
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

void SupportCallManager::SetVideoBgMode(VideoBgMode mode) {
  bg_mode_.store(static_cast<int>(mode));
  if (mode == VideoBgMode::None) {
    std::lock_guard lock(frame_mutex_);
    prev_fg_mask_.clear();
  }
}

bool SupportCallManager::SetCustomBackgroundRgba(int width, int height, const uint8_t* rgba) {
  if (!rgba || width <= 0 || height <= 0) return false;
  // Center-crop to match 4:3 (192x144) aspect ratio cleanly without stretching.
  const double target_aspect = static_cast<double>(kCamOutWidth) / static_cast<double>(kCamOutHeight);
  const double src_aspect = static_cast<double>(width) / static_cast<double>(height);
  int crop_w = width, crop_h = height, crop_x = 0, crop_y = 0;
  if (src_aspect > target_aspect) {
    crop_w = std::max(1, static_cast<int>(std::round(height * target_aspect)));
    crop_x = (width - crop_w) / 2;
  } else {
    crop_h = std::max(1, static_cast<int>(std::round(width / target_aspect)));
    crop_y = (height - crop_h) / 2;
  }
  std::vector<uint8_t> rgb(static_cast<size_t>(kCamOutWidth) * static_cast<size_t>(kCamOutHeight) * 3);
  for (int y = 0; y < kCamOutHeight; ++y) {
    const int sy = std::clamp(crop_y + (y * crop_h) / kCamOutHeight, 0, height - 1);
    for (int x = 0; x < kCamOutWidth; ++x) {
      const int sx = std::clamp(crop_x + (x * crop_w) / kCamOutWidth, 0, width - 1);
      const size_t sidx = (static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)) * 4;
      const size_t didx = (static_cast<size_t>(y) * static_cast<size_t>(kCamOutWidth) + static_cast<size_t>(x)) * 3;
      rgb[didx + 0] = rgba[sidx + 0];
      rgb[didx + 1] = rgba[sidx + 1];
      rgb[didx + 2] = rgba[sidx + 2];
    }
  }
  std::lock_guard lock(frame_mutex_);
  custom_bg_rgb_ = std::move(rgb);
  bg_mode_.store(static_cast<int>(VideoBgMode::CustomImage));
  return true;
}

bool SupportCallManager::HasCustomBackground() const {
  std::lock_guard lock(frame_mutex_);
  return custom_bg_rgb_.size() ==
         static_cast<size_t>(kCamOutWidth) * static_cast<size_t>(kCamOutHeight) * 3;
}

void SupportCallManager::ApplyVideoBackgroundEffect(std::vector<uint8_t>& rgb, int w, int h) {
  const auto mode = static_cast<VideoBgMode>(bg_mode_.load());
  if (mode == VideoBgMode::None) return;
  const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
  if (rgb.size() < pixels * 3) return;

  // 1. Sample 8 border zones (top-left, top-mid, top-right, mid-left, mid-right, upper-left, upper-right, low-sides)
  //    in YCbCr to model the room background around the person.
  struct BgSample { float y = 0, cb = 128, cr = 128; int n = 0; };
  std::array<BgSample, 6> zones{};
  auto add_zone = [&](int z, int x, int y) {
    const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
    float yy, cb, cr;
    RgbToYCbCr(rgb[idx], rgb[idx + 1], rgb[idx + 2], yy, cb, cr);
    zones[static_cast<size_t>(z)].y += yy;
    zones[static_cast<size_t>(z)].cb += cb;
    zones[static_cast<size_t>(z)].cr += cr;
    zones[static_cast<size_t>(z)].n += 1;
  };
  for (int y = 0; y < 10 && y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int z = (x < w / 3) ? 0 : (x < (2 * w) / 3 ? 1 : 2);
      add_zone(z, x, y);
    }
  }
  for (int y = 10; y < (h * 68) / 100; ++y) {
    for (int x = 0; x < 12 && x < w; ++x) add_zone(3, x, y);
    for (int x = std::max(0, w - 12); x < w; ++x) add_zone(4, x, y);
  }
  for (int y = (h * 68) / 100; y < h; ++y) {
    for (int x = 0; x < 6 && x < w; ++x) add_zone(5, x, y);
    for (int x = std::max(0, w - 6); x < w; ++x) add_zone(5, x, y);
  }
  for (auto& z : zones) {
    if (z.n > 0) { z.y /= z.n; z.cb /= z.n; z.cr /= z.n; }
  }

  // 2. Compute soft portrait foreground mask (head ellipse + shoulders silhouette + skin-tone lock + border color distance).
  std::vector<float> raw_mask(pixels, 0.0f);
  for (int y = 0; y < h; ++y) {
    const float ny = static_cast<float>(y) / static_cast<float>(h);
    for (int x = 0; x < w; ++x) {
      const float nx = static_cast<float>(x) / static_cast<float>(w);
      const size_t p = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
      const size_t idx = p * 3;
      float yy, cb, cr;
      RgbToYCbCr(rgb[idx], rgb[idx + 1], rgb[idx + 2], yy, cb, cr);

      // Distance from closest room-border color cluster
      float min_dist = 1e9f;
      for (const auto& z : zones) {
        if (z.n == 0) continue;
        const float dy = (yy - z.y) * 0.75f;
        const float dcb = (cb - z.cb) * 1.45f;
        const float dcr = (cr - z.cr) * 1.45f;
        const float d = std::sqrt(dy * dy + dcb * dcb + dcr * dcr);
        if (d < min_dist) min_dist = d;
      }

      // Portrait geometric prior: head oval + torso/shoulders
      const float hdx = (nx - 0.50f) / 0.23f;
      const float hdy = (ny - 0.36f) / 0.27f;
      const float head_d = std::sqrt(hdx * hdx + hdy * hdy);
      const float head_prior = std::clamp(1.25f - head_d, 0.0f, 1.0f);

      const float tdx = (nx - 0.50f) / (0.28f + std::max(0.0f, ny - 0.45f) * 0.45f);
      const float tdy = (ny - 0.88f) / 0.42f;
      const float torso_d = std::sqrt(tdx * tdx + tdy * tdy);
      const float torso_prior = (ny > 0.48f) ? std::clamp(1.22f - torso_d, 0.0f, 1.0f) : 0.0f;

      const float spatial = std::max(head_prior, torso_prior);
      const bool is_skin = (yy > 50.0f && cb >= 76.0f && cb <= 128.0f && cr >= 132.0f && cr <= 176.0f);
      const float color_fg = std::clamp((min_dist - 18.0f) / 26.0f, 0.0f, 1.0f);

      float fg = 0.0f;
      if (is_skin && spatial > 0.12f) {
        fg = 1.0f;
      } else if (spatial > 0.72f) {
        fg = std::max(0.75f, color_fg);
      } else if (spatial > 0.10f) {
        fg = std::clamp(color_fg * 0.78f + spatial * 0.52f - 0.16f, 0.0f, 1.0f);
      } else {
        // Far outer corners are almost always background unless dramatically distinct + near bottom
        fg = (ny > 0.75f && color_fg > 0.75f) ? color_fg * 0.45f : 0.0f;
      }
      raw_mask[p] = fg;
    }
  }

  // 3. Feather the mask smoothly (2-pass separable box blur) + temporal EMA to eliminate edge flicker.
  std::vector<float> smooth1, smooth2;
  BoxBlurFloat(raw_mask, smooth1, w, h, 4);
  BoxBlurFloat(smooth1, smooth2, w, h, 3);
  {
    std::lock_guard lock(frame_mutex_);
    if (prev_fg_mask_.size() == pixels) {
      for (size_t i = 0; i < pixels; ++i) {
        smooth2[i] = 0.62f * smooth2[i] + 0.38f * prev_fg_mask_[i];
      }
    }
    prev_fg_mask_ = smooth2;
  }

  // 4. Prepare background buffer (creamy Gaussian-like blur OR custom uploaded image).
  std::vector<uint8_t> bg_buf;
  if (mode == VideoBgMode::Blur) {
    std::vector<uint8_t> pass1;
    BoxBlurRgb(rgb, pass1, w, h, 7);
    BoxBlurRgb(pass1, bg_buf, w, h, 6);
  } else {
    {
      std::lock_guard lock(frame_mutex_);
      if (custom_bg_rgb_.size() == pixels * 3) {
        bg_buf = custom_bg_rgb_;
      }
    }
    if (bg_buf.size() != pixels * 3) {
      bg_buf = BuildDefaultStudioBg(w, h);
    }
  }

  // 5. Alpha-composite sharp person over blurred/custom background.
  for (size_t i = 0; i < pixels; ++i) {
    const float a = std::clamp((smooth2[i] - 0.15f) / 0.70f, 0.0f, 1.0f);
    const float inv = 1.0f - a;
    const size_t idx = i * 3;
    rgb[idx + 0] = static_cast<uint8_t>(std::clamp(rgb[idx + 0] * a + bg_buf[idx + 0] * inv, 0.0f, 255.0f));
    rgb[idx + 1] = static_cast<uint8_t>(std::clamp(rgb[idx + 1] * a + bg_buf[idx + 1] * inv, 0.0f, 255.0f));
    rgb[idx + 2] = static_cast<uint8_t>(std::clamp(rgb[idx + 2] * a + bg_buf[idx + 2] * inv, 0.0f, 255.0f));
  }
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
  //    Rate-limit BEFORE color conversion, downscaling, and background blur so the UI thread never stalls.
  if (camera_ && cam_enabled_.load()) {
    Uint64 ts = 0;
    SDL_Surface* raw = SDL_AcquireCameraFrame(camera_, &ts);
    if (raw) {
      const auto now = std::chrono::steady_clock::now();
      const bool due = (last_video_send_.time_since_epoch().count() == 0 ||
                        now - last_video_send_ >= std::chrono::milliseconds(100));
      if (!due) {
        SDL_ReleaseCameraFrame(camera_, raw);
      } else {
        last_video_send_ = now;
        SDL_Surface* rgb = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGB24);
        SDL_ReleaseCameraFrame(camera_, raw);
        if (rgb) {
          std::vector<uint8_t> scaled(static_cast<size_t>(kCamOutWidth) *
                                      static_cast<size_t>(kCamOutHeight) * 3);
          DownscaleRgb24(static_cast<const uint8_t*>(rgb->pixels), rgb->w, rgb->h,
                         rgb->pitch, scaled.data(), kCamOutWidth, kCamOutHeight);
          SDL_DestroySurface(rgb);

          ApplyVideoBackgroundEffect(scaled, kCamOutWidth, kCamOutHeight);

          {
            std::lock_guard lock(frame_mutex_);
            local_frame_.width = kCamOutWidth;
            local_frame_.height = kCamOutHeight;
            local_frame_.rgb = scaled;
            ++local_frame_.sequence;
          }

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
