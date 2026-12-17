#ifndef CROSSDESK_GUI_FEATURES_SUPPORT_CALL_MANAGER_H_
#define CROSSDESK_GUI_FEATURES_SUPPORT_CALL_MANAGER_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct SDL_AudioStream;
struct SDL_Camera;

namespace crossdesk {

struct WebcamFrameRgb {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgb;  // width * height * 3 (RGB24)
  uint64_t sequence = 0;
};

enum class VideoBgMode : int {
  None = 0,
  Blur = 1,
  CustomImage = 2,
};

// Full-duplex 16 kHz G.711 u-law voice + 192x144 RGB24 webcam call manager
// backed directly by SDL3 Audio + SDL3 Camera (no virtual drivers needed).
class SupportCallManager {
 public:
  using SendPacketFn = std::function<void(const std::string& json_payload)>;
  using SendAudioPcmFn = std::function<void(const int16_t* pcm_48k_mono, size_t samples)>;
  using SendVideoNv12Fn = std::function<void(const uint8_t* nv12, size_t size, int width, int height)>;

  SupportCallManager() = default;
  ~SupportCallManager();

  SupportCallManager(const SupportCallManager&) = delete;
  SupportCallManager& operator=(const SupportCallManager&) = delete;

  bool Start(bool enable_mic, bool enable_cam);
  // Native WebRTC mode: 48 kHz mono PCM (Opus 10ms = 480 samples) + 640x480 NV12 (H.264 @ 24fps).
  bool StartRtc(bool enable_mic, bool enable_cam);
  bool StartCameraPreview();
  void Stop();

  static std::vector<std::string> ListMicrophones();
  static std::vector<std::string> ListSpeakers();
  static std::vector<std::string> ListCameras();

  void SetPreferredDevices(const std::string& mic_name,
                           const std::string& speaker_name,
                           const std::string& camera_name);

  void SetMicEnabled(bool enabled);
  bool SetCamEnabled(bool enabled);

  void SetVideoBgMode(VideoBgMode mode);
  VideoBgMode GetVideoBgMode() const { return static_cast<VideoBgMode>(bg_mode_.load()); }
  bool SetCustomBackgroundRgba(int width, int height, const uint8_t* rgba);
  bool HasCustomBackground() const;

  bool IsActive() const { return active_.load(); }
  bool IsRtcMode() const { return rtc_mode_.load(); }
  bool IsMicEnabled() const { return mic_enabled_.load(); }
  bool IsCamEnabled() const { return cam_enabled_.load(); }
  float GetMicLevel() const { return mic_level_.load(); }

  // Polled periodically from the UI tick (~16 ms) while active.
  void Poll(const SendPacketFn& send_packet);
  // Native WebRTC poll: emits 10ms 48 kHz PCM frames (Opus) + 640x480 NV12 frames (H.264).
  void PollRtc(const SendAudioPcmFn& send_audio, const SendVideoNv12Fn& send_video);

  // Feed an incoming audio or video packet received over the control channel.
  void OnRemoteAudioPacket(const std::string& b64_ulaw);
  void OnRemoteVideoPacket(int width, int height, const std::string& b64_qoi);
  // Feed decoded native WebRTC 48 kHz mono PCM audio / NV12 video directly from MiniRTC.
  void OnRemotePcmAudio(const int16_t* pcm, size_t samples);
  void OnRemoteNv12Video(const uint8_t* nv12, size_t size, int width, int height);

  bool CopyLatestLocalFrame(WebcamFrameRgb& out, uint64_t& last_seq) const;
  bool CopyLatestRemoteFrame(WebcamFrameRgb& out, uint64_t& last_seq) const;
  void ClearRemoteFrame();

  std::string LastError() const;

 private:
  bool OpenAudio();
  void CloseAudio();
  bool OpenCamera();
  void CloseCamera();
  void ApplyVideoBackgroundEffect(std::vector<uint8_t>& rgb, int width, int height);

  std::atomic<bool> active_{false};
  std::atomic<bool> rtc_mode_{false};
  std::atomic<bool> mic_enabled_{true};
  std::atomic<bool> cam_enabled_{false};
  std::atomic<float> mic_level_{0.0f};
  std::atomic<int> bg_mode_{0};

  int audio_sample_rate_ = 24000;
  std::mutex playback_mutex_;

  SDL_AudioStream* capture_stream_ = nullptr;
  SDL_AudioStream* playback_stream_ = nullptr;
  SDL_Camera* camera_ = nullptr;

  std::chrono::steady_clock::time_point last_video_send_{};

  mutable std::mutex frame_mutex_;
  std::string preferred_mic_;
  std::string preferred_speaker_;
  std::string preferred_camera_;
  WebcamFrameRgb local_frame_;
  WebcamFrameRgb remote_frame_;
  std::vector<uint8_t> custom_bg_rgb_;  // 192 * 144 * 3
  std::vector<float> prev_fg_mask_;     // 192 * 144 temporal smoothing
  std::vector<float> bg_model_rgb_;     // adaptive room background model
  std::string last_error_;
};

}  // namespace crossdesk

#endif  // CROSSDESK_GUI_FEATURES_SUPPORT_CALL_MANAGER_H_
