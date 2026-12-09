#ifndef CROSSDESK_GUI_FEATURES_SESSION_RECORDER_H_
#define CROSSDESK_GUI_FEATURES_SESSION_RECORDER_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace crossdesk {

// Cross-platform MJPEG-AVI session recorder (zero external dependencies).
// Encodes incoming remote NV12 frames on a dedicated background thread so UI
// and WebRTC decoding stay responsive.
class SessionRecorder {
 public:
  SessionRecorder() = default;
  ~SessionRecorder();

  SessionRecorder(const SessionRecorder&) = delete;
  SessionRecorder& operator=(const SessionRecorder&) = delete;

  bool Start(const std::string& remote_id, const std::string& display_name);
  std::string Stop();

  bool IsRecording() const { return recording_.load(); }
  int64_t ElapsedSeconds() const;
  std::string OutputPath() const;

  // Non-blocking frame submission (drops frame if encoder is busy or rate-limited).
  void PushNv12Frame(const uint8_t* nv12, int width, int height);

  static std::filesystem::path DefaultRecordingsDirectory();

 private:
  struct IndexEntry {
    uint32_t offset = 0;
    uint32_t size = 0;
  };

  void WorkerLoop();
  void WriteHeaderPlaceholder(int w, int h);
  void FinalizeAviFile();

  std::atomic<bool> recording_{false};
  std::atomic<bool> stop_requested_{false};
  std::chrono::steady_clock::time_point started_at_{};
  std::chrono::steady_clock::time_point last_accept_{};

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<uint8_t> pending_nv12_;
  int pending_w_ = 0;
  int pending_h_ = 0;
  bool has_pending_ = false;

  std::thread worker_;
  std::filesystem::path output_path_;
  std::ofstream file_;
  int out_w_ = 0;
  int out_h_ = 0;
  uint32_t frame_count_ = 0;
  uint32_t movi_start_pos_ = 0;
  std::vector<IndexEntry> index_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_SESSION_RECORDER_H_
