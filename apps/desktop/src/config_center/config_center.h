/*
 * @Author: DI JUNKUN
 * @Date: 2024-05-29
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _CONFIG_CENTER_H_
#define _CONFIG_CENTER_H_

#include <minirtc.h>

#include <array>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "privacy/privacy_screen_mode.h"
#include "slint_backend_preference.h"

namespace crossdesk {

class ConfigCenter {
 public:
  enum class LANGUAGE {
    CHINESE = 0, ENGLISH = 1, RUSSIAN = 2, TRADITIONAL_CHINESE = 3,
    JAPANESE = 4, KOREAN = 5, GERMAN = 6, FRENCH = 7, SPANISH = 8,
    BRAZILIAN_PORTUGUESE = 9, TURKISH = 10, HEBREW = 11, SYSTEM = 12
  };
  // config.ini and numeric console commands reserve 10 for "follow system".
  static constexpr int kSystemLanguageSetting = 10;
  static LANGUAGE LanguageFromSetting(long value);
  static int LanguageSettingValue(LANGUAGE language);
  enum class CONNECTION_MODE { DEVICE_ID = 0, DIRECT_IP = 1 };
  // Persisted values. Zero was the combined H.264/H.265 option.
  enum class VIDEO_ENCODE_FORMAT { H264 = 3, H265 = 2, AV1 = 1 };
  // Display order shared by the desktop and console settings.
  static constexpr std::array kVideoEncodeFormats{
      VIDEO_ENCODE_FORMAT::H264, VIDEO_ENCODE_FORMAT::H265, VIDEO_ENCODE_FORMAT::AV1};
  enum class TURN_MODE {
    DISABLED = 0,
    AUTO_UDP_TCP = 1,
    FORCE_UDP = 2,
    FORCE_TCP = 3
  };

 public:
  enum class LoadMode { RepairFile, ReadOnly };
  explicit ConfigCenter(const std::string& config_path = "config.ini",
                        LoadMode mode = LoadMode::RepairFile);
  ~ConfigCenter();

  struct StreamWindowSize {
    int width;
    int height;
    bool operator==(const StreamWindowSize& other) const {
      return width == other.width && height == other.height;
    }
  };

  // write config
  int SetLanguage(LANGUAGE language);
  int SetSlintBackend(SlintBackendPreference backend);
  int SetConnectionMode(CONNECTION_MODE mode);
  int SetNetworkAccess(bool enable_ip, bool ip_only);
  // The Windows transport host stores this even though it has no LAN listener.
  int SetDesktopRealtimeRateControl(bool enabled);
  int SetVideoEncodeFormat(VIDEO_ENCODE_FORMAT video_encode_format);
  int ApplyServerVideoPolicy(int direct_bps, int relay_bps,
                             VIDEO_ENCODE_FORMAT format, bool encoder_default_sharp);
  int SetTurnMode(TURN_MODE turn_mode);
  int SetForceRelay(bool force_relay);
  int SetServerHost(const std::string& signal_server_host);
  int SetServerPort(int signal_server_port);
  static std::optional<std::string> NormalizeSignalingProxy(const std::string& proxy);
  int SetSignalingProxy(const std::string& proxy);
  int SetServerEndpoint(const std::string& address, int port);
  int SetSelfHosted(bool enable_self_hosted);
#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  bool MigrateAutostart();
  static bool MigrateAutostartFromFile(const std::string& config_path,
                                       bool client_running);
#endif
  int SetAutostart(bool enabled);
#ifdef _WIN32
  int SetAutostart(bool enabled, std::string& error,
                   const std::function<bool(std::string&)>& attach_gui = {});
#endif
  int SetDaemon(bool enable_daemon);
  int SetPrivacyScreen(bool enable_privacy_screen);
  int SetPrivacyLocalUnlock(bool allowed);
#ifdef __APPLE__
  int SetAutoVirtualDisplay(bool enabled);
  bool IsAutoVirtualDisplay() const { return auto_virtual_display_.load(); }
  int SetMacosImmersiveFullscreen(bool enabled);
  bool IsMacosImmersiveFullscreenEnabled() const { return macos_immersive_fullscreen_.load(); }
#endif
  int SetMuteLocalAudio(bool enabled);
  bool IsMuteLocalAudio() const { return mute_local_audio_.load(); }
  int SetLockOnDisconnect(bool enabled);
  int SetTrustedDevicesOnly(bool enabled);
  int SetSaveRemotePreviews(bool enabled);
  int SetPauseVideoWhenMinimized(bool enabled);
  int SetUseRemoteCursor(bool enabled);
  int SetClipboardSyncEnabled(bool enabled);
  int SetDeviceClipboardSyncEnabled(const std::string& device, bool enabled);
  int SetSwapMacosCtrlCmd(bool enabled);
  int SetInputSensitivity(const std::string& device, int mouse_percent, int wheel_percent);
  int SetStreamWindowSize(const std::string& device, StreamWindowSize size);
  int SetPortableServicePromptSuppressed(bool suppressed);
  int SetLastPresentedRelease(const std::string& version);
  int SetFileTransferSavePath(const std::string& path);
  int SetHasPersonalPassword(bool enabled);
  int SetDeskHubEnabled(bool enabled);
  int SetHideWallpaperOnConnect(bool enabled);
  int SetThemeMode(int mode);
  int SetCallMicDevice(const std::string& name);
  int SetCallSpeakerDevice(const std::string& name);
  int SetCallCameraDevice(const std::string& name);
  int SetCallBgMode(int mode);
  int SetCallBgImagePath(const std::string& path);
  int SetDefaultLocalPrinter(const std::string& printer_name);
  int SetExitLockPasswordHash(const std::string& hash);
  std::string GetExitLockPasswordHash() const;
  bool IsExitLockEnabled() const { return !GetExitLockPasswordHash().empty(); }
  static std::string HashExitLockPassword(const std::string& password);
  int SetAutoRecordSessions(bool enable);
  int SetAutostartBootstrapApplied(bool applied);
  bool IsFavoriteDeviceId(const std::string& device_id) const;
  int SetFavoriteDeviceId(const std::string& device_id, bool favorite);

  // read config

  LANGUAGE GetLanguage() const;
  SlintBackendPreference GetSlintBackend() const;
  CONNECTION_MODE GetConnectionMode() const;
  bool IsIpDirectEnabled() const;
  bool IsIpDirectOnly() const { return ip_direct_only_.load(); }
  VIDEO_ENCODE_FORMAT GetVideoEncodeFormat() const;
  int GetVideoEncodeFormatIndex() const;
  MiniRtcVideoCodec GetPreferredVideoCodec() const;
  bool IsDesktopRealtimeRateControlEnabled() const { return desktop_realtime_rate_control_.load(); }
  MiniRtcDesktopEncodingMode GetDesktopEncodingMode() const {
    return IsDesktopRealtimeRateControlEnabled() ? MiniRtcDesktopEncodingMode::LowLoad
                                                : MiniRtcDesktopEncodingMode::EncoderDefault;
  }
  TURN_MODE GetTurnMode() const;
  int GetDirectStartBitrateBps() const;
  int GetRelayStartBitrateBps() const;
  struct StartingBitrateCorrection {
    std::string key;
    std::string entered;
    int fallback_bps;
  };
  std::vector<StartingBitrateCorrection> TakeInvalidStartingBitrates();
  bool IsReceiverPaddingProbingDisabled() const;
  bool IsForceRelay() const;
  bool IsEnableSrtp() const;
  const std::string& GetSignalingProxy() const { return signaling_proxy_; }
  bool HasValidSignalingProxy() const { return signaling_proxy_valid_; }
  std::string GetSignalServerHost() const;
  int GetSignalServerPort() const;
  std::string GetDefaultServerHost() const;
  int GetDefaultSignalServerPort() const;
  bool IsSelfHosted() const;
  bool IsEnableAutostart() const;
  bool IsEnableDaemon() const;
  bool IsEnablePrivacyScreen() const;
  bool IsPrivacyLocalUnlockAllowed() const;
  std::string GetPrivacyCustomText() const;
  int SetPrivacyCustomText(const std::string& text);
  std::string GetPrivacyCustomImage() const;
  int SetPrivacyCustomImage(const std::string& image_path);
  bool IsPrivacyShowText() const { return privacy_show_text_.load(); }
  int SetPrivacyShowText(bool enabled);
  bool IsPrivacyShowImage() const { return privacy_show_image_.load(); }
  int SetPrivacyShowImage(bool enabled);
  bool IsPrivacyShowTimer() const { return privacy_show_timer_.load(); }
  int SetPrivacyShowTimer(bool enabled);
  int GetPrivacyTheme() const { return privacy_theme_.load(); }
  int SetPrivacyTheme(int theme);
  bool IsPrivacyShowTechnician() const { return privacy_show_technician_.load(); }
  int SetPrivacyShowTechnician(bool enabled);
  std::string GetPrivacyTechnicianName() const;
  void SetPrivacyTechnicianName(const std::string& name);
  int GetPrivacyImageOpacity() const { return privacy_image_opacity_.load(); }
  int SetPrivacyImageOpacity(int percent);
  bool IsNotifyDeviceStatus() const { return notify_device_status_.load(); }
  int SetNotifyDeviceStatus(bool enabled);
#if defined(_WIN32) || defined(__APPLE__)
  int SetPrivacyScreenMode(PrivacyScreenMode mode);
  PrivacyScreenMode GetPrivacyScreenMode() const { return privacy_screen_mode_.load(); }
#else
  static constexpr PrivacyScreenMode GetPrivacyScreenMode() { return PrivacyScreenMode::black; }
#endif
  bool IsLockOnDisconnect() const;
  bool IsTrustedDevicesOnly() const;
  bool IsSaveRemotePreviews() const;
  bool IsShowRecentConnections() const;
  int SetShowRecentConnections(bool enabled);
  bool IsPauseVideoWhenMinimized() const;
  bool UseRemoteCursor() const { return use_remote_cursor_.load(); }
  bool IsClipboardSyncEnabled() const { return clipboard_sync_enabled_.load(); }
  bool IsDeviceClipboardSyncEnabled(const std::string& device) const;
  bool IsSwapMacosCtrlCmd() const { return swap_macos_ctrl_cmd_.load(); }
  int GetMouseSensitivityPercent() const { return mouse_sensitivity_percent_.load(); }
  int GetWheelSensitivityPercent(const std::string& device) const;
  std::optional<StreamWindowSize> GetStreamWindowSize(const std::string& device) const;
  bool IsPortableServicePromptSuppressed() const;
  std::string GetLastPresentedRelease() const;
  std::string GetFileTransferSavePath() const;
  bool HasPersonalPassword() const { return has_personal_password_.load(); }
  bool IsDeskHubEnabled() const { return deskhub_enabled_.load(); }
  bool IsHideWallpaperOnConnect() const { return hide_wallpaper_on_connect_.load(); }
  int GetThemeMode() const { return theme_mode_.load(); }
  std::string GetCallMicDevice() const;
  std::string GetCallSpeakerDevice() const;
  std::string GetCallCameraDevice() const;
  int GetCallBgMode() const { return call_bg_mode_.load(); }
  std::string GetCallBgImagePath() const;
  std::string GetDefaultLocalPrinter() const;
  bool IsAutoRecordSessions() const { return auto_record_sessions_.load(); }
  bool IsAutostartBootstrapApplied() const { return autostart_bootstrap_applied_.load(); }

  int Load(LoadMode mode = LoadMode::RepairFile);
  int Save();
  // Only connection/admission preferences cross into the SYSTEM host profile.
  std::string ExportSharedHostConfig(std::optional<bool> ip_only = {},
                                     std::optional<bool> enable_ip = {}) const;
  // The protected machine snapshot is authoritative for the SYSTEM host.
  // The caller must successfully publish it before changing live policy.
  void UsePersistedHostIpPolicy(bool only, std::optional<bool> enable_ip = {}) {
    if (enable_ip) enable_ip_direct_ = *enable_ip;
    ip_direct_only_ = only;
  }
  int MirrorHostIpPolicy(bool only, std::optional<bool> enable_ip = {});
  int ApplySharedHostConfig(const std::string& contents, bool* save_failed = nullptr,
                            bool import_ip_policy = false, bool apply_lan_availability = false);

 private:
  int CommitIni(bool warn_only = false);
  int StoreValues(std::initializer_list<std::pair<const char*, std::string>> values);
  mutable std::mutex file_path_mutex_;
  std::string config_path_;
  struct IniStorage;
  std::unique_ptr<IniStorage> ini_;
  const char* section_ = "Settings";

  LANGUAGE language_ = LANGUAGE::SPANISH;
  CONNECTION_MODE connection_mode_ = CONNECTION_MODE::DEVICE_ID;
  bool enable_ip_direct_ = false;
  std::atomic<bool> ip_direct_only_{false};
  std::atomic<bool> desktop_realtime_rate_control_{false};
  VIDEO_ENCODE_FORMAT video_encode_format_ = VIDEO_ENCODE_FORMAT::H265;
  TURN_MODE turn_mode_ = TURN_MODE::AUTO_UDP_TCP;
  static constexpr int kDefaultDirectStartBitrateBps = 16'000'000;
  static constexpr int kDefaultRelayStartBitrateBps = 10'000'000;
  int direct_start_bitrate_bps_ = kDefaultDirectStartBitrateBps;
  int relay_start_bitrate_bps_ = kDefaultRelayStartBitrateBps;
  static constexpr bool kDefaultDisableReceiverPaddingProbing = true;
  bool disable_receiver_padding_probing_ = kDefaultDisableReceiverPaddingProbing;
  std::string signaling_proxy_;
  bool signaling_proxy_valid_ = true;
  std::string signal_server_host_ = "";
  std::string signal_server_host_default_ = "";
  int signal_server_port_ = 0;
  int server_port_default_ = 9099;
  bool enable_self_hosted_ = false;
  bool enable_autostart_ = true;
  bool enable_daemon_ = false;
  std::atomic<bool> enable_privacy_screen_{false};
  std::atomic<bool> privacy_local_unlock_allowed_{true};
  std::atomic<bool> notify_device_status_{false};
  mutable std::mutex privacy_custom_mutex_;
  std::string privacy_custom_text_{"Soporte técnico en curso — Torobyte"};
  std::string privacy_custom_image_;
  std::atomic<bool> privacy_show_text_{true};
  std::atomic<bool> privacy_show_image_{true};
  std::atomic<bool> privacy_show_timer_{true};
  std::atomic<int> privacy_theme_{0};
  std::atomic<bool> privacy_show_technician_{true};
  std::string privacy_technician_name_;
  std::atomic<int> privacy_image_opacity_{100};
#if defined(_WIN32) || defined(__APPLE__)
  std::atomic<PrivacyScreenMode> privacy_screen_mode_{kDefaultPrivacyScreenMode};
#endif
#ifdef __APPLE__
  std::atomic<bool> auto_virtual_display_{true};
  std::atomic<bool> macos_immersive_fullscreen_{true};
#endif
  std::atomic<bool> mute_local_audio_{false};
  std::atomic<bool> lock_on_disconnect_{false};
  std::atomic<bool> trusted_devices_only_{false};
  std::atomic<bool> save_remote_previews_{true};
  std::atomic<bool> show_recent_connections_{true};
  std::atomic<bool> pause_video_when_minimized_{true};
  std::atomic<bool> use_remote_cursor_{true};
  std::atomic<bool> clipboard_sync_enabled_{true};
  std::atomic<bool> swap_macos_ctrl_cmd_{false};
  std::atomic<int> mouse_sensitivity_percent_{100};
  int legacy_wheel_sensitivity_percent_ = 100;
  std::map<std::string, int> device_wheel_sensitivity_;
  bool portable_service_prompt_suppressed_ = false;
  std::string last_presented_release_;
  std::string file_transfer_save_path_ = "";
  std::atomic<bool> has_personal_password_{false};
  std::atomic<bool> deskhub_enabled_{false};
  std::atomic<bool> hide_wallpaper_on_connect_{false};
  std::atomic<int> theme_mode_{0};
  mutable std::mutex media_devices_mutex_;
  std::string call_mic_device_;
  std::string call_speaker_device_;
  std::string call_camera_device_;
  std::atomic<int> call_bg_mode_{0};
  std::string call_bg_image_path_;
  std::string default_local_printer_;
  std::string exit_lock_password_hash_;
  std::atomic<bool> auto_record_sessions_{false};
  std::atomic<bool> autostart_bootstrap_applied_{false};
  mutable std::mutex favorites_mutex_;
  std::vector<std::string> favorite_device_ids_;
};
}  // namespace crossdesk
#endif
