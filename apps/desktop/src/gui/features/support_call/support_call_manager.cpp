#include "features/support_call/support_call_manager.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_camera.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <queue>

#include "rd_log.h"
#include "thumbnail/stb_image.h"
#include "thumbnail/stb_image_write.h"

namespace crossdesk {
#ifdef __APPLE__
bool SegmentPersonMaskMac(const uint8_t* rgb24, int width, int height,
                          std::vector<float>& out_mask);
#endif
namespace {

constexpr int kCallSampleRate = 24000;     // Legacy wideband 24 kHz IMA-ADPCM
constexpr int kRtcSampleRate = 48000;      // Native WebRTC Opus 48 kHz mono (10ms = 480 samples)
constexpr int kAudioFrameSamples = 480;    // 20 ms @ 24 kHz OR 10 ms @ 48 kHz
constexpr int kCamOutWidth = 400;          // Legacy DataChannel webcam
constexpr int kCamOutHeight = 300;
constexpr int kRtcCamWidth = 640;          // Native WebRTC H.264 HD webcam (640x480 @ 24 fps)
constexpr int kRtcCamHeight = 480;

// Fast BT.601 RGB24 -> packed NV12 conversion for MiniRTC H.264 encoder.
void Rgb24ToNv12(const uint8_t* rgb, int w, int h, std::vector<uint8_t>& nv12) {
  const size_t y_size = static_cast<size_t>(w) * static_cast<size_t>(h);
  nv12.resize(y_size + y_size / 2);
  uint8_t* y_plane = nv12.data();
  uint8_t* uv_plane = nv12.data() + y_size;
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = rgb + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
    uint8_t* yrow = y_plane + static_cast<size_t>(y) * static_cast<size_t>(w);
    for (int x = 0; x < w; ++x) {
      const int r = row[x * 3 + 0];
      const int g = row[x * 3 + 1];
      const int b = row[x * 3 + 2];
      const int yy = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
      yrow[x] = static_cast<uint8_t>(std::clamp(yy, 0, 255));
    }
  }
  for (int y = 0; y < h; y += 2) {
    const uint8_t* row0 = rgb + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
    const uint8_t* row1 = rgb + static_cast<size_t>(y + 1) * static_cast<size_t>(w) * 3;
    uint8_t* uvrow = uv_plane + static_cast<size_t>(y / 2) * static_cast<size_t>(w);
    for (int x = 0; x < w; x += 2) {
      const int r = (row0[x * 3 + 0] + row0[(x + 1) * 3 + 0] + row1[x * 3 + 0] + row1[(x + 1) * 3 + 0]) >> 2;
      const int g = (row0[x * 3 + 1] + row0[(x + 1) * 3 + 1] + row1[x * 3 + 1] + row1[(x + 1) * 3 + 1]) >> 2;
      const int b = (row0[x * 3 + 2] + row0[(x + 1) * 3 + 2] + row1[x * 3 + 2] + row1[(x + 1) * 3 + 2]) >> 2;
      const int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
      const int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
      uvrow[x + 0] = static_cast<uint8_t>(std::clamp(u, 0, 255));
      uvrow[x + 1] = static_cast<uint8_t>(std::clamp(v, 0, 255));
    }
  }
}

// Fast BT.601 packed NV12 -> RGB24 conversion for Slint Image rendering.
void Nv12ToRgb24(const uint8_t* nv12, int w, int h, std::vector<uint8_t>& rgb) {
  const size_t y_size = static_cast<size_t>(w) * static_cast<size_t>(h);
  rgb.resize(y_size * 3);
  const uint8_t* y_plane = nv12;
  const uint8_t* uv_plane = nv12 + y_size;
  for (int y = 0; y < h; ++y) {
    const uint8_t* yrow = y_plane + static_cast<size_t>(y) * static_cast<size_t>(w);
    const uint8_t* uvrow = uv_plane + static_cast<size_t>(y / 2) * static_cast<size_t>(w);
    uint8_t* dst = rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
    for (int x = 0; x < w; ++x) {
      const int c = static_cast<int>(yrow[x]) - 16;
      const int d = static_cast<int>(uvrow[(x & ~1) + 0]) - 128;
      const int e = static_cast<int>(uvrow[(x & ~1) + 1]) - 128;
      const int r = (298 * c + 409 * e + 128) >> 8;
      const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
      const int b = (298 * c + 516 * d + 128) >> 8;
      dst[x * 3 + 0] = static_cast<uint8_t>(std::clamp(r, 0, 255));
      dst[x * 3 + 1] = static_cast<uint8_t>(std::clamp(g, 0, 255));
      dst[x * 3 + 2] = static_cast<uint8_t>(std::clamp(b, 0, 255));
    }
  }
}

// IMA-ADPCM tables (16-bit wideband voice at 4:1 compression, crystal clear & zero external deps)
constexpr int kImaIndexTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8};
constexpr int kImaStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

// Lightweight voice DSP: 80 Hz high-pass rumble filter + gentle noise gate + soft limiter.
void ProcessVoicePcm(int16_t* pcm, size_t count, float& hp_prev_in, float& hp_prev_out, float& gate_gain) {
  if (!pcm || count == 0) return;
  double sum_sq = 0.0;
  for (size_t i = 0; i < count; ++i) {
    const float x = static_cast<float>(pcm[i]);
    const float y = 0.979f * (hp_prev_out + x - hp_prev_in);
    hp_prev_in = x;
    hp_prev_out = y;
    sum_sq += static_cast<double>(y) * static_cast<double>(y);
    pcm[i] = static_cast<int16_t>(std::clamp(y, -32767.0f, 32767.0f));
  }
  const float rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(count)));
  // Gentle noise gate below ~-54 dBFS (rms < 55) so even soft/distant mics are never muted.
  const float target_gate = (rms < 55.0f) ? 0.25f : (rms < 110.0f ? (0.25f + 0.75f * (rms - 55.0f) / 55.0f) : 1.0f);
  for (size_t i = 0; i < count; ++i) {
    gate_gain = 0.94f * gate_gain + 0.06f * target_gate;
    float s = static_cast<float>(pcm[i]) * gate_gain * 1.25f;
    // Soft-knee limiter above 26000
    if (s > 26000.0f) s = 26000.0f + (s - 26000.0f) * 0.25f;
    else if (s < -26000.0f) s = -26000.0f + (s + 26000.0f) * 0.25f;
    pcm[i] = static_cast<int16_t>(std::clamp(s, -32767.0f, 32767.0f));
  }
}

std::vector<uint8_t> EncodeImaAdpcmBlock(const int16_t* pcm, size_t count) {
  if (!pcm || count == 0) return {};
  std::vector<uint8_t> out;
  out.reserve(6 + (count + 1) / 2);
  // Magic header "AD" + initial 16-bit predictor (LE) + initial step index + reserved
  int pred = pcm[0];
  int index = 0;
  out.push_back(0x41);  // 'A'
  out.push_back(0x44);  // 'D'
  out.push_back(static_cast<uint8_t>(pred & 0xFF));
  out.push_back(static_cast<uint8_t>((pred >> 8) & 0xFF));
  out.push_back(static_cast<uint8_t>(index));
  out.push_back(0);
  uint8_t cur_byte = 0;
  bool high_nibble = false;
  for (size_t i = 1; i < count; ++i) {
    int diff = static_cast<int>(pcm[i]) - pred;
    int sign = 0;
    if (diff < 0) { sign = 8; diff = -diff; }
    int step = kImaStepTable[index];
    int delta = 0;
    int vpdiff = step >> 3;
    if (diff >= step) { delta |= 4; diff -= step; vpdiff += step; }
    step >>= 1;
    if (diff >= step) { delta |= 2; diff -= step; vpdiff += step; }
    step >>= 1;
    if (diff >= step) { delta |= 1; vpdiff += step; }
    pred += sign ? -vpdiff : vpdiff;
    pred = std::clamp(pred, -32768, 32767);
    int code = delta | sign;
    index = std::clamp(index + kImaIndexTable[code], 0, 88);
    if (!high_nibble) {
      cur_byte = static_cast<uint8_t>(code & 0x0F);
      high_nibble = true;
    } else {
      cur_byte |= static_cast<uint8_t>((code & 0x0F) << 4);
      out.push_back(cur_byte);
      high_nibble = false;
    }
  }
  if (high_nibble) out.push_back(cur_byte);
  return out;
}

std::vector<int16_t> DecodeImaAdpcmBlock(const std::vector<uint8_t>& block) {
  std::vector<int16_t> pcm;
  if (block.size() < 7 || block[0] != 0x41 || block[1] != 0x44) return pcm;
  int pred = static_cast<int16_t>(static_cast<uint16_t>(block[2]) |
                                  (static_cast<uint16_t>(block[3]) << 8));
  int index = std::clamp(static_cast<int>(block[4]), 0, 88);
  pcm.reserve(1 + (block.size() - 6) * 2);
  pcm.push_back(static_cast<int16_t>(pred));
  for (size_t i = 6; i < block.size(); ++i) {
    for (int nib = 0; nib < 2; ++nib) {
      int code = (nib == 0) ? (block[i] & 0x0F) : ((block[i] >> 4) & 0x0F);
      int step = kImaStepTable[index];
      int vpdiff = step >> 3;
      if (code & 4) vpdiff += step;
      if (code & 2) vpdiff += (step >> 1);
      if (code & 1) vpdiff += (step >> 2);
      pred += (code & 8) ? -vpdiff : vpdiff;
      pred = std::clamp(pred, -32768, 32767);
      index = std::clamp(index + kImaIndexTable[code], 0, 88);
      pcm.push_back(static_cast<int16_t>(pred));
    }
  }
  return pcm;
}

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

static void StbiCallJpgWrite(void* ctx, void* data, int size) {
  auto* out = static_cast<std::vector<uint8_t>*>(ctx);
  if (!out || !data || size <= 0) return;
  const auto* p = static_cast<const uint8_t*>(data);
  out->insert(out->end(), p, p + size);
}

// High-quality 24-bit JPEG webcam encoder (~12-26 KB for 480x360, zero banding).
std::vector<uint8_t> CompressRgbFrame(const uint8_t* rgb, int width, int height,
                                      int quality = 80) {
  std::vector<uint8_t> out;
  out.reserve(24576);
  stbi_write_jpg_to_func(StbiCallJpgWrite, &out, width, height, 3, rgb, quality);
  return out;
}

bool DecompressRgbFrame(const std::vector<uint8_t>& in, int width, int height,
                        std::vector<uint8_t>& out_rgb) {
  if (width <= 0 || height <= 0 || width > 1280 || height > 720) return false;
  // Auto-detect standard JPEG (magic 0xFF 0xD8) for crisp full-color frames
  if (in.size() >= 4 && in[0] == 0xFF && in[1] == 0xD8) {
    int dw = 0, dh = 0, comp = 0;
    unsigned char* decoded = stbi_load_from_memory(
        in.data(), static_cast<int>(in.size()), &dw, &dh, &comp, 3);
    if (!decoded || dw <= 0 || dh <= 0) {
      if (decoded) stbi_image_free(decoded);
      return false;
    }
    const size_t bytes = static_cast<size_t>(dw) * static_cast<size_t>(dh) * 3;
    out_rgb.assign(decoded, decoded + bytes);
    stbi_image_free(decoded);
    return true;
  }
  // Backward-compatible legacy QOI-lite decoder for older clients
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

// Smooth bilinear RGB24 downscaler (eliminates jagged aliasing on webcam frames).
void DownscaleRgb24(const uint8_t* src, int src_w, int src_h, int src_pitch,
                    uint8_t* dst, int dst_w, int dst_h) {
  if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
  const float x_ratio = static_cast<float>(src_w - 1) / std::max(1, dst_w - 1);
  const float y_ratio = static_cast<float>(src_h - 1) / std::max(1, dst_h - 1);
  for (int y = 0; y < dst_h; ++y) {
    const float fy = y * y_ratio;
    const int y0 = std::min(static_cast<int>(fy), src_h - 1);
    const int y1 = std::min(y0 + 1, src_h - 1);
    const float wy = fy - static_cast<float>(y0);
    const uint8_t* row0 = src + static_cast<size_t>(y0) * static_cast<size_t>(src_pitch);
    const uint8_t* row1 = src + static_cast<size_t>(y1) * static_cast<size_t>(src_pitch);
    uint8_t* drow = dst + static_cast<size_t>(y) * static_cast<size_t>(dst_w) * 3;
    for (int x = 0; x < dst_w; ++x) {
      const float fx = x * x_ratio;
      const int x0 = std::min(static_cast<int>(fx), src_w - 1);
      const int x1 = std::min(x0 + 1, src_w - 1);
      const float wx = fx - static_cast<float>(x0);
      const float w00 = (1.0f - wx) * (1.0f - wy);
      const float w10 = wx * (1.0f - wy);
      const float w01 = (1.0f - wx) * wy;
      const float w11 = wx * wy;
      for (int c = 0; c < 3; ++c) {
        const float v = row0[x0 * 3 + c] * w00 + row0[x1 * 3 + c] * w10 +
                        row1[x0 * 3 + c] * w01 + row1[x1 * 3 + c] * w11;
        drow[x * 3 + c] = static_cast<uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f));
      }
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

// Edge-preserving Guided Filter (He et al.) using grayscale camera frame as guide
// so the foreground mask snaps crisply to real hair, head, and shoulder contours.
void GuidedFilterMask(const std::vector<float>& guide,
                      const std::vector<float>& src_mask,
                      std::vector<float>& out_mask,
                      int w, int h, int radius, float eps) {
  const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
  std::vector<float> mean_I, mean_p, corr_II, corr_Ip;
  std::vector<float> II(n), Ip(n);
  for (size_t i = 0; i < n; ++i) {
    II[i] = guide[i] * guide[i];
    Ip[i] = guide[i] * src_mask[i];
  }
  BoxBlurFloat(guide, mean_I, w, h, radius);
  BoxBlurFloat(src_mask, mean_p, w, h, radius);
  BoxBlurFloat(II, corr_II, w, h, radius);
  BoxBlurFloat(Ip, corr_Ip, w, h, radius);

  std::vector<float> a(n), b(n);
  for (size_t i = 0; i < n; ++i) {
    const float var_I = corr_II[i] - mean_I[i] * mean_I[i];
    const float cov_Ip = corr_Ip[i] - mean_I[i] * mean_p[i];
    a[i] = cov_Ip / (var_I + eps);
    b[i] = mean_p[i] - a[i] * mean_I[i];
  }
  std::vector<float> mean_a, mean_b;
  BoxBlurFloat(a, mean_a, w, h, radius);
  BoxBlurFloat(b, mean_b, w, h, radius);
  out_mask.resize(n);
  for (size_t i = 0; i < n; ++i) {
    out_mask[i] = std::clamp(mean_a[i] * guide[i] + mean_b[i], 0.0f, 1.0f);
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

std::vector<std::string> SupportCallManager::ListMicrophones() {
  std::vector<std::string> out;
  if (!SDL_WasInit(SDL_INIT_AUDIO)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return out;
  }
  int count = 0;
  SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count);
  if (ids) {
    for (int i = 0; i < count; ++i) {
      const char* name = SDL_GetAudioDeviceName(ids[i]);
      if (name && *name) out.emplace_back(name);
    }
    SDL_free(ids);
  }
  return out;
}

std::vector<std::string> SupportCallManager::ListSpeakers() {
  std::vector<std::string> out;
  if (!SDL_WasInit(SDL_INIT_AUDIO)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return out;
  }
  int count = 0;
  SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
  if (ids) {
    for (int i = 0; i < count; ++i) {
      const char* name = SDL_GetAudioDeviceName(ids[i]);
      if (name && *name) out.emplace_back(name);
    }
    SDL_free(ids);
  }
  return out;
}

std::vector<std::string> SupportCallManager::ListCameras() {
  std::vector<std::string> out;
  if (!SDL_WasInit(SDL_INIT_CAMERA)) {
    if (!SDL_InitSubSystem(SDL_INIT_CAMERA)) return out;
  }
  int count = 0;
  SDL_CameraID* ids = SDL_GetCameras(&count);
  if (ids) {
    for (int i = 0; i < count; ++i) {
      const char* name = SDL_GetCameraName(ids[i]);
      if (name && *name) out.emplace_back(name);
    }
    SDL_free(ids);
  }
  return out;
}

void SupportCallManager::SetPreferredDevices(const std::string& mic_name,
                                             const std::string& speaker_name,
                                             const std::string& camera_name) {
  bool audio_changed = false;
  bool cam_changed = false;
  {
    std::lock_guard lock(frame_mutex_);
    audio_changed = (preferred_mic_ != mic_name || preferred_speaker_ != speaker_name);
    cam_changed = (preferred_camera_ != camera_name);
    preferred_mic_ = mic_name;
    preferred_speaker_ = speaker_name;
    preferred_camera_ = camera_name;
  }
  if (active_.load()) {
    if (audio_changed) {
      CloseAudio();
      OpenAudio();
    }
    if (cam_changed && cam_enabled_.load()) {
      CloseCamera();
      cam_enabled_.store(OpenCamera());
    }
  }
}

#ifdef __APPLE__
int EnsureMacMicrophonePermission(bool request);
#endif

bool SupportCallManager::OpenAudio() {
  if (!SDL_WasInit(SDL_INIT_AUDIO)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      std::lock_guard lock(frame_mutex_);
      last_error_ = std::string("No se pudo iniciar el audio: ") + SDL_GetError();
      LOG_WARN("SupportCall: {}", last_error_);
      return false;
    }
  }
  std::string want_mic, want_speaker;
  {
    std::lock_guard lock(frame_mutex_);
    want_mic = preferred_mic_;
    want_speaker = preferred_speaker_;
  }
  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_S16;
  spec.channels = 1;
  spec.freq = audio_sample_rate_;

  if (!playback_stream_) {
    SDL_AudioDeviceID play_id = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!want_speaker.empty()) {
      int count = 0;
      if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count)) {
        for (int i = 0; i < count; ++i) {
          const char* n = SDL_GetAudioDeviceName(ids[i]);
          if (n && want_speaker == n) {
            play_id = ids[i];
            break;
          }
        }
        SDL_free(ids);
      }
    }
    playback_stream_ = SDL_OpenAudioDeviceStream(play_id, &spec, nullptr, nullptr);
    if (!playback_stream_ && play_id != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
      playback_stream_ = SDL_OpenAudioDeviceStream(
          SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (playback_stream_) {
      SDL_ResumeAudioStreamDevice(playback_stream_);
    } else {
      LOG_WARN("SupportCall: playback audio unavailable: {}", SDL_GetError());
    }
  }
  if (!capture_stream_) {
    bool can_open_mic = true;
#ifdef __APPLE__
    const int mic_perm = EnsureMacMicrophonePermission(true);
    if (mic_perm == 0) {
      can_open_mic = false;
      LOG_INFO("SupportCall: waiting for macOS microphone permission prompt");
    } else if (mic_perm < 0) {
      can_open_mic = false;
      std::lock_guard lock(frame_mutex_);
      last_error_ = "Permite el micrófono en Ajustes del Sistema > Privacidad y Seguridad > Micrófono.";
      LOG_WARN("SupportCall: macOS microphone permission denied");
    }
#endif
    if (can_open_mic) {
    SDL_AudioDeviceID rec_id = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    if (!want_mic.empty()) {
      int count = 0;
      if (SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count)) {
        for (int i = 0; i < count; ++i) {
          const char* n = SDL_GetAudioDeviceName(ids[i]);
          if (n && want_mic == n) {
            rec_id = ids[i];
            break;
          }
        }
        SDL_free(ids);
      }
    }
    capture_stream_ = SDL_OpenAudioDeviceStream(rec_id, &spec, nullptr, nullptr);
    if (!capture_stream_ && rec_id != SDL_AUDIO_DEVICE_DEFAULT_RECORDING) {
      capture_stream_ = SDL_OpenAudioDeviceStream(
          SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, nullptr, nullptr);
    }
    if (capture_stream_) {
      SDL_ResumeAudioStreamDevice(capture_stream_);
    } else {
      LOG_WARN("SupportCall: microphone capture unavailable: {}", SDL_GetError());
    }
    }
  }
  return playback_stream_ != nullptr || capture_stream_ != nullptr;
}

void SupportCallManager::CloseAudio() {
  std::lock_guard plk(playback_mutex_);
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
  std::string want_cam;
  {
    std::lock_guard lock(frame_mutex_);
    want_cam = preferred_camera_;
  }
  SDL_CameraID chosen = ids[0];
  if (!want_cam.empty()) {
    for (int i = 0; i < count; ++i) {
      const char* n = SDL_GetCameraName(ids[i]);
      if (n && want_cam == n) {
        chosen = ids[i];
        break;
      }
    }
  }
  SDL_CameraSpec desired{};
  desired.width = 640;
  desired.height = 480;
  desired.framerate_numerator = 30;
  desired.framerate_denominator = 1;
  camera_ = SDL_OpenCamera(chosen, &desired);
  if (!camera_) {
    camera_ = SDL_OpenCamera(chosen, nullptr);
  }
  if (!camera_ && chosen != ids[0]) {
    camera_ = SDL_OpenCamera(ids[0], &desired);
    if (!camera_) camera_ = SDL_OpenCamera(ids[0], nullptr);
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
  if (rtc_mode_.exchange(false) || audio_sample_rate_ != kCallSampleRate) {
    CloseAudio();
    audio_sample_rate_ = kCallSampleRate;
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
  LOG_INFO("SupportCall: started legacy (mic={}, cam={})", mic_enabled_.load(), cam_enabled_.load());
  return true;
}

bool SupportCallManager::StartRtc(bool enable_mic, bool enable_cam) {
  {
    std::lock_guard lock(frame_mutex_);
    last_error_.clear();
  }
  if (!rtc_mode_.exchange(true) || audio_sample_rate_ != kRtcSampleRate) {
    CloseAudio();
    audio_sample_rate_ = kRtcSampleRate;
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
  LOG_INFO("SupportCall: started native WebRTC 48kHz Opus + 640x480 H.264 (mic={}, cam={})",
           mic_enabled_.load(), cam_enabled_.load());
  return true;
}

bool SupportCallManager::StartCameraPreview() {
  {
    std::lock_guard lock(frame_mutex_);
    last_error_.clear();
  }
  mic_enabled_.store(false);
  CloseAudio();
  const bool ok = OpenCamera();
  cam_enabled_.store(ok);
  active_.store(ok);
  last_video_send_ = {};
  return ok;
}

void SupportCallManager::Stop() {
  if (active_.exchange(false)) {
    rtc_mode_.store(false);
    mic_enabled_.store(false);
    cam_enabled_.store(false);
    mic_level_.store(0.0f);
    CloseCamera();
    CloseAudio();
    std::lock_guard lock(frame_mutex_);
    local_frame_ = {};
    remote_frame_ = {};
    LOG_INFO("SupportCall: stopped");
  }
}

void SupportCallManager::SetMicEnabled(bool enabled) {
  mic_enabled_.store(enabled);
  if (!enabled) mic_level_.store(0.0f);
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

  std::vector<float> smooth2;
  bool neural_ok = false;
#ifdef __APPLE__
  // Native Apple Neural Engine / Vision full-body person segmentation (macOS 12+).
  neural_ok = SegmentPersonMaskMac(rgb.data(), w, h, smooth2) && smooth2.size() == pixels;
#endif

  if (!neural_ok) {
    // Multi-cue edge-aware person & body contour segmentation (Windows / fallback):
    // 1. Build grayscale guide & YCbCr map + locate real face/skin centroid to track body position.
    std::vector<float> guide(pixels, 0.0f);
    std::vector<float> y_ch(pixels), cb_ch(pixels), cr_ch(pixels);
    float skin_sx = 0.0f, skin_sy = 0.0f, skin_w = 0.0f;
    for (int y = 0; y < h; ++y) {
      const float ny = static_cast<float>(y) / static_cast<float>(h);
      for (int x = 0; x < w; ++x) {
        const float nx = static_cast<float>(x) / static_cast<float>(w);
        const size_t p = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
        const size_t idx = p * 3;
        float yy, cb, cr;
        RgbToYCbCr(rgb[idx], rgb[idx + 1], rgb[idx + 2], yy, cb, cr);
        y_ch[p] = yy; cb_ch[p] = cb; cr_ch[p] = cr;
        guide[p] = yy / 255.0f;
        if (ny > 0.08f && ny < 0.72f && nx > 0.14f && nx < 0.86f &&
            yy > 48.0f && cb >= 76.0f && cb <= 128.0f && cr >= 132.0f && cr <= 176.0f) {
          skin_sx += nx;
          skin_sy += ny;
          skin_w += 1.0f;
        }
      }
    }
    const float cx = (skin_w > 45.0f) ? std::clamp(skin_sx / skin_w, 0.25f, 0.75f) : 0.50f;
    const float cy = (skin_w > 45.0f) ? std::clamp(skin_sy / skin_w, 0.22f, 0.55f) : 0.36f;

    // 2. Sample 12 border color clusters around top, left, right perimeter.
    struct BgSample { float y = 0, cb = 128, cr = 128; int n = 0; };
    std::array<BgSample, 12> zones{};
    auto add_zone = [&](int z, int x, int y) {
      const size_t p = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
      zones[static_cast<size_t>(z)].y += y_ch[p];
      zones[static_cast<size_t>(z)].cb += cb_ch[p];
      zones[static_cast<size_t>(z)].cr += cr_ch[p];
      zones[static_cast<size_t>(z)].n += 1;
    };
    for (int y = 0; y < 8 && y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        add_zone(std::min(3, (x * 4) / w), x, y);
      }
    }
    for (int y = 8; y < h; ++y) {
      const int band = std::min(3, ((y - 8) * 4) / std::max(1, h - 8));
      for (int x = 0; x < 8 && x < w; ++x) add_zone(4 + band, x, y);
      for (int x = std::max(0, w - 8); x < w; ++x) add_zone(8 + band, x, y);
    }
    for (auto& z : zones) {
      if (z.n > 0) { z.y /= static_cast<float>(z.n); z.cb /= static_cast<float>(z.n); z.cr /= static_cast<float>(z.n); }
    }

    // 3. Geodesic edge-stopping background distance from top/left/right frame borders (Dijkstra).
    //    Background pixels connected smoothly to the border have low cost; crossing the person's
    //    hair/face/shoulder silhouette incurs high color-gradient cost.
    constexpr float kInf = 1e9f;
    std::vector<float> bg_cost(pixels, kInf);
    using Node = std::pair<float, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
    auto seed_border = [&](int x, int y) {
      const int idx = y * w + x;
      bg_cost[static_cast<size_t>(idx)] = 0.0f;
      pq.push({0.0f, idx});
    };
    for (int x = 0; x < w; ++x) seed_border(x, 0);
    for (int y = 1; y < (h * 78) / 100; ++y) {
      seed_border(0, y);
      seed_border(w - 1, y);
    }
    constexpr int kDx[4] = {-1, 1, 0, 0};
    constexpr int kDy[4] = {0, 0, -1, 1};
    while (!pq.empty()) {
      const auto [d, cur] = pq.top();
      pq.pop();
      if (d > bg_cost[static_cast<size_t>(cur)]) continue;
      if (d > 140.0f) break;
      const int ux = cur % w;
      const int uy = cur / w;
      const size_t up = static_cast<size_t>(cur);
      for (int k = 0; k < 4; ++k) {
        const int vx = ux + kDx[k];
        const int vy = uy + kDy[k];
        if (vx < 0 || vx >= w || vy < 0 || vy >= h) continue;
        const size_t vp = static_cast<size_t>(vy * w + vx);
        const float dy = std::fabs(y_ch[vp] - y_ch[up]) * 0.65f;
        const float dcb = std::fabs(cb_ch[vp] - cb_ch[up]) * 1.45f;
        const float dcr = std::fabs(cr_ch[vp] - cr_ch[up]) * 1.45f;
        const float step = 0.35f + dy + dcb + dcr;
        const float nd = d + step;
        if (nd < bg_cost[vp]) {
          bg_cost[vp] = nd;
          pq.push({nd, static_cast<int>(vp)});
        }
      }
    }

    // 4. Fuse geodesic border connectivity + color-cluster distance + tracked person geometry.
    std::vector<float> raw_mask(pixels, 0.0f);
    for (int y = 0; y < h; ++y) {
      const float ny = static_cast<float>(y) / static_cast<float>(h);
      for (int x = 0; x < w; ++x) {
        const float nx = static_cast<float>(x) / static_cast<float>(w);
        const size_t p = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
        const float yy = y_ch[p], cb = cb_ch[p], cr = cr_ch[p];

        float min_dist = 1e9f;
        for (const auto& z : zones) {
          if (z.n == 0) continue;
          const float dy = (yy - z.y) * 0.72f;
          const float dcb = (cb - z.cb) * 1.50f;
          const float dcr = (cr - z.cr) * 1.50f;
          const float dist = std::sqrt(dy * dy + dcb * dcb + dcr * dcr);
          if (dist < min_dist) min_dist = dist;
        }
        const float color_fg = std::clamp((min_dist - 16.0f) / 28.0f, 0.0f, 1.0f);
        const float geo_fg = std::clamp((bg_cost[p] - 24.0f) / 38.0f, 0.0f, 1.0f);

        // Dynamic head + shoulders/torso prior centered on detected face (cx, cy).
        const float hdx = (nx - cx) / 0.22f;
        const float hdy = (ny - cy) / 0.25f;
        const float head_prior = std::clamp(1.20f - std::sqrt(hdx * hdx + hdy * hdy), 0.0f, 1.0f);

        const float shoulder_y = cy + 0.16f;
        const float torso_w = 0.26f + std::max(0.0f, ny - shoulder_y) * 0.52f;
        const float tdx = (nx - cx) / torso_w;
        const float tdy = (ny - (cy + 0.56f)) / 0.44f;
        const float torso_prior = (ny > shoulder_y)
            ? std::clamp(1.22f - std::sqrt(tdx * tdx + tdy * tdy), 0.0f, 1.0f)
            : 0.0f;
        const float spatial = std::max(head_prior, torso_prior);
        const bool is_skin = (yy > 48.0f && cb >= 76.0f && cb <= 128.0f && cr >= 132.0f && cr <= 176.0f);

        float fg = 0.0f;
        if (is_skin && spatial > 0.08f) {
          fg = 1.0f;
        } else if (geo_fg > 0.72f && spatial > 0.05f) {
          fg = std::max(geo_fg, color_fg);
        } else if (spatial > 0.78f && geo_fg > 0.25f) {
          fg = std::clamp(0.45f + 0.55f * std::max(geo_fg, color_fg), 0.0f, 1.0f);
        } else {
          fg = std::clamp(geo_fg * 0.62f + color_fg * 0.35f + spatial * 0.25f - 0.22f, 0.0f, 1.0f);
        }
        raw_mask[p] = fg;
      }
    }

    // 5. Refine with edge-preserving Guided Filter so the mask hugs real hair/shoulders/body edges!
    GuidedFilterMask(guide, raw_mask, smooth2, w, h, 5, 0.008f);
  }

  // 6. Smooth temporal EMA to eliminate edge shimmer between frames.
  {
    std::lock_guard lock(frame_mutex_);
    if (prev_fg_mask_.size() == pixels) {
      const float alpha_cur = neural_ok ? 0.78f : 0.65f;
      const float alpha_prev = 1.0f - alpha_cur;
      for (size_t i = 0; i < pixels; ++i) {
        smooth2[i] = alpha_cur * smooth2[i] + alpha_prev * prev_fg_mask_[i];
      }
    }
    prev_fg_mask_ = smooth2;
  }

  // 7. Prepare background buffer (creamy Gaussian-like blur OR custom uploaded image).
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
      } else if (custom_bg_rgb_.size() == static_cast<size_t>(kCamOutWidth) * static_cast<size_t>(kCamOutHeight) * 3) {
        bg_buf.resize(pixels * 3);
        DownscaleRgb24(custom_bg_rgb_.data(), kCamOutWidth, kCamOutHeight,
                       kCamOutWidth * 3, bg_buf.data(), w, h);
      }
    }
    if (bg_buf.size() != pixels * 3) {
      bg_buf = BuildDefaultStudioBg(w, h);
    }
  }

  // 8. Alpha-composite sharp person over blurred/custom background.
  for (size_t i = 0; i < pixels; ++i) {
    const float a = neural_ok
        ? std::clamp((smooth2[i] - 0.08f) / 0.80f, 0.0f, 1.0f)
        : std::clamp((smooth2[i] - 0.18f) / 0.66f, 0.0f, 1.0f);
    const float inv = 1.0f - a;
    const size_t idx = i * 3;
    rgb[idx + 0] = static_cast<uint8_t>(std::clamp(rgb[idx + 0] * a + bg_buf[idx + 0] * inv, 0.0f, 255.0f));
    rgb[idx + 1] = static_cast<uint8_t>(std::clamp(rgb[idx + 1] * a + bg_buf[idx + 1] * inv, 0.0f, 255.0f));
    rgb[idx + 2] = static_cast<uint8_t>(std::clamp(rgb[idx + 2] * a + bg_buf[idx + 2] * inv, 0.0f, 255.0f));
  }
}

void SupportCallManager::Poll(const SendPacketFn& send_packet) {
  if (!active_.load()) return;
#ifdef __APPLE__
  if (!capture_stream_ && mic_enabled_.load() && EnsureMacMicrophonePermission(false) == 1) {
    OpenAudio();
  }
#endif

  // 1. Drain captured microphone audio in 20 ms wideband 24 kHz chunks (480 samples -> 246 bytes IMA-ADPCM).
  if (capture_stream_) {
    static thread_local float hp_in = 0.0f, hp_out = 0.0f, gate_gain = 1.0f;
    std::array<int16_t, kAudioFrameSamples> pcm{};
    const int chunk_bytes = kAudioFrameSamples * static_cast<int>(sizeof(int16_t));
    int sent_chunks = 0;
    while (SDL_GetAudioStreamAvailable(capture_stream_) >= chunk_bytes && sent_chunks < 4) {
      const int got = SDL_GetAudioStreamData(capture_stream_, pcm.data(), chunk_bytes);
      if (got < chunk_bytes) break;
      ++sent_chunks;
      if (!mic_enabled_.load()) { mic_level_.store(0.0f); continue; }
      double sq = 0.0;
      for (int16_t s : pcm) sq += static_cast<double>(s) * static_cast<double>(s);
      const float lvl = std::clamp(static_cast<float>(std::sqrt(sq / pcm.size()) / 4200.0), 0.0f, 1.0f);
      mic_level_.store(mic_level_.load() * 0.45f + lvl * 0.55f);
      ProcessVoicePcm(pcm.data(), pcm.size(), hp_in, hp_out, gate_gain);
      const auto adpcm = EncodeImaAdpcmBlock(pcm.data(), pcm.size());
      nlohmann::json pkt{
          {"type", "torobyte_call_audio"},
          {"d", Base64Encode(adpcm.data(), adpcm.size())},
      };
      if (send_packet) send_packet(pkt.dump());
    }
  }

  // 2. Capture & send webcam frame at ~15 fps (400x300 HD JPEG) if camera is active.
  //    Rate-limit BEFORE color conversion, downscaling, and background blur so the UI thread never stalls.
  if (camera_ && cam_enabled_.load()) {
    Uint64 ts = 0;
    SDL_Surface* raw = SDL_AcquireCameraFrame(camera_, &ts);
    if (raw) {
      const auto now = std::chrono::steady_clock::now();
      const bool due = (last_video_send_.time_since_epoch().count() == 0 ||
                        now - last_video_send_ >= std::chrono::milliseconds(66));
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

          if (send_packet) {
            int send_w = kCamOutWidth;
            int send_h = kCamOutHeight;
            auto compressed = CompressRgbFrame(scaled.data(), send_w, send_h, 76);
            // Guarantee Base64 JSON packet stays safely under 64 KB WebRTC DataChannel cap.
            if (compressed.size() > 36000) {
              compressed = CompressRgbFrame(scaled.data(), send_w, send_h, 58);
            }
            nlohmann::json pkt{
                {"type", "torobyte_call_video"},
                {"w", send_w},
                {"h", send_h},
                {"d", Base64Encode(compressed.data(), compressed.size())},
            };
            send_packet(pkt.dump());
          }
        }
      }
    }
  }
}

void SupportCallManager::PollRtc(const SendAudioPcmFn& send_audio,
                                 const SendVideoNv12Fn& send_video) {
  if (!active_.load()) return;
#ifdef __APPLE__
  if (!capture_stream_ && mic_enabled_.load() && EnsureMacMicrophonePermission(false) == 1) {
    OpenAudio();
  }
#endif

  // 1. Drain captured microphone audio in exact 10 ms 48 kHz chunks (480 samples = 960 bytes for Opus).
  if (capture_stream_) {
    static thread_local float hp_in = 0.0f, hp_out = 0.0f, gate_gain = 1.0f;
    std::array<int16_t, kAudioFrameSamples> pcm{};
    const int chunk_bytes = kAudioFrameSamples * static_cast<int>(sizeof(int16_t));
    int sent_chunks = 0;
    while (SDL_GetAudioStreamAvailable(capture_stream_) >= chunk_bytes && sent_chunks < 8) {
      const int got = SDL_GetAudioStreamData(capture_stream_, pcm.data(), chunk_bytes);
      if (got < chunk_bytes) break;
      ++sent_chunks;
      if (!mic_enabled_.load()) { mic_level_.store(0.0f); continue; }
      double sq = 0.0;
      for (int16_t s : pcm) sq += static_cast<double>(s) * static_cast<double>(s);
      const float lvl = std::clamp(static_cast<float>(std::sqrt(sq / pcm.size()) / 4200.0), 0.0f, 1.0f);
      mic_level_.store(mic_level_.load() * 0.45f + lvl * 0.55f);
      ProcessVoicePcm(pcm.data(), pcm.size(), hp_in, hp_out, gate_gain);
      if (send_audio) send_audio(pcm.data(), pcm.size());
    }
  }

  // 2. Capture & send HD webcam frame at ~24 fps (640x480 NV12 -> MiniRTC H.264 hardware/software RTP).
  if (camera_ && cam_enabled_.load()) {
    Uint64 ts = 0;
    SDL_Surface* raw = SDL_AcquireCameraFrame(camera_, &ts);
    if (raw) {
      const auto now = std::chrono::steady_clock::now();
      const bool due = (last_video_send_.time_since_epoch().count() == 0 ||
                        now - last_video_send_ >= std::chrono::milliseconds(41));
      if (!due) {
        SDL_ReleaseCameraFrame(camera_, raw);
      } else {
        last_video_send_ = now;
        SDL_Surface* rgb = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGB24);
        SDL_ReleaseCameraFrame(camera_, raw);
        if (rgb) {
          std::vector<uint8_t> scaled(static_cast<size_t>(kRtcCamWidth) *
                                      static_cast<size_t>(kRtcCamHeight) * 3);
          DownscaleRgb24(static_cast<const uint8_t*>(rgb->pixels), rgb->w, rgb->h,
                         rgb->pitch, scaled.data(), kRtcCamWidth, kRtcCamHeight);
          SDL_DestroySurface(rgb);

          ApplyVideoBackgroundEffect(scaled, kRtcCamWidth, kRtcCamHeight);

          {
            std::lock_guard lock(frame_mutex_);
            local_frame_.width = kRtcCamWidth;
            local_frame_.height = kRtcCamHeight;
            local_frame_.rgb = scaled;
            ++local_frame_.sequence;
          }

          if (send_video) {
            std::vector<uint8_t> nv12;
            Rgb24ToNv12(scaled.data(), kRtcCamWidth, kRtcCamHeight, nv12);
            send_video(nv12.data(), nv12.size(), kRtcCamWidth, kRtcCamHeight);
          }
        }
      }
    }
  }
}

void SupportCallManager::OnRemotePcmAudio(const int16_t* pcm, size_t samples) {
  if (!active_.load() || !pcm || samples == 0) return;
  std::lock_guard plk(playback_mutex_);
  if (!playback_stream_) return;
  // Tight low-latency Meet-style jitter trim: keep <= 240 ms buffered, trim excess gently to ~80 ms.
  const int max_bytes = (audio_sample_rate_ * 2 * 24) / 100;
  const int target_bytes = (audio_sample_rate_ * 2 * 8) / 100;
  const int avail = SDL_GetAudioStreamAvailable(playback_stream_);
  if (avail > max_bytes) {
    int to_drop = avail - target_bytes;
    std::array<uint8_t, 2048> discard{};
    while (to_drop > 0) {
      const int n = SDL_GetAudioStreamData(
          playback_stream_, discard.data(),
          std::min<int>(to_drop, static_cast<int>(discard.size())));
      if (n <= 0) break;
      to_drop -= n;
    }
  }
  SDL_PutAudioStreamData(playback_stream_, pcm,
                         static_cast<int>(samples * sizeof(int16_t)));
}

void SupportCallManager::OnRemoteNv12Video(const uint8_t* nv12, size_t size,
                                           int width, int height) {
  if (!active_.load() || !nv12 || width <= 0 || height <= 0 ||
      width > 1920 || height > 1080) return;
  const size_t expected = (static_cast<size_t>(width) * static_cast<size_t>(height) * 3) / 2;
  if (size < expected) return;
  std::vector<uint8_t> rgb;
  Nv12ToRgb24(nv12, width, height, rgb);
  std::lock_guard lock(frame_mutex_);
  remote_frame_.width = width;
  remote_frame_.height = height;
  remote_frame_.rgb = std::move(rgb);
  ++remote_frame_.sequence;
}

void SupportCallManager::OnRemoteAudioPacket(const std::string& b64_payload) {
  if (!active_.load() || !playback_stream_ || b64_payload.empty()) return;
  const auto bytes = Base64Decode(b64_payload);
  if (bytes.empty()) return;
  std::vector<int16_t> pcm;
  if (bytes.size() >= 7 && bytes[0] == 0x41 && bytes[1] == 0x44) {
    // Wideband 24 kHz 16-bit IMA-ADPCM packet
    pcm = DecodeImaAdpcmBlock(bytes);
  } else {
    // Backward-compatible legacy 16 kHz G.711 u-law -> simple 1.5x upsample to 24 kHz
    pcm.reserve((bytes.size() * 3) / 2 + 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
      const int16_t s0 = ULawToLinear(bytes[i]);
      pcm.push_back(s0);
      if ((i & 1) == 0 && i + 1 < bytes.size()) {
        const int16_t s1 = ULawToLinear(bytes[i + 1]);
        pcm.push_back(static_cast<int16_t>((static_cast<int>(s0) + static_cast<int>(s1)) / 2));
      }
    }
  }
  if (pcm.empty()) return;
  // Smooth low-latency jitter buffer: if drift exceeds 480 ms, trim only the oldest excess
  // (keeping ~140 ms queued) instead of clearing the whole stream to silence.
  const int max_bytes = (kCallSampleRate * 2 * 48) / 100;
  const int target_bytes = (kCallSampleRate * 2 * 14) / 100;
  const int avail = SDL_GetAudioStreamAvailable(playback_stream_);
  if (avail > max_bytes) {
    int to_drop = avail - target_bytes;
    std::array<uint8_t, 2048> discard{};
    while (to_drop > 0) {
      const int n = SDL_GetAudioStreamData(
          playback_stream_, discard.data(),
          std::min<int>(to_drop, static_cast<int>(discard.size())));
      if (n <= 0) break;
      to_drop -= n;
    }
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
