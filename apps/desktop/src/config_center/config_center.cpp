#include "config_center.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include "SimpleIni.h"
#include "autostart.h"
#include "platform/autostart_backend.h"
#include "rd_log.h"
#include <minirtc.h>

#ifdef _WIN32
#include "platform/windows/runtime_daemon.h"
#include "platform/windows/service/autostart_control.h"
#endif

#ifdef __APPLE__
#include "platform/macos/runtime_daemon.h"
#endif

#if defined(__linux__) && !defined(__OHOS__)
#include "platform/linux/runtime_daemon.h"
#endif

namespace crossdesk {

struct ConfigCenter::IniStorage : CSimpleIniA {
  SlintBackendPreference slint_backend = SlintBackendPreference::automatic;
  std::vector<StartingBitrateCorrection> invalid_start_bitrates;
  std::set<std::string> clipboard_disabled_devices;
  nlohmann::json stream_window_sizes = nlohmann::json::object();
};

namespace {

std::optional<ConfigCenter::VIDEO_ENCODE_FORMAT> VideoFormatFromSetting(long value) {
  using Format = ConfigCenter::VIDEO_ENCODE_FORMAT;
  switch (value) {
    case 0:  // Combined H.264/H.265 in the previous release.
    case static_cast<long>(Format::H265):
      return Format::H265;
    case static_cast<long>(Format::H264):
      return Format::H264;
    case static_cast<long>(Format::AV1):
      return Format::AV1;
    default:
      return std::nullopt;
  }
}

bool IsValidTurnModeValue(long value) {
  return value >= static_cast<long>(ConfigCenter::TURN_MODE::DISABLED) &&
         value <= static_cast<long>(ConfigCenter::TURN_MODE::FORCE_TCP);
}

bool ValidStreamWindowSize(std::int64_t width, std::int64_t height) {
  return width >= 640 && height >= 360 && width <= 32768 && height <= 32768;
}

bool IsValidInputSensitivity(std::int64_t percent) {
  return percent >= 10 && percent <= 500;
}

int ReadStartingBitrate(const CSimpleIniA& ini, const char* section,
                        const char* key, int fallback,
                        std::vector<ConfigCenter::StartingBitrateCorrection>* invalid = nullptr) {
  const char* value = ini.GetValue(section, key, nullptr);
  if (!value) return fallback;
  const char* end = value + std::strlen(value);
  int bps = 0;
  const auto parsed = std::from_chars(value, end, bps);
  if (parsed.ec != std::errc{} || parsed.ptr != end ||
      bps < 300'000 || bps > 20'000'000) {
    if (invalid) {
      // Keep a short printable value for the notice. Malformed text and long
      // input still identify the affected key without breaking the layout.
      const bool printable = end - value <= 24 &&
          std::all_of(value, end, [](unsigned char ch) { return ch >= 32 && ch <= 126; });
      invalid->push_back({key, printable ? std::string(value, end) : std::string{}, fallback});
    }
    LOG_WARN("Invalid {} configuration, using {} bps", key, fallback);
    return fallback;
  }
  return bps;
}

}  // namespace

ConfigCenter::ConfigCenter(const std::string& config_path, LoadMode mode)
    : config_path_(config_path), ini_(std::make_unique<IniStorage>()) {
  ini_->SetUnicode(true);
  Load(mode);
}

ConfigCenter::~ConfigCenter() {}

ConfigCenter::LANGUAGE ConfigCenter::LanguageFromSetting(long value) {
  if (value == static_cast<long>(LANGUAGE::ENGLISH)) return LANGUAGE::ENGLISH;
  return LANGUAGE::SPANISH;
}

int ConfigCenter::LanguageSettingValue(LANGUAGE language) {
  if (language == LANGUAGE::ENGLISH) return static_cast<int>(LANGUAGE::ENGLISH);
  return static_cast<int>(LANGUAGE::SPANISH);
}

std::vector<ConfigCenter::StartingBitrateCorrection> ConfigCenter::TakeInvalidStartingBitrates() {
  return std::exchange(ini_->invalid_start_bitrates, {});
}

int ConfigCenter::Load(LoadMode mode) {
  ini_->invalid_start_bitrates.clear();
  SI_Error rc = ini_->LoadFile(config_path_.c_str());
  if (rc < 0) {
    std::error_code error;
    if (std::filesystem::exists(config_path_, error) || error) {
      // An unreadable existing configuration must not silently disable access
      // restrictions or overwrite the user's settings with default values.
      trusted_devices_only_.store(true);
      ip_direct_only_.store(true);
      clipboard_sync_enabled_.store(false);
      LOG_ERROR("Cannot read existing configuration; disabling ID connections and clipboard sync and restricting LAN access");
      return -1;
    }
    if (mode == LoadMode::RepairFile) Save();
    return -1;
  }

  const std::string_view backend = ini_->GetValue(section_, "slint_backend", "auto");
  const auto selected = std::find(kSlintBackendNames.begin(), kSlintBackendNames.end(), backend);
  ini_->slint_backend = selected == kSlintBackendNames.end()
      ? SlintBackendPreference::automatic
      : static_cast<SlintBackendPreference>(selected - kSlintBackendNames.begin());

  bool persist_config_migration = false;
  // Hardware codecs are always preferred, with software fallback in MiniRTC.
  persist_config_migration |= ini_->Delete(section_, "hardware_video_codec");
  // These options now belong only to the active remote connection. Discard
  // legacy local defaults so they cannot affect this host or new connections.
  persist_config_migration |= ini_->Delete(section_, "video_quality");
  persist_config_migration |= ini_->Delete(section_, "video_frame_rate");
  persist_config_migration |= ini_->Delete(section_, "video_adaptation_policy");
  persist_config_migration |= ini_->Delete(section_, "video_content_type");
  persist_config_migration |= ini_->Delete(section_, "screen_content");
  persist_config_migration |=
      ini_->Delete(section_, "enable_desktop_quality_optimization");
  persist_config_migration |=
      ini_->Delete(section_, "enable_minimize_to_tray");
  persist_config_migration |= ini_->Delete(section_, "silent_autostart");
  // The legacy global flag carries no release identity.
  persist_config_migration |=
      ini_->Delete(section_, "sponsorship_prompt_dismissed");

  language_ = LanguageFromSetting(
      ini_->GetLongValue(section_, "language", LanguageSettingValue(language_)));

  enable_ip_direct_ = ini_->GetBoolValue(section_, "enable_ip_direct", true);
  ip_direct_only_ = ini_->GetBoolValue(section_, "ip_direct_only", false);
  connection_mode_ =
      enable_ip_direct_ &&
              std::strcmp(ini_->GetValue(section_, "connection_mode", "id"), "ip") == 0
          ? CONNECTION_MODE::DIRECT_IP
          : CONNECTION_MODE::DEVICE_ID;

  // Windows selects the capture backend automatically; discard old forced choices.
  persist_config_migration |= ini_->Delete(section_, "screen_capture_method");

  desktop_realtime_rate_control_.store(ini_->GetBoolValue(
      section_, "desktop_realtime_rate_control", ini_->GetBoolValue(section_, "nvenc_single_pass", false)));
  if (ini_->Delete(section_, "nvenc_single_pass")) {
    ini_->SetBoolValue(section_, "desktop_realtime_rate_control", desktop_realtime_rate_control_.load());
    persist_config_migration = true;
  }
  const long codec = ini_->GetLongValue(section_, "video_encode_format", 0);
  video_encode_format_ = VideoFormatFromSetting(codec).value_or(VIDEO_ENCODE_FORMAT::H265);
  if (codec != static_cast<long>(video_encode_format_)) {
    ini_->SetLongValue(section_, "video_encode_format", static_cast<long>(video_encode_format_));
    persist_config_migration = true;
  }

  const char* turn_mode_value = ini_->GetValue(section_, "turn_mode", nullptr);
  if (turn_mode_value != nullptr && strlen(turn_mode_value) > 0) {
    const long parsed_turn_mode = ini_->GetLongValue(
        section_, "turn_mode", static_cast<long>(turn_mode_));
    if (IsValidTurnModeValue(parsed_turn_mode)) {
      turn_mode_ = static_cast<TURN_MODE>(parsed_turn_mode);
    } else {
      LOG_WARN("Invalid TURN mode [{}], using auto UDP/TCP",
               parsed_turn_mode);
      turn_mode_ = TURN_MODE::AUTO_UDP_TCP;
    }
  } else {
    const bool legacy_enable_turn = ini_->GetBoolValue(
        section_, "enable_turn", turn_mode_ != TURN_MODE::DISABLED);
    turn_mode_ = legacy_enable_turn ? TURN_MODE::AUTO_UDP_TCP
                                    : TURN_MODE::DISABLED;
    ini_->SetLongValue(section_, "turn_mode", static_cast<long>(turn_mode_));
    persist_config_migration = true;
  }
  // Migrate the former user switch. Keep true in the file for older builds,
  // while the current application always requests encrypted native media.
  if (!ini_->GetBoolValue(section_, "enable_srtp", false)) {
    ini_->SetBoolValue(section_, "enable_srtp", true);
    persist_config_migration = true;
  }
  direct_start_bitrate_bps_ = ReadStartingBitrate(
      *ini_, section_, "direct_start_bitrate_bps", kDefaultDirectStartBitrateBps,
      &ini_->invalid_start_bitrates);
  relay_start_bitrate_bps_ = ReadStartingBitrate(
      *ini_, section_, "relay_start_bitrate_bps", kDefaultRelayStartBitrateBps,
      &ini_->invalid_start_bitrates);
  disable_receiver_padding_probing_ = ini_->GetBoolValue(
      section_, "disable_receiver_padding_probing",
      kDefaultDisableReceiverPaddingProbing);
  if (!ini_->GetValue(section_, "disable_receiver_padding_probing", nullptr)) {
    ini_->SetBoolValue(section_, "disable_receiver_padding_probing",
                      disable_receiver_padding_probing_);
    persist_config_migration = true;
  }
  // Populate old configurations and repair invalid values so the file shows
  // the estimates that will actually be used for subsequent connections.
  for (const auto& entry :
       {std::make_pair("direct_start_bitrate_bps", direct_start_bitrate_bps_),
        std::make_pair("relay_start_bitrate_bps", relay_start_bitrate_bps_)}) {
    if (std::to_string(entry.second) != ini_->GetValue(section_, entry.first, "")) {
      ini_->SetLongValue(section_, entry.first, entry.second);
      persist_config_migration = true;
    }
  }
  enable_self_hosted_ =
      ini_->GetBoolValue(section_, "enable_self_hosted", enable_self_hosted_);

  const std::string proxy = ini_->GetValue(section_, "signaling_proxy", "");
  // Preserve an invalid manual setting for correction. Peer creation rejects it
  // rather than silently making a direct connection.
  const auto normalized_proxy = NormalizeSignalingProxy(proxy);
  signaling_proxy_valid_ = normalized_proxy.has_value();
  if (!signaling_proxy_valid_) LOG_WARN("Invalid signaling_proxy setting; ID login requires a valid proxy or an empty setting");
  signaling_proxy_ = normalized_proxy.value_or(proxy);
  const char* signal_server_host_value =
      ini_->GetValue(section_, "signal_server_host", nullptr);
  if (signal_server_host_value != nullptr &&
      strlen(signal_server_host_value) > 0) {
    signal_server_host_ = signal_server_host_value;
  } else {
    signal_server_host_.clear();
  }
  const char* signal_server_port_value =
      ini_->GetValue(section_, "signal_server_port", nullptr);
  if (signal_server_port_value != nullptr &&
      strlen(signal_server_port_value) > 0) {
    signal_server_port_ =
        static_cast<int>(ini_->GetLongValue(section_, "signal_server_port", 0));
  } else {
    signal_server_port_ = 0;
  }
  // One-time migration: move built-in Torobyte server out of self-hosted UI
  // fields and default connection mode to ID-only.
  if (!ini_->GetBoolValue(section_, "torobyte_defaults_v2", false)) {
    const std::string builtin_host = GetDefaultServerHost();
    if (signal_server_host_.empty() || signal_server_host_ == builtin_host) {
      enable_self_hosted_ = false;
      signal_server_host_.clear();
      signal_server_port_ = 0;
    }
    enable_ip_direct_ = true;
    ip_direct_only_ = false;
    connection_mode_ = CONNECTION_MODE::DEVICE_ID;
    ini_->SetBoolValue(section_, "enable_self_hosted", enable_self_hosted_);
    ini_->SetValue(section_, "signal_server_host", signal_server_host_.c_str());
    ini_->SetLongValue(section_, "signal_server_port",
                       static_cast<long>(signal_server_port_));
    ini_->SetBoolValue(section_, "enable_ip_direct", enable_ip_direct_);
    ini_->SetBoolValue(section_, "ip_direct_only", ip_direct_only_);
    ini_->SetValue(section_, "connection_mode", "id");
    ini_->SetBoolValue(section_, "torobyte_defaults_v2", true);
    persist_config_migration = true;
  }
  // One-time migration v5: enable incoming LAN connections by default ("Aceptar"),
  // switch to sharp EncoderDefault (disable blocky LowLoad rate control),
  // and raise start bitrates to 16/10 Mbps for crisp remote desktop rendering.
  if (!ini_->GetBoolValue(section_, "torobyte_defaults_v5", false)) {
    enable_ip_direct_ = true;
    desktop_realtime_rate_control_.store(false);
    if (direct_start_bitrate_bps_ < kDefaultDirectStartBitrateBps) {
      direct_start_bitrate_bps_ = kDefaultDirectStartBitrateBps;
    }
    if (relay_start_bitrate_bps_ < kDefaultRelayStartBitrateBps) {
      relay_start_bitrate_bps_ = kDefaultRelayStartBitrateBps;
    }
    ini_->SetBoolValue(section_, "enable_ip_direct", true);
    ini_->SetBoolValue(section_, "desktop_realtime_rate_control", false);
    ini_->SetLongValue(section_, "direct_start_bitrate_bps", direct_start_bitrate_bps_);
    ini_->SetLongValue(section_, "relay_start_bitrate_bps", relay_start_bitrate_bps_);
    ini_->SetBoolValue(section_, "torobyte_defaults_v5", true);
    persist_config_migration = true;
  }
  enable_autostart_ =
      ini_->GetBoolValue(section_, "enable_autostart", true);
  deskhub_enabled_.store(
      ini_->GetBoolValue(section_, "deskhub_enabled", false));
  hide_wallpaper_on_connect_.store(
      ini_->GetBoolValue(section_, "hide_wallpaper_on_connect", false));
  if (!ini_->GetBoolValue(section_, "torobyte_defaults_v4", false)) {
    hide_wallpaper_on_connect_.store(false);
    ini_->SetBoolValue(section_, "hide_wallpaper_on_connect", false);
    ini_->SetBoolValue(section_, "torobyte_defaults_v4", true);
    persist_config_migration = true;
  }
  theme_mode_.store(static_cast<int>(
      std::clamp<long>(ini_->GetLongValue(section_, "theme_mode", 0), 0, 2)));
  {
    std::lock_guard<std::mutex> lock(media_devices_mutex_);
    call_mic_device_ = ini_->GetValue(section_, "call_mic_device", "");
    call_speaker_device_ = ini_->GetValue(section_, "call_speaker_device", "");
    call_camera_device_ = ini_->GetValue(section_, "call_camera_device", "");
    call_bg_image_path_ = ini_->GetValue(section_, "call_bg_image_path", "");
    default_local_printer_ = ini_->GetValue(section_, "default_local_printer", "");
    exit_lock_password_hash_ = ini_->GetValue(section_, "exit_lock_password_hash", "");
  }
  call_bg_mode_.store(static_cast<int>(
      std::clamp<long>(ini_->GetLongValue(section_, "call_bg_mode", 0), 0, 2)));
  auto_record_sessions_.store(
      ini_->GetBoolValue(section_, "auto_record_sessions", false));
  autostart_bootstrap_applied_.store(
      ini_->GetBoolValue(section_, "autostart_bootstrap_applied", false));
  if (const char* favs = ini_->GetValue(section_, "favorite_device_ids", nullptr);
      favs && *favs) {
    std::lock_guard<std::mutex> lock(favorites_mutex_);
    favorite_device_ids_.clear();
    std::string cur;
    for (const char* p = favs; ; ++p) {
      if (*p == ',' || *p == '\0') {
        if (!cur.empty()) favorite_device_ids_.push_back(cur);
        cur.clear();
        if (*p == '\0') break;
      } else if (*p != ' ' && *p != '\t') {
        cur.push_back(*p);
      }
    }
  }
  enable_daemon_ = ini_->GetBoolValue(section_, "enable_daemon", enable_daemon_);
  enable_privacy_screen_.store(
      ini_->GetBoolValue(section_, "enable_privacy_screen", false));
  notify_device_status_.store(
      ini_->GetBoolValue(section_, "notify_device_status", false));
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    privacy_custom_text_ = ini_->GetValue(
        section_, "privacy_custom_text", "Soporte técnico en curso — Torobyte");
    privacy_custom_image_ = ini_->GetValue(section_, "privacy_custom_image", "");
  }
  privacy_show_text_.store(ini_->GetBoolValue(section_, "privacy_show_text", true));
  privacy_show_image_.store(ini_->GetBoolValue(section_, "privacy_show_image", true));
  privacy_show_timer_.store(ini_->GetBoolValue(section_, "privacy_show_timer", true));
  privacy_theme_.store(static_cast<int>(ini_->GetLongValue(section_, "privacy_theme", 0)));
  privacy_show_technician_.store(ini_->GetBoolValue(section_, "privacy_show_technician", true));
  privacy_image_opacity_.store(std::clamp(
      static_cast<int>(ini_->GetLongValue(section_, "privacy_image_opacity", 100)), 10, 100));
  privacy_local_unlock_allowed_.store(
      ini_->GetBoolValue(section_, "privacy_local_unlock_allowed", true));
  {
    std::string txt, img;
    {
      std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
      txt = privacy_custom_text_;
      img = privacy_custom_image_;
    }
    // Mirror privacy cover settings on startup so the Band Module always has current values.
#ifdef _WIN32
    try {
      std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      std::ofstream out(dir / "privacy_cover.txt", std::ios::binary | std::ios::trunc);
      if (out) {
        std::replace(txt.begin(), txt.end(), '\r', ' ');
        std::replace(txt.begin(), txt.end(), '\n', ' ');
        std::replace(img.begin(), img.end(), '\r', ' ');
        std::replace(img.begin(), img.end(), '\n', ' ');
        out << txt << "\n" << img << "\n"
            << (privacy_show_text_.load() ? "1" : "0") << "\n"
            << (privacy_show_image_.load() ? "1" : "0") << "\n"
            << (privacy_show_timer_.load() ? "1" : "0") << "\n";
      }
    } catch (...) {}
#endif
  }
#ifdef __APPLE__
  auto_virtual_display_.store(ini_->GetBoolValue(section_, "auto_virtual_display", true));
  macos_immersive_fullscreen_.store(ini_->GetBoolValue(section_, "macos_immersive_fullscreen", true));
#endif
#if defined(_WIN32) || defined(__APPLE__)
  // Older versions allowed both switches to be set. Display-off took precedence.
  // Preserve the saved mode even if it is unavailable on this architecture.
  // Switching to physical display-off requires the user's explicit selection.
  auto privacy_mode = kPrivacyScreenModes[0];
  if (ini_->GetBoolValue(section_, "privacy_display_off", false))
    privacy_mode = PrivacyScreenMode::display_off;
  else if (ini_->GetBoolValue(section_, "privacy_black_screen", false))
    privacy_mode = PrivacyScreenMode::black;
  privacy_screen_mode_.store(privacy_mode);
#elif defined(__linux__) && !defined(__OHOS__)
  persist_config_migration |= ini_->Delete(section_, "privacy_black_screen");
  persist_config_migration |= ini_->Delete(section_, "privacy_display_off");
#endif
  mute_local_audio_.store(ini_->GetBoolValue(section_, "mute_local_audio", false));
  lock_on_disconnect_.store(
      ini_->GetBoolValue(section_, "lock_on_disconnect", false));
  has_personal_password_.store(
      ini_->GetBoolValue(section_, "has_personal_password", false));
  trusted_devices_only_.store(
      ini_->GetValue(section_, "trusted_devices_only", nullptr) != nullptr &&
      ini_->GetBoolValue(section_, "trusted_devices_only", true));
  save_remote_previews_.store(
      ini_->GetBoolValue(section_, "save_remote_previews", true));
  show_recent_connections_.store(
      ini_->GetBoolValue(section_, "show_recent_connections", true));
  pause_video_when_minimized_.store(
      ini_->GetBoolValue(section_, "pause_video_when_minimized", true));
  use_remote_cursor_.store(ini_->GetBoolValue(section_, "use_remote_cursor", true));
  clipboard_sync_enabled_.store(ini_->GetBoolValue(section_, "clipboard_sync_enabled", true));
  ini_->clipboard_disabled_devices.clear();
  const auto disabled_devices = nlohmann::json::parse(
      ini_->GetValue(section_, "clipboard_disabled_devices", "[]"), nullptr, false);
  if (disabled_devices.is_array()) {
    for (const auto& device : disabled_devices)
      if (device.is_string()) ini_->clipboard_disabled_devices.insert(device.get<std::string>());
  }
  swap_macos_ctrl_cmd_.store(
      ini_->GetBoolValue(section_, "swap_macos_ctrl_cmd", false));
  auto read_sensitivity = [&](const char* key) {
    const long percent = ini_->GetLongValue(section_, key, 100);
    return IsValidInputSensitivity(percent) ? static_cast<int>(percent) : 100;
  };
  mouse_sensitivity_percent_ = read_sensitivity("mouse_sensitivity_percent");
  legacy_wheel_sensitivity_percent_ = read_sensitivity("wheel_sensitivity_percent");
  const auto devices = nlohmann::json::parse(
      ini_->GetValue(section_, "device_wheel_sensitivity", "{}"), nullptr, false);
  device_wheel_sensitivity_.clear();
  if (devices.is_object()) {
    for (const auto& [device, value] : devices.items()) {
      if (!device.empty() && value.is_number_integer() &&
          IsValidInputSensitivity(value.get<std::int64_t>()))
        device_wheel_sensitivity_.emplace(device, value.get<int>());
    }
  }
  auto sizes = nlohmann::json::parse(
      ini_->GetValue(section_, "device_stream_window_sizes", "{}"), nullptr, false);
  ini_->stream_window_sizes = sizes.is_object() ? std::move(sizes) : nlohmann::json::object();
  portable_service_prompt_suppressed_ =
      ini_->GetBoolValue(section_, "portable_service_prompt_suppressed",
                        portable_service_prompt_suppressed_);
  last_presented_release_ = ini_->GetValue(
      section_, "last_presented_release",
      ini_->GetValue(section_, "sponsorship_prompt_dismissed_version", ""));

  const char* file_transfer_save_path_value =
      ini_->GetValue(section_, "file_transfer_save_path", nullptr);
  if (file_transfer_save_path_value != nullptr &&
      strlen(file_transfer_save_path_value) > 0) {
    file_transfer_save_path_ = file_transfer_save_path_value;
  } else {
    file_transfer_save_path_ = "";
  }

  if (mode == LoadMode::RepairFile && persist_config_migration && CommitIni() < 0) {
    return -1;
  }

  return 0;
}

namespace {
int CommitIniFile(const CSimpleIniA& ini, const std::string& path, bool warn_only) {
  // Write beside the destination and rename only after a complete save. A
  // failed write must not truncate the last usable configuration.
  const auto log_failure = [warn_only](const std::string& message) {
    if (warn_only) LOG_WARN("{}", message);
    else LOG_ERROR("{}", message);
  };
  static std::atomic<unsigned long> sequence{0};
  const std::string temporary = path + ".tmp-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
      "-" + std::to_string(sequence++);
  std::error_code error;
  if (ini.SaveFile(temporary.c_str()) < 0) {
    log_failure("Failed to write configuration: " + path);
    std::filesystem::remove(temporary, error);
    return -1;
  }
  const auto previous = std::filesystem::status(path, error);
  if (!error && std::filesystem::is_regular_file(previous)) {
    std::filesystem::permissions(temporary, previous.permissions(), error);
    if (error) {
      log_failure("Failed to preserve configuration permissions: " + error.message());
      std::filesystem::remove(temporary, error);
      return -1;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (!error) return 0;
  log_failure("Failed to replace configuration " + path + ": " + error.message());
  std::filesystem::remove(temporary, error);
  return -1;
}
}  // namespace

int ConfigCenter::CommitIni(bool warn_only) {
  return CommitIniFile(*ini_, config_path_, warn_only);
}

int ConfigCenter::StoreValues(
    std::initializer_list<std::pair<const char*, std::string>> values) {
  std::vector<std::pair<const char*, std::optional<std::string>>> previous;
  for (const auto& value : values) {
    const char* old = ini_->GetValue(section_, value.first, nullptr);
    previous.emplace_back(value.first, old ? std::optional<std::string>(old) : std::nullopt);
    ini_->SetValue(section_, value.first, value.second.c_str());
  }
  if (CommitIni() == 0) return 0;
  for (const auto& value : previous) {
    if (value.second) ini_->SetValue(section_, value.first, value.second->c_str());
    else ini_->Delete(section_, value.first);
  }
  return -1;
}

int ConfigCenter::Save() {
  ini_->SetValue(section_, "slint_backend", SlintBackendName(GetSlintBackend()));
  ini_->SetLongValue(section_, "language", LanguageSettingValue(language_));
  ini_->SetValue(section_, "connection_mode",
                connection_mode_ == CONNECTION_MODE::DIRECT_IP ? "ip" : "id");
  ini_->SetBoolValue(section_, "enable_ip_direct", enable_ip_direct_);
  ini_->SetBoolValue(section_, "ip_direct_only", ip_direct_only_);
  ini_->SetBoolValue(section_, "desktop_realtime_rate_control", desktop_realtime_rate_control_.load());
  ini_->SetLongValue(section_, "video_encode_format",
                    static_cast<long>(video_encode_format_));
  ini_->SetLongValue(section_, "turn_mode", static_cast<long>(turn_mode_));
  ini_->SetLongValue(section_, "direct_start_bitrate_bps", direct_start_bitrate_bps_);
  ini_->SetLongValue(section_, "relay_start_bitrate_bps", relay_start_bitrate_bps_);
  ini_->SetBoolValue(section_, "disable_receiver_padding_probing",
                    disable_receiver_padding_probing_);
  ini_->SetBoolValue(section_, "enable_turn",
                    turn_mode_ != TURN_MODE::DISABLED);
  ini_->SetBoolValue(section_, "enable_srtp", true);
  ini_->SetBoolValue(section_, "enable_self_hosted", enable_self_hosted_);
  ini_->SetBoolValue(section_, "torobyte_defaults_v2", true);

  ini_->SetValue(section_, "signaling_proxy", signaling_proxy_.c_str());

  // only save when self hosted
  if (enable_self_hosted_) {
    ini_->SetValue(section_, "signal_server_host", signal_server_host_.c_str());
    ini_->SetLongValue(section_, "signal_server_port",
                      static_cast<long>(signal_server_port_));
  } else {
    ini_->SetValue(section_, "signal_server_host", "");
    ini_->SetLongValue(section_, "signal_server_port", 0);
  }

  ini_->SetBoolValue(section_, "enable_autostart", enable_autostart_);
  ini_->SetBoolValue(section_, "enable_daemon", enable_daemon_);
  ini_->SetBoolValue(section_, "enable_privacy_screen",
                    enable_privacy_screen_.load());
  ini_->SetBoolValue(section_, "privacy_local_unlock_allowed",
                    privacy_local_unlock_allowed_.load());
#ifdef __APPLE__
  ini_->SetBoolValue(section_, "auto_virtual_display", auto_virtual_display_.load());
  ini_->SetBoolValue(section_, "macos_immersive_fullscreen", macos_immersive_fullscreen_.load());
#endif
#if defined(_WIN32) || defined(__APPLE__)
  const auto privacy_mode = GetPrivacyScreenMode();
  ini_->SetBoolValue(section_, "privacy_black_screen", privacy_mode == PrivacyScreenMode::black);
  ini_->SetBoolValue(section_, "privacy_display_off", privacy_mode == PrivacyScreenMode::display_off);
#endif
  ini_->SetBoolValue(section_, "mute_local_audio", mute_local_audio_.load());
  ini_->SetBoolValue(section_, "lock_on_disconnect", lock_on_disconnect_.load());
  ini_->SetBoolValue(section_, "has_personal_password", has_personal_password_.load());
  ini_->SetBoolValue(section_, "deskhub_enabled", deskhub_enabled_.load());
  ini_->SetBoolValue(section_, "hide_wallpaper_on_connect", hide_wallpaper_on_connect_.load());
  ini_->SetLongValue(section_, "theme_mode", theme_mode_.load());
  {
    std::lock_guard<std::mutex> lock(media_devices_mutex_);
    ini_->SetValue(section_, "call_mic_device", call_mic_device_.c_str());
    ini_->SetValue(section_, "call_speaker_device", call_speaker_device_.c_str());
    ini_->SetValue(section_, "call_camera_device", call_camera_device_.c_str());
    ini_->SetValue(section_, "call_bg_image_path", call_bg_image_path_.c_str());
    ini_->SetValue(section_, "default_local_printer", default_local_printer_.c_str());
    ini_->SetValue(section_, "exit_lock_password_hash", exit_lock_password_hash_.c_str());
  }
  ini_->SetLongValue(section_, "call_bg_mode", call_bg_mode_.load());
  ini_->SetBoolValue(section_, "auto_record_sessions", auto_record_sessions_.load());
  ini_->SetBoolValue(section_, "autostart_bootstrap_applied", autostart_bootstrap_applied_.load());
  ini_->SetBoolValue(section_, "trusted_devices_only", trusted_devices_only_.load());
  ini_->SetBoolValue(section_, "save_remote_previews",
                    save_remote_previews_.load());
  ini_->SetBoolValue(section_, "show_recent_connections",
                    show_recent_connections_.load());
  ini_->SetBoolValue(section_, "pause_video_when_minimized",
                    pause_video_when_minimized_.load());
  ini_->SetBoolValue(section_, "use_remote_cursor", use_remote_cursor_.load());
  ini_->SetBoolValue(section_, "clipboard_sync_enabled", clipboard_sync_enabled_.load());
  ini_->SetBoolValue(section_, "swap_macos_ctrl_cmd",
                    swap_macos_ctrl_cmd_.load());
  ini_->SetLongValue(section_, "mouse_sensitivity_percent", GetMouseSensitivityPercent());
  ini_->SetBoolValue(section_, "portable_service_prompt_suppressed",
                    portable_service_prompt_suppressed_);
  ini_->SetValue(section_, "last_presented_release",
                last_presented_release_.c_str());

  ini_->SetValue(section_, "file_transfer_save_path",
                file_transfer_save_path_.c_str());

  SI_Error rc = CommitIni();
  if (rc < 0) {
    return -1;
  }

  return 0;
}

std::string ConfigCenter::ExportSharedHostConfig(std::optional<bool> ip_only,
                                                 std::optional<bool> enable_ip) const {
  CSimpleIniA host;
  host.SetUnicode(true);
  host.SetLongValue(section_, "shared_identity_config_version", 1);
  host.SetBoolValue(section_, "enable_self_hosted", enable_self_hosted_);
  host.SetValue(section_, "signaling_proxy", signaling_proxy_.c_str());
  host.SetValue(section_, "signal_server_host", signal_server_host_.c_str());
  host.SetLongValue(section_, "signal_server_port", signal_server_port_);
  host.SetLongValue(section_, "turn_mode", static_cast<long>(turn_mode_));
  host.SetLongValue(section_, "direct_start_bitrate_bps", direct_start_bitrate_bps_);
  host.SetLongValue(section_, "relay_start_bitrate_bps", relay_start_bitrate_bps_);
  host.SetBoolValue(section_, "disable_receiver_padding_probing",
                    disable_receiver_padding_probing_);
  const bool realtime_rc = desktop_realtime_rate_control_.load();
  host.SetBoolValue(section_, "desktop_realtime_rate_control", realtime_rc);
  // Older persistent hosts still read the NVIDIA-only spelling.
  host.SetBoolValue(section_, "nvenc_single_pass", realtime_rc);
  host.SetLongValue(section_, "video_encode_format", static_cast<long>(video_encode_format_));
  host.SetBoolValue(section_, "trusted_devices_only", trusted_devices_only_.load());
  host.SetBoolValue(section_, "lock_on_disconnect", lock_on_disconnect_.load());
  host.SetBoolValue(section_, "enable_privacy_screen", enable_privacy_screen_.load());
  host.SetBoolValue(section_, "privacy_local_unlock_allowed", privacy_local_unlock_allowed_.load());
  host.SetBoolValue(section_, "privacy_show_text", privacy_show_text_.load());
  host.SetBoolValue(section_, "privacy_show_image", privacy_show_image_.load());
  host.SetBoolValue(section_, "privacy_show_timer", privacy_show_timer_.load());
#if defined(_WIN32) || defined(__APPLE__)
  {
    const auto pmode = GetPrivacyScreenMode();
    host.SetBoolValue(section_, "privacy_black_screen", pmode == PrivacyScreenMode::black);
    host.SetBoolValue(section_, "privacy_display_off", pmode == PrivacyScreenMode::display_off);
  }
#endif
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    host.SetValue(section_, "privacy_custom_text", privacy_custom_text_.c_str());
    host.SetValue(section_, "privacy_custom_image", privacy_custom_image_.c_str());
  }
  host.SetBoolValue(section_, "save_remote_previews", false);
  host.SetBoolValue(section_, "enable_ip_direct", enable_ip.value_or(enable_ip_direct_));
  host.SetBoolValue(section_, "shared_lan_policy", true);
  host.SetBoolValue(section_, "ip_direct_only", ip_only.value_or(IsIpDirectOnly()));
  std::string contents;
  host.Save(contents);
  return contents;
}

int ConfigCenter::ApplySharedHostConfig(const std::string& contents, bool* save_failed,
                                        bool import_ip_policy, bool apply_lan_availability) {
  if (save_failed) *save_failed = false;
  CSimpleIniA host;
  host.SetUnicode(true);
  if (host.LoadData(contents.c_str(), contents.size()) < 0 ||
      host.GetLongValue(section_, "shared_identity_config_version", 0) != 1) return -1;
  // Only bootstrap may import the policy. Ordinary asynchronous config
  // snapshots cannot re-enable ID behind the separate policy handshake.
  const bool ip_only = import_ip_policy
      ? host.GetBoolValue(section_, "ip_direct_only", false) : IsIpDirectOnly();
  // Older hosts hardcoded enable_ip_direct=false for their headless copy.
  const bool enable_ip = (import_ip_policy || apply_lan_availability) &&
      host.GetBoolValue(section_, "shared_lan_policy", false)
      ? host.GetBoolValue(section_, "enable_ip_direct", false) : enable_ip_direct_;
  const bool self_hosted = host.GetBoolValue(section_, "enable_self_hosted", false);
  const auto proxy = NormalizeSignalingProxy(host.GetValue(section_, "signaling_proxy", ""));
  if (!proxy) return -1;
  const std::string server = host.GetValue(section_, "signal_server_host", "");
  const long port = host.GetLongValue(section_, "signal_server_port", 0);
  const long turn = host.GetLongValue(section_, "turn_mode", static_cast<long>(turn_mode_));
  const bool realtime_rc = host.GetBoolValue(section_, "desktop_realtime_rate_control",
      host.GetBoolValue(section_, "nvenc_single_pass", desktop_realtime_rate_control_.load()));
  const auto format = VideoFormatFromSetting(host.GetLongValue(
      section_, "video_encode_format", static_cast<long>(video_encode_format_)));
  const int direct_bps = ReadStartingBitrate(
      host, section_, "direct_start_bitrate_bps", kDefaultDirectStartBitrateBps);
  const int relay_bps = ReadStartingBitrate(
      host, section_, "relay_start_bitrate_bps", kDefaultRelayStartBitrateBps);
  const bool disable_receiver_padding_probing = host.GetBoolValue(
      section_, "disable_receiver_padding_probing",
      kDefaultDisableReceiverPaddingProbing);
  const bool trusted = host.GetBoolValue(section_, "trusted_devices_only", false);
  const bool lock = host.GetBoolValue(section_, "lock_on_disconnect", lock_on_disconnect_.load());
  const bool priv_enable = host.GetBoolValue(section_, "enable_privacy_screen", enable_privacy_screen_.load());
  const bool priv_unlock = host.GetBoolValue(section_, "privacy_local_unlock_allowed", privacy_local_unlock_allowed_.load());
  const bool priv_show_text = host.GetBoolValue(section_, "privacy_show_text", privacy_show_text_.load());
  const bool priv_show_img = host.GetBoolValue(section_, "privacy_show_image", privacy_show_image_.load());
  const bool priv_show_timer = host.GetBoolValue(section_, "privacy_show_timer", privacy_show_timer_.load());
  const bool priv_black = host.GetBoolValue(section_, "privacy_black_screen", false);
  const bool priv_disp_off = host.GetBoolValue(section_, "privacy_display_off", false);
  std::string priv_text = host.GetValue(section_, "privacy_custom_text", "");
  std::string priv_img = host.GetValue(section_, "privacy_custom_image", "");
  MiniRtcSignalServerAddress address{};
  if (!IsValidTurnModeValue(turn) || !format ||
      (self_hosted && (port < 1 || port > 65535 ||
       MiniRtcParseSignalServerAddress(server.data(), server.size(), &address) != 0))) return -1;
  if (StoreValues({{"enable_ip_direct", enable_ip ? "true" : "false"},
                   {"ip_direct_only", ip_only ? "true" : "false"},
                   {"enable_self_hosted", self_hosted ? "true" : "false"},
                   {"signaling_proxy", *proxy},
                   {"signal_server_host", server}, {"signal_server_port", std::to_string(port)},
                   {"turn_mode", std::to_string(turn)}, {"video_encode_format", std::to_string(static_cast<int>(*format))},
                   {"desktop_realtime_rate_control", realtime_rc ? "true" : "false"},
                   {"direct_start_bitrate_bps", std::to_string(direct_bps)},
                   {"relay_start_bitrate_bps", std::to_string(relay_bps)},
                   {"disable_receiver_padding_probing",
                    disable_receiver_padding_probing ? "true" : "false"},
                   {"trusted_devices_only", trusted ? "true" : "false"},
                   {"lock_on_disconnect", lock ? "true" : "false"},
                   {"enable_privacy_screen", priv_enable ? "true" : "false"},
                   {"privacy_local_unlock_allowed", priv_unlock ? "true" : "false"},
                   {"privacy_show_text", priv_show_text ? "true" : "false"},
                   {"privacy_show_image", priv_show_img ? "true" : "false"},
                   {"privacy_show_timer", priv_show_timer ? "true" : "false"},
                   {"privacy_black_screen", priv_black ? "true" : "false"},
                   {"privacy_display_off", priv_disp_off ? "true" : "false"},
                   {"privacy_custom_text", priv_text},
                   {"privacy_custom_image", priv_img}}) != 0) {
    if (save_failed) *save_failed = true;
    return -1;
  }
  ip_direct_only_ = ip_only;
  enable_ip_direct_ = enable_ip;
  enable_self_hosted_ = self_hosted;
  signaling_proxy_ = *proxy;
  signaling_proxy_valid_ = true;
  signal_server_host_ = server;
  signal_server_port_ = static_cast<int>(port);
  turn_mode_ = static_cast<TURN_MODE>(turn);
  direct_start_bitrate_bps_ = direct_bps;
  relay_start_bitrate_bps_ = relay_bps;
  disable_receiver_padding_probing_ = disable_receiver_padding_probing;
  desktop_realtime_rate_control_.store(realtime_rc);
  video_encode_format_ = *format;
  trusted_devices_only_.store(trusted);
  lock_on_disconnect_.store(lock);
  enable_privacy_screen_.store(priv_enable);
  privacy_local_unlock_allowed_.store(priv_unlock);
  privacy_show_text_.store(priv_show_text);
  privacy_show_image_.store(priv_show_img);
  privacy_show_timer_.store(priv_show_timer);
#if defined(_WIN32) || defined(__APPLE__)
  privacy_screen_mode_.store(
      priv_disp_off ? PrivacyScreenMode::display_off
                    : (priv_black ? PrivacyScreenMode::black : PrivacyScreenMode::cover));
#endif
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    if (!priv_text.empty()) privacy_custom_text_ = priv_text;
    privacy_custom_image_ = priv_img;
  }
#ifdef _WIN32
  try {
    std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::ofstream out(dir / "privacy_cover.txt", std::ios::binary | std::ios::trunc);
    if (out) {
      std::string ct = priv_text.empty() ? GetPrivacyCustomText() : priv_text;
      std::string ci = priv_img;
      std::replace(ct.begin(), ct.end(), '\r', ' ');
      std::replace(ct.begin(), ct.end(), '\n', ' ');
      std::replace(ci.begin(), ci.end(), '\r', ' ');
      std::replace(ci.begin(), ci.end(), '\n', ' ');
      out << ct << "\n" << ci << "\n"
          << (priv_show_text ? "1" : "0") << "\n"
          << (priv_show_img ? "1" : "0") << "\n"
          << (priv_show_timer ? "1" : "0") << "\n";
    }
  } catch (...) {}
#endif
  return 0;
}

// setters

int ConfigCenter::SetSlintBackend(SlintBackendPreference backend) {
  if (static_cast<unsigned>(backend) >= kSlintBackendNames.size()) return -1;
  if (backend == GetSlintBackend()) return 0;
  if (StoreValues({{"slint_backend", SlintBackendName(backend)}}) != 0) return -1;
  ini_->slint_backend = backend;
  return 0;
}

int ConfigCenter::SetLanguage(LANGUAGE language) {
  const int value = static_cast<int>(language);
  if (value < 0 || value > static_cast<int>(LANGUAGE::SYSTEM)) return -1;
  if (StoreValues({{"language", std::to_string(LanguageSettingValue(language))}}) != 0) return -1;
  language_ = language;
  return 0;
}

int ConfigCenter::SetConnectionMode(CONNECTION_MODE mode) {
  if (mode != CONNECTION_MODE::DEVICE_ID && mode != CONNECTION_MODE::DIRECT_IP) {
    return -1;
  }
  if (mode == CONNECTION_MODE::DIRECT_IP && !IsIpDirectEnabled()) return -1;
  if (mode == CONNECTION_MODE::DEVICE_ID && ip_direct_only_) return -1;
  if (mode == connection_mode_) return 0;
  if (StoreValues({{"connection_mode",
                    mode == CONNECTION_MODE::DIRECT_IP ? "ip" : "id"}}) != 0) {
    return -1;
  }
  connection_mode_ = mode;
  return 0;
}

int ConfigCenter::SetNetworkAccess(bool enable_ip, bool ip_only) {
  if (enable_ip == enable_ip_direct_ && ip_only == ip_direct_only_) return 0;
  const auto mode = enable_ip ? connection_mode_ : CONNECTION_MODE::DEVICE_ID;
  if (StoreValues({{"enable_ip_direct", enable_ip ? "true" : "false"},
                   {"ip_direct_only", ip_only ? "true" : "false"},
                   {"connection_mode", mode == CONNECTION_MODE::DIRECT_IP ? "ip" : "id"}}) != 0)
    return -1;
  enable_ip_direct_ = enable_ip;
  ip_direct_only_ = ip_only;
  connection_mode_ = mode;
  return 0;
}

int ConfigCenter::MirrorHostIpPolicy(bool only, std::optional<bool> enable_ip) {
  // RTC callbacks immediately follow the protected machine snapshot. Retry a
  // failed user-cache write on later heartbeats, even if live policy matches.
  UsePersistedHostIpPolicy(only, enable_ip);
  if (ini_->GetBoolValue(section_, "ip_direct_only", false) == only &&
      ini_->GetBoolValue(section_, "enable_ip_direct", true) == enable_ip_direct_) return 0;
  return StoreValues({{"ip_direct_only", only ? "true" : "false"},
                      {"enable_ip_direct", enable_ip_direct_ ? "true" : "false"}});
}

int ConfigCenter::SetDesktopRealtimeRateControl(bool enabled) {
  if (desktop_realtime_rate_control_.load() == enabled) return 0;
  if (StoreValues({{"desktop_realtime_rate_control", enabled ? "true" : "false"}}) != 0) return -1;
  desktop_realtime_rate_control_.store(enabled);
  return 0;
}

int ConfigCenter::SetVideoEncodeFormat(VIDEO_ENCODE_FORMAT format) {
  if (std::find(kVideoEncodeFormats.begin(), kVideoEncodeFormats.end(), format) ==
      kVideoEncodeFormats.end()) return -1;
  if (StoreValues({{"video_encode_format", std::to_string(static_cast<int>(format))}}) != 0) return -1;
  video_encode_format_ = format;
  return 0;
}

int ConfigCenter::ApplyServerVideoPolicy(int direct_bps, int relay_bps,
                                         VIDEO_ENCODE_FORMAT format,
                                         bool encoder_default_sharp) {
  direct_bps = std::clamp(direct_bps, 300'000, 20'000'000);
  relay_bps = std::clamp(relay_bps, 300'000, 15'000'000);
  const bool low_load = !encoder_default_sharp;
  if (StoreValues({{"direct_start_bitrate_bps", std::to_string(direct_bps)},
                   {"relay_start_bitrate_bps", std::to_string(relay_bps)},
                   {"video_encode_format", std::to_string(static_cast<int>(format))},
                   {"desktop_realtime_rate_control", low_load ? "true" : "false"}}) != 0) {
    return -1;
  }
  direct_start_bitrate_bps_ = direct_bps;
  relay_start_bitrate_bps_ = relay_bps;
  video_encode_format_ = format;
  desktop_realtime_rate_control_.store(low_load);
  return 0;
}

int ConfigCenter::SetTurnMode(TURN_MODE mode) {
  if (!IsValidTurnModeValue(static_cast<long>(mode))) return -1;
  if (StoreValues({{"turn_mode", std::to_string(static_cast<int>(mode))},
                   {"enable_turn", mode == TURN_MODE::DISABLED ? "false" : "true"}}) != 0) return -1;
  turn_mode_ = mode;
  return 0;
}

int ConfigCenter::SetForceRelay(bool force_relay) {
  if (!force_relay) {
    return SetTurnMode(TURN_MODE::AUTO_UDP_TCP);
  }
  // Use TURN/UDP by default, preserving an explicitly configured TCP relay.
  return SetTurnMode(turn_mode_ == TURN_MODE::FORCE_TCP ? TURN_MODE::FORCE_TCP
                                                     : TURN_MODE::FORCE_UDP);
}

std::optional<std::string> ConfigCenter::NormalizeSignalingProxy(const std::string& proxy) {
  char url[MiniRtcSignalingProxyCapacity];
  if (MiniRtcNormalizeSignalingProxy(proxy.data(), proxy.size(), url, sizeof(url)) != 0)
    return std::nullopt;
  return std::string(url);
}

int ConfigCenter::SetSignalingProxy(const std::string& proxy) {
  const auto url = NormalizeSignalingProxy(proxy);
  if (!url) return -1;
  if (*url == signaling_proxy_) return 0;
  if (StoreValues({{"signaling_proxy", *url}}) != 0) return -1;
  signaling_proxy_ = *url;
  signaling_proxy_valid_ = true;
  return 0;
}

int ConfigCenter::SetServerHost(const std::string& host) {
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(host.data(), host.size(), &address) != 0) return -1;
  if (address.port) return SetServerEndpoint(host, address.port);
  const auto normalized = std::string(address.host) + address.target;
  if (StoreValues({{"signal_server_host", normalized}}) != 0) return -1;
  signal_server_host_ = normalized;
  return 0;
}

int ConfigCenter::SetServerEndpoint(const std::string& host, int port) {
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(host.data(), host.size(), &address) != 0) return -1;
  if (address.port) port = address.port;
  if (port < 1 || port > 65535) return -1;
  const auto normalized = std::string(address.host) + address.target;
  if (StoreValues({{"signal_server_host", normalized},
                   {"signal_server_port", std::to_string(port)}}) != 0) return -1;
  signal_server_host_ = normalized;
  signal_server_port_ = port;
  return 0;
}

int ConfigCenter::SetServerPort(int port) {
  if (port < 1 || port > 65535 || StoreValues({{"signal_server_port", std::to_string(port)}}) != 0) return -1;
  signal_server_port_ = port;
  return 0;
}

int ConfigCenter::SetSelfHosted(bool enabled) {
  if (enabled && (signal_server_host_.empty() || signal_server_port_ < 1 || signal_server_port_ > 65535)) return -1;
  if (StoreValues({{"enable_self_hosted", enabled ? "true" : "false"}}) != 0) return -1;
  enable_self_hosted_ = enabled;
  return 0;
}

#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
namespace {
bool LegacyAutostartEnabled(const CSimpleIniA& ini) {
  return ini.GetBoolValue("Settings", "enable_autostart", false) &&
         !ini.GetBoolValue("Settings", "autostart_tray_migrated", false);
}

bool MigrateLoginEntry(bool restore_missing) {
  return platform::MigrateLegacyAutostart("CrossDesk") &&
         (!restore_missing || IsAutostartEnabled("CrossDesk") || EnableAutostart("CrossDesk"));
}
}  // namespace

bool ConfigCenter::MigrateAutostart() {
  const bool restore = LegacyAutostartEnabled(*ini_);
  if (!MigrateLoginEntry(restore)) return false;
  // Record success once, so later removals in the system startup manager stick.
  return !restore || StoreValues({{"autostart_tray_migrated", "true"}}) == 0;
}

bool ConfigCenter::MigrateAutostartFromFile(const std::string& config_path,
                                           bool client_running) {
  CSimpleIniA ini;
  ini.SetUnicode(true);
  if (ini.LoadFile(config_path.c_str()) < 0) return false;
  const bool restore = LegacyAutostartEnabled(ini);
  if (!MigrateLoginEntry(restore)) return false;
  // A running client owns this file. Otherwise only mark the login migration;
  // unrelated settings must reach the GUI exactly as the user entered them.
  if (client_running || !restore) return true;
  ini.SetBoolValue("Settings", "autostart_tray_migrated", true);
  return CommitIniFile(ini, config_path, false) == 0;
}
#endif

#ifdef _WIN32
int ConfigCenter::SetAutostart(bool enabled, std::string& error,
                               const std::function<bool(std::string&)>& attach_gui) {
  error.clear();
  // System registration determines success; INI only mirrors the last
  // successfully applied preference. Unsupported builds never touch services.
  if (!SupportsServiceAutostart()) {
    if (enabled) {
      error = "Unattended startup requires the installed Release build";
      return -1;
    }
  } else if (attach_gui || !ServiceAutostartMatches(enabled)) {
    if (!SetServiceAutostart(enabled, error, attach_gui)) {
      LOG_ERROR("Cannot configure autostart: {}", error);
      return -1;
    }
  }
  enable_autostart_ = enabled;
  ini_->SetBoolValue(section_, "enable_autostart", enabled);
  // Keep both in-memory copies even if the file is temporarily unwritable,
  // so a later settings save can persist them. Never roll back the service.
  CommitIni(true);
  return 0;
}
#endif

int ConfigCenter::SetAutostart(bool enabled) {
#ifdef _WIN32
  std::string error;
  return SetAutostart(enabled, error);
#else
  const bool previous = IsAutostartEnabled("CrossDesk");
  const auto configure = [](bool value) {
    return value ? EnableAutostart("CrossDesk") : DisableAutostart("CrossDesk");
  };
#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (enabled && previous && !platform::MigrateLegacyAutostart("CrossDesk")) {
    LOG_ERROR("Failed to migrate the existing autostart entry");
    return -1;
  }
#endif
  if (enabled != previous && !configure(enabled)) {
    LOG_ERROR("Cannot configure autostart");
    return -1;
  }
  if (StoreValues({{"enable_autostart", enabled ? "true" : "false"},
                   {"autostart_tray_migrated", "true"}}) != 0) {
    if (enabled != previous && !configure(previous))
      LOG_ERROR("Cannot restore autostart");
    return -1;
  }
  enable_autostart_ = enabled;
  return 0;
#endif
}

int ConfigCenter::SetDaemon(bool enabled) {
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  const bool previous = enable_daemon_;
#endif
  if (StoreValues({{"enable_daemon", enabled ? "true" : "false"}}) != 0) return -1;
  enable_daemon_ = enabled;
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  std::string error;
#ifdef _WIN32
  auto& daemon = platform::WindowsRuntimeDaemon::Instance();
#elif defined(__APPLE__)
  auto& daemon = platform::MacRuntimeDaemon::Instance();
#else
  auto& daemon = platform::LinuxRuntimeDaemon::Instance();
#endif
  if (!daemon.SetEnabled(enabled, error)) {
    LOG_ERROR("Cannot apply daemon setting: {}", error);
    if (StoreValues({{"enable_daemon", previous ? "true" : "false"}}) == 0) {
      enable_daemon_ = previous;
    } else {
      LOG_ERROR("Cannot restore daemon preference after startup failure");
    }
    return -1;
  }
#endif
  return 0;
}

int ConfigCenter::SetPrivacyScreen(bool enable_privacy_screen) {
  const bool previous = enable_privacy_screen_.load();
  if (previous == enable_privacy_screen) return 0;
  ini_->SetBoolValue(section_, "enable_privacy_screen", enable_privacy_screen);
  if (CommitIni() < 0) {
    ini_->SetBoolValue(section_, "enable_privacy_screen", previous);
    LOG_ERROR("Failed to save automatic privacy screen preference");
    return -1;
  }
  // RTC callbacks read only the value committed by the settings thread.
  enable_privacy_screen_.store(enable_privacy_screen);
  LOG_INFO("Privacy screen on incoming connection: {}", enable_privacy_screen);
  return 0;
}

int ConfigCenter::SetPrivacyLocalUnlock(bool allowed) {
  if (privacy_local_unlock_allowed_.load() == allowed) return 0;
  if (StoreValues({{"privacy_local_unlock_allowed", allowed ? "true" : "false"}}) != 0)
    return -1;
  privacy_local_unlock_allowed_.store(allowed);
  return 0;
}

bool ConfigCenter::IsPrivacyLocalUnlockAllowed() const {
  return privacy_local_unlock_allowed_.load();
}

#ifdef __APPLE__
int ConfigCenter::SetAutoVirtualDisplay(bool enabled) {
  if (auto_virtual_display_.load() == enabled) return 0;
  if (StoreValues({{"auto_virtual_display", enabled ? "true" : "false"}}) != 0) return -1;
  auto_virtual_display_.store(enabled);
  return 0;
}

int ConfigCenter::SetMacosImmersiveFullscreen(bool enabled) {
  if (macos_immersive_fullscreen_.load() == enabled) return 0;
  if (StoreValues({{"macos_immersive_fullscreen", enabled ? "true" : "false"}}) != 0) return -1;
  macos_immersive_fullscreen_.store(enabled);
  return 0;
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
int ConfigCenter::SetPrivacyScreenMode(PrivacyScreenMode mode) {
  if (GetPrivacyScreenMode() == mode) return 0;
  if (!IsPrivacyScreenModeSupported(mode)) return -1;
  if (StoreValues({{"privacy_black_screen", mode == PrivacyScreenMode::black ? "true" : "false"},
                   {"privacy_display_off", mode == PrivacyScreenMode::display_off ? "true" : "false"}}) != 0)
    return -1;
  privacy_screen_mode_.store(mode);
  return 0;
}
#endif

static void MirrorPrivacyCoverConfigFile(const std::string& text,
                                         const std::string& image_path,
                                         bool show_text = true,
                                         bool show_image = true,
                                         bool show_timer = true) {
#ifdef _WIN32
  try {
    std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::ofstream out(dir / "privacy_cover.txt", std::ios::binary | std::ios::trunc);
    if (out) {
      std::string clean_text = text;
      std::replace(clean_text.begin(), clean_text.end(), '\r', ' ');
      std::replace(clean_text.begin(), clean_text.end(), '\n', ' ');
      std::string clean_img = image_path;
      std::replace(clean_img.begin(), clean_img.end(), '\r', ' ');
      std::replace(clean_img.begin(), clean_img.end(), '\n', ' ');
      out << clean_text << "\n" << clean_img << "\n"
          << (show_text ? "1" : "0") << "\n"
          << (show_image ? "1" : "0") << "\n"
          << (show_timer ? "1" : "0") << "\n";
    }
  } catch (...) {}
#else
  (void)text;
  (void)image_path;
  (void)show_text;
  (void)show_image;
  (void)show_timer;
#endif
}

std::string ConfigCenter::GetPrivacyCustomText() const {
  std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
  return privacy_custom_text_;
}

int ConfigCenter::SetPrivacyCustomText(const std::string& text) {
  if (StoreValues({{"privacy_custom_text", text}}) != 0) return -1;
  std::string img;
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    privacy_custom_text_ = text;
    img = privacy_custom_image_;
  }
  MirrorPrivacyCoverConfigFile(text, img, privacy_show_text_.load(),
                               privacy_show_image_.load(),
                               privacy_show_timer_.load());
  return 0;
}

std::string ConfigCenter::GetPrivacyCustomImage() const {
  std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
  return privacy_custom_image_;
}

int ConfigCenter::SetPrivacyCustomImage(const std::string& image_path) {
  if (StoreValues({{"privacy_custom_image", image_path}}) != 0) return -1;
  std::string txt;
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    privacy_custom_image_ = image_path;
    txt = privacy_custom_text_;
  }
  MirrorPrivacyCoverConfigFile(txt, image_path, privacy_show_text_.load(),
                               privacy_show_image_.load(),
                               privacy_show_timer_.load());
  return 0;
}

int ConfigCenter::SetPrivacyShowText(bool enabled) {
  if (StoreValues({{"privacy_show_text", enabled ? "true" : "false"}}) != 0)
    return -1;
  privacy_show_text_.store(enabled);
  std::string txt, img;
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    txt = privacy_custom_text_;
    img = privacy_custom_image_;
  }
  MirrorPrivacyCoverConfigFile(txt, img, enabled, privacy_show_image_.load(),
                               privacy_show_timer_.load());
  return 0;
}

int ConfigCenter::SetPrivacyShowImage(bool enabled) {
  if (StoreValues({{"privacy_show_image", enabled ? "true" : "false"}}) != 0)
    return -1;
  privacy_show_image_.store(enabled);
  std::string txt, img;
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    txt = privacy_custom_text_;
    img = privacy_custom_image_;
  }
  MirrorPrivacyCoverConfigFile(txt, img, privacy_show_text_.load(), enabled,
                               privacy_show_timer_.load());
  return 0;
}

int ConfigCenter::SetPrivacyShowTimer(bool enabled) {
  if (StoreValues({{"privacy_show_timer", enabled ? "true" : "false"}}) != 0)
    return -1;
  privacy_show_timer_.store(enabled);
  std::string txt, img;
  {
    std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
    txt = privacy_custom_text_;
    img = privacy_custom_image_;
  }
  MirrorPrivacyCoverConfigFile(txt, img, privacy_show_text_.load(),
                               privacy_show_image_.load(), enabled);
  return 0;
}

int ConfigCenter::SetPrivacyTheme(int theme) {
  if (theme < 0 || theme > 2) theme = 0;
  if (StoreValues({{"privacy_theme", std::to_string(theme)}}) != 0) return -1;
  privacy_theme_.store(theme);
  return 0;
}

int ConfigCenter::SetPrivacyShowTechnician(bool enabled) {
  if (StoreValues({{"privacy_show_technician", enabled ? "true" : "false"}}) != 0)
    return -1;
  privacy_show_technician_.store(enabled);
  return 0;
}

std::string ConfigCenter::GetPrivacyTechnicianName() const {
  std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
  return privacy_technician_name_;
}

void ConfigCenter::SetPrivacyTechnicianName(const std::string& name) {
  std::lock_guard<std::mutex> lk(privacy_custom_mutex_);
  privacy_technician_name_ = name;
}

int ConfigCenter::SetPrivacyImageOpacity(int percent) {
  percent = std::clamp(percent, 10, 100);
  if (StoreValues({{"privacy_image_opacity", std::to_string(percent)}}) != 0)
    return -1;
  privacy_image_opacity_.store(percent);
  return 0;
}

int ConfigCenter::SetNotifyDeviceStatus(bool enabled) {
  if (StoreValues({{"notify_device_status", enabled ? "true" : "false"}}) != 0)
    return -1;
  notify_device_status_.store(enabled);
  return 0;
}

int ConfigCenter::SetTrustedDevicesOnly(bool enabled) {
  if (StoreValues({{"trusted_devices_only", enabled ? "true" : "false"}}) != 0) return -1;
  trusted_devices_only_.store(enabled);
  return 0;
}
bool ConfigCenter::IsTrustedDevicesOnly() const { return trusted_devices_only_.load(); }

int ConfigCenter::SetMuteLocalAudio(bool enabled) {
  if (mute_local_audio_.load() == enabled) return 0;
  if (StoreValues({{"mute_local_audio", enabled ? "true" : "false"}}) != 0) return -1;
  mute_local_audio_.store(enabled);
  return 0;
}

int ConfigCenter::SetLockOnDisconnect(bool enabled) {
  if (StoreValues({{"lock_on_disconnect", enabled ? "true" : "false"}}) != 0)
    return -1;
  lock_on_disconnect_.store(enabled);
  return 0;
}

int ConfigCenter::SetHasPersonalPassword(bool enabled) {
  if (StoreValues({{"has_personal_password", enabled ? "true" : "false"}}) != 0)
    return -1;
  has_personal_password_.store(enabled);
  return 0;
}

int ConfigCenter::SetDeskHubEnabled(bool enabled) {
  if (StoreValues({{"deskhub_enabled", enabled ? "true" : "false"}}) != 0)
    return -1;
  deskhub_enabled_.store(enabled);
  return 0;
}

int ConfigCenter::SetHideWallpaperOnConnect(bool enabled) {
  if (StoreValues({{"hide_wallpaper_on_connect", enabled ? "true" : "false"}}) != 0)
    return -1;
  hide_wallpaper_on_connect_.store(enabled);
  return 0;
}

int ConfigCenter::SetThemeMode(int mode) {
  const int clamped = std::clamp(mode, 0, 2);
  if (StoreValues({{"theme_mode", std::to_string(clamped)}}) != 0)
    return -1;
  theme_mode_.store(clamped);
  return 0;
}

int ConfigCenter::SetCallMicDevice(const std::string& name) {
  if (StoreValues({{"call_mic_device", name}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  call_mic_device_ = name;
  return 0;
}

int ConfigCenter::SetCallSpeakerDevice(const std::string& name) {
  if (StoreValues({{"call_speaker_device", name}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  call_speaker_device_ = name;
  return 0;
}

int ConfigCenter::SetCallCameraDevice(const std::string& name) {
  if (StoreValues({{"call_camera_device", name}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  call_camera_device_ = name;
  return 0;
}

int ConfigCenter::SetCallBgMode(int mode) {
  const int clamped = std::clamp(mode, 0, 2);
  if (StoreValues({{"call_bg_mode", std::to_string(clamped)}}) != 0) return -1;
  call_bg_mode_.store(clamped);
  return 0;
}

int ConfigCenter::SetCallBgImagePath(const std::string& path) {
  if (StoreValues({{"call_bg_image_path", path}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  call_bg_image_path_ = path;
  return 0;
}

std::string ConfigCenter::GetCallBgImagePath() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return call_bg_image_path_;
}

int ConfigCenter::SetDefaultLocalPrinter(const std::string& printer_name) {
  if (StoreValues({{"default_local_printer", printer_name}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  default_local_printer_ = printer_name;
  return 0;
}

std::string ConfigCenter::GetDefaultLocalPrinter() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return default_local_printer_;
}

namespace {
// Self-contained SHA-256 (FIPS 180-4) so config_center stays zero-dependency.
std::string Sha256Hex(const std::string& input) {
  static constexpr uint32_t kK[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  auto rotr = [](uint32_t x, uint32_t n) -> uint32_t { return (x >> n) | (x << (32 - n)); };
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::vector<uint8_t> msg(input.begin(), input.end());
  const uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8ULL;
  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) msg.push_back(0x00);
  for (int i = 7; i >= 0; --i) msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));
  for (size_t off = 0; off < msg.size(); off += 64) {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      w[i] = (uint32_t(msg[off + i * 4]) << 24) | (uint32_t(msg[off + i * 4 + 1]) << 16) |
             (uint32_t(msg[off + i * 4 + 2]) << 8) | uint32_t(msg[off + i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
      const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t temp2 = S0 + maj;
      hh = g; g = f; f = e; e = d + temp1; d = c; c = b; b = a; a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (uint32_t v : h) {
    for (int i = 7; i >= 0; --i) out.push_back(kHex[(v >> (i * 4)) & 0xF]);
  }
  return out;
}
}  // namespace

std::string ConfigCenter::HashExitLockPassword(const std::string& password) {
  if (password.empty()) return "";
  return Sha256Hex("torobyte_exit_lock_v1:" + password);
}

int ConfigCenter::SetExitLockPasswordHash(const std::string& hash) {
  if (StoreValues({{"exit_lock_password_hash", hash}}) != 0) return -1;
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  exit_lock_password_hash_ = hash;
  return 0;
}

std::string ConfigCenter::GetExitLockPasswordHash() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return exit_lock_password_hash_;
}

int ConfigCenter::SetAutoRecordSessions(bool enable) {
  if (StoreValues({{"auto_record_sessions", enable ? "true" : "false"}}) != 0)
    return -1;
  auto_record_sessions_.store(enable);
  return 0;
}

std::string ConfigCenter::GetCallMicDevice() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return call_mic_device_;
}

std::string ConfigCenter::GetCallSpeakerDevice() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return call_speaker_device_;
}

std::string ConfigCenter::GetCallCameraDevice() const {
  std::lock_guard<std::mutex> lock(media_devices_mutex_);
  return call_camera_device_;
}

int ConfigCenter::SetAutostartBootstrapApplied(bool applied) {
  if (StoreValues({{"autostart_bootstrap_applied", applied ? "true" : "false"}}) != 0)
    return -1;
  autostart_bootstrap_applied_.store(applied);
  return 0;
}

bool ConfigCenter::IsLockOnDisconnect() const {
  return lock_on_disconnect_.load();
}

int ConfigCenter::SetSaveRemotePreviews(bool enabled) {
  if (StoreValues({{"save_remote_previews", enabled ? "true" : "false"}}) != 0) {
    return -1;
  }
  save_remote_previews_.store(enabled);
  return 0;
}

bool ConfigCenter::IsSaveRemotePreviews() const {
  return save_remote_previews_.load();
}

int ConfigCenter::SetShowRecentConnections(bool enabled) {
  if (StoreValues({{"show_recent_connections", enabled ? "true" : "false"}}) != 0) {
    return -1;
  }
  show_recent_connections_.store(enabled);
  return 0;
}

bool ConfigCenter::IsShowRecentConnections() const {
  return show_recent_connections_.load();
}

int ConfigCenter::SetPauseVideoWhenMinimized(bool enabled) {
  if (StoreValues({{"pause_video_when_minimized", enabled ? "true" : "false"}}) != 0) {
    return -1;
  }
  pause_video_when_minimized_.store(enabled);
  return 0;
}

bool ConfigCenter::IsPauseVideoWhenMinimized() const {
  return pause_video_when_minimized_.load();
}

int ConfigCenter::SetUseRemoteCursor(bool enabled) {
  if (UseRemoteCursor() == enabled) return 0;
  if (StoreValues({{"use_remote_cursor", enabled ? "true" : "false"}}) != 0) return -1;
  use_remote_cursor_.store(enabled);
  return 0;
}

int ConfigCenter::SetClipboardSyncEnabled(bool enabled) {
  if (IsClipboardSyncEnabled() == enabled) return 0;
  if (StoreValues({{"clipboard_sync_enabled", enabled ? "true" : "false"}}) != 0) return -1;
  clipboard_sync_enabled_.store(enabled);
  return 0;
}

bool ConfigCenter::IsDeviceClipboardSyncEnabled(const std::string& device) const {
  return ini_->clipboard_disabled_devices.count(device) == 0;
}

int ConfigCenter::SetDeviceClipboardSyncEnabled(const std::string& device, bool enabled) {
  if (device.empty()) return -1;
  if (enabled == IsDeviceClipboardSyncEnabled(device)) return 0;
  auto disabled = ini_->clipboard_disabled_devices;
  if (enabled) disabled.erase(device);
  else disabled.insert(device);
  if (StoreValues({{"clipboard_disabled_devices", nlohmann::json(disabled).dump()}}) != 0)
    return -1;
  ini_->clipboard_disabled_devices = std::move(disabled);
  return 0;
}

int ConfigCenter::SetSwapMacosCtrlCmd(bool enabled) {
  if (swap_macos_ctrl_cmd_.load() == enabled) return 0;
  if (StoreValues({{"swap_macos_ctrl_cmd", enabled ? "true" : "false"}}) != 0) {
    return -1;
  }
  swap_macos_ctrl_cmd_.store(enabled);
  return 0;
}

int ConfigCenter::GetWheelSensitivityPercent(const std::string& device) const {
  const auto found = device_wheel_sensitivity_.find(device);
  return found == device_wheel_sensitivity_.end() ? legacy_wheel_sensitivity_percent_
                                                 : found->second;
}

int ConfigCenter::SetInputSensitivity(const std::string& device,
                                     int mouse_percent, int wheel_percent) {
  if (device.empty() || !IsValidInputSensitivity(mouse_percent) ||
      !IsValidInputSensitivity(wheel_percent)) return -1;

  const auto mouse = std::make_pair("mouse_sensitivity_percent", std::to_string(mouse_percent));
  if (wheel_percent != GetWheelSensitivityPercent(device)) {
    auto devices = device_wheel_sensitivity_;
    devices[device] = wheel_percent;
    if (StoreValues({mouse, {"device_wheel_sensitivity", nlohmann::json(devices).dump()}}) != 0)
      return -1;
    device_wheel_sensitivity_ = std::move(devices);
  } else if (mouse_percent != GetMouseSensitivityPercent() && StoreValues({mouse}) != 0) {
    return -1;
  }
  mouse_sensitivity_percent_.store(mouse_percent);
  return 0;
}

std::optional<ConfigCenter::StreamWindowSize> ConfigCenter::GetStreamWindowSize(
    const std::string& device) const {
  const auto& sizes = ini_->stream_window_sizes;
  const auto it = sizes.find(device);
  if (it == sizes.end() || !it->is_array() || it->size() != 2 ||
      !(*it)[0].is_number_integer() || !(*it)[1].is_number_integer())
    return std::nullopt;
  const auto width = (*it)[0].get<std::int64_t>();
  const auto height = (*it)[1].get<std::int64_t>();
  if (!ValidStreamWindowSize(width, height)) return std::nullopt;
  return StreamWindowSize{static_cast<int>(width), static_cast<int>(height)};
}

int ConfigCenter::SetStreamWindowSize(const std::string& device, StreamWindowSize size) {
  if (device.empty() || !ValidStreamWindowSize(size.width, size.height)) return -1;
  if (GetStreamWindowSize(device) == size) return 0;
  auto sizes = ini_->stream_window_sizes;
  sizes[device] = {size.width, size.height};
  if (StoreValues({{"device_stream_window_sizes", sizes.dump()}}) != 0) return -1;
  ini_->stream_window_sizes = std::move(sizes);
  return 0;
}

int ConfigCenter::SetPortableServicePromptSuppressed(bool suppressed) {
  portable_service_prompt_suppressed_ = suppressed;
  ini_->SetBoolValue(section_, "portable_service_prompt_suppressed",
                    portable_service_prompt_suppressed_);
  SI_Error rc = CommitIni();
  if (rc < 0) {
    return -1;
  }

  return 0;
}

int ConfigCenter::SetLastPresentedRelease(const std::string& version) {
  if (version.empty() ||
      StoreValues({{"last_presented_release", version}}) != 0) {
    return -1;
  }
  last_presented_release_ = version;
  return 0;
}

// getters

SlintBackendPreference ConfigCenter::GetSlintBackend() const {
  return ini_->slint_backend;
}

ConfigCenter::LANGUAGE ConfigCenter::GetLanguage() const { return language_; }

ConfigCenter::CONNECTION_MODE ConfigCenter::GetConnectionMode() const {
  if (ip_direct_only_) return CONNECTION_MODE::DIRECT_IP;
  return enable_ip_direct_ ? connection_mode_ : CONNECTION_MODE::DEVICE_ID;
}

bool ConfigCenter::IsIpDirectEnabled() const {
  // Keep LAN available until the Windows host acknowledges leaving IP-only.
  return ip_direct_only_ || enable_ip_direct_;
}

ConfigCenter::VIDEO_ENCODE_FORMAT ConfigCenter::GetVideoEncodeFormat() const {
  return video_encode_format_;
}

int ConfigCenter::GetVideoEncodeFormatIndex() const {
  return static_cast<int>(std::find(kVideoEncodeFormats.begin(), kVideoEncodeFormats.end(),
                                    video_encode_format_) - kVideoEncodeFormats.begin());
}

MiniRtcVideoCodec ConfigCenter::GetPreferredVideoCodec() const {
  switch (video_encode_format_) {
    case VIDEO_ENCODE_FORMAT::H264: return MiniRtcVideoCodec::H264Only;
    case VIDEO_ENCODE_FORMAT::AV1: return MiniRtcVideoCodec::AV1;
    case VIDEO_ENCODE_FORMAT::H265: return MiniRtcVideoCodec::H265;
  }
  return MiniRtcVideoCodec::H265;
}

ConfigCenter::TURN_MODE ConfigCenter::GetTurnMode() const {
  return turn_mode_;
}

int ConfigCenter::GetDirectStartBitrateBps() const {
  return direct_start_bitrate_bps_;
}

int ConfigCenter::GetRelayStartBitrateBps() const {
  return relay_start_bitrate_bps_;
}

bool ConfigCenter::IsReceiverPaddingProbingDisabled() const {
  return disable_receiver_padding_probing_;
}

bool ConfigCenter::IsForceRelay() const {
  return turn_mode_ == TURN_MODE::FORCE_UDP || turn_mode_ == TURN_MODE::FORCE_TCP;
}

bool ConfigCenter::IsEnableSrtp() const { return true; }

std::string ConfigCenter::GetSignalServerHost() const {
  return signal_server_host_;
}

int ConfigCenter::GetSignalServerPort() const { return signal_server_port_; }

std::string ConfigCenter::GetDefaultServerHost() const {
  // Obfuscated built-in Torobyte signaling endpoint (not exposed in UI or config.ini).
  static constexpr unsigned char kKey = 0x5A;
  static constexpr unsigned char kEncoded[] = {
      'r' ^ kKey, 'e' ^ kKey, 'm' ^ kKey, 'o' ^ kKey, 't' ^ kKey, 'o' ^ kKey,
      '.' ^ kKey, 't' ^ kKey, 'o' ^ kKey, 'r' ^ kKey, 'o' ^ kKey, 'b' ^ kKey,
      'y' ^ kKey, 't' ^ kKey, 'e' ^ kKey, '.' ^ kKey, 'c' ^ kKey, 'o' ^ kKey,
      'm' ^ kKey};
  std::string decoded(sizeof(kEncoded), '\0');
  for (size_t i = 0; i < sizeof(kEncoded); ++i) {
    decoded[i] = static_cast<char>(kEncoded[i] ^ kKey);
  }
  return decoded;
}

int ConfigCenter::GetDefaultSignalServerPort() const {
  return (0x238B ^ 0x0000);
}

bool ConfigCenter::IsSelfHosted() const { return enable_self_hosted_; }

bool ConfigCenter::IsEnableAutostart() const {
#ifdef _WIN32
  return IsServiceAutostartEnabled();
#elif defined(__linux__) && !defined(__OHOS__)
  // Uninstalling or desktop startup settings can remove the registration while
  // leaving config.ini intact. Report the actual entry, not the saved intent.
  return IsAutostartEnabled("CrossDesk");
#else
  return enable_autostart_;
#endif
}

bool ConfigCenter::IsEnableDaemon() const { return enable_daemon_; }

bool ConfigCenter::IsEnablePrivacyScreen() const {
  return enable_privacy_screen_.load();
}

bool ConfigCenter::IsPortableServicePromptSuppressed() const {
  return portable_service_prompt_suppressed_;
}

std::string ConfigCenter::GetLastPresentedRelease() const {
  return last_presented_release_;
}

int ConfigCenter::SetFileTransferSavePath(const std::string& path) {
  if (path.size() >= 512 || std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32 || c == 127; })) return -1;
  std::lock_guard<std::mutex> lock(file_path_mutex_);
  if (StoreValues({{"file_transfer_save_path", path}}) != 0) return -1;
  file_transfer_save_path_ = path;
  return 0;
}

std::string ConfigCenter::GetFileTransferSavePath() const {
  std::lock_guard<std::mutex> lock(file_path_mutex_);
  return file_transfer_save_path_;
}

bool ConfigCenter::IsFavoriteDeviceId(const std::string& device_id) const {
  if (device_id.empty()) return false;
  std::lock_guard<std::mutex> lock(favorites_mutex_);
  return std::find(favorite_device_ids_.begin(), favorite_device_ids_.end(),
                   device_id) != favorite_device_ids_.end();
}

int ConfigCenter::SetFavoriteDeviceId(const std::string& device_id, bool favorite) {
  if (device_id.empty()) return -1;
  std::string joined;
  {
    std::lock_guard<std::mutex> lock(favorites_mutex_);
    auto it = std::find(favorite_device_ids_.begin(), favorite_device_ids_.end(),
                        device_id);
    if (favorite && it == favorite_device_ids_.end()) {
      favorite_device_ids_.push_back(device_id);
    } else if (!favorite && it != favorite_device_ids_.end()) {
      favorite_device_ids_.erase(it);
    }
    for (size_t i = 0; i < favorite_device_ids_.size(); ++i) {
      if (i > 0) joined.push_back(',');
      joined += favorite_device_ids_[i];
    }
  }
  return StoreValues({{"favorite_device_ids", joined}});
}
}  // namespace crossdesk
