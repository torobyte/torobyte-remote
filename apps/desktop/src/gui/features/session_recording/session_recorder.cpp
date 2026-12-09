#include "session_recorder.h"

#include <libyuv.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <sstream>

#include "nv12_scaler.h"
#include "rd_log.h"
#include "thumbnail/stb_image_write.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace crossdesk {
namespace {

constexpr int kTargetFps = 8;
constexpr auto kMinFrameInterval = std::chrono::milliseconds(1000 / kTargetFps);
constexpr int kMaxRecordWidth = 1280;
constexpr int kMaxRecordHeight = 720;
constexpr int kJpegQuality = 72;

void WriteU32(std::ofstream& f, uint32_t v) {
  unsigned char b[4] = {
      static_cast<unsigned char>(v & 0xFFu),
      static_cast<unsigned char>((v >> 8) & 0xFFu),
      static_cast<unsigned char>((v >> 16) & 0xFFu),
      static_cast<unsigned char>((v >> 24) & 0xFFu),
  };
  f.write(reinterpret_cast<const char*>(b), 4);
}

void WriteU16(std::ofstream& f, uint16_t v) {
  unsigned char b[2] = {
      static_cast<unsigned char>(v & 0xFFu),
      static_cast<unsigned char>((v >> 8) & 0xFFu),
  };
  f.write(reinterpret_cast<const char*>(b), 2);
}

void WriteFourCC(std::ofstream& f, const char cc[4]) {
  f.write(cc, 4);
}

void StbiVecWrite(void* ctx, void* data, int size) {
  if (!ctx || !data || size <= 0) return;
  auto* vec = static_cast<std::vector<uint8_t>*>(ctx);
  const auto* p = static_cast<const uint8_t*>(data);
  vec->insert(vec->end(), p, p + size);
}

std::string SanitizeToken(const std::string& raw) {
  std::string out;
  for (unsigned char c : raw) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('_');
    }
    if (out.size() >= 28) break;
  }
  return out;
}

}  // namespace

SessionRecorder::~SessionRecorder() { Stop(); }

std::filesystem::path SessionRecorder::DefaultRecordingsDirectory() {
  std::filesystem::path base;
#ifdef _WIN32
  PWSTR videos_dir = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &videos_dir)) &&
      videos_dir) {
    base = std::filesystem::path(videos_dir);
    CoTaskMemFree(videos_dir);
  } else if (const char* up = std::getenv("USERPROFILE"); up && *up) {
    base = std::filesystem::path(up) / "Videos";
  }
#elif defined(__APPLE__)
  if (const char* home = std::getenv("HOME"); home && *home) {
    base = std::filesystem::path(home) / "Movies";
  }
#else
  if (const char* home = std::getenv("HOME"); home && *home) {
    base = std::filesystem::path(home) / "Videos";
  }
#endif
  if (base.empty()) base = std::filesystem::temp_directory_path();
  return base / "TorobyteRemoto";
}

bool SessionRecorder::Start(const std::string& remote_id,
                            const std::string& display_name) {
  if (recording_.load()) return true;
  Stop();

  const auto dir = DefaultRecordingsDirectory();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);

  const std::time_t tt = std::time(nullptr);
  std::tm tm_val{};
#ifdef _WIN32
  localtime_s(&tm_val, &tt);
#else
  localtime_r(&tt, &tm_val);
#endif
  char ts[32]{};
  std::strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm_val);
  std::string label = SanitizeToken(display_name);
  std::string id_clean = SanitizeToken(remote_id);
  std::string fname = "Torobyte_" + (label.empty() ? id_clean : (label + "_" + id_clean)) +
                      "_" + ts + ".avi";
  output_path_ = dir / fname;
  file_.open(output_path_, std::ios::binary | std::ios::trunc);
  if (!file_.is_open()) {
    LOG_WARN("SessionRecorder: cannot open {}", output_path_.string());
    return false;
  }

  out_w_ = 0;
  out_h_ = 0;
  frame_count_ = 0;
  movi_start_pos_ = 0;
  index_.clear();
  {
    std::lock_guard lock(mutex_);
    pending_nv12_.clear();
    has_pending_ = false;
  }
  started_at_ = std::chrono::steady_clock::now();
  last_accept_ = {};
  stop_requested_.store(false);
  recording_.store(true);
  worker_ = std::thread([this]() { WorkerLoop(); });
  LOG_INFO("SessionRecorder: started -> {}", output_path_.string());
  return true;
}

std::string SessionRecorder::Stop() {
  const bool was_running = recording_.exchange(false);
  stop_requested_.store(true);
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
  if (was_running) {
    FinalizeAviFile();
    LOG_INFO("SessionRecorder: stopped ({} frames) -> {}", frame_count_,
             output_path_.string());
  } else if (file_.is_open()) {
    file_.close();
  }
  return output_path_.string();
}

int64_t SessionRecorder::ElapsedSeconds() const {
  if (!recording_.load()) return 0;
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::steady_clock::now() - started_at_)
      .count();
}

std::string SessionRecorder::OutputPath() const { return output_path_.string(); }

void SessionRecorder::PushNv12Frame(const uint8_t* nv12, int width, int height) {
  if (!recording_.load() || !nv12 || width <= 0 || height <= 0 ||
      (width % 2) != 0 || (height % 2) != 0) {
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (last_accept_.time_since_epoch().count() != 0 &&
      now - last_accept_ < kMinFrameInterval) {
    return;
  }
  std::unique_lock lock(mutex_, std::try_to_lock);
  if (!lock.owns_lock() || has_pending_) return;
  const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 3 / 2;
  pending_nv12_.resize(bytes);
  std::memcpy(pending_nv12_.data(), nv12, bytes);
  pending_w_ = width;
  pending_h_ = height;
  has_pending_ = true;
  last_accept_ = now;
  lock.unlock();
  cv_.notify_one();
}

void SessionRecorder::WriteHeaderPlaceholder(int w, int h) {
  out_w_ = w;
  out_h_ = h;
  file_.seekp(0, std::ios::beg);
  // RIFF AVI header + hdrl + LIST movi (fixed 224-byte header)
  WriteFourCC(file_, "RIFF");
  WriteU32(file_, 0);  // [4] file size - 8 (patched on finalize)
  WriteFourCC(file_, "AVI ");

  WriteFourCC(file_, "LIST");
  WriteU32(file_, 192);  // hdrl list size
  WriteFourCC(file_, "hdrl");

  // avih (56 bytes)
  WriteFourCC(file_, "avih");
  WriteU32(file_, 56);
  WriteU32(file_, static_cast<uint32_t>(1000000 / kTargetFps));  // dwMicroSecPerFrame
  WriteU32(file_, 0);        // dwMaxBytesPerSec
  WriteU32(file_, 0);        // dwPaddingGranularity
  WriteU32(file_, 0x10u);    // AVIF_HASINDEX
  WriteU32(file_, 0);        // [48] dwTotalFrames (patched)
  WriteU32(file_, 0);        // dwInitialFrames
  WriteU32(file_, 1);        // dwStreams
  WriteU32(file_, 1024 * 1024);  // dwSuggestedBufferSize
  WriteU32(file_, static_cast<uint32_t>(w));
  WriteU32(file_, static_cast<uint32_t>(h));
  WriteU32(file_, 0); WriteU32(file_, 0); WriteU32(file_, 0); WriteU32(file_, 0);

  // LIST strl (116 bytes)
  WriteFourCC(file_, "LIST");
  WriteU32(file_, 116);
  WriteFourCC(file_, "strl");

  // strh (56 bytes)
  WriteFourCC(file_, "strh");
  WriteU32(file_, 56);
  WriteFourCC(file_, "vids");
  WriteFourCC(file_, "MJPG");
  WriteU32(file_, 0);
  WriteU16(file_, 0);
  WriteU16(file_, 0);
  WriteU32(file_, 0);
  WriteU32(file_, 1);           // dwScale
  WriteU32(file_, kTargetFps);  // dwRate
  WriteU32(file_, 0);
  WriteU32(file_, 0);           // [140] dwLength (patched)
  WriteU32(file_, 1024 * 1024);
  WriteU32(file_, 10000);
  WriteU32(file_, 0);
  WriteU16(file_, 0); WriteU16(file_, 0);
  WriteU16(file_, static_cast<uint16_t>(w));
  WriteU16(file_, static_cast<uint16_t>(h));

  // strf BITMAPINFOHEADER (40 bytes)
  WriteFourCC(file_, "strf");
  WriteU32(file_, 40);
  WriteU32(file_, 40);
  WriteU32(file_, static_cast<uint32_t>(w));
  WriteU32(file_, static_cast<uint32_t>(h));
  WriteU16(file_, 1);
  WriteU16(file_, 24);
  WriteFourCC(file_, "MJPG");
  WriteU32(file_, static_cast<uint32_t>(w * h * 3));
  WriteU32(file_, 0); WriteU32(file_, 0); WriteU32(file_, 0); WriteU32(file_, 0);

  // LIST movi
  WriteFourCC(file_, "LIST");
  movi_start_pos_ = static_cast<uint32_t>(file_.tellp());
  WriteU32(file_, 0);  // patched on finalize
  WriteFourCC(file_, "movi");
}

void SessionRecorder::FinalizeAviFile() {
  if (!file_.is_open()) return;
  if (out_w_ <= 0 || out_h_ <= 0 || frame_count_ == 0) {
    file_.close();
    std::error_code ec;
    std::filesystem::remove(output_path_, ec);
    return;
  }
  const uint32_t movi_end = static_cast<uint32_t>(file_.tellp());
  const uint32_t movi_size = movi_end - (movi_start_pos_ + 4);

  // Append idx1 chunk
  WriteFourCC(file_, "idx1");
  WriteU32(file_, static_cast<uint32_t>(index_.size() * 16));
  for (const auto& e : index_) {
    WriteFourCC(file_, "00dc");
    WriteU32(file_, 0x10u);  // AVIIF_KEYFRAME
    WriteU32(file_, e.offset);
    WriteU32(file_, e.size);
  }
  const uint32_t file_end = static_cast<uint32_t>(file_.tellp());

  // Patch sizes & frame counts
  file_.seekp(4, std::ios::beg);
  WriteU32(file_, file_end - 8);
  file_.seekp(48, std::ios::beg);
  WriteU32(file_, frame_count_);
  file_.seekp(140, std::ios::beg);
  WriteU32(file_, frame_count_);
  file_.seekp(movi_start_pos_, std::ios::beg);
  WriteU32(file_, movi_size);

  file_.flush();
  file_.close();
}

void SessionRecorder::WorkerLoop() {
  std::vector<uint8_t> local_nv12;
  std::vector<uint8_t> scaled_nv12;
  std::vector<uint8_t> scratch;
  std::vector<uint8_t> rgba;
  std::vector<uint8_t> jpeg;
  jpeg.reserve(128 * 1024);

  while (true) {
    int w = 0, h = 0;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this]() { return has_pending_ || stop_requested_.load(); });
      if (!has_pending_ && stop_requested_.load()) break;
      local_nv12.swap(pending_nv12_);
      w = pending_w_;
      h = pending_h_;
      has_pending_ = false;
    }
    if (w <= 0 || h <= 0 || !file_.is_open()) continue;

    if (out_w_ == 0 || out_h_ == 0) {
      const double scale = std::min(
          {1.0, static_cast<double>(kMaxRecordWidth) / w,
           static_cast<double>(kMaxRecordHeight) / h});
      const int dw = std::max(16, (static_cast<int>(w * scale)) & ~1);
      const int dh = std::max(16, (static_cast<int>(h * scale)) & ~1);
      WriteHeaderPlaceholder(dw, dh);
    }

    const uint8_t* src_nv12 = local_nv12.data();
    if (w != out_w_ || h != out_h_) {
      scaled_nv12.resize(static_cast<size_t>(out_w_) * static_cast<size_t>(out_h_) * 3 / 2);
      if (ScaleNv12ViaI420(local_nv12.data(), w, local_nv12.data() + w * h, w,
                           w, h, scaled_nv12.data(), out_w_,
                           scaled_nv12.data() + out_w_ * out_h_, out_w_,
                           out_w_, out_h_, libyuv::kFilterBilinear, &scratch) != 0) {
        continue;
      }
      src_nv12 = scaled_nv12.data();
    }

    rgba.resize(static_cast<size_t>(out_w_) * static_cast<size_t>(out_h_) * 4);
    if (libyuv::NV12ToABGR(src_nv12, out_w_, src_nv12 + out_w_ * out_h_, out_w_,
                           rgba.data(), out_w_ * 4, out_w_, out_h_) != 0) {
      continue;
    }

    jpeg.clear();
    if (stbi_write_jpg_to_func(StbiVecWrite, &jpeg, out_w_, out_h_, 4,
                               rgba.data(), kJpegQuality) == 0 ||
        jpeg.empty()) {
      continue;
    }

    const uint32_t chunk_pos = static_cast<uint32_t>(file_.tellp());
    const uint32_t rel_offset = chunk_pos - (movi_start_pos_ + 4);
    const uint32_t jpeg_size = static_cast<uint32_t>(jpeg.size());
    WriteFourCC(file_, "00dc");
    WriteU32(file_, jpeg_size);
    file_.write(reinterpret_cast<const char*>(jpeg.data()),
                static_cast<std::streamsize>(jpeg_size));
    if (jpeg_size & 1u) {
      const char pad = 0;
      file_.write(&pad, 1);
    }
    index_.push_back({rel_offset, jpeg_size});
    ++frame_count_;
    // Guard against 32-bit RIFF AVI 1.8 GB boundary
    if (chunk_pos > 1800000000u) {
      recording_.store(false);
      break;
    }
  }
}

}  // namespace crossdesk
