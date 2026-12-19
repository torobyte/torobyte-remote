#include "application/gui_application.h"
#include "application/login_launch_policy.h"
#include "app/exit_lock_watchdog.h"
#include "thumbnail/stb_image.h"

#include <SDL3/SDL.h>
#include <display_stream_id.h>
#include <libyuv.h>
#include <openssl/rand.h>
#include <remote_action.h>
#include <slint.h>
#include <tinyfiledialogs.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "crossdesk_ui.h"
#include "fa_solid_900.h"
#include "features/about/about_catalog.h"
#include "features/account/account_client.h"
#include "features/telemetry/agent_telemetry.h"
#include "features/feedback/diagnostic_export.h"
#include "features/file_transfer/transfer_notification_layout.h"
#include "features/file_transfer/transfer_notification_state.h"
#include "features/file_transfer/file_browser_window.h"
#include "features/gallery/gallery_fullscreen_transition.h"
#include "features/gallery/gallery_window_state.h"
#include "features/gallery/gallery_workspace.h"
#include "features/gallery/preview_bandwidth.h"
#include "features/gallery/preview_resolution.h"
#include "features/input/pointer_motion.h"
#include "relative_mouse_motion.h"
#include "features/input/stream_keyboard_focus.h"
#include "filesystem_utf8.h"
#include "localization.h"
#include "platform.h"
#ifndef __OHOS__
#include "platform/instance_activation.h"
#endif
#include "platform/native_cursor.h"
#include "platform/video_renderer.h"
#include "rendering/slint_video_presenter.h"
#include "rendering/video_geometry.h"
#include "rendering/video_frame_diagnostics.h"
#include "runtime/privacy_control_state.h"
#if _WIN32
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include "platform/windows/gui/folder_dialog.h"
#include "platform/windows/gui/slint_backend.h"
#include "platform/windows/gui/session_end_observer.h"
#include "platform/windows/gui/stream_fullscreen.h"
#include "platform/windows/gui/stream_titlebar.h"
#include "platform/windows/gui/tray/win_tray.h"
#include "platform/windows/gui/window_fullscreen_shortcut.h"
#include "platform/windows/gui/window_icons.h"
#include "platform/windows/gui/window_taskbar.h"
#include "platform/windows/runtime_daemon.h"
#include "platform/windows/service/autostart_control.h"
#include "platform/windows/service/interactive_desktop.h"
#include "platform/windows/service/service_host.h"
#include "platform/windows/service/unattended_config.h"
#elif defined(__APPLE__)
#include "platform/macos/gui/tray/mac_tray.h"
#include "platform/macos/gui/video_frame_scheduler.h"
#include "platform/macos/gui/metal_video_renderer.h"
#include "platform/window_drag.h"
#elif defined(__OHOS__)
#include "platform/harmony/harmony_autostart.h"
#include "platform/harmony/gui/tray/harmony_tray.h"
#include "platform/harmony/gui/window_state.h"
#include "tools/file_transfer.h"
#elif (defined(__linux__) && !defined(__OHOS__))
#include <GL/gl.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <unistd.h>

#include "platform/linux/gui/cuda_graphics.h"
#include "platform/linux/gui/tray/linux_tray.h"
#include "platform/linux/gui/wayland_activation.h"
#include "platform/linux/headless/headless_console.h"
// Xlib defines Status as a macro, which collides with UpdateChecker::Status.
#undef Status
#endif
#include "rd_log.h"
#include "server_window_state.h"
#include "signal_server_settings.h"
#include <minirtc.h>
#include "ui/announcement_text.h"
#include "ui/model_update.h"
#include "ui/release_notes_text.h"
#include "ui/ui_localization.h"
#include "update_checker.h"
#if CROSSDESK_HAS_UPDATER
#include "updater/update_controller.h"
#include "updater/update_platform.h"
#endif
#include "window_geometry.h"
#include "window_presentation.h"

namespace crossdesk {
namespace {

using namespace std::chrono_literals;

std::string FriendlyDiagCommandName(const std::string& cmd_type,
                                    const std::string& cmd_arg) {
  if (cmd_type == "maint_full") return "Mantención completa y aceleración";
  if (cmd_type == "maint_clean") return "Limpieza de archivos temporales";
  if (cmd_type == "maint_optimize") return "Optimización del sistema";
  if (cmd_type == "diag_disk") return "Espacio en todos los discos";
  if (cmd_type == "diag_net") return "Diagnóstico Red / IPs";
  if (cmd_type == "diag_top") return "Top procesos (CPU / RAM)";
  if (cmd_type == "diag_sys") return "Información del equipo";
  if (cmd_type == "diag_services") return "Servicios del sistema";
  if (cmd_type == "remote_update") return "Actualización remota";
  if (cmd_type == "powershell" || cmd_type == "shell" || cmd_type == "bash" || cmd_type == "script") {
    if (cmd_arg.find("flushdns") != std::string::npos || cmd_arg.find("dscacheutil") != std::string::npos) {
      return "Vaciar caché DNS (Flush DNS)";
    }
    if (cmd_arg.find("Spooler") != std::string::npos || cmd_arg.find("lpstat") != std::string::npos) {
      return "Reiniciar Spooler de impresión";
    }
    if (cmd_arg.find("Responding") != std::string::npos || cmd_arg.find("HUNG=") != std::string::npos) {
      return cmd_arg.find("Stop-Process") != std::string::npos || cmd_arg.find("kill -9") != std::string::npos
                 ? "Destrabar programas congelados"
                 : "Programas en ejecución / congelados";
    }
    if (cmd_arg.find("DISM") != std::string::npos) return "Verificar salud de Windows (DISM)";
    if (cmd_arg.find("explorer") != std::string::npos || cmd_arg.find("Finder") != std::string::npos) {
      return "Reiniciar Explorador / Finder";
    }
    if (cmd_arg.find("Automatic") != std::string::npos) return "Servicios automáticos caídos";
    return cmd_type == "bash" ? "Comando Terminal macOS" : "Comando remoto";
  }
  return cmd_type;
}

bool IsHostOnlyRuntime() {
#if defined(TOROBYTE_HOST_ONLY) && TOROBYTE_HOST_ONLY
  return true;
#else
  static const bool cached = []() -> bool {
#if CROSSDESK_HAS_UPDATER
    try {
      const auto exe = updater::ExecutablePath();
      if (!exe.empty()) {
        const auto u8 = exe.u8string();
        const std::string s(u8.begin(), u8.end());
        if (s.find("Torobyte Remoto Host") != std::string::npos ||
            s.find("Torobyte Remote Host") != std::string::npos ||
            s.find("Torobyte Soporte Rapido") != std::string::npos) {
          return true;
        }
        std::error_code ec;
        if (std::filesystem::exists(exe.parent_path() / "torobyte_host_only.flag", ec) ||
            std::filesystem::exists(exe.parent_path().parent_path() / "Resources" / "torobyte_host_only.flag", ec)) {
          return true;
        }
      }
    } catch (...) {}
#endif
    return false;
  }();
  return cached;
#endif
}

bool IsPreciseScrollEvent([[maybe_unused]] const slint::Window& window) {
#ifdef __APPLE__
  return window.is_precise_scroll_event();
#else
  return false;
#endif
}

bool SupportsControlHandCursor([[maybe_unused]] const slint::Window& window) {
#if defined(_WIN32)
  return LoadCursorW(nullptr, IDC_HAND) != nullptr;
#elif defined(__linux__) && !defined(__OHOS__)
  // Match winit's pointer aliases, without using any move/grab fallback.
  constexpr const char* names[] = {"pointer", "hand2", "hand1", "hand",
                                  "pointing_hand"};
  if (window.wayland_surface()) {
    const char* theme = std::getenv("XCURSOR_THEME");
    for (const char* name : names) {
      if (auto* images = XcursorLibraryLoadImages(name, theme, 24)) {
        const bool available = images->nimage > 0;
        XcursorImagesDestroy(images);
        if (available) return true;
      }
    }
    return false;
  }
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display{
      XOpenDisplay(nullptr), XCloseDisplay};
  if (!display) return false;
  for (const char* name : names) {
    const Cursor cursor = XcursorLibraryLoadCursor(display.get(), name);
    if (cursor != None) {
      XFreeCursor(display.get(), cursor);
      return true;
    }
  }
  return false;
#else
  // AppKit supplies pointingHandCursor; other adapters resolve pointer.
  return true;
#endif
}

std::optional<std::string> GenerateRandomPassword(std::string_view current) {
  constexpr std::string_view alphabet =
      "0123456789abcdefghijklmnopqrstuvwxyz";
  constexpr auto unbiased_limit = 256 - 256 % alphabet.size();
  std::string password;
  do {
    password.clear();
    while (password.size() < 6) {
      unsigned char value;
      if (RAND_bytes(&value, sizeof(value)) != 1) {
        return std::nullopt;
      }
      // Reject the incomplete bucket so every character is equally likely.
      if (value < unbiased_limit) {
        password.push_back(alphabet[value % alphabet.size()]);
      }
    }
  } while (password == current ||
           password.find_first_not_of("0123456789") == std::string::npos);
  return password;
}

std::string CreatePasswordChangeRequestId(uint64_t sequence) {
  const auto timestamp = std::chrono::system_clock::now()
                             .time_since_epoch()
                             .count();
  std::random_device random;
  return std::to_string(timestamp) + "-" + std::to_string(random()) + "-" +
         std::to_string(sequence);
}

#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
bool HasNonEmptyEnvironmentVariable(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr && value[0] != '\0';
}

class ScopedUnsetEnvironmentVariable {
 public:
  explicit ScopedUnsetEnvironmentVariable(const char* name) : name_(name) {
    if (const char* value = std::getenv(name_)) {
      original_value_ = value;
    }
    unsetenv(name_);
  }

  ~ScopedUnsetEnvironmentVariable() {
    if (original_value_) {
      setenv(name_, original_value_->c_str(), 1);
    } else {
      unsetenv(name_);
    }
  }

  ScopedUnsetEnvironmentVariable(const ScopedUnsetEnvironmentVariable&) =
      delete;
  ScopedUnsetEnvironmentVariable& operator=(
      const ScopedUnsetEnvironmentVariable&) = delete;

 private:
  const char* name_;
  std::optional<std::string> original_value_;
};

::Window X11GetActiveWindow(Display* display) {
  if (!display) {
    return 0;
  }

  const ::Window root = DefaultRootWindow(display);
  const Atom active_window_atom =
      XInternAtom(display, "_NET_ACTIVE_WINDOW", True);
  if (active_window_atom != None) {
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long item_count = 0;
    unsigned long bytes_after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(display, root, active_window_atom, 0, 1, False,
                           XA_WINDOW, &actual_type, &actual_format, &item_count,
                           &bytes_after, &data) == Success &&
        actual_type == XA_WINDOW && actual_format == 32 && item_count == 1 &&
        data) {
      const ::Window active_window = *reinterpret_cast<const ::Window*>(data);
      XFree(data);
      return active_window;
    }
    if (data) {
      XFree(data);
    }
  }

  ::Window focused_window = 0;
  int revert_to = RevertToNone;
  XGetInputFocus(display, &focused_window, &revert_to);
  return focused_window == None || focused_window == PointerRoot
             ? 0
             : focused_window;
}

std::optional<unsigned long> X11GetWindowProcessId(Display* display,
                                                   ::Window x11_window) {
  if (!display || !x11_window) {
    return std::nullopt;
  }

  const Atom process_id_atom = XInternAtom(display, "_NET_WM_PID", True);
  if (process_id_atom == None) {
    return std::nullopt;
  }

  Atom actual_type = None;
  int actual_format = 0;
  unsigned long item_count = 0;
  unsigned long bytes_after = 0;
  unsigned char* data = nullptr;
  const int status = XGetWindowProperty(
      display, x11_window, process_id_atom, 0, 1, False, XA_CARDINAL,
      &actual_type, &actual_format, &item_count, &bytes_after, &data);
  if (status != Success || actual_type != XA_CARDINAL || actual_format != 32 ||
      item_count != 1 || !data) {
    if (data) {
      XFree(data);
    }
    return std::nullopt;
  }

  const auto process_id = *reinterpret_cast<const unsigned long*>(data);
  XFree(data);
  return process_id;
}

bool X11WindowMatches(Display* display, ::Window x11_window,
                      const slint::Window& slint_window) {
  if (!display || !x11_window) {
    return false;
  }

  XWindowAttributes attributes;
  if (!XGetWindowAttributes(display, x11_window, &attributes)) {
    return false;
  }

  int root_x = 0;
  int root_y = 0;
  ::Window child = 0;
  if (!XTranslateCoordinates(display, x11_window, DefaultRootWindow(display), 0,
                             0, &root_x, &root_y, &child)) {
    return false;
  }

  const auto position = slint_window.position();
  const auto size = slint_window.size();
  constexpr int kGeometryTolerance = 4;
  return std::abs(root_x - position.x) <= kGeometryTolerance &&
         std::abs(root_y - position.y) <= kGeometryTolerance &&
         std::abs(attributes.width - static_cast<int>(size.width)) <=
             kGeometryTolerance &&
         std::abs(attributes.height - static_cast<int>(size.height)) <=
             kGeometryTolerance;
}

::Window ActiveX11StreamWindow(Display* display, const slint::Window& window) {
  const auto active = X11GetActiveWindow(display);
  if (!X11WindowMatches(display, active, window) ||
      X11GetWindowProcessId(display, active) != static_cast<unsigned long>(getpid()))
    return 0;
  return active;
}

bool X11PointOnDisplay(Display* display, ::Window root, int x, int y) {
  XWindowAttributes bounds{};
  if (!XGetWindowAttributes(display, root, &bounds) ||
      x < 0 || y < 0 || x >= bounds.width || y >= bounds.height) return false;

  // The X screen can include gaps between outputs that have no physical display.
  std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)> resources(
      XRRGetScreenResourcesCurrent(display, root), XRRFreeScreenResources);
  if (!resources) return true;
  bool has_active_output = false;
  for (int i = 0; i < resources->ncrtc; ++i) {
    std::unique_ptr<XRRCrtcInfo, decltype(&XRRFreeCrtcInfo)> info(
        XRRGetCrtcInfo(display, resources.get(), resources->crtcs[i]), XRRFreeCrtcInfo);
    if (!info || !info->mode || !info->width || !info->height) continue;
    has_active_output = true;
    if (x >= info->x && y >= info->y &&
        x - info->x < static_cast<int>(info->width) &&
        y - info->y < static_cast<int>(info->height)) return true;
  }
  return !has_active_output;
}

std::string X11WindowTitle(Display* display, ::Window window) {
  if (!display || !window) return {};
  unsigned char* name = nullptr;
  unsigned long length = 0, remaining = 0;
  Atom type = None;
  int format = 0;
  XGetWindowProperty(display, window, XInternAtom(display, "_NET_WM_NAME", False),
                     0, 1024, False, XInternAtom(display, "UTF8_STRING", False),
                     &type, &format, &length, &remaining, &name);
  const std::string title = name && format == 8
      ? std::string(reinterpret_cast<char*>(name), length) : std::string{};
  if (name) XFree(name);
  return title;
}

bool X11ActivateWindow(Display* display, std::string_view title) {
  if (!display) return false;
  Atom type = None;
  int format = 0;
  unsigned long count = 0, remaining = 0;
  unsigned char* data = nullptr;
  const auto root = DefaultRootWindow(display);
  if (XGetWindowProperty(display, root, XInternAtom(display, "_NET_CLIENT_LIST", False),
                         0, 4096, False, XA_WINDOW, &type, &format, &count,
                         &remaining, &data) != Success || !data) {
    if (data) XFree(data);
    return false;
  }
  bool activated = false;
  if (type == XA_WINDOW && format == 32) {
    const auto* windows = reinterpret_cast<const ::Window*>(data);
    for (unsigned long i = 0; i < count; ++i) {
      if (X11GetWindowProcessId(display, windows[i]) !=
          static_cast<unsigned long>(getpid())) continue;
      if (X11WindowTitle(display, windows[i]) != title) continue;
      XEvent event{};
      event.xclient.type = ClientMessage;
      event.xclient.window = windows[i];
      event.xclient.message_type = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
      event.xclient.format = 32;
      event.xclient.data.l[0] = 1;
      event.xclient.data.l[1] = CurrentTime;
      activated = XSendEvent(display, root, False,
                             SubstructureRedirectMask | SubstructureNotifyMask,
                             &event) != 0;
      XFlush(display);
      break;
    }
  }
  XFree(data);
  return activated;
}

#endif

#if _WIN32
HICON LoadSlintTrayIcon() {
  HMODULE module = GetModuleHandleW(nullptr);
  HICON icon = reinterpret_cast<HICON>(
      LoadImageW(module, L"IDI_ICON1", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
  return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}
#endif

slint::SharedString UiText(std::string_view value) {
  return slint::SharedString(value);
}

slint::SharedString LocalDateTime(int64_t seconds) {
  const auto timestamp = static_cast<std::time_t>(seconds);
  std::tm local{};
#ifdef _WIN32
  if (localtime_s(&local, &timestamp) != 0) return {};
#else
  if (!localtime_r(&timestamp, &local)) return {};
#endif
  char date[32]{};
  std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
  return UiText(date);
}

std::vector<std::string> ReservedGroupNames(int language) {
  return {localization::Literal("全部设备", language),
          localization::Literal("未分组", language)};
}

const char* GroupNameErrorMessage(gallery::Workspace::GroupNameError error) {
  using Error = gallery::Workspace::GroupNameError;
  switch (error) {
    case Error::kOk: return nullptr;
    case Error::kEmpty: return "请输入分组名称";
    case Error::kTooLong: return "分组名称过长";
    case Error::kReserved: return "不能使用系统保留分组名称";
    case Error::kDuplicate: return "分组名称已存在";
    case Error::kNotFound: return "此分组已更名或删除，请重新选择。";
  }
  return "保存失败，请重试";
}

slint::SharedString TrustFingerprint(std::string fingerprint) {
  for (size_t i = 8; i < fingerprint.size(); i += 9) fingerprint.insert(i, " ");
  return UiText(fingerprint);
}

ui::TrustedDeviceEntry TrustRow(const TrustedDevices::Device& device,
                               const std::string& remote = {}) {
  auto id = device.device_id;
  if (id.rfind("C-", 0) == 0) id.erase(0, 2);
  return {UiText(remote), UiText(device.public_key),
      UiText(device.name.empty() ? id : device.name), UiText(id), {}};
}

void RegisterFontAwesome(slint::Window& window) {
  if (const auto error = window.window_handle().register_font_from_data(
          fa_solid_900_ttf, fa_solid_900_ttf_len)) {
    LOG_ERROR("Failed to register Font Awesome for Slint window: {}",
              error->data());
  }
}

std::string FormatPeerId(const char* id) {
  if (!id) {
    return {};
  }
  std::string compact(id);
  if (compact.size() != 9) {
    return compact;
  }
  compact.insert(3, " ");
  compact.insert(7, " ");
  return compact;
}

std::string FormatPeerId(const std::string& id) {
  return FormatPeerId(id.c_str());
}

std::string FormatRemotePeerIdInput(std::string_view input) {
  std::string digits = gallery::Workspace::NormalizeId(std::string(input));
  digits.erase(std::remove_if(digits.begin(), digits.end(),
                              [](unsigned char c) {
                                return c < '0' || c > '9';
                              }),
               digits.end());
  if (digits.size() > 9) {
    digits.resize(9);
  }
  if (digits.size() > 3) {
    digits.insert(3, " ");
  }
  if (digits.size() > 7) {
    digits.insert(7, " ");
  }
  return digits;
}

std::string CompactPeerId(std::string id) {
  return gallery::Workspace::NormalizeId(id);
}

std::string Trim(std::string value) {
  const auto first =
      std::find_if_not(value.begin(), value.end(),
                       [](unsigned char ch) { return std::isspace(ch) != 0; });
  const auto last =
      std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) {
        return std::isspace(ch) != 0;
      }).base();
  if (first >= last) {
    return {};
  }
  return std::string(first, last);
}

std::optional<int> ParsePort(const slint::SharedString& text) {
  const std::string value(text);
  int port = 0;
  const auto [end, error] =
      std::from_chars(value.data(), value.data() + value.size(), port);
  if (error != std::errc{} || end != value.data() + value.size() || port <= 0 ||
      port > 65535) {
    return std::nullopt;
  }
  return port;
}

std::string StripNineDigits(const std::string& raw);

std::string ConnectionStatusText(MiniRtcConnectionStatus status, int language) {
  switch (status) {
    case MiniRtcConnectionStatus::MiniRtcConnectionConnected:
      return localization::p2p_connected[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionConnecting:
      return localization::p2p_connecting[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionGathering:
      return localization::p2p_gathering[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionDisconnected:
      return localization::p2p_disconnected[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionNoSuchTransmissionId:
      return localization::no_such_id[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword:
      return localization::reinput_password[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionClosed:
      return localization::p2p_closed[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable:
      return localization::device_offline[language];
    case MiniRtcConnectionStatus::MiniRtcConnectionFailed:
    default:
      return localization::p2p_failed[language];
  }
}

std::string FormatResolution(int width, int height) {
  return std::to_string(width) + " × " + std::to_string(height);
}

std::string FormatBitrate(uint32_t bits_per_second) {
  char text[48];
  if (bits_per_second < 1000) {
    std::snprintf(text, sizeof(text), "%u bps", bits_per_second);
  } else if (bits_per_second < 1000000) {
    std::snprintf(text, sizeof(text), "%u kbps", bits_per_second / 1000);
  } else {
    std::snprintf(text, sizeof(text), "%.1f Mbps", bits_per_second / 1000000.0);
  }
  return text;
}

std::string FormatTransferRate(uint32_t bits_per_second) {
  return bits_per_second == 0 ? std::string{} : FormatBitrate(bits_per_second);
}

std::string FormatLossRate(float loss_rate) {
  if (loss_rate < 0.01f) {
    return "0%";
  }
  char text[24];
  std::snprintf(text, sizeof(text), "%.0f%%", loss_rate * 100.0f);
  return text;
}

std::string FormatFileSize(uint64_t bytes) {
  char text[48];
  if (bytes < 1024) {
    std::snprintf(text, sizeof(text), "%llu B",
                  static_cast<unsigned long long>(bytes));
  } else if (bytes < 1024 * 1024) {
    std::snprintf(text, sizeof(text), "%.2f KB", bytes / 1024.0);
  } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
    std::snprintf(text, sizeof(text), "%.2f MB", bytes / (1024.0 * 1024.0));
  } else {
    std::snprintf(text, sizeof(text), "%.2f GB",
                  bytes / (1024.0 * 1024.0 * 1024.0));
  }
  return text;
}

uint32_t DecodeFirstUtf8CodePoint(const std::string& text) {
  if (text.empty()) {
    return 0;
  }
  const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
  if (bytes[0] < 0x80) {
    return bytes[0];
  }
  if ((bytes[0] & 0xE0) == 0xC0 && text.size() >= 2) {
    return ((bytes[0] & 0x1F) << 6) | (bytes[1] & 0x3F);
  }
  if ((bytes[0] & 0xF0) == 0xE0 && text.size() >= 3) {
    return ((bytes[0] & 0x0F) << 12) | ((bytes[1] & 0x3F) << 6) |
           (bytes[2] & 0x3F);
  }
  if ((bytes[0] & 0xF8) == 0xF0 && text.size() >= 4) {
    return ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3F) << 12) |
           ((bytes[2] & 0x3F) << 6) | (bytes[3] & 0x3F);
  }
  return 0;
}

int SlintKeyToWindowsVk(const std::string& text) {
  const uint32_t key = DecodeFirstUtf8CodePoint(text);
  if (key >= 'a' && key <= 'z') {
    return static_cast<int>(key - 'a' + 'A');
  }
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
    return static_cast<int>(key);
  }
  if (key >= 0xF704 && key <= 0xF71B) {
    return 0x70 + static_cast<int>(key - 0xF704);
  }

  switch (key) {
    case 0x08:
      return 0x08;
    case 0x09:
    case 0x19:
      return 0x09;
    case 0x0A:
      return 0x0D;
    case 0x1B:
      return 0x1B;
    case 0x7F:
    case 0xF728:  // macOS NSDeleteFunctionKey (Forward Delete)
      return 0x2E;
    case 0x10:
      return 0xA0;
    case 0x15:
      return 0xA1;
#ifdef __APPLE__
    // Slint reports Command as Control and Control as Meta on macOS.
    // Match native capture before the per-session Ctrl/Command swap.
    case 0x11:
      return 0x5B;
    case 0x16:
      return 0x5C;
    case 0x17:
      return 0xA2;
    case 0x18:
      return 0xA3;
#else
    case 0x11:
      return 0xA2;
    case 0x16:
      return 0xA3;
    case 0x17:
      return 0x5B;
    case 0x18:
      return 0x5C;
#endif
    case 0x12:
      return 0xA4;
#if defined(__linux__) && !defined(__OHOS__)
    case 0xF749:  // Right Alt in the Linux Slint runtime.
#endif
    case 0x13:
      return 0xA5;
    case 0x14:
      return 0x14;
    case 0x20:
      return 0x20;
    case 0xF700:
      return 0x26;
    case 0xF701:
      return 0x28;
    case 0xF702:
      return 0x25;
    case 0xF703:
      return 0x27;
    case 0xF727:
      return 0x2D;
    case 0xF729:
      return 0x24;
    case 0xF72B:
      return 0x23;
    case 0xF72C:
      return 0x21;
    case 0xF72D:
      return 0x22;
    case 0xF72F:
      return 0x91;
    case 0xF730:
      return 0x13;
    case 0xF731:
      return 0x2C;
    case 0xF734:
      return 0xB2;
    case 0xF735:
      return 0x5D;
    case 0xF748:
      return 0xA6;
    case ';':
    case ':':
      return 0xBA;
    case '\'':
    case '"':
      return 0xDE;
    case '`':
    case '~':
      return 0xC0;
    case ',':
    case '<':
      return 0xBC;
    case '.':
    case '>':
      return 0xBE;
    case '/':
    case '?':
      return 0xBF;
    case '\\':
    case '|':
      return 0xDC;
    case '[':
    case '{':
      return 0xDB;
    case ']':
    case '}':
      return 0xDD;
    case '-':
    case '_':
      return 0xBD;
    case '=':
    case '+':
      return 0xBB;
    case '!':
      return '1';
    case '@':
      return '2';
    case '#':
      return '3';
    case '$':
      return '4';
    case '%':
      return '5';
    case '^':
      return '6';
    case '&':
      return '7';
    case '*':
      return '8';
    case '(':
      return '9';
    case ')':
      return '0';
    default:
      return -1;
  }
}

struct WindowDragState {
  bool active = false;
  bool use_global_pointer = false;
  float pointer_start_x = 0;
  float pointer_start_y = 0;
  float last_local_x = 0;
  float last_local_y = 0;
  float global_to_physical_scale = 1;
  slint::PhysicalPosition window_start;
  slint::PhysicalPosition last_target;
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  std::unique_ptr<Display, decltype(&XCloseDisplay)> x11_display{nullptr,
                                                              XCloseDisplay};
  slint::Timer pointer_timer;
#endif

  bool ReadGlobalPointer(float* x, float* y) {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && std::strcmp(driver, "x11") == 0) {
      // Slint can dispatch motion before SDL pumps its XInput2 events, and
      // pointer warps do not emit raw motion at all. Query X11 directly so
      // dragging never depends on SDL's cached global pointer position.
      if (!x11_display) {
        x11_display.reset(XOpenDisplay(nullptr));
      }
      if (!x11_display) {
        return false;
      }
      ::Window root, child;
      int root_x, root_y, local_x, local_y;
      unsigned int buttons;
      if (!XQueryPointer(x11_display.get(), DefaultRootWindow(x11_display.get()),
                         &root, &child, &root_x, &root_y, &local_x, &local_y,
                         &buttons)) {
        return false;
      }
      *x = static_cast<float>(root_x);
      *y = static_cast<float>(root_y);
      return true;
    }
#endif
    SDL_GetGlobalMouseState(x, y);
    return true;
  }
};

bool CanUseGlobalPointerPosition() {
  const char* driver = SDL_GetCurrentVideoDriver();
  if (driver == nullptr) {
    return false;
  }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  // Wayland deliberately does not expose global pointer coordinates or allow
  // clients to position top-level windows.
  return std::strcmp(driver, "wayland") != 0;
#else
  return true;
#endif
}

#ifndef __OHOS__
std::optional<VideoPoint> FileDropPosition(const slint::Window& window) {
  float x = 0, y = 0;
#if defined(_WIN32)
  POINT point{};
  if (!GetCursorPos(&point) || !ScreenToClient(window.win32_hwnd(), &point)) return {};
  x = point.x / window.scale_factor();
  y = point.y / window.scale_factor();
#elif defined(__APPLE__)
  if (!MacFileDropPosition(window.appkit_view(), x, y)) return {};
#elif defined(__linux__)
  if (window.wayland_surface()) return {};
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  if (!display) return {};
  ::Window current = DefaultRootWindow(display.get()), root, child;
  int rx, ry, cx, cy;
  unsigned int buttons;
  for (;;) {
    if (!XQueryPointer(display.get(), current, &root, &child, &rx, &ry, &cx, &cy, &buttons))
      return {};
    if (X11GetWindowProcessId(display.get(), current) == static_cast<unsigned long>(getpid())) break;
    if (!child) return {};
    current = child;
  }
  x = cx / window.scale_factor();
  y = cy / window.scale_factor();
#else
  return {};
#endif
  return VideoPoint{x, y};
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
auto StreamKeyboardTarget(const slint::Window& window) {
#if defined(_WIN32)
  return [hwnd = window.win32_hwnd()] {
    POINT point{};
    return hwnd && GetForegroundWindow() == hwnd && GetCursorPos(&point) &&
           GetAncestor(WindowFromPoint(point), GA_ROOT) == hwnd;
  };
#else
  return [view = window.appkit_view()] { return IsMacStreamKeyboardTarget(view); };
#endif
}
#endif

std::optional<VideoPoint> StreamPointerPosition(const slint::Window& window) {
#if defined(_WIN32)
  const HWND hwnd = window.win32_hwnd();
  POINT point{};
  if (!hwnd || GetForegroundWindow() != hwnd || !GetCursorPos(&point) ||
      !ScreenToClient(hwnd, &point)) return {};
  const float scale = window.scale_factor();
  return VideoPoint{point.x / scale, point.y / scale};
#elif defined(__APPLE__)
  VideoPoint point{};
  if (GetMacStreamPointerPosition(window.appkit_view(), point.x, point.y)) return point;
  return {};
#elif defined(__linux__) && !defined(__OHOS__)
  if (window.wayland_surface()) return {};
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  const auto active = ActiveX11StreamWindow(display.get(), window);
  ::Window root, child;
  int root_x, root_y, client_x, client_y;
  unsigned int buttons;
  if (!active || !XQueryPointer(display.get(), active, &root, &child, &root_x, &root_y,
                               &client_x, &client_y, &buttons)) return {};
  const float scale = window.scale_factor();
  return VideoPoint{client_x / scale, client_y / scale};
#else
  return {};
#endif
}

// Place the native cursor in the stream's client area so Slint hit-tests its
// controls at the same position as the scaled video cursor. A video edge exit
// can also land outside the window if the destination is on a display.
bool PlaceStreamControlPointer(const slint::Window& window, float x, float y,
                               bool edge_exit = false) {
#if defined(_WIN32)
  const HWND hwnd = window.win32_hwnd();
  if (!hwnd || GetForegroundWindow() != hwnd) return false;
  RECT client{};
  POINT current{};
  if (!GetClientRect(hwnd, &client) || IsRectEmpty(&client) || !GetCursorPos(&current) ||
      GetAncestor(WindowFromPoint(current), GA_ROOT) != hwnd ||
      !ScreenToClient(hwnd, &current) || !PtInRect(&client, current)) return false;
  const float scale = window.scale_factor();
  POINT target{std::lround(x * scale), std::lround(y * scale)};
  if (!edge_exit) {
    target.x = std::clamp(target.x, client.left, client.right - 1);
    target.y = std::clamp(target.y, client.top, client.bottom - 1);
  }
  if (!ClientToScreen(hwnd, &target)) return false;
  const bool valid_target = edge_exit ? MonitorFromPoint(target, MONITOR_DEFAULTTONULL) != nullptr
                                     : GetAncestor(WindowFromPoint(target), GA_ROOT) == hwnd;
  return valid_target && SetCursorPos(target.x, target.y) && GetCursorPos(&current) &&
         current.x == target.x && current.y == target.y;
#elif defined(__APPLE__)
  return edge_exit ? PlaceMacStreamEdgePointer(window.appkit_view(), x, y)
                   : PlaceMacStreamControlPointer(window.appkit_view(), x, y);
#elif defined(__linux__) && !defined(__OHOS__)
  if (window.wayland_surface()) return false;
  std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
  const auto active = ActiveX11StreamWindow(display.get(), window);
  if (!active) return false;
  const auto size = window.size();
  if (!size.width || !size.height) return false;
  const float scale = window.scale_factor();
  int px = std::lround(x * scale);
  int py = std::lround(y * scale);
  if (edge_exit) {
    const auto screen_root = DefaultRootWindow(display.get());
    int screen_x, screen_y;
    ::Window child;
    if (!XTranslateCoordinates(display.get(), active, screen_root, px, py,
                               &screen_x, &screen_y, &child) ||
        !X11PointOnDisplay(display.get(), screen_root, screen_x, screen_y)) return false;
    XWarpPointer(display.get(), active, screen_root, 0, 0, 0, 0, screen_x, screen_y);
  } else {
    px = std::clamp(px, 0, static_cast<int>(size.width) - 1);
    py = std::clamp(py, 0, static_cast<int>(size.height) - 1);
    XWarpPointer(display.get(), active, active, 0, 0, 0, 0, px, py);
  }
  ::Window root, child;
  int root_x, root_y, client_x, client_y;
  unsigned int buttons;
  return XQueryPointer(display.get(), active, &root, &child, &root_x, &root_y,
                       &client_x, &client_y, &buttons) && client_x == px && client_y == py;
#else
  return false;
#endif
}

constexpr int kStreamTitlebarLogicalHeight = 32;

SDL_DisplayID DisplayForSlintWindow(const slint::Window& window) {
  const auto position = window.position();
  const auto size = window.size();
#if defined(__APPLE__)
  const float scale = std::max(window.scale_factor(), 0.01f);
  const SDL_Point center{
      static_cast<int>(
          std::lround(position.x / scale + size.width / (2.0f * scale))),
      static_cast<int>(
          std::lround(position.y / scale + size.height / (2.0f * scale)))};
#else
  const SDL_Point center{
      position.x + static_cast<int>(size.width / 2),
      position.y + static_cast<int>(size.height / 2)};
#endif
  const SDL_DisplayID display = SDL_GetDisplayForPoint(&center);
  return display != 0 ? display : SDL_GetPrimaryDisplay();
}

#if !defined(__APPLE__)
window_geometry::PhysicalSize PhysicalWindowSize(const slint::Window& window,
                                                 float logical_width,
                                                 float logical_height) {
  const auto size = window.size();
  if (size.width > 0 && size.height > 0) {
    return {static_cast<int>(size.width), static_cast<int>(size.height)};
  }

  const float scale = std::max(window.scale_factor(), 0.01f);
  return {std::max(1, static_cast<int>(std::lround(logical_width * scale))),
          std::max(1, static_cast<int>(std::lround(logical_height * scale)))};
}

window_geometry::PhysicalRect PhysicalDisplayBounds(const SDL_Rect& bounds) {
  return {bounds.x, bounds.y, bounds.w, bounds.h};
}
#endif

bool PositionWindowAtCenter(slint::Window& window, const slint::Window& anchor,
                            float logical_width, float logical_height) {
  if (!CanUseGlobalPointerPosition()) {
    return false;
  }

  const SDL_DisplayID display = DisplayForSlintWindow(anchor);
  SDL_Rect usable_bounds{};
  if (display == 0 || !SDL_GetDisplayUsableBounds(display, &usable_bounds)) {
    LOG_WARN("Unable to obtain usable display bounds for stream window: {}",
             SDL_GetError());
    return false;
  }

#if defined(__APPLE__)
  const float target_x =
      static_cast<float>(usable_bounds.x) +
      std::max(0.0f, (usable_bounds.w - logical_width) / 2.0f);
  const float target_y =
      static_cast<float>(usable_bounds.y) +
      std::max(0.0f, (usable_bounds.h - logical_height) / 2.0f);
  window.set_position(
      slint::LogicalPosition(slint::Point<float>{target_x, target_y}));
#else
  const auto target = window_geometry::CenteredPosition(
      PhysicalDisplayBounds(usable_bounds),
      PhysicalWindowSize(window, logical_width, logical_height));
  window.set_position(slint::PhysicalPosition(
      slint::Point<int32_t>{target.x, target.y}));
#endif
  return true;
}

template <typename WindowHandle>
void DragWindow(WindowHandle& component, int phase, float mouse_x,
                float mouse_y, WindowDragState& state) {
  if (phase == 1) {
#if defined(__APPLE__)
    // Let AppKit run the native move loop. This preserves macOS window
    // snapping, Spaces, multi-display, and high-DPI behavior without manually
    // updating the window position for every pointer event.
    if (!StartNativeWindowDrag()) {
      LOG_WARN("Unable to start native macOS window drag");
    }
    state.active = false;
    return;
#endif
    auto& window = component->window();
    state.active = true;
    state.last_local_x = mouse_x;
    state.last_local_y = mouse_y;
    state.window_start = window.position();
    state.last_target = state.window_start;
    state.use_global_pointer =
        CanUseGlobalPointerPosition() &&
        state.ReadGlobalPointer(&state.pointer_start_x, &state.pointer_start_y);
    if (state.use_global_pointer) {
#if defined(__APPLE__)
      // Cocoa reports global pointer positions in logical screen points,
      // while Slint/winit accepts physical window positions.
      state.global_to_physical_scale = window.scale_factor();
#else
      state.global_to_physical_scale = 1.0f;
#endif
    }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    if (state.use_global_pointer && state.x11_display) {
      // Moving the window can leave consecutive pointer events at identical
      // local coordinates, so Slint need not emit another TouchArea::moved.
      // Follow the global pointer throughout the drag, including those moves.
      state.pointer_timer.start(
          slint::TimerMode::Repeated, std::chrono::milliseconds(16),
          [weak = slint::ComponentWeakHandle(component), &state] {
            if (auto window = weak.lock()) {
              DragWindow(*window, 2, 0, 0, state);
            } else {
              state.active = false;
              state.pointer_timer.stop();
            }
          });
    }
#endif
    return;
  }
  if (phase == 0) {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    state.pointer_timer.stop();
    if (state.use_global_pointer && state.x11_display) {
      DragWindow(component, 2, mouse_x, mouse_y, state);
    }
#endif
    state.active = false;
    return;
  }
  if (!state.active || phase != 2) {
    return;
  }

  auto& window = component->window();
  if (state.use_global_pointer) {
    float pointer_x = 0;
    float pointer_y = 0;
    if (!state.ReadGlobalPointer(&pointer_x, &pointer_y)) {
      return;
    }
    const int delta_x = static_cast<int>(std::lround(
        (pointer_x - state.pointer_start_x) * state.global_to_physical_scale));
    const int delta_y = static_cast<int>(std::lround(
        (pointer_y - state.pointer_start_y) * state.global_to_physical_scale));
    const slint::PhysicalPosition target(slint::Point<int32_t>{
        state.window_start.x + delta_x, state.window_start.y + delta_y});
    if (target.x != state.last_target.x || target.y != state.last_target.y) {
      window.set_position(target);
      state.last_target = target;
    }
    return;
  }

  // Retain the previous behavior for backends without global pointer access.
  const float scale = window.scale_factor();
  const auto position = window.position();
  const int delta_x =
      static_cast<int>(std::lround((mouse_x - state.last_local_x) * scale));
  const int delta_y =
      static_cast<int>(std::lround((mouse_y - state.last_local_y) * scale));
  if (delta_x != 0 || delta_y != 0) {
    window.set_position(slint::PhysicalPosition(
        slint::Point<int32_t>{position.x + delta_x, position.y + delta_y}));
  }
  state.last_local_x = mouse_x;
  state.last_local_y = mouse_y;
}

}  // namespace

struct GuiApplication::StreamView {
  explicit StreamView(std::shared_ptr<RemoteSession> props)
      : session(std::move(props)), renderer(CreateVideoRenderer()),
        presenter(renderer, session->remote_id_) {}

  std::shared_ptr<RemoteSession> session;
  std::shared_ptr<VideoRenderer> renderer;
  SlintVideoPresenter presenter;
  std::shared_ptr<slint::VectorModel<slint::SharedString>> display_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  std::shared_ptr<slint::VectorModel<slint::SharedString>> display_tab_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  std::shared_ptr<slint::VectorModel<slint::SharedString>> resolution_model =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  DisplayResolutionInfo resolution_choices;
  struct DisplayWindow {
    slint::ComponentHandle<ui::DisplayWindow> window = ui::DisplayWindow::create();
    std::shared_ptr<gui_detail::DisplayWindowFrame> frame;
  };
  std::map<int, DisplayWindow> display_windows;
  std::vector<int> tab_displays;  // Visible tab index to negotiated display slot.
  std::vector<int> subscribed_displays;
  std::chrono::steady_clock::time_point retry_display_subscription{};

  struct CursorTexture {
    std::weak_ptr<const CapturedCursorImage> pixels;
    slint::Image image;
  };
  CursorImageCache<CursorTexture> cursor_textures;
  std::weak_ptr<const CapturedCursorImage> stream_cursor_pixels;
  std::shared_ptr<const CapturedCursorImage> native_cursor_bitmap;
  uint64_t native_cursor_image_id = 0;
  void* native_cursor_window = nullptr;
  std::optional<int> confirmed_frame_rate;
  std::shared_ptr<slint::VectorModel<ui::NetworkStatsRow>> stats_model =
      std::make_shared<slint::VectorModel<ui::NetworkStatsRow>>();
  std::shared_ptr<slint::VectorModel<ui::ChatEntry>> chat_model =
      std::make_shared<slint::VectorModel<ui::ChatEntry>>();
  bool chat_model_bound = false;
  uint64_t chat_revision = 0;
  int applied_dark_mode = -1;
  float last_chat_sidebar_inset = -1.0f;
  uint64_t local_cam_seq = 0;
  uint64_t remote_cam_seq = 0;
  bool printer_queried = false;
  bool authenticated_technician = false;
  std::chrono::steady_clock::time_point session_connected_since{};
  std::chrono::steady_clock::time_point guest_connected_since{};
  bool guest_limit_triggered = false;
  bool win_auto_unlock_dispatched = false;
  WindowDragState drag;
  RelativeMouseMotion game_motion;
  enum class SensitivityCapture { Ready, Active, Unavailable, Handoff, HandoffInside, WarpedEdge };
  SensitivityCapture sensitivity_capture = SensitivityCapture::Ready;
  std::optional<VideoEdge> sensitivity_exit_edge;
  PointerMotion sensitivity_motion;
  std::string endpoint;
  unsigned endpoint_window_number = 1;
  ConfigCenter::StreamWindowSize normal_size{1280, 720};
  int position_attempts = 2;
#if defined(_WIN32)
  WindowsStreamFullscreen windows_fullscreen;
#endif
#if defined(__APPLE__)
  int chrome_attempts = 30;
  std::vector<slint::SharedString> titlebar_labels;
  std::vector<slint::SharedString> titlebar_full_names;
  slint::SharedString titlebar_open_label;
  slint::SharedString titlebar_open_help;
  bool titlebar_can_open = false;
  int titlebar_selection = -1;
#endif
  std::future<std::shared_ptr<unlock::SavedPassword>> unlock_lookup;
  std::string lookup_nonce;
  std::future<bool> unlock_saved;
  bool was_visible = false;
  slint::ComponentHandle<ui::StreamWindow> window = ui::StreamWindow::create();

  bool Visible() const {
    return window->window().is_visible() && !window->window().is_minimized();
  }

  bool Fullscreen() const {
#if defined(__APPLE__)
    return IsStreamWindowFullscreen(window->window().appkit_view());
#else
    return window->window().is_fullscreen();
#endif
  }

  static std::pair<bool, bool> ApplyMacWindowState(const ui::StreamWindow& stream) {
    const auto& native = stream.window();
#if defined(__APPLE__)
    const bool fullscreen = IsStreamWindowFullscreen(native.appkit_view());
    const bool maximized = !fullscreen && native.is_maximized();
    stream.set_immersive_fullscreen(fullscreen && IsMacStreamImmersiveFullscreen(native.appkit_view()));
#else
    const bool fullscreen = native.is_fullscreen();
    const bool maximized = native.is_maximized();
#endif
    stream.set_fullscreen_enabled(fullscreen);
    stream.set_window_maximized(maximized);
    return {fullscreen, maximized};
  }

  void ObserveWindowState() {
    const auto& native = window->window();
#if defined(__APPLE__)
    if (IsStreamWindowFullscreenTransitioning(native.appkit_view())) return;
    const auto [fullscreen, maximized] = ApplyMacWindowState(*window);
#else
    const bool fullscreen = Fullscreen();
    const bool maximized = native.is_maximized();
#endif
#if defined(_WIN32)
    if (window->get_windows_titlebar() && native.win32_hwnd() &&
        !ConfigureWindowsStreamTitlebar(window))
      window->set_windows_titlebar(false);
    window->set_fullscreen_top_padding(
        windows_fullscreen.Update(native.win32_hwnd(), fullscreen));
#endif
#if !defined(__APPLE__)
    window->set_fullscreen_enabled(fullscreen);
    window->set_window_maximized(maximized);
#endif
    if (position_attempts > 0 || !Visible() || fullscreen || maximized) return;
    const auto size = native.size();
    const float scale = native.scale_factor();
    if (!(scale > 0)) return;
    // Save logical client dimensions so moving between displays with different
    // backing scales does not change the apparent size on the next connection.
    const int width = std::lround(size.width / scale);
    const int height = std::lround(size.height / scale);
    if (width >= 640 && height >= 360) normal_size = {width, height};
  }

  void SaveSize(ConfigCenter& config) {
    if (position_attempts > 0) return;  // The window closed before its first show.
    ObserveWindowState();
    if (config.SetStreamWindowSize(session->device_preference_key_, normal_size) != 0)
      LOG_WARN("Could not save control window size");
  }

  void UpdateNativeCursorWindow() {
    if constexpr (!kHasNativeStreamCursor) return;
    void* handle = nullptr;
    if (Visible()) {
#if defined(__APPLE__)
      handle = window->window().appkit_view();
#elif defined(_WIN32)
      handle = window->window().win32_hwnd();
#endif
    }
    if (native_cursor_window != handle) {
      DetachNativeCursor();
      native_cursor_window = handle;
    }
  }

  void SyncNativeCursor() {
    if (!native_cursor_window) return;
    NativeCursorSpec spec;
    if (window->get_native_cursor_wants_transparent()) {
      spec.mode = NativeCursorMode::Transparent;
    } else if (window->get_native_cursor_wants_bitmap() && native_cursor_bitmap) {
      spec.mode = NativeCursorMode::Bitmap;
      spec.image_id = native_cursor_image_id;
      spec.bitmap = native_cursor_bitmap.get();
      spec.scale = window->get_remote_cursor_bitmap_scale();
    }
    if (spec.mode != NativeCursorMode::System) {
      const auto bounds = window->get_remote_cursor_frame();
      spec.bounds = {bounds.x, bounds.y, bounds.width, bounds.height};
    }
    const auto mode = ApplyNativeStreamCursor(native_cursor_window, spec);
    window->set_native_cursor_active(mode == NativeCursorMode::Bitmap);
    window->set_native_cursor_transparent(mode == NativeCursorMode::Transparent);
  }

  std::optional<VideoBounds> VideoFrame() const {
    if (!window->get_has_frame()) return std::nullopt;
    const auto frame = window->get_video_frame();
    if (!(frame.width > 0 && frame.height > 0)) return std::nullopt;
    return VideoBounds{frame.x, frame.y, frame.x + frame.width, frame.y + frame.height};
  }

  bool WaitingForSensitivityReentry() const {
    return sensitivity_capture == SensitivityCapture::Handoff ||
           sensitivity_capture == SensitivityCapture::HandoffInside ||
           sensitivity_capture == SensitivityCapture::WarpedEdge;
  }

  void DetachNativeCursor() {
    if (auto* handle = std::exchange(native_cursor_window, nullptr))
      ClearNativeStreamCursor(handle);
    window->set_native_cursor_active(false);
    window->set_native_cursor_transparent(false);
  }

  ~StreamView() {
#ifndef __OHOS__
    if (sensitivity_capture == SensitivityCapture::Active)
      window->window().set_relative_mouse_capture(false);
#endif
    for (auto& [_, display] : display_windows) display.window->hide();
    session->display_windows_.Reset();
    DetachNativeCursor();
    session->SetVideoRenderer(nullptr);
#if defined(__APPLE__)
    ReleaseMacStreamFullscreenPresentation(window->window().appkit_view());
#endif
    presenter.Detach();
    window->hide();
  }
};

struct GuiApplication::SlintUi {
#if _WIN32
  SessionEndObserver session_end;
#endif
  gallery::Workspace gallery;
  std::filesystem::path gallery_path;
  std::vector<std::string> gallery_ids;
  std::set<std::string> gallery_hidden_active_ids;
  struct GroupEditor {
    std::string id;
    std::shared_ptr<slint::VectorModel<ui::DeviceGroupOption>> options =
        std::make_shared<slint::VectorModel<ui::DeviceGroupOption>>();
  };
  GroupEditor group_editors[2];
  // Snapshot while the import picker is open; never includes credentials.
  std::shared_ptr<slint::VectorModel<ui::GalleryRecentDevice>> gallery_recent_model =
      std::make_shared<slint::VectorModel<ui::GalleryRecentDevice>>();
  std::string gallery_focus, gallery_auth_id, gallery_requested_auth,
      gallery_control_id;
  std::chrono::steady_clock::time_point gallery_synced{};
  std::chrono::steady_clock::time_point gallery_network_synced{};
  std::shared_ptr<slint::VectorModel<ui::GalleryNetworkDevice>> gallery_network_model =
      std::make_shared<slint::VectorModel<ui::GalleryNetworkDevice>>();
  std::shared_ptr<slint::VectorModel<ui::HostChatEntry>> host_chat_model =
      std::make_shared<slint::VectorModel<ui::HostChatEntry>>();
  std::shared_ptr<slint::VectorModel<ui::SupportChatEntry>> support_chat_model =
      std::make_shared<slint::VectorModel<ui::SupportChatEntry>>();
  std::optional<slint::ComponentHandle<ui::RemoteSupportChatWindow>> remote_chat;
  bool remote_chat_visible = false;
  bool host_chat_model_bound = false;
  int last_host_call_state = 0;
  int remote_chat_position_attempts = 0;
  uint64_t host_local_cam_seq = 0;
  uint64_t host_remote_cam_seq = 0;
  uint64_t host_chat_revision = 0;
  std::chrono::steady_clock::time_point last_theme_poll{};
  std::chrono::steady_clock::time_point last_printer_poll{};
  std::chrono::steady_clock::time_point last_random_password_rotation{};
  bool random_password_rotation_armed = false;
  bool prev_had_inbound_controller = false;
  bool current_dark_mode = false;
  bool theme_initialized = false;
  std::vector<std::string> call_mic_names;
  std::vector<std::string> call_speaker_names;
  std::vector<std::string> call_cam_names;
  std::vector<std::string> local_printer_names;
  SupportCallManager settings_cam_preview;
  uint64_t settings_preview_cam_seq = 0;
  std::string settings_preview_last_cam;
  std::unordered_map<std::string, bool> pending_auto_calls;
  std::atomic<bool> local_printer_installing{false};
  gallery::WindowState connection_window, gallery_window;
  gallery::FullscreenTransition gallery_transition;
  int restore_ticks[2] = {};
  float loaded_window_scale[2] = {};
  bool gallery_shown = false;
  std::optional<slint::PhysicalSize> observed_gallery_size;
  struct Preview {
    std::weak_ptr<RemoteSession> session;
    uint64_t sequence = 0;
    slint::Image image;
  };
  std::unordered_map<std::string, Preview> gallery_previews;
  struct PendingPreview {
    std::shared_ptr<RemoteSession> props;
    PreviewSubscription demand;
    bool needs_sync = false;
  };
  std::vector<PendingPreview> gallery_pending_previews;
  std::vector<gallery::PreviewBandwidthDemand> gallery_bandwidth_demands;
  gallery::PreviewBandwidthAllocator gallery_bandwidth_allocator;
  struct BatchOperation {
    std::string id, action, file;
    // Only explicit add-device requests carry credentials; never persisted.
    std::optional<std::string> password;
    bool remember_password = false;
    enum class State { Queued, Running, AwaitingPassword, Finished };
    State state = State::Queued;
    uint32_t file_id = 0;
    std::weak_ptr<RemoteSession> session;
    std::chrono::steady_clock::time_point started{};
  };
  // Transient concurrency control only; completed operations are discarded.
  std::vector<BatchOperation> batch_operations;
  std::string saved_window_signature;
  std::chrono::steady_clock::time_point window_saved{};
  std::shared_ptr<slint::VectorModel<ui::GalleryTile>> gallery_model =
      std::make_shared<slint::VectorModel<ui::GalleryTile>>();
  std::shared_ptr<slint::VectorModel<ui::GalleryActionDevice>> gallery_selected_model =
      std::make_shared<slint::VectorModel<ui::GalleryActionDevice>>();
  int input_display = -1;  // Detached window owning input, or -1 for the main view.
  int pointer_display = -1;  // Target of the last sent position, also used for forced button-up.
  int PointerDisplay(const RemoteSession& session) const {
    if (!session.display_input_supported_) return -1;
    if (input_display >= 0 || !gallery_control_id.empty() ||
        !session.display_windows_.RoutesByDisplay())
      return input_display;
    const int selected = session.selected_display_.load();
    return selected < kMaxResolutionDisplays ? selected : -1;
  }
  float pointer_x = 0, pointer_y = 0;
  std::set<int> pressed_mouse_buttons;
  PointerMotion pointer_motion;
  uint64_t announcement_version = UINT64_MAX;
  std::string announcement_selected_id, announcement_selected_revision;
  // Share the window shell and dialogs, but keep each component's UI state and
  // native window independent. Only the wall instance ever uses gallery mode.
  slint::ComponentHandle<ui::MainWindow> main = ui::MainWindow::create();
  slint::ComponentHandle<ui::MainWindow> wall = ui::MainWindow::create();
  std::shared_ptr<std::atomic<bool>> account_alive =
      std::make_shared<std::atomic<bool>>(true);
  bool ab_callbacks_bound = false;
  std::optional<account::SavedSession> account_session;
  int guest_session_limit_seconds = 60;
  bool exit_lock_pending_uninstall = false;
  std::string mascot_gif_path;
  int64_t mascot_gif_mtime = 0;
  std::vector<slint::Image> mascot_gif_frames;
  std::vector<int> mascot_gif_delays_ms;
  size_t mascot_gif_idx = 0;
  std::chrono::steady_clock::time_point mascot_gif_next_tick{};
  std::chrono::steady_clock::time_point last_branding_poll{};
  std::atomic<bool> branding_poll_in_flight{false};
  std::chrono::steady_clock::time_point last_telemetry_poll{};
  std::atomic<bool> telemetry_in_flight{false};
  std::chrono::steady_clock::time_point last_ab_auto_poll{};
  std::atomic<bool> standalone_call_active{false};
  std::atomic<uint64_t> standalone_call_gen{0};
  std::string standalone_call_room;
  std::string standalone_call_peer_id;
struct StandaloneRtcCall {
  std::atomic<bool> alive{true};
  std::atomic<bool> connected{false};
  std::atomic<bool> end_notified{false};
  bool is_host = false;
  std::string local_user_id;
  std::string join_target;
  std::string room;
  std::string my_id;
  std::string server_host;
  int server_port = 9099;
  bool with_video = true;
  MiniRtcParams rtc_params{};
  MiniRtcPeerPtr* peer = nullptr;
  std::mutex peer_mu;
  SupportCallManager* call_mgr = nullptr;
  std::function<void()> on_connected;
  std::function<void()> on_remote_end;

  static void OnSignalStatus(MiniRtcSignalStatus status, const char*, size_t, void* ud) {
    auto* self = static_cast<StandaloneRtcCall*>(ud);
    if (!self || !self->alive.load()) return;
    if (status == MiniRtcSignalStatus::MiniRtcSignalConnected) {
      if (self->is_host) {
        const std::string host = self->server_host;
        const int port = self->server_port;
        const std::string room = self->room;
        const std::string my_id = self->my_id;
        const std::string tid = self->local_user_id;
        const bool vid = self->with_video;
        std::thread([host, port, room, my_id, tid, vid] {
          account::PostCallRoomSignal(host, port, room, my_id, "rtc_ready",
                                      {{"tid", tid}, {"video", vid}});
        }).detach();
      } else {
        std::lock_guard lk(self->peer_mu);
        if (self->peer && !self->join_target.empty()) {
          MiniRtcJoinConnection(self->peer, self->join_target.c_str());
        }
      }
    }
  }

  static void OnConnectionStatus(MiniRtcConnectionStatus status, const char*, size_t, void* ud) {
    auto* self = static_cast<StandaloneRtcCall*>(ud);
    if (!self || !self->alive.load()) return;
    if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      self->connected.store(true);
      if (self->on_connected) self->on_connected();
    } else if (status == MiniRtcConnectionStatus::MiniRtcConnectionClosed ||
               status == MiniRtcConnectionStatus::MiniRtcConnectionFailed ||
               status == MiniRtcConnectionStatus::MiniRtcConnectionDisconnected) {
      if (self->connected.exchange(false) && !self->end_notified.exchange(true)) {
        if (self->on_remote_end) self->on_remote_end();
      }
    }
  }

  static void OnReceiveAudio(const char* data, size_t size, const char*, size_t,
                             const char*, size_t, void* ud) {
    auto* self = static_cast<StandaloneRtcCall*>(ud);
    if (!self || !self->alive.load() || !self->call_mgr || !data || size < 2) return;
    self->call_mgr->OnRemotePcmAudio(reinterpret_cast<const int16_t*>(data),
                                     size / sizeof(int16_t));
  }

  static void OnReceiveVideo(const MiniRtcVideoFrame* frame, const char*, size_t,
                             const char*, size_t, void* ud) {
    auto* self = static_cast<StandaloneRtcCall*>(ud);
    if (!self || !self->alive.load() || !self->call_mgr || !frame || !frame->data || frame->size == 0)
      return;
    self->call_mgr->OnRemoteNv12Video(reinterpret_cast<const uint8_t*>(frame->data),
                                      frame->size, static_cast<int>(frame->width),
                                      static_cast<int>(frame->height));
  }

  static void OnReceiveData(const char* data, size_t size, const char*, size_t,
                            const char*, size_t, void* ud) {
    auto* self = static_cast<StandaloneRtcCall*>(ud);
    if (!self || !self->alive.load() || !data || size == 0) return;
    std::string msg(data, size);
    if (msg.find("\"end\"") != std::string::npos && !self->end_notified.exchange(true)) {
      if (self->on_remote_end) self->on_remote_end();
    }
  }
};

void StopStandaloneRtcCallAsync(std::shared_ptr<StandaloneRtcCall>& slot, bool notify_peer) {
  auto ctx = std::move(slot);
  slot.reset();
  if (!ctx) return;
  ctx->alive.store(false);
  if (notify_peer && ctx->connected.load()) {
    std::lock_guard lk(ctx->peer_mu);
    if (ctx->peer) {
      const char* end_json = "{\"action\":\"end\"}";
      MiniRtcSendReliableDataFrame(ctx->peer, end_json, std::strlen(end_json), "call_ctrl");
    }
  }
  ctx->connected.store(false);
  std::thread([ctx = std::move(ctx)] {
    MiniRtcPeerPtr* p = nullptr;
    {
      std::lock_guard lk(ctx->peer_mu);
      p = ctx->peer;
      ctx->peer = nullptr;
    }
    if (p) {
      if (!ctx->join_target.empty()) {
        MiniRtcLeaveConnection(p, ctx->join_target.c_str());
      }
      MiniRtcDestroyPeer(&p);
    }
  }).detach();
}

  std::mutex standalone_call_send_mu;
  std::deque<nlohmann::json> standalone_call_audio_q;
  std::atomic<bool> standalone_call_audio_sender_running{false};
  std::mutex standalone_call_video_mu;
  std::optional<nlohmann::json> standalone_call_latest_video;
  std::atomic<bool> standalone_call_video_sender_running{false};
  std::shared_ptr<StandaloneRtcCall> standalone_rtc_call;
  std::vector<account::FolderInfo> account_folders;
  std::vector<account::UserInfo> account_technicians;
  std::shared_ptr<slint::VectorModel<ui::AddressBookFolder>> ab_owned_model =
      std::make_shared<slint::VectorModel<ui::AddressBookFolder>>();
  std::shared_ptr<slint::VectorModel<ui::AddressBookFolder>> ab_shared_model =
      std::make_shared<slint::VectorModel<ui::AddressBookFolder>>();
  std::shared_ptr<slint::VectorModel<ui::AddressBookDevice>> ab_devices_model =
      std::make_shared<slint::VectorModel<ui::AddressBookDevice>>();
  std::shared_ptr<slint::VectorModel<ui::AddressBookShare>> ab_shares_model =
      std::make_shared<slint::VectorModel<ui::AddressBookShare>>();
  std::shared_ptr<slint::VectorModel<ui::AddressBookTechnician>> ab_techs_model =
      std::make_shared<slint::VectorModel<ui::AddressBookTechnician>>();
  std::shared_ptr<slint::VectorModel<slint::SharedString>> ab_edit_folder_names =
      std::make_shared<slint::VectorModel<slint::SharedString>>();
  std::shared_ptr<slint::VectorModel<int>> ab_edit_folder_ids =
      std::make_shared<slint::VectorModel<int>>();
  std::shared_ptr<slint::VectorModel<ui::AbScriptRow>> ab_scripts_model =
      std::make_shared<slint::VectorModel<ui::AbScriptRow>>();
  std::vector<ui::AbScriptRow> ab_all_diag_rows;
  std::shared_ptr<slint::VectorModel<ui::AbDiagActivityRow>> ab_diag_activities_model =
      std::make_shared<slint::VectorModel<ui::AbDiagActivityRow>>();
  std::vector<ui::AbDiagActivityRow> ab_diag_activities;
  std::shared_ptr<slint::VectorModel<ui::AbDiagVisualRow>> ab_diag_visual_model =
      std::make_shared<slint::VectorModel<ui::AbDiagVisualRow>>();
  std::shared_ptr<slint::VectorModel<ui::AbRemoteFileRow>> ab_files_model =
      std::make_shared<slint::VectorModel<ui::AbRemoteFileRow>>();
  std::string ab_files_device_id;
  std::string ab_files_current_path;
  std::set<int64_t> ab_collapsed_folders;
  std::map<std::string, bool> ab_prev_online_map;
  bool ab_prefs_synced = false;
  bool prefs_poll_in_flight = false;
  std::chrono::steady_clock::time_point last_prefs_poll{};
  std::chrono::steady_clock::time_point local_prefs_saved_at{};
  std::string last_synced_prefs_sig;
  std::string last_synced_priv_img_sig;
  std::string ab_files_parent_path;
  std::map<std::string, std::string> ab_files_shortcuts;
  int64_t ab_selected_folder_id = 0;
  bool ab_show_offline = false;
  std::string ab_search_query;
  int64_t ab_share_folder_id = 0;
  auto& Window(bool gallery) { return gallery ? wall : main; }
  std::shared_ptr<slint::VectorModel<ui::ReleaseNoteBlock>>
      release_note_blocks_model =
          std::make_shared<slint::VectorModel<ui::ReleaseNoteBlock>>();
  std::map<std::string, StreamView> streams;
  bool releasing_input = false;
  bool gallery_previous_mouse_control = false;
  std::shared_ptr<slint::VectorModel<ui::RecentConnection>> recent_model =
      std::make_shared<slint::VectorModel<ui::RecentConnection>>();
  struct TransferNotification {
    std::chrono::steady_clock::time_point completed_at{};
    RemoteSession::FileTransferInfo info;
    transfer_notification::Presentation presentation;
  };
  std::map<uint32_t, TransferNotification> transfer_notifications;
  std::optional<slint::ComponentHandle<ui::FileTransferNotification>> transfer_window;
  std::optional<slint::ComponentHandle<ui::AccessRequestPopupWindow>> access_request_popup;
  std::optional<slint::ComponentHandle<ui::MaintenanceProgressWindow>> maintenance_progress_popup;
  std::atomic<uint64_t> maint_popup_gen{0};
  std::vector<uint32_t> visible_transfer_ids;
  std::string transfer_details_peer;
  std::chrono::steady_clock::time_point next_transfer_sync{};
  std::optional<slint::ComponentHandle<ui::ClipboardFileNotification>> clipboard_notification;
  uint64_t clipboard_notification_id = 0;
  SDL_DisplayID clipboard_notification_display = 0;
  std::map<std::string, std::unique_ptr<FileBrowserWindow>> file_browsers;
  SDL_DisplayID transfer_display = 0;
  std::shared_ptr<slint::VectorModel<ui::ControllerEntry>> controller_model =
      std::make_shared<slint::VectorModel<ui::ControllerEntry>>();
  std::vector<std::string> controller_ids;
  std::string trusted_device_signature;
  std::shared_ptr<slint::VectorModel<ui::TrustedDeviceEntry>> trusted_device_model =
      std::make_shared<slint::VectorModel<ui::TrustedDeviceEntry>>();
  std::shared_ptr<slint::VectorModel<ui::TrustedDeviceEntry>> trust_candidate_model =
      std::make_shared<slint::VectorModel<ui::TrustedDeviceEntry>>();
  std::string connection_dialog_remote_id;
  bool connection_password_initialized = false;
  bool connection_dialog_gallery = false;
  std::string access_request_sent_target;
  std::string access_request_id;
  int access_request_state = 0;  // 0 = none, 1 = waiting, 2 = rejected
  uint64_t access_request_seq = 0;
  struct AutoReconnectEntry {
    std::string password;
    bool remember = false;
    int attempts_left = 40;
    int attempts_made = 0;
    std::chrono::steady_clock::time_point next_attempt{};
    std::chrono::steady_clock::time_point attempt_started_at{};
    std::chrono::steady_clock::time_point original_connected_since{};
    bool saved_authenticated_technician = false;
    bool has_saved_size = false;
    int saved_width = 0;
    int saved_height = 0;
    bool handoff_ready = false;
  };
  std::unordered_map<std::string, AutoReconnectEntry> auto_reconnects;
  bool portable_service_dialog_initialized = false;
  std::string recent_model_signature;
  gallery::PreviewResolutionDebouncer recent_preview_resolution;
  gallery::PreviewResolution recent_preview_size;
  std::unordered_map<std::string, slint::Image> recent_preview_images;
  std::optional<std::string> recent_group_filter;
  std::vector<std::string> recent_filter_groups;
  slint::Timer timer;
  std::shared_ptr<void> file_dialog_lifetime = std::make_shared<int>(0);
  bool file_dialog_open = false;
#if _WIN32
  struct ReceiveFolderDialog {
    bool gallery;
    std::stop_source stop;
    std::future<std::string> result;
  };
  std::optional<ReceiveFolderDialog> receive_folder_dialog;
#endif
  std::future<feedback::ExportResult> diagnostic_export;
  std::string diagnostic_saved_path;
  WindowDragState main_drag, gallery_drag;
  int main_native_titlebar_attempts = 30;
  int gallery_native_titlebar_attempts = 0;
  int localized_language = -1;
  LoginLaunchTrayPolicy login_launch_tray;
  slint::Timer video_timer;
#if defined(__APPLE__)
  bool keychain_preparation_started = false;
  std::future<bool> keychain_preparation;
  MacVideoFrameScheduler video_scheduler;
#endif
#ifndef __OHOS__
  std::unique_ptr<platform::InstanceActivationReceiver> activation_receiver;
#endif
#if _WIN32
  std::unique_ptr<WinTray> tray;
  WindowFullscreenShortcut window_shortcut;
#elif defined(__APPLE__)
  std::unique_ptr<MacTray> tray;
#elif defined(__OHOS__)
  std::unique_ptr<HarmonyTray> tray;
#elif (defined(__linux__) && !defined(__OHOS__))
  std::unique_ptr<LinuxTray> tray;
  Display* x11_focus_display = nullptr;
  int main_activation_attempts = 0;
  std::string main_activation_token;
  std::chrono::steady_clock::time_point last_x11_activation_poll{};
#endif

  ~SlintUi() {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
    if (x11_focus_display) {
      XCloseDisplay(x11_focus_display);
    }
#endif
  }
};

GuiApplication::GuiApplication(std::unique_ptr<ConfigCenter> config) {
  config_center_ = std::move(config);
}
GuiApplication::~GuiApplication() {
  if (ui_) {
    ui_->settings_cam_preview.Stop();
  }
#ifdef _WIN32
  if (host_input_currently_blocked_.exchange(false)) {
    BlockInput(FALSE);
  }
#endif
  if (!cache_path_.empty()) {
    wallpaper_.SetHidden(false, std::filesystem::path(cache_path_));
  }
#if defined(__linux__) && !defined(__OHOS__)
  crossdesk_set_wayland_keyboard_observer(nullptr, nullptr);
#endif
}

int GuiApplication::Run(bool login_launch) {
#ifndef __OHOS__
  // Publish the GUI endpoint before configuration/media initialization, so a
  // second launch can queue activation even while this window is starting.
  auto activation_receiver =
      std::make_unique<platform::InstanceActivationReceiver>();
  std::string activation_error;
  activation_receiver->Start(activation_error);
#endif
  path_manager_ = std::make_unique<PathManager>("CrossDesk");
  if (!path_manager_) {
    return -1;
  }
  exec_log_path_ = path_manager_->GetLogPath().string();
  dll_log_path_ = exec_log_path_;
  InitializeLogger();
#ifndef __OHOS__
  if (!activation_error.empty()) LOG_WARN("{}", activation_error);
#endif
  cache_path_ = path_manager_->GetCachePath().string();
  wallpaper_.RecoverIfNeeded(path_manager_->GetCachePath());
  announcements_.SetStorageDirectory(path_manager_->GetCachePath() /
                                     "announcement_reads");
  if (!config_center_)
    config_center_ = std::make_unique<ConfigCenter>(cache_path_ + "/config.ini");
#if defined(__linux__) && !defined(__OHOS__)
  if (config_center_->IsIpDirectOnly() &&
      (HeadlessConsole::Instance().active() || std::getenv("CROSSDESK_HEADLESS_ACTIVE"))) {
    auto& console = HeadlessConsole::Instance();
    console.SetLanguage(static_cast<int>(config_center_->GetLanguage()));
    const auto message = console.Text("console_ip_only_unsupported");
    console.Notify(message);
    LOG_ERROR("{}", message);
    return -1;
  }
#endif
#ifdef _WIN32
  if (SupportsServiceAutostart() && SharedHostIdentity::Configured()) {
    // User-session features attach after unlock; the persistent host keeps
    // its transport, capture and input across this transition.
    if (IsUnattendedEnabled() && !IsCurrentSessionUserDesktopActive()) {
      LOG_INFO("Waiting for the unlocked user desktop before attaching GUI features");
      do {
        Sleep(250);
      } while (IsUnattendedEnabled() && !IsCurrentSessionUserDesktopActive());
    }
    std::string identity_error;
    if (!AttachExistingGuiIdentity(!login_launch, identity_error)) {
      // Startup has already retried transient I/O. A new process would reset
      // the retry budget and hide a persistent failure.
      platform::WindowsRuntimeDaemon::Instance().Shutdown(false);
      if (!login_launch) {
        std::wstring text =
            L"CrossDesk could not attach to the shared machine identity.\n\n";
        if (!identity_error.empty()) {
          const int needed = MultiByteToWideChar(
              CP_UTF8, 0, identity_error.data(),
              static_cast<int>(identity_error.size()), nullptr, 0);
          if (needed > 0) {
            std::wstring wide_error(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, identity_error.data(),
                                static_cast<int>(identity_error.size()),
                                wide_error.data(), needed);
            text += L"Reason: " + wide_error + L"\n\n";
          }
        }
        text += L"Correct the reported problem, then open CrossDesk again.";
        MessageBoxW(nullptr, text.c_str(), L"CrossDesk",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
      }
      return -1;
    }
  }
#endif
  InitializeTrustedDevices(path_manager_->GetConfigPath() / "trusted-devices");
#ifdef __APPLE__
  StartMacPermissionMigration(false);
#endif

  LOG_INFO("CrossDesk version: {} (Slint UI)", CROSSDESK_VERSION);

  strncpy(signal_server_ip_self_, config_center_->GetSignalServerHost().c_str(),
          sizeof(signal_server_ip_self_) - 1);
  const int signal_port = config_center_->GetSignalServerPort();
  if (signal_port > 0 && signal_port <= 65535) {
    std::snprintf(signal_server_port_self_, sizeof(signal_server_port_self_),
                  "%d", signal_port);
  }

#if defined(__linux__) && !defined(__OHOS__)
  try {
    if (!InitializeSettings()) return -1;
  } catch (const std::system_error&) {
    // Credential I/O errors are logged by SettingsManager. Exit cleanly rather
    // than initializing a new identity or crashing with an uncaught exception.
    return -1;
  }
#else
  if (!InitializeSettings()) return -1;
#endif
#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (config_center_ && !config_center_->IsAutostartBootstrapApplied()) {
    config_center_->SetAutostart(true);
    config_center_->SetAutostartBootstrapApplied(true);
    enable_autostart_ = config_center_->IsEnableAutostart();
  }
#endif
#ifdef _WIN32
  // Older credential caches and trust stores are available after settings initialization.
  std::string autostart_migration_error;
  MigrateServiceAutostart(true, autostart_migration_error);
  if (!unattended_host_ && config_center_ && !config_center_->IsAutostartBootstrapApplied()) {
    std::string bootstrap_error;
    if (SupportsServiceAutostart()) {
      SetGuiAutostart(true, bootstrap_error);
    } else {
      if (config_center_->SetAutostart(true) != 0) {
        // Fallback for non-service / portable Windows builds: register HKCU Run entry
        wchar_t exe_path[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
          HKEY key = nullptr;
          if (RegOpenKeyExW(HKEY_CURRENT_USER,
                            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                            0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
            std::wstring val = L"\"";
            val += exe_path;
            val += L"\"";
            RegSetValueExW(key, L"TorobyteRemote", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(key);
          }
        }
      }
    }
    config_center_->SetAutostartBootstrapApplied(true);
    enable_autostart_ = config_center_->IsEnableAutostart();
  }
  // Upgrade an already-enabled standalone host before the GUI opens its peer.
  // Until an identity is attached the GUI can still run on its own identity,
  // e.g. before its first connection has obtained a device ID.
  if (SupportsServiceAutostart() && IsUnattendedEnabled() && !shared_identity_) {
    std::string error;
    if (!SetGuiAutostart(true, error)) {
      LOG_WARN("Could not upgrade the unattended host: {}", error);
      // A pre-existing, armed machine identity still owns the network peer.
      if (IsUnattendedEnabled() && SharedHostIdentity::Configured()) return -1;
    }
  }
#endif
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().BindSettings(
      config_center_.get(), [this] {
        std::lock_guard<std::mutex> lock(password_change_mutex_);
        return HasActiveSession() || password_change_pending_ || credential_recovery_in_progress_;
      }, [this](SettingEffect effect) {
        ApplySettingsFromConfig(effect == SettingEffect::reconnect);
      });
#endif
#ifdef __APPLE__
  if (login_launch) SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
#endif
  if (!InitializeSDL()) {
    return -1;
  }
#if _WIN32
  const auto backend = ConfigureWindowsSlintBackend(config_center_->GetSlintBackend());
  if (!backend.success) {
    LOG_ERROR("{}", backend.diagnostic);
    SDL_Quit();
    return -1;
  }
  LOG_INFO("Slint backend: {}; {}", backend.backend, backend.diagnostic);
#endif
  InitializeModules();
  update_checker_ = std::make_unique<UpdateChecker>(
      CROSSDESK_VERSION,
      []() -> UpdateCheckResult {
        return CheckUpdate();
      });
#if CROSSDESK_HAS_UPDATER
  updater_ = std::make_unique<updater::Controller>(path_manager_->GetCachePath());
#endif
  InitializeUi();
#ifdef _WIN32
  if (!autostart_migration_error.empty()) {
    const auto& reason = localization::Literal(autostart_migration_error, localization_language_index_);
    const auto& retry = localization::Literal("Startup settings will be retried on the next launch",
                                              localization_language_index_);
    ui_->main->set_autostart_warning(UiText(
        (reason.empty() ? autostart_migration_error : reason) + " " + retry));
  }
#endif
  InitializeLan();
#ifndef __OHOS__
  ui_->activation_receiver = std::move(activation_receiver);
#endif
  // Configure the initial geometry before the native window becomes visible.
  // Subsequent ticks only acknowledge that placement and its resolved DPI.
  RestoreWindowGeometry(true);

  // The native tray icon is managed outside Slint, so Slint cannot count it
  // when deciding whether the last hidden window should stop the event loop.
  // Keep the loop alive until the tray's explicit Exit action requests quit.
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  const bool tray_supported = ui_->tray != nullptr;
#else
  const bool tray_supported = false;
#endif
  const bool minimized_to_tray =
      login_launch && tray_supported && MinimizeMainWindowToTray();
  if (ui_->login_launch_tray.Begin(login_launch, tray_supported,
                                   minimized_to_tray,
                                   std::chrono::steady_clock::now()) ==
      LoginLaunchTrayPolicy::Action::kShowMainWindow) {
    PresentInitialMainWindow();
  }
  UpdateTickInterval();
  slint::run_event_loop(slint::EventLoopMode::RunUntilQuit);
  Cleanup();
  return 0;
}

void GuiApplication::InitializeLogger() { InitLogger(exec_log_path_); }

bool GuiApplication::InitializeSettings() {
  settings_.Load();
  if (!settings_.UpgradeHistory()) return false;
  settings_.SelectHistoryServer();
  settings_.ApplyPreviewPreference();
  ReloadRecentConnections();
  if (!remote_resolutions_.Load(
          std::filesystem::path(cache_path_) / "remote_display_resolutions.json"))
    LOG_WARN("Could not load remembered remote display resolutions");
  localization_language_index_ =
      localization::detail::ClampLanguageIndex(language_button_value_);
  localization_language_ =
      static_cast<ConfigCenter::LANGUAGE>(language_button_value_);
  SyncPrivacyScreenSettings();
  return true;
}

bool GuiApplication::InitializeSDL() {
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  ConfigureLinuxCudaGraphics();
  // Standard Wayland top-level windows cannot choose an absolute screen
  // position. Use the session's XWayland compatibility server for the GUI so
  // auxiliary windows such as the controlled-side status window can be
  // placed deterministically. Capture and input still detect the surrounding
  // Wayland session through XDG_SESSION_TYPE and continue to use the portal.
  const char* requested_video_driver = std::getenv("SDL_VIDEODRIVER");
  const bool video_driver_allows_x11 =
      requested_video_driver == nullptr || requested_video_driver[0] == '\0' ||
      std::strcmp(requested_video_driver, "x11") == 0;
  use_xwayland_gui_ = IsWaylandSession() &&
                      HasNonEmptyEnvironmentVariable("DISPLAY") &&
                      video_driver_allows_x11;
  if (use_xwayland_gui_) {
    setenv("SDL_VIDEODRIVER", "x11", 1);
    LOG_INFO(
        "Wayland session detected; using XWayland for positioned GUI "
        "windows while retaining Wayland portal capture and input");
  }
#endif
  // SDL disables the screensaver by default. A background remote desktop app
  // should leave automatic display sleep under the user's system settings.
#ifndef __OHOS__
  SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
#endif
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    LOG_ERROR("SDL initialization failed: {}", SDL_GetError());
    return false;
  }
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  const char* active_video_driver = SDL_GetCurrentVideoDriver();
  // X11 permits the manual move/position operations used by the frameless
  // main window. Keep native Wayland decorations as a compatibility fallback.
  use_x11_custom_titlebar_ =
      active_video_driver != nullptr &&
      std::strcmp(active_video_driver, "x11") == 0;
#endif

  if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(0)) {
    screen_width_ = mode->w;
    screen_height_ = mode->h;
  }
  clipboard_.Initialize(config_center_->IsClipboardSyncEnabled());
  return true;
}

void GuiApplication::InitializeModules() {
  if (modules_inited_) {
    return;
  }
  devices_.Initialize();
  CreateConnectionPeer();
  modules_inited_ = true;
}

void GuiApplication::InitializeUi() {
#if defined(__linux__) && !defined(__OHOS__)
  crossdesk_set_wayland_keyboard_observer(
      [](void* context, uint64_t surface, uint32_t seat, WaylandKeyEvent kind,
         uint32_t value, uint64_t order) {
        static_cast<KeyboardController*>(context)->ObserveWaylandKey(
            surface, seat, kind, value, order);
      },
      &keyboard_);
#endif
#if defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  // The first component fixes the backend for the lifetime of this process.
  const char* requested_slint_backend = std::getenv("SLINT_BACKEND");
  if (requested_slint_backend && *requested_slint_backend) {
    LOG_INFO("Using requested Slint backend: {}", requested_slint_backend);
  } else {
    auto preference = config_center_->GetSlintBackend();
#ifdef __APPLE__
    // Prefer the bundled Skia (Metal) renderer on macOS.
    if (preference == SlintBackendPreference::automatic) preference = SlintBackendPreference::gpu;
#endif
    if (preference != SlintBackendPreference::automatic) {
      const char* backend = SlintBackendName(preference);
      if (setenv("SLINT_BACKEND", backend, 1) == 0) {
        LOG_INFO("Using Slint backend: {}", backend);
      } else {
        LOG_WARN("Unable to select Slint backend: {}", backend);
      }
    }
  }
#endif
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  // Detect the desktop session before temporarily hiding Wayland variables
  // for the XWayland GUI backend below.
  const bool is_wayland_session = IsWaylandSession();
  // Winit prefers Wayland whenever WAYLAND_DISPLAY/WAYLAND_SOCKET is present.
  // Hide them only while Slint selects its process-wide window backend, then
  // restore the environment before the rest of the application starts.
  std::optional<ScopedUnsetEnvironmentVariable> wayland_display_guard;
  std::optional<ScopedUnsetEnvironmentVariable> wayland_socket_guard;
  if (use_xwayland_gui_) {
    wayland_display_guard.emplace("WAYLAND_DISPLAY");
    wayland_socket_guard.emplace("WAYLAND_SOCKET");
  }
  // Match crossdesk.desktop even when the Debian launcher runs crossdesk-bin.
  // Set this before creating any windows so X11 and Wayland share the same id.
  slint::set_xdg_app_id("crossdesk");
#endif
  ui_ = std::make_unique<SlintUi>();
#if defined(__linux__) && !defined(__OHOS__)
  // Headless sessions already report the corrections in the log.
  if (!HeadlessConsole::Instance().active() && !std::getenv("CROSSDESK_HEADLESS_ACTIVE"))
#endif
  {
    std::string details;
    for (const auto& correction : config_center_->TakeInvalidStartingBitrates()) {
      if (!details.empty()) details += "\n";
      details += correction.key + " = ";
      if (!correction.entered.empty()) details += correction.entered + " → ";
      details += std::to_string(correction.fallback_bps) + " bps";
    }
    ui_->main->set_config_warning(UiText(details));
  }
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
    window->set_update_server_host(kUpdateServerHost);
  }
  ui_->main->set_lan_mode(config_center_->GetConnectionMode() ==
                          ConfigCenter::CONNECTION_MODE::DIRECT_IP);
#if _WIN32
  ui_->session_end.Start();
  ui_->window_shortcut.SetDeskHubCapsLockHandler(
      [this](HWND target, bool down, bool repeat) {
        if (!ui_ || exit_ || ui_->gallery_control_id.empty() ||
            ui_->gallery_transition.Active() || privacy_.Snapshot().input_blocked ||
            target != GetForegroundWindow() ||
            target != ui_->wall->window().win32_hwnd())
          return false;
        if (!repeat) keyboard_.SendKeyCommand(VK_CAPITAL, down);
        return true;
      });
  if (!ui_->window_shortcut.Start([this](HWND target) {
        if (!ui_ || exit_ || !target || target != GetForegroundWindow()) return false;
        for (auto& [_, view] : ui_->streams) {
          if (view.Visible() && target == view.window->window().win32_hwnd())
            return RequestWindowFullscreen(view);
        }
        return false;
      }, [this](const MSG& release) { devices_.ObserveWindowKeyRelease(release); })) {
    LOG_WARN("Could not install the window keyboard message hook");
  }
#endif
  // Never pop up the post-update release notes dialog automatically; silently record current version.
  const auto last_presented = config_center_->GetLastPresentedRelease();
  if (last_presented.empty() || IsNewerVersion(last_presented, CROSSDESK_VERSION)) {
    config_center_->SetLastPresentedRelease(CROSSDESK_VERSION);
  }
  ui_->main->set_release_welcome_pending(false);
  ui_->main->set_release_welcome_open(false);
#if defined(__APPLE__)
  SetMacStreamImmersiveFullscreen(config_center_->IsMacosImmersiveFullscreenEnabled());
  ui_->video_scheduler.Start([this](double queued_ms) {
    for (auto& [_, view] : ui_->streams)
      if (view.Visible() && view.session->frame_dirty_)
        view.session->video_latency_->RecordFrameWake(queued_ms);
    PresentPendingVideoFrame();
  });
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::make_shared<const std::function<void()>>(
          ui_->video_scheduler.Notifier()), std::memory_order_release);
#else
  // Wake the event loop as decoded frames arrive, including on high-rate
  // streams. The timer also handles redraws when no new frames arrive.
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::make_shared<const std::function<void()>>(
          [this] { RequestVideoPresent(); }), std::memory_order_release);
#endif
  // Keep the native Windows frame. On some OpenGL drivers winit's undecorated
  // window draws at the caption inset while mouse events use the client origin.
#if defined(__linux__) && !defined(__OHOS__)
  ui_->main->set_custom_titlebar(use_x11_custom_titlebar_);
  // Set this only at startup so dismissing the notice lasts until exit.
  ui_->main->set_wayland_notice_open(is_wayland_session);
#endif
  ui_->main->set_host_only_mode(IsHostOnlyRuntime());
  InitAccountSession();
  ui_->main->set_release_note_blocks(ui_->release_note_blocks_model);
  RegisterFontAwesome(ui_->main->window());
  ui_->main->set_recent_connections(ui_->recent_model);
  LoadHistoryWorkspace();
  ui_->wall->set_gallery_tiles(ui_->gallery_model);
  ui_->wall->set_gallery_selected_devices(ui_->gallery_selected_model);
  ui_->wall->set_gallery_network_devices(ui_->gallery_network_model);
  ui_->wall->set_gallery_mode(true);
  ui_->wall->set_custom_titlebar(ui_->main->get_custom_titlebar());
  ui_->wall->set_release_note_blocks(ui_->release_note_blocks_model);
  ui_->wall->set_update_open(false);
  RegisterFontAwesome(ui_->wall->window());
  // The first DeskHub window is 960 x 720 logical pixels including its titlebar.
  // Slint sizes the client area, which excludes native window decorations.
  auto default_gallery_size =
      slint::LogicalSize(slint::Size<float>{960.0f, 720.0f});
#if defined(_WIN32)
  default_gallery_size =
      WindowsGalleryClientSize(ui_->wall->window(), default_gallery_size);
#elif defined(__APPLE__)
  default_gallery_size.height -= MainWindowInitialPositionYOffset();
#endif
  ui_->gallery_window.wall_size = default_gallery_size;
  try {
    std::ifstream file(std::filesystem::path(cache_path_) / "deskhub.json.window");
    if (file) {
      const auto saved = nlohmann::json::parse(file);
      const float scale = std::max(ui_->main->window().scale_factor(), 1.0f);
      ui_->loaded_window_scale[0] = ui_->loaded_window_scale[1] = scale;
      const int width = std::clamp(
          saved.value("width", int(default_gallery_size.width)), 640, 7680);
      const int height = std::clamp(
          saved.value("height", int(default_gallery_size.height)), 486, 4320);
      ui_->gallery_window.wall_size =
          slint::LogicalSize(slint::Size<float>{float(width), float(height)});
      ui_->gallery_window.wall_fullscreen = saved.value("fullscreen", false);
      ui_->gallery_window.wall_maximized = saved.value("maximized", false);
#if defined(__APPLE__)
      // Older state used Slint's cached zoom flag, which could misclassify the
      // fixed-size connection window as maximized. Keep its geometry/fullscreen
      // state, but only trust the maximized flag written by the native check.
      if (saved.value("version", 1) < 2)
        ui_->gallery_window.wall_maximized = false;
#endif
      if (saved.contains("wall_x"))
        ui_->gallery_window.wall_position =
            slint::PhysicalPosition(slint::Point<int32_t>{
                int(saved.at("wall_x").get<float>() * scale),
                int(saved.at("wall_y").get<float>() * scale)});
      if (saved.contains("connection_x"))
        ui_->connection_window.connection_position =
            slint::PhysicalPosition(slint::Point<int32_t>{
                int(saved.at("connection_x").get<float>() * scale),
                int(saved.at("connection_y").get<float>() * scale)});
      const float tile_width = saved.value("tile_width", 216.0f);
      if (std::isfinite(tile_width))
        // The rendered grid constrains the restored width to available space.
        ui_->wall->set_gallery_tile_width(std::max(tile_width, 184.0f));
      const float focus_rail_height = saved.value("focus_rail_height", 70.875f);
      if (std::isfinite(focus_rail_height))
        ui_->wall->set_gallery_focus_rail_height(std::max(focus_rail_height, 54.0f));
      ui_->connection_window.BeginRestore();
    }
  } catch (...) {
    LOG_WARN("Could not restore DeskHub window state");
  }
  ResetSettingsUi();
  ResetSettingsUi(true);
  ui_->main->set_controllers(ui_->controller_model);
  ui_->main->on_controller_selected([this](int index) {
    if (index >= 0 && index < static_cast<int>(ui_->controller_ids.size()))
      selected_server_remote_id_ = ui_->controller_ids[index];
  });
  ui_->main->on_send_controller_file([this](slint::SharedString id) {
    OpenFileManager(std::string(id));
  });
  ui_->main->on_disconnect_controller([this](slint::SharedString id) {
    CloseServerController(std::string(id));
  });
  ui_->main->on_disconnect_all_controllers([this] {
    const auto ids = ui_->controller_ids;
    for (const auto& id : ids) CloseServerController(id);
  });
  BindMainCallbacks();
  BindMainCallbacks(true);
  InitializeSystemTray();
  UpdateLocalization();
  SyncMainWindow();
}

void GuiApplication::PresentInitialMainWindow() {
  if (!ui_) {
    return;
  }
  ui_->login_launch_tray.Cancel();
  ui_->main->show();
#if _WIN32
  ConfigureWindowsWindowIcons(ui_->main->window().win32_hwnd());
#elif defined(__APPLE__)
  ConfigureMainWindowChrome(ui_->main->window().appkit_view());
  PrepareNativeFileDialog();
#endif
}

void GuiApplication::ShowMainWindow(const std::string& activation_token) {
#if !defined(__linux__) || defined(__OHOS__)
  (void)activation_token;
#endif
  if (!ui_) {
    return;
  }
  ui_->login_launch_tray.Cancel();
  ui_->main->window().set_minimized(false);
  ui_->main->show();
#if _WIN32
  const HWND window = ui_->main->window().win32_hwnd();
  ConfigureWindowsWindowIcons(window);
  ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
  BringWindowToTop(window);
  SetForegroundWindow(window);
#endif
#if defined(__APPLE__)
  ConfigureMainWindowChrome(ui_->main->window().appkit_view());
  MacActivateWindow(ui_->main->window().appkit_view());
  // A window restored from the tray may only obtain its NSWindow after the
  // callback returns, so let the regular UI tick configure it.
  ui_->main_native_titlebar_attempts = 30;
#elif defined(__linux__) && !defined(__OHOS__)
  // Mapping/unminimizing through Slint is asynchronous. Retry native lookup
  // after the window manager has updated its client list and geometry.
  ui_->main_activation_attempts = 30;
  ui_->main_activation_token = activation_token;
#endif
}

void GuiApplication::InitializeSystemTray() {
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  if (!ui_) {
    return;
  }
  auto show_window = [this] {
    slint::invoke_from_event_loop([this] { ShowMainWindow(); });
  };
  auto hide_window = [this] {
    slint::invoke_from_event_loop([this] {
      if (ui_) {
        ui_->main->hide();
      }
    });
  };
  auto open_settings = [this] {
    slint::invoke_from_event_loop([this] {
      if (!ui_) {
        return;
      }
      ShowMainWindow();
      ui_->main->set_settings_open(true);
    });
  };
  auto exit_app = [this] {
    slint::invoke_from_event_loop([this] {
      if (config_center_ && config_center_->IsExitLockEnabled()) {
        ShowMainWindow();
        if (ui_) {
          ui_->main->set_exit_lock_prompt_input("");
          ui_->main->set_exit_lock_prompt_error("");
          ui_->main->set_exit_lock_prompt_open(true);
        }
        return;
      }
      exit_lock::MarkAuthorizedExit();
      exit_ = true;
    });
  };
  if (config_center_ && config_center_->IsExitLockEnabled()) {
    exit_lock::EnsureWatchdogSpawned();
  }
  const bool host_only_tray = IsHostOnlyRuntime();
  const char* kTrayTooltip = host_only_tray ? "Torobyte Remote Host" : "Torobyte Remote";
#if _WIN32
  const wchar_t* kTrayTooltipWide = host_only_tray ? L"Torobyte Remote Host" : L"Torobyte Remote";
#endif
#if _WIN32
  ui_->tray = std::make_unique<WinTray>(
      std::move(show_window), std::move(hide_window),
      std::move(open_settings), std::move(exit_app), LoadSlintTrayIcon(),
      kTrayTooltipWide, localization_language_index_);
#elif defined(__APPLE__)
  ui_->tray = std::make_unique<MacTray>(
      std::move(show_window), std::move(hide_window), std::move(open_settings),
      std::move(exit_app), kTrayTooltip, localization_language_index_);
#elif defined(__OHOS__)
  ui_->tray = std::make_unique<HarmonyTray>(
      std::move(show_window), std::move(hide_window), std::move(open_settings),
      std::move(exit_app), kTrayTooltip, localization_language_index_);
#elif (defined(__linux__) && !defined(__OHOS__))
  ui_->tray = std::make_unique<LinuxTray>(
      std::move(show_window), std::move(hide_window),
      std::move(open_settings), std::move(exit_app), kTrayTooltip,
      localization_language_index_);
#endif
#endif
}

bool GuiApplication::MinimizeMainWindowToTray() {
  if (!ui_) {
    return false;
  }
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  return ui_->tray && ui_->tray->MinimizeToTray();
#else
  return false;
#endif
}

void GuiApplication::ResetSettingsUi(bool gallery_window) {
  if (!ui_) {
    return;
  }
#if _WIN32
  if (ui_->receive_folder_dialog &&
      ui_->receive_folder_dialog->gallery == gallery_window) {
    CancelReceiveFolderDialog();
  }
#endif
  auto& main = ui_->Window(gallery_window);
  main->set_language_index(
      localization::detail::ClampLanguageIndex(language_button_value_) ==
              localization::kEnglishLanguage
          ? 1
          : 0);
  main->set_slint_backend_index(static_cast<int>(config_center_->GetSlintBackend()));
  main->set_codec_index(video_encode_format_button_value_);
  main->set_network_mode_index(config_center_->IsIpDirectOnly() ? 1 :
                               config_center_->IsIpDirectEnabled() ? 2 : 0);
  main->set_can_change_ip_only(CanChangeIpOnlyPolicy());
  main->set_settings_save_error("");
  try {
    bool listen_all = true;
    if (lan_) {
      listen_all = lan_->identity().listen_all();
    } else {
      const auto directory = LanDirectory();
      if (std::filesystem::exists(directory / "identity.json")) {
        lan::Identity identity(directory);
        identity.Load();
        listen_all = identity.listen_all();
      }
    }
    main->set_lan_listen_all(listen_all);
    main->set_lan_listen_all_draft(listen_all);
  } catch (const std::exception& error) {
    main->set_settings_save_error(
        main->global<ui::LanStrings>().invoke_error_message(UiText(error.what())));
  }
  main->set_force_relay_enabled(config_center_->IsForceRelay());
  main->set_self_hosted_enabled(enable_self_hosted_);
  main->set_deskhub_enabled(config_center_->IsDeskHubEnabled());
  main->set_deskhub_enabled_draft(config_center_->IsDeskHubEnabled());
  main->set_hide_wallpaper_on_connect(config_center_->IsHideWallpaperOnConnect());
  main->set_auto_record_sessions(config_center_->IsAutoRecordSessions());
  main->set_theme_mode_index(config_center_->GetThemeMode());
  {
    const bool eng = localization_language_index_ == 1;
    auto populate_list = [&](const std::vector<std::string>& raw_names,
                             const std::string& saved,
                             const char* default_en,
                             const char* default_es,
                             std::vector<std::string>& out_names,
                             int& out_idx) {
      out_names.clear();
      out_names.push_back("");  // Index 0 = OS default
      std::vector<slint::SharedString> labels;
      labels.push_back(UiText(eng ? default_en : default_es));
      out_idx = 0;
      for (const auto& name : raw_names) {
        if (name.empty()) continue;
        if (name == saved) out_idx = static_cast<int>(out_names.size());
        out_names.push_back(name);
        labels.push_back(UiText(name));
      }
      if (!saved.empty() && out_idx == 0) {
        out_idx = static_cast<int>(out_names.size());
        out_names.push_back(saved);
        labels.push_back(UiText(saved));
      }
      return std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(labels));
    };
    if (ui_) {
      int mic_idx = 0, spk_idx = 0, cam_idx = 0;
      main->set_call_mic_options(populate_list(
          SupportCallManager::ListMicrophones(), config_center_->GetCallMicDevice(),
          "System default", "Predeterminado del sistema", ui_->call_mic_names, mic_idx));
      main->set_call_mic_index(mic_idx);
      main->set_call_speaker_options(populate_list(
          SupportCallManager::ListSpeakers(), config_center_->GetCallSpeakerDevice(),
          "System default", "Predeterminado del sistema", ui_->call_speaker_names, spk_idx));
      main->set_call_speaker_index(spk_idx);
      main->set_call_cam_options(populate_list(
          SupportCallManager::ListCameras(), config_center_->GetCallCameraDevice(),
          "Default camera", "Cámara predeterminada", ui_->call_cam_names, cam_idx));
      main->set_call_cam_index(cam_idx);
      main->set_call_bg_mode(std::clamp(config_center_->GetCallBgMode(), 0, 2));
      const std::string saved_bg = config_center_->GetCallBgImagePath();
      main->set_call_bg_image_name(
          UiText(saved_bg.empty() ? std::string()
                                  : std::filesystem::path(saved_bg).filename().string()));
    }
    if (ui_) {
      const auto printers = RemotePrintManager::ListLocalPrinters();
      const std::string saved_printer = config_center_->GetDefaultLocalPrinter();
      std::vector<slint::SharedString> printer_labels;
      printer_labels.push_back(UiText(
          eng ? "System default printer" : "Impresora predeterminada del sistema"));
      printer_labels.push_back(UiText(
          eng ? "Open preview / print dialog" : "Abrir vista previa / diálogo"));
      int printer_idx = (saved_printer == "__preview__") ? 1 : 0;
      ui_->local_printer_names = printers;
      for (size_t i = 0; i < printers.size(); ++i) {
        printer_labels.push_back(UiText(printers[i]));
        if (!saved_printer.empty() && saved_printer == printers[i]) {
          printer_idx = static_cast<int>(i) + 2;
        }
      }
      main->set_local_printer_options(
          std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(printer_labels)));
      main->set_local_printer_index(printer_idx);
    }
  }
  main->set_local_remote_printer_installed(RemotePrintManager::IsVirtualPrinterInstalled());
#ifdef _WIN32
  // The machine setting can also be changed by the CLI or another admin.
  enable_autostart_ = config_center_->IsEnableAutostart();
  main->set_vb_cable_setup_visible(true);
#endif
  main->set_autostart_enabled(enable_autostart_);
#if defined(__OHOS__)
  main->set_autostart_system_managed(true);
#endif
  main->set_daemon_enabled(enable_daemon_);
  main->set_save_remote_previews(config_center_->IsSaveRemotePreviews());
  main->set_show_recent_connections(config_center_->IsShowRecentConnections());
  main->set_desktop_realtime_rate_control(config_center_->IsDesktopRealtimeRateControlEnabled());
  main->set_clipboard_sync_enabled(config_center_->IsClipboardSyncEnabled());
  main->set_use_remote_cursor(config_center_->UseRemoteCursor());
  main->set_pause_video_when_minimized(config_center_->IsPauseVideoWhenMinimized());
  main->set_mute_local_audio_available(SpeakerCapturer::SupportsMutedOutput());
  main->set_mute_local_audio(config_center_->IsMuteLocalAudio());
  main->set_privacy_on_connect_enabled(
      config_center_->IsEnablePrivacyScreen());
  main->set_privacy_local_unlock_allowed(config_center_->IsPrivacyLocalUnlockAllowed());
#ifdef __APPLE__
  main->set_auto_virtual_display_available(true);
  main->set_auto_virtual_display(config_center_->IsAutoVirtualDisplay());
  main->set_immersive_fullscreen_available(true);
  main->set_immersive_fullscreen(config_center_->IsMacosImmersiveFullscreenEnabled());
#endif
  main->set_swap_macos_ctrl_cmd_available(MacosModifierSwap::kSupported);
  main->set_swap_macos_ctrl_cmd(config_center_->IsSwapMacosCtrlCmd());
  main->invoke_sync_swap_macos_ctrl_cmd(main->get_swap_macos_ctrl_cmd());
  main->set_lock_on_disconnect_enabled(config_center_->IsLockOnDisconnect());
  main->set_trusted_devices_only(config_center_->IsTrustedDevicesOnly());
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  main->set_privacy_setting_available(true);
  main->set_lock_on_disconnect_available(true);
#else
  main->set_privacy_setting_available(false);
  main->set_lock_on_disconnect_available(false);
#endif
#if defined(_WIN32) || defined(__APPLE__)
  const auto mode = config_center_->GetPrivacyScreenMode();
  const auto& modes = kPrivacyScreenModes;
  const auto selected = std::find(std::begin(modes), std::end(modes), mode);
  main->set_privacy_mode_index(selected == std::end(modes) ? 0 : static_cast<int>(selected - modes));
#endif
  main->set_privacy_custom_text(UiText(config_center_->GetPrivacyCustomText()));
  main->set_privacy_show_text(config_center_->IsPrivacyShowText());
  main->set_privacy_show_image(config_center_->IsPrivacyShowImage());
  main->set_privacy_show_timer(config_center_->IsPrivacyShowTimer());
  main->set_privacy_theme_index(config_center_->GetPrivacyTheme());
  main->set_privacy_show_technician(config_center_->IsPrivacyShowTechnician());
  main->set_privacy_image_opacity(config_center_->GetPrivacyImageOpacity());
  main->set_notify_device_status_enabled(config_center_->IsNotifyDeviceStatus());
  {
    const std::string img = config_center_->GetPrivacyCustomImage();
    main->set_privacy_custom_image_name(
        img.empty() ? slint::SharedString{}
                    : UiText(std::filesystem::path(img).filename().string()));
  }
#if defined(__OHOS__)
  // The sandbox default is not the system desktop. Show the actual receive
  // location until a public directory has been selected and authorized.
  main->set_file_save_path(UiText(file_transfer_save_path_buf_[0]
      ? std::string(file_transfer_save_path_buf_)
      : FileReceiver().OutputDir().string()));
#else
  main->set_file_save_path(file_transfer_save_path_buf_);
#endif
  main->set_signaling_proxy(UiText(config_center_->GetSignalingProxy()));
  main->set_server_host(signal_server_ip_self_);
  main->set_server_port(signal_server_port_self_);
  main->set_self_host_settings_error("");
  main->set_gallery_resolution_index(ui_->gallery.stream_settings.resolution);
  main->set_gallery_frame_rate_index(ui_->gallery.stream_settings.FrameRateIndex());
  main->set_gallery_resolution_draft(ui_->gallery.stream_settings.resolution);
  main->set_gallery_frame_rate_draft(ui_->gallery.stream_settings.FrameRateIndex());
  main->set_gallery_bandwidth_index(ui_->gallery.stream_settings.BandwidthIndex());
  main->set_gallery_bandwidth_draft(ui_->gallery.stream_settings.BandwidthIndex());
  main->set_gallery_settings_error("");
}

void GuiApplication::BindMainCallbacks(bool gallery_window) {
  auto* main = ui_->Window(gallery_window).operator->();
  main->on_gallery_pointer([this, main](slint::PointerEventButton button,
                                 slint::PointerEventKind kind, float x,
                                 float y) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendPointerInput(static_cast<int>(button), static_cast<int>(kind), x, y,
                       main->get_gallery_pointer_shift());
  });
  main->on_gallery_scroll([this, main](float dx, float dy, float x, float y) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendScrollInput(dx, dy, x, y, main->get_gallery_pointer_shift(),
                      IsPreciseScrollEvent(main->window()));
  });
  main->on_gallery_key([this](slint::SharedString text, bool pressed,
                             bool ctrl, bool alt, bool shift, bool meta) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      SendKeyInput(std::string(text), pressed, ctrl, alt, shift, meta);
  });
  main->on_open_gallery([this] { ShowGalleryWindow(); });
  main->on_connection_mode_changed([this, main](bool lan_mode) {
    if (!IdConnectionsAllowed()) return;
    const auto mode = lan_mode ? ConfigCenter::CONNECTION_MODE::DIRECT_IP
                               : ConfigCenter::CONNECTION_MODE::DEVICE_ID;
    if (config_center_->SetConnectionMode(mode) != 0) {
      LOG_WARN("Could not save connection mode preference");
      main->set_offline_warning(UiText(
          localization::Literal("无法保存连接模式，下次启动可能不会恢复当前模式。", localization_language_index_)));
    }
  });
  main->on_toggle_gallery_fullscreen(
      [this] { ToggleGalleryFullscreen(); });
  main->on_gallery_action(
      [this, main](slint::SharedString action, slint::SharedString value) {
        GalleryAction(std::string(action), std::string(value),
                      main->get_gallery_mode());
      });
  main->on_gallery_swap([this, main](slint::SharedString source,
                                     slint::SharedString target) {
    if (!main->get_gallery_mode()) return true;
    auto updated = ui_->gallery;
    if (!updated.SwapPositions(std::string(source), std::string(target),
                               ui_->gallery_ids))
      return true;
    if (!updated.Save(ui_->gallery_path)) return false;
    ui_->gallery = std::move(updated);
    ui_->gallery_synced = {};
    SyncGallery();
    return true;
  });
  main->on_gallery_add_device(
      [this](slint::SharedString id, slint::SharedString password,
             slint::SharedString group, bool remember) {
        return AddGalleryDevice(std::string(id), std::string(password),
                                std::string(group), remember);
      });
  main->on_gallery_add_ip(
      [this](slint::SharedString endpoint, slint::SharedString password,
             slint::SharedString group, bool remember) {
        return AddGalleryDevice(std::string(endpoint), std::string(password),
                                std::string(group), remember, true);
      });
  main->on_gallery_import_recent([this](slint::SharedString group) {
    return ImportGalleryRecent(std::string(group));
  });
  main->on_device_group_action(
      [this, main](slint::SharedString action, slint::SharedString value) {
        DeviceGroupAction(std::string(action), std::string(value),
                          main->get_gallery_mode());
      });
  main->on_device_group_save([this, main](slint::SharedString group) {
    return SaveDeviceGroups(std::string(group), main->get_gallery_mode());
  });
  main->on_recent_group_selected([this](int index) {
    if (index == 1) ui_->recent_group_filter = "";
    else if (index >= 2 && index - 2 < int(ui_->recent_filter_groups.size()))
      ui_->recent_group_filter = ui_->recent_filter_groups[index - 2];
    else ui_->recent_group_filter.reset();
    SyncMainWindow();
  });
  main->on_recent_direction_selected([this] { SyncMainWindow(); });
  main->on_rename_group(
      [this, main](slint::SharedString old_name, slint::SharedString new_name) {
        return RenameGroup(std::string(old_name), std::string(new_name),
                           main->get_gallery_mode());
      });
  main->on_delete_group([this](slint::SharedString name) {
    return DeleteGroup(std::string(name));
  });
  main->on_delete_announcement([this](slint::SharedString id,
                                          slint::SharedString revision) {
    const auto parse = [](const slint::SharedString& value)
        -> std::optional<int64_t> {
      const std::string_view text(value.data());
      int64_t number = 0;
      const auto result =
          std::from_chars(text.data(), text.data() + text.size(), number);
      if (result.ec != std::errc{} ||
          result.ptr != text.data() + text.size() || number <= 0)
        return std::nullopt;
      return number;
    };
    const auto announcement_id = parse(id);
    const auto announcement_revision = parse(revision);
    if (!announcement_id || !announcement_revision) return;
    announcements_.Dismiss(*announcement_id, *announcement_revision);
    SyncAnnouncements();
  });
  main->on_refresh_announcements([this] { announcements_.Refresh(); });
  main->on_read_all_announcements([this] {
    announcements_.ReadAll();
    SyncAnnouncements();
  });
  main->on_open_announcement_link([this](slint::SharedString link) {
    const std::string url(link);
    if (announcement_text::IsWebUrl(url)) OpenUrl(url);
  });
  main->on_load_more_announcements([this] {
    announcements_.LoadMore();
    SyncAnnouncements();
  });
  main->on_open_announcement([this](slint::SharedString id,
                                         slint::SharedString revision) {
    const auto snapshot = announcements_.Get();
    for (const auto& item : snapshot.items) {
      if (std::to_string(item["id"].get<int64_t>()) != id.data() ||
          std::to_string(item["revision"].get<int64_t>()) != revision.data())
        continue;
      ui_->announcement_selected_id = id.data();
      ui_->announcement_selected_revision = revision.data();
      ui_->announcement_version = UINT64_MAX;
      announcements_.Read(item["id"], item["revision"]);
      SyncAnnouncements();
      break;
    }
  });
  main->window().on_close_requested([this, main] {
    // Closing DeskHub disconnects its remote sessions. The connection window
    // still minimizes to the tray without terminating the application.
    if (main->get_gallery_mode()) CloseGalleryWindow();
    else MinimizeMainWindowToTray();
    return slint::CloseRequestResponse::HideWindow;
  });
  main->on_main_title_drag([this, main](int phase, float x, float y) {
    if (ui_) {
      DragWindow(ui_->Window(main->get_gallery_mode()), phase, x, y,
                 main->get_gallery_mode() ? ui_->gallery_drag : ui_->main_drag);
    }
  });
  main->on_minimize_main_window([this, main] {
    if (ui_) {
      main->window().set_minimized(true);
    }
  });
  main->on_close_main_window([this, main] {
    if (!ui_) {
      return;
    }
    if (main->get_gallery_mode()) CloseGalleryWindow();
    else MinimizeMainWindowToTray();
    main->hide();
  });
  main->set_exit_lock_enabled(config_center_ && config_center_->IsExitLockEnabled());
  main->on_set_exit_lock_password([this, main](slint::SharedString pw) {
    const std::string raw(pw);
    if (raw.size() < 4 || raw.size() > 64) {
      main->set_exit_lock_status("La clave debe tener entre 4 y 64 caracteres.");
      return;
    }
    if (!config_center_) return;
    const std::string hash = ConfigCenter::HashExitLockPassword(raw);
    if (config_center_->SetExitLockPasswordHash(hash) == 0) {
      main->set_exit_lock_enabled(true);
      main->set_exit_lock_draft("");
      main->set_exit_lock_status("Protección activada: se pedirá esta clave al salir y se reiniciará si se fuerza el cierre.");
      exit_lock::EnsureWatchdogSpawned();
    } else {
      main->set_exit_lock_status("No se pudo guardar la clave de protección.");
    }
  });
  main->on_disable_exit_lock([this, main](slint::SharedString pw) {
    if (!config_center_) return;
    const std::string candidate = ConfigCenter::HashExitLockPassword(std::string(pw));
    if (candidate.empty() || candidate != config_center_->GetExitLockPasswordHash()) {
      main->set_exit_lock_status("Contraseña actual incorrecta.");
      return;
    }
    if (config_center_->SetExitLockPasswordHash("") == 0) {
      exit_lock::MarkAuthorizedExit();
      main->set_exit_lock_enabled(false);
      main->set_exit_lock_draft("");
      main->set_exit_lock_status("Protección contra cierre desactivada.");
    }
  });
  main->on_confirm_exit_lock_quit([this, main](slint::SharedString pw) {
    if (!config_center_) return;
    const std::string candidate = ConfigCenter::HashExitLockPassword(std::string(pw));
    if (candidate.empty() || candidate != config_center_->GetExitLockPasswordHash()) {
      main->set_exit_lock_prompt_error("Contraseña incorrecta.");
      return;
    }
    main->set_exit_lock_prompt_open(false);
    main->set_exit_lock_prompt_input("");
    main->set_exit_lock_prompt_error("");
    exit_lock::MarkAuthorizedExit();
    if (ui_ && ui_->exit_lock_pending_uninstall) {
      ui_->exit_lock_pending_uninstall = false;
#ifdef __APPLE__
      std::thread([]() {
        if (std::filesystem::exists("/Applications/Desinstalar Torobyte Remoto.app")) {
          std::system("open \"/Applications/Desinstalar Torobyte Remoto.app\" &");
        } else if (std::filesystem::exists("/Applications/Desinstalar Torobyte Remote.app")) {
          std::system("open \"/Applications/Desinstalar Torobyte Remote.app\" &");
        } else {
          std::system(
              "osascript -e 'display dialog \"¿Deseas desinstalar Torobyte Remote y eliminar todas sus configuraciones, caché, registros e impresora virtual?\" "
              "with title \"Desinstalar Torobyte Remote\" buttons {\"Cancelar\", \"Desinstalar todo\"} default button \"Cancelar\" with icon caution' "
              "&& osascript -e 'do shell script \"pkill -x CrossDesk || true; pkill -x Torobyte\\\\ Remote || true; "
              "rm -rf /Applications/Torobyte\\\\ Remote.app /Applications/Torobyte\\\\ Remote\\\\ Host.app /Applications/Desinstalar\\\\ Torobyte\\\\ Remote.app "
              "/Library/Audio/Plug-Ins/HAL/CrossDeskMicrophone.driver /usr/libexec/cups/backend/torobyte-print /Users/Shared/TorobyteRemotePrintSpool; "
              "lpadmin -x Torobyte_Remote_Printer 2>/dev/null || true; "
              "rm -rf $HOME/.config/CrossDesk $HOME/.cache/CrossDesk $HOME/Library/Logs/CrossDesk $HOME/Library/LaunchAgents/CrossDesk.plist; "
              "security delete-generic-password -s \\\"CrossDesk Saved Passwords\\\" 2>/dev/null || true; "
              "security delete-generic-password -s \\\"CrossDesk Connection\\\" 2>/dev/null || true; "
              "security delete-generic-password -s \\\"CrossDesk Windows Unlock\\\" 2>/dev/null || true\" with administrator privileges' &");
        }
      }).detach();
#endif
      return;
    }
    exit_ = true;
  });
  main->on_copy_local_id([this] {
    if (!SDL_SetClipboardText(client_id_)) {
      LOG_WARN("Copy local id failed: {}", SDL_GetError());
      return false;
    }
    return true;
  });
  main->on_copy_password([this](slint::SharedString password) {
    return !password.empty() && clipboard_.SetLocalTextWithoutSync(std::string(password));
  });
  main->on_signal_reconnect_requested([this](bool register_device) {
#ifdef _WIN32
    if (DetachedHostFrontend() && service_host_in_other_session_) {
      offline_warning_text_ = localization::host_other_session[localization_language_index_];
      show_offline_warning_window_ = true;
      return;
    }
#endif
    LOG_INFO("Signal reconnect requested from the status bar");
    if (ForceSignalReconnect(register_device) != 0) {
      LOG_WARN("Signal reconnect could not be started");
      offline_warning_text_ = localization::host_reconnect_failed[localization_language_index_];
      show_offline_warning_window_ = true;
    }
  });
  main->on_toggle_password_visibility([this, main] {
    show_password_ = !show_password_;
    main->set_password_visible(show_password_);
  });
  main->on_reset_password([this, main](slint::SharedString value) {
    const std::string password(value);
    if (!main->get_lan_mode()) {
      const bool ok = RequestPasswordChange(password);
      if (ok && ui_) {
        ui_->last_random_password_rotation = std::chrono::steady_clock::now();
        ui_->random_password_rotation_armed = true;
      }
      return ok;
    }
    if (!lan::ValidPassword(password)) return false;
    if (!LanAvailable()) return true;  // The initialization error is shown on the main view.
    try {
      lan_error_.clear();
      lan_->SetPassword(password);
      main->set_lan_password_pending(lan_->password_pending());
    } catch (const std::exception& error) {
      lan_error_ = error.what();
    }
    return true;
  });
  main->on_set_personal_password([this](slint::SharedString value) {
    return RequestPersonalPasswordChange(std::string(value));
  });
  main->on_send_host_chat([this](slint::SharedString value) {
    SendHostChatMessage(std::string(value));
  });
  main->on_refresh_media_devices([this, main] {
    if (!ui_ || !config_center_) return;
    const bool eng = localization_language_index_ == 1;
    auto refresh_one = [&](const std::vector<std::string>& raw_names,
                           const std::string& current_sel,
                           const char* def_en,
                           const char* def_es,
                           std::vector<std::string>& out_names,
                           int& out_idx) {
      out_names.clear();
      out_names.push_back("");
      std::vector<slint::SharedString> labels;
      labels.push_back(UiText(eng ? def_en : def_es));
      out_idx = 0;
      for (const auto& name : raw_names) {
        if (name.empty()) continue;
        if (name == current_sel) out_idx = static_cast<int>(out_names.size());
        out_names.push_back(name);
        labels.push_back(UiText(name));
      }
      return std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(labels));
    };
    auto cur_of = [](const std::vector<std::string>& vec, int idx) -> std::string {
      return (idx >= 0 && static_cast<size_t>(idx) < vec.size()) ? vec[static_cast<size_t>(idx)] : "";
    };
    int mic_idx = 0, spk_idx = 0, cam_idx = 0;
    const std::string cur_mic = cur_of(ui_->call_mic_names, main->get_call_mic_index());
    const std::string cur_spk = cur_of(ui_->call_speaker_names, main->get_call_speaker_index());
    const std::string cur_cam = cur_of(ui_->call_cam_names, main->get_call_cam_index());
    main->set_call_mic_options(refresh_one(
        SupportCallManager::ListMicrophones(),
        cur_mic.empty() ? config_center_->GetCallMicDevice() : cur_mic,
        "System default", "Predeterminado del sistema", ui_->call_mic_names, mic_idx));
    main->set_call_mic_index(mic_idx);
    main->set_call_speaker_options(refresh_one(
        SupportCallManager::ListSpeakers(),
        cur_spk.empty() ? config_center_->GetCallSpeakerDevice() : cur_spk,
        "System default", "Predeterminado del sistema", ui_->call_speaker_names, spk_idx));
    main->set_call_speaker_index(spk_idx);
    main->set_call_cam_options(refresh_one(
        SupportCallManager::ListCameras(),
        cur_cam.empty() ? config_center_->GetCallCameraDevice() : cur_cam,
        "Default camera", "Cámara predeterminada", ui_->call_cam_names, cam_idx));
    main->set_call_cam_index(cam_idx);
  });
  main->on_refresh_local_printers([this, main] {
    if (!ui_ || !config_center_) return;
    const bool eng = localization_language_index_ == 1;
    const auto printers = RemotePrintManager::ListLocalPrinters();
    const std::string saved_printer = config_center_->GetDefaultLocalPrinter();
    std::vector<slint::SharedString> labels;
    labels.push_back(UiText(
        eng ? "System default printer" : "Impresora predeterminada del sistema"));
    labels.push_back(UiText(
        eng ? "Open preview / print dialog" : "Abrir vista previa / diálogo"));
    int printer_idx = (saved_printer == "__preview__") ? 1 : 0;
    ui_->local_printer_names = printers;
    for (size_t i = 0; i < printers.size(); ++i) {
      labels.push_back(UiText(printers[i]));
      if (!saved_printer.empty() && saved_printer == printers[i]) {
        printer_idx = static_cast<int>(i) + 2;
      }
    }
    main->set_local_printer_options(
        std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(labels)));
    main->set_local_printer_index(printer_idx);
    main->set_local_remote_printer_installed(RemotePrintManager::IsVirtualPrinterInstalled());
  });
  main->on_select_local_printer([this, main](int index) {
    if (!ui_ || !config_center_) return;
    std::string chosen;
    if (index == 1) {
      chosen = "__preview__";
    } else if (index >= 2 &&
               static_cast<size_t>(index - 2) < ui_->local_printer_names.size()) {
      chosen = ui_->local_printer_names[static_cast<size_t>(index - 2)];
    }
    config_center_->SetDefaultLocalPrinter(chosen);
    main->set_local_printer_index(index >= 0 ? index : 0);
    // Sync all open remote stream top bars immediately.
    for (auto& [_, sv] : ui_->streams) {
      if (!sv.session) continue;
      int stream_idx = (chosen == "__preview__") ? 1 : 0;
      {
        std::lock_guard lock(sv.session->remote_print_mutex_);
        if (!chosen.empty() && chosen != "__preview__") {
          for (size_t i = 0; i < sv.session->remote_print_printers_.size(); ++i) {
            if (sv.session->remote_print_printers_[i] == chosen) {
              stream_idx = static_cast<int>(i) + 2;
              break;
            }
          }
        }
        sv.session->remote_print_target_index_ = stream_idx;
      }
      sv.window->set_remote_print_target_index(stream_idx);
    }
  });
  main->on_toggle_call_preview([this, main] {
    if (!ui_) return;
    if (ui_->settings_cam_preview.IsActive()) {
      ui_->settings_cam_preview.Stop();
      ui_->settings_preview_cam_seq = 0;
      ui_->settings_preview_last_cam.clear();
      main->set_call_preview_active(false);
      main->set_call_preview_has_frame(false);
      main->set_call_preview_frame(slint::Image{});
      main->set_call_preview_status("");
      return;
    }
    auto pick_dev = [](const std::vector<std::string>& vec, int idx) -> std::string {
      return (idx >= 0 && static_cast<size_t>(idx) < vec.size()) ? vec[static_cast<size_t>(idx)] : "";
    };
    const std::string sel_cam = pick_dev(ui_->call_cam_names, main->get_call_cam_index());
    ApplySavedCallVideoConfig(ui_->settings_cam_preview);
    ui_->settings_cam_preview.SetPreferredDevices(
        pick_dev(ui_->call_mic_names, main->get_call_mic_index()),
        pick_dev(ui_->call_speaker_names, main->get_call_speaker_index()),
        sel_cam);
    ui_->settings_preview_cam_seq = 0;
    ui_->settings_preview_last_cam = sel_cam;
    const bool ok = ui_->settings_cam_preview.StartCameraPreview();
    main->set_call_preview_active(ok);
    main->set_call_preview_has_frame(false);
    main->set_call_preview_status(UiText(ui_->settings_cam_preview.LastError()));
  });
  main->on_select_call_bg_mode([this, main](int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    if (config_center_) config_center_->SetCallBgMode(clamped);
    main->set_call_bg_mode(clamped);
    const auto bg_mode = static_cast<VideoBgMode>(clamped);
    if (ui_) {
      ui_->settings_cam_preview.SetVideoBgMode(bg_mode);
      for (auto& [_, sv] : ui_->streams) {
        if (sv.session) sv.session->support_call_.SetVideoBgMode(bg_mode);
      }
    }
    host_support_call_.SetVideoBgMode(bg_mode);
  });
  main->on_pick_call_bg_image_setting([this, main] {
    OpenFileDialog(
        localization_language_index_ == 1 ? "Select camera background image"
                                          : "Seleccionar imagen de fondo para cámara",
        [this, main](std::string path) {
          if (path.empty() || !thumbnail_) return;
          std::vector<unsigned char> rgba;
          int w = 0, h = 0;
          if (thumbnail_->DecodeImage(std::filesystem::path(path), 192, 144, &rgba, &w, &h)) {
            if (config_center_) {
              config_center_->SetCallBgImagePath(path);
              config_center_->SetCallBgMode(2);
            }
            if (ui_ && ui_->account_session) {
              const auto [host, port] = ActiveAccountServer();
              const std::string token = ui_->account_session->token;
              std::thread([host, port, token, path] {
                try {
                  std::ifstream in(std::filesystem::path(path), std::ios::binary);
                  std::string bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
                  if (!bytes.empty() && bytes.size() <= 3 * 1024 * 1024) {
                    static constexpr char kB64[] =
                        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                    std::string b64;
                    b64.reserve(((bytes.size() + 2) / 3) * 4);
                    size_t i = 0;
                    while (i < bytes.size()) {
                      uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
                      bool h2 = i < bytes.size();
                      if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
                      bool h3 = i < bytes.size();
                      if (h3) v |= static_cast<unsigned char>(bytes[i++]);
                      b64.push_back(kB64[(v >> 18) & 63]);
                      b64.push_back(kB64[(v >> 12) & 63]);
                      b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
                      b64.push_back(h3 ? kB64[v & 63] : '=');
                    }
                    account::SaveUserPreferences(
                        host, port, token,
                        {{"call_bg_mode", 2},
                         {"call_bg_image_name", std::filesystem::path(path).filename().string()},
                         {"call_bg_image_b64", b64}});
                  }
                } catch (...) {}
              }).detach();
            }
            main->set_call_bg_mode(2);
            main->set_call_bg_image_name(
                UiText(std::filesystem::path(path).filename().string()));
            main->set_call_preview_status(UiText(
                localization_language_index_ == 1 ? "Custom camera background saved"
                                                  : "Fondo personalizado guardado"));
            if (ui_) {
              ui_->settings_cam_preview.SetCustomBackgroundRgba(w, h, rgba.data());
              for (auto& [_, sv] : ui_->streams) {
                if (sv.session) {
                  sv.session->support_call_.SetCustomBackgroundRgba(w, h, rgba.data());
                }
              }
            }
            host_support_call_.SetCustomBackgroundRgba(w, h, rgba.data());
          } else {
            main->set_call_preview_status(UiText(
                localization_language_index_ == 1 ? "Unsupported image format (use PNG or JPG)"
                                                  : "Formato no compatible (usa PNG o JPG)"));
          }
        });
  });
  auto push_privacy_to_session = [this](const std::shared_ptr<RemoteSession>& sess, bool include_image) {
    if (!sess || !config_center_) return;
    const auto pmode = config_center_->GetPrivacyScreenMode();
    std::string tech_name;
    if (ui_ && ui_->account_session) {
      const auto& u = ui_->account_session->user;
      tech_name = u.display_name.empty() ? u.username : u.display_name;
    }
    if (tech_name.empty()) {
      const char* env_u = std::getenv("USER");
      if (!env_u || !*env_u) env_u = std::getenv("USERNAME");
      if (env_u && *env_u) tech_name = env_u;
    }
    nlohmann::json cfg_msg = {
        {"type", "torobyte_privacy_config"},
        {"show_text", config_center_->IsPrivacyShowText()},
        {"show_image", config_center_->IsPrivacyShowImage()},
        {"show_timer", config_center_->IsPrivacyShowTimer()},
        {"theme", config_center_->GetPrivacyTheme()},
        {"show_technician", config_center_->IsPrivacyShowTechnician()},
        {"technician_name", tech_name},
        {"image_opacity", config_center_->GetPrivacyImageOpacity()},
        {"allow_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
        {"custom_text", config_center_->GetPrivacyCustomText()},
        {"black_screen", pmode == PrivacyScreenMode::black},
        {"display_off", pmode == PrivacyScreenMode::display_off},
    };
    const std::string img_path = config_center_->GetPrivacyCustomImage();
    if (include_image && img_path.empty()) {
      cfg_msg["image_clear"] = true;
    }
    if (!include_image || img_path.empty()) {
      SendSessionControlJson(sess, cfg_msg);
      return;
    }
    // Load & base64-encode custom privacy image (cached in memory by path+size)
    static std::mutex s_img_mu;
    static std::string s_cached_path;
    static uintmax_t s_cached_size = 0;
    static std::string s_cached_name;
    static std::string s_cached_b64;
    std::string fname;
    std::string b64;
    try {
      std::error_code ec;
      const auto fsz = std::filesystem::file_size(std::filesystem::path(img_path), ec);
      if (!ec && fsz > 0 && fsz <= 3 * 1024 * 1024) {
        std::lock_guard lk(s_img_mu);
        if (s_cached_path == img_path && s_cached_size == fsz && !s_cached_b64.empty()) {
          fname = s_cached_name;
          b64 = s_cached_b64;
        } else {
          std::ifstream in(std::filesystem::path(img_path), std::ios::binary);
          std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
          if (!bytes.empty()) {
            static constexpr char kB64[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            b64.reserve(((bytes.size() + 2) / 3) * 4);
            size_t i = 0;
            while (i < bytes.size()) {
              uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
              bool h2 = i < bytes.size();
              if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
              bool h3 = i < bytes.size();
              if (h3) v |= static_cast<unsigned char>(bytes[i++]);
              b64.push_back(kB64[(v >> 18) & 63]);
              b64.push_back(kB64[(v >> 12) & 63]);
              b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
              b64.push_back(h3 ? kB64[v & 63] : '=');
            }
            fname = std::filesystem::path(img_path).filename().string();
            s_cached_path = img_path;
            s_cached_size = fsz;
            s_cached_name = fname;
            s_cached_b64 = b64;
          }
        }
      }
    } catch (...) {}
    if (!b64.empty() && b64.size() <= 28672) {
      cfg_msg["image_name"] = fname;
      cfg_msg["image_b64"] = b64;
      SendSessionControlJson(sess, cfg_msg);
    } else {
      SendSessionControlJson(sess, cfg_msg);
      if (!b64.empty()) {
        constexpr size_t kChunk = 32768;
        const int total = static_cast<int>((b64.size() + kChunk - 1) / kChunk);
        for (int idx = 0; idx < total; ++idx) {
          const size_t off = static_cast<size_t>(idx) * kChunk;
          const size_t len = std::min(kChunk, b64.size() - off);
          SendSessionControlJson(sess, {
              {"type", "torobyte_privacy_image_chunk"},
              {"name", fname},
              {"idx", idx},
              {"total", total},
              {"data", b64.substr(off, len)},
          });
        }
      }
    }
  };
  auto broadcast_privacy_to_all = [this, push_privacy_to_session](bool include_image) {
    std::vector<std::shared_ptr<RemoteSession>> active_sessions;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [_, sess] : remote_sessions_) {
        if (sess && !sess->closing_ && sess->connection_established_) {
          active_sessions.push_back(sess);
        }
      }
    }
    for (const auto& sess : active_sessions) {
      push_privacy_to_session(sess, include_image);
    }
  };
  main->on_apply_privacy_settings([this, main, broadcast_privacy_to_all] {
    if (!config_center_) return;
    config_center_->SetPrivacyScreen(main->get_privacy_on_connect_enabled());
    config_center_->SetPrivacyLocalUnlock(main->get_privacy_local_unlock_allowed());
    config_center_->SetPrivacyShowText(main->get_privacy_show_text());
    config_center_->SetPrivacyShowImage(main->get_privacy_show_image());
    config_center_->SetPrivacyShowTimer(main->get_privacy_show_timer());
    config_center_->SetPrivacyTheme(main->get_privacy_theme_index());
    config_center_->SetPrivacyShowTechnician(main->get_privacy_show_technician());
    config_center_->SetPrivacyImageOpacity(main->get_privacy_image_opacity());
    config_center_->SetPrivacyCustomText(std::string(main->get_privacy_custom_text()));
    config_center_->SetLockOnDisconnect(main->get_lock_on_disconnect_enabled());
#if defined(_WIN32) || defined(__APPLE__)
    const int mode_idx = main->get_privacy_mode_index();
    const auto& modes = kPrivacyScreenModes;
    if (mode_idx >= 0 && mode_idx < static_cast<int>(std::size(modes))) {
      config_center_->SetPrivacyScreenMode(modes[mode_idx]);
    }
#endif
    SyncPrivacyScreenSettings();
    PublishSharedIdentity(true);
    // Broadcast updated privacy config in real time to ALL active remote sessions!
    broadcast_privacy_to_all(false);
    // Sync all privacy preferences to technician's online account
    if (ui_) ui_->local_prefs_saved_at = std::chrono::steady_clock::now();
    if (ui_ && ui_->account_session) {
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const nlohmann::json prefs_payload = {
          {"privacy_on_connect", config_center_->IsEnablePrivacyScreen()},
          {"privacy_mode", static_cast<int>(config_center_->GetPrivacyScreenMode())},
          {"privacy_theme", config_center_->GetPrivacyTheme()},
          {"privacy_show_text", config_center_->IsPrivacyShowText()},
          {"privacy_show_image", config_center_->IsPrivacyShowImage()},
          {"privacy_show_timer", config_center_->IsPrivacyShowTimer()},
          {"privacy_show_technician", config_center_->IsPrivacyShowTechnician()},
          {"privacy_image_opacity", config_center_->GetPrivacyImageOpacity()},
          {"privacy_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
          {"lock_on_disconnect", config_center_->IsLockOnDisconnect()},
          {"privacy_custom_text", config_center_->GetPrivacyCustomText()},
      };
      std::thread([host, port, token, prefs_payload] {
        account::SaveUserPreferences(host, port, token, prefs_payload);
      }).detach();
    }
    main->set_settings_save_status(
        UiText(localization_language_index_ == 1 ? "✓ Privacy applied"
                                                 : "✓ Privacidad aplicada"));
  });
  main->on_save_privacy_custom_text([this, main, broadcast_privacy_to_all](slint::SharedString text) {
    if (!config_center_) return;
    const std::string s(text);
    config_center_->SetPrivacyCustomText(s);
    SyncPrivacyScreenSettings();
    PublishSharedIdentity(true);
    broadcast_privacy_to_all(false);
    main->set_settings_save_status(
        UiText(localization_language_index_ == 1 ? "✓ Privacy text saved"
                                                 : "✓ Texto aplicado"));
    if (ui_) ui_->local_prefs_saved_at = std::chrono::steady_clock::now();
    if (ui_ && ui_->account_session) {
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      std::thread([host, port, token, s] {
        account::SaveUserPreferences(host, port, token, {{"privacy_custom_text", s}});
      }).detach();
    }
  });
  main->on_pick_privacy_custom_image([this, main, broadcast_privacy_to_all] {
    OpenFileDialog(
        localization_language_index_ == 1
            ? "Select privacy screen background image"
            : "Seleccionar imagen de fondo para pantalla de privacidad",
        [this, main, broadcast_privacy_to_all](std::string path) {
          if (path.empty() || !config_center_) return;
          config_center_->SetPrivacyCustomImage(path);
          const std::string fname = std::filesystem::path(path).filename().string();
          main->set_privacy_custom_image_name(UiText(fname));
          SyncPrivacyScreenSettings();
          PublishSharedIdentity(true);
          broadcast_privacy_to_all(true);
          if (ui_) ui_->local_prefs_saved_at = std::chrono::steady_clock::now();
          if (ui_ && ui_->account_session) {
            const auto [host, port] = ActiveAccountServer();
            const std::string token = ui_->account_session->token;
            std::thread([host, port, token, path, fname] {
              try {
                std::ifstream in(std::filesystem::path(path), std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
                if (!bytes.empty() && bytes.size() <= 3 * 1024 * 1024) {
                  static constexpr char kB64[] =
                      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                  std::string b64;
                  b64.reserve(((bytes.size() + 2) / 3) * 4);
                  size_t i = 0;
                  while (i < bytes.size()) {
                    uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
                    bool h2 = i < bytes.size();
                    if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
                    bool h3 = i < bytes.size();
                    if (h3) v |= static_cast<unsigned char>(bytes[i++]);
                    b64.push_back(kB64[(v >> 18) & 63]);
                    b64.push_back(kB64[(v >> 12) & 63]);
                    b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
                    b64.push_back(h3 ? kB64[v & 63] : '=');
                  }
                  account::SaveUserPreferences(
                      host, port, token,
                      {{"privacy_custom_image_name", fname},
                       {"privacy_custom_image_b64", b64}});
                }
              } catch (...) {}
            }).detach();
          }
        });
  });
  main->on_clear_privacy_custom_image([this, main, broadcast_privacy_to_all] {
    if (!config_center_) return;
    config_center_->SetPrivacyCustomImage("");
    main->set_privacy_custom_image_name("");
    SyncPrivacyScreenSettings();
    PublishSharedIdentity(true);
    broadcast_privacy_to_all(true);
    if (ui_) ui_->local_prefs_saved_at = std::chrono::steady_clock::now();
    if (ui_ && ui_->account_session) {
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      std::thread([host, port, token] {
        account::SaveUserPreferences(
            host, port, token,
            {{"privacy_custom_image_name", ""}, {"privacy_custom_image_b64", ""}});
      }).detach();
    }
  });
  main->on_set_notify_device_status([this](bool enabled) {
    if (config_center_) config_center_->SetNotifyDeviceStatus(enabled);
  });
  main->on_open_peer_chat([this](slint::SharedString remote_id, slint::SharedString display_name) {
    OpenStandaloneChat(std::string(remote_id), std::string(display_name));
  });
  main->on_sr_approve_connection([this] {
    std::lock_guard lock(sr_mutex_);
    if (!sr_pending_controller_id_.empty()) {
      sr_approved_controllers_.insert(sr_pending_controller_id_);
      sr_pending_controller_id_.clear();
    }
    if (ui_) ui_->main->set_sr_approval_open(false);
  });
  main->on_sr_reject_connection([this] {
    std::string target;
    {
      std::lock_guard lock(sr_mutex_);
      target = sr_pending_controller_id_;
      sr_pending_controller_id_.clear();
    }
    if (!target.empty()) CloseServerController(target);
    if (ui_) ui_->main->set_sr_approval_open(false);
  });
  main->on_sr_link_code_edited([this](slint::SharedString raw) {
    std::string cleaned;
    for (unsigned char ch : std::string(raw)) {
      if (std::isalnum(ch)) {
        cleaned.push_back(static_cast<char>(std::toupper(ch)));
        if (cleaned.size() == 6) break;
      }
    }
    if (ui_ && std::string(raw) != cleaned) {
      ui_->main->set_sr_link_code_input(UiText(cleaned));
    }
  });
  main->on_sr_link_with_code([this](slint::SharedString code) {
    std::string tok;
    for (unsigned char ch : std::string(code)) {
      if (std::isalnum(ch)) {
        tok.push_back(static_cast<char>(std::toupper(ch)));
        if (tok.size() == 6) break;
      }
    }
    if (tok.size() < 4) {
      std::lock_guard lock(sr_mutex_);
      sr_status_text_ = "Ingresa un código válido de 4 a 6 caracteres (ej: TOROBY).";
      return;
    }
    {
      std::lock_guard lock(sr_mutex_);
      sr_config_.active = true;
      sr_config_.token = tok;
      sr_last_checkin_pw_.clear();
      sr_force_recheckin_ = true;
      sr_status_text_ = "Vinculando equipo con código " + tok + "…";
      account::SaveSrLink(cache_path_, sr_config_);
    }
    if (ui_) {
      ui_->main->set_sr_link_code_input("");
      ui_->main->set_sr_link_modal_open(false);
    }
  });
  main->on_sr_client_info_changed([this](slint::SharedString name,
                                         slint::SharedString desc) {
    {
      std::lock_guard lock(sr_mutex_);
      sr_client_name_ = std::string(name);
      sr_client_description_ = std::string(desc);
      sr_force_recheckin_ = true;
      sr_status_text_ = "Actualizando tus datos con el técnico…";
    }
    SyncMainWindow();
  });
  main->on_sr_cancel_clicked([] {
    slint::quit_event_loop();
  });
  main->on_approve_access_request([this] {
    std::string to_id, req_id;
    {
      std::lock_guard lock(access_request_mutex_);
      if (!incoming_access_request_.active) return;
      to_id = incoming_access_request_.from_id;
      req_id = incoming_access_request_.request_id;
      incoming_access_request_ = {};
    }
    if (ui_) ui_->main->set_access_request_open(false);
    if (to_id.empty() || req_id.empty() || password_saved_[0] == '\0') return;
    {
      std::lock_guard lock(sr_mutex_);
      sr_approved_controllers_.insert(to_id);
      const std::string digits = StripNineDigits(to_id);
      if (digits.size() == 9) sr_approved_controllers_.insert(digits);
    }
    const std::string payload = nlohmann::json{
        {"type", "access_response"},
        {"to_id", to_id},
        {"request_id", req_id},
        {"accepted", true},
        {"password", std::string(password_saved_)}}.dump();
    if (peer_) PeerSendSignalMessage(peer_, payload.data(), payload.size());
  });
  main->on_reject_access_request([this] {
    std::string to_id, req_id;
    {
      std::lock_guard lock(access_request_mutex_);
      if (!incoming_access_request_.active) return;
      to_id = incoming_access_request_.from_id;
      req_id = incoming_access_request_.request_id;
      incoming_access_request_ = {};
    }
    if (ui_) ui_->main->set_access_request_open(false);
    if (to_id.empty() || req_id.empty()) return;
    const std::string payload = nlohmann::json{
        {"type", "access_response"},
        {"to_id", to_id},
        {"request_id", req_id},
        {"accepted", false}}.dump();
    if (peer_) PeerSendSignalMessage(peer_, payload.data(), payload.size());
  });
  main->on_toggle_recent_favorite([this](slint::SharedString remote_id, bool favorite) {
    if (config_center_) {
      config_center_->SetFavoriteDeviceId(std::string(remote_id), favorite);
    }
    if (ui_) ui_->recent_model_signature.clear();
  });
  main->on_add_recent_to_addressbook([this](slint::SharedString remote_id, slint::SharedString display_name) {
    if (!ui_) return;
    ui_->main->set_address_book_open(true);
    OpenAddressBookWindow();
    if (ui_->account_session && ui_->ab_edit_folder_ids->row_count() > 0) {
      const std::string rid(remote_id);
      const std::string rid_digits = StripNineDigits(rid);
      const std::string name_str(display_name);
      // If this ID already exists in Equipos, open it for editing instead of duplicating!
      const account::DeviceInfo* existing_dev = nullptr;
      std::string existing_folder;
      for (const auto& f : ui_->account_folders) {
        for (const auto& d : f.devices) {
          if (StripNineDigits(d.device_id) == rid_digits) {
            existing_dev = &d;
            existing_folder = f.name;
            break;
          }
        }
        if (existing_dev) break;
      }
      if (existing_dev) {
        int folder_idx = 0;
        for (size_t i = 0; i < ui_->ab_edit_folder_ids->row_count(); ++i) {
          if (auto val = ui_->ab_edit_folder_ids->row_data(i);
              val && *val == existing_dev->folder_id) {
            folder_idx = static_cast<int>(i);
            break;
          }
        }
        ui_->main->set_ab_device_modal_id(static_cast<int>(existing_dev->id));
        ui_->main->set_ab_device_modal_folder_index(folder_idx);
        ui_->main->set_ab_device_modal_name(UiText(existing_dev->name));
        ui_->main->set_ab_device_modal_device_id(UiText(FormatPeerId(existing_dev->device_id.c_str())));
        ui_->main->set_ab_device_modal_password("");
        ui_->main->set_ab_device_modal_has_existing_password(existing_dev->has_password);
        ui_->main->set_ab_device_modal_notes(UiText(existing_dev->notes));
        ui_->main->set_ab_error_text(UiText(
            "Este equipo ya está registrado en «" + existing_folder + "». Puedes editarlo aquí."));
        ui_->main->set_ab_device_modal_open(true);
      } else {
        ui_->main->set_ab_error_text("");
        ui_->main->set_ab_device_modal_id(0);
        ui_->main->set_ab_device_modal_folder_index(0);
        ui_->main->set_ab_device_modal_name(UiText(name_str.empty() ? FormatPeerId(rid.c_str()) : name_str));
        ui_->main->set_ab_device_modal_device_id(UiText(FormatPeerId(rid.c_str())));
        ui_->main->set_ab_device_modal_password("");
        ui_->main->set_ab_device_modal_has_existing_password(false);
        ui_->main->set_ab_device_modal_notes("");
        ui_->main->set_ab_device_modal_open(true);
      }
    }
  });
  main->on_install_local_remote_printer([this] {
    if (!ui_ || ui_->local_printer_installing.exchange(true)) return;
    std::thread([this]() {
      std::string err;
      RemotePrintManager::RequestInstallVirtualPrinterElevated(&err);
      ui_->local_printer_installing.store(false);
    }).detach();
  });
#ifdef __APPLE__
  main->set_macos_uninstall_available(true);
  main->on_uninstall_macos_app([this] {
    if (config_center_ && config_center_->IsExitLockEnabled() && ui_) {
      ui_->exit_lock_pending_uninstall = true;
      ui_->main->set_exit_lock_prompt_input("");
      ui_->main->set_exit_lock_prompt_error("Ingresa la clave de protección para desinstalar.");
      ui_->main->set_exit_lock_prompt_open(true);
      return;
    }
    std::thread([]() {
      if (std::filesystem::exists("/Applications/Desinstalar Torobyte Remoto.app")) {
        std::system("open \"/Applications/Desinstalar Torobyte Remoto.app\" &");
      } else if (std::filesystem::exists("/Applications/Desinstalar Torobyte Remote.app")) {
        std::system("open \"/Applications/Desinstalar Torobyte Remote.app\" &");
      } else {
        std::system(
            "osascript -e 'display dialog \"¿Deseas desinstalar Torobyte Remote y eliminar todas sus configuraciones, caché, registros e impresora virtual?\" "
            "with title \"Desinstalar Torobyte Remote\" buttons {\"Cancelar\", \"Desinstalar todo\"} default button \"Cancelar\" with icon caution' "
            "&& osascript -e 'do shell script \"pkill -x CrossDesk || true; pkill -x Torobyte\\\\ Remote || true; "
            "rm -rf /Applications/Torobyte\\\\ Remote.app /Applications/Torobyte\\\\ Remote\\\\ Host.app /Applications/Desinstalar\\\\ Torobyte\\\\ Remote.app "
            "/Library/Audio/Plug-Ins/HAL/CrossDeskMicrophone.driver /usr/libexec/cups/backend/torobyte-print /Users/Shared/TorobyteRemotePrintSpool; "
            "lpadmin -x Torobyte_Remote_Printer 2>/dev/null || true; "
            "rm -rf $HOME/.config/CrossDesk $HOME/.cache/CrossDesk $HOME/Library/Logs/CrossDesk $HOME/Library/LaunchAgents/CrossDesk.plist; "
            "security delete-generic-password -s \\\"CrossDesk Saved Passwords\\\" 2>/dev/null || true; "
            "security delete-generic-password -s \\\"CrossDesk Connection\\\" 2>/dev/null || true; "
            "security delete-generic-password -s \\\"CrossDesk Windows Unlock\\\" 2>/dev/null || true\" with administrator privileges' &");
      }
    }).detach();
  });
#endif
  main->on_refresh_password([this] {
    const auto password = GenerateRandomPassword(password_saved_);
    if (!password) {
      LOG_ERROR("Could not generate a random password");
      offline_warning_text_ = localization::failed[localization_language_index_];
      show_offline_warning_window_ = true;
      return;
    }
    if (ui_) {
      ui_->last_random_password_rotation = std::chrono::steady_clock::now();
      ui_->random_password_rotation_armed = true;
    }
    RequestPasswordChange(*password);
  });
  main->on_lan_select_address([this, main](slint::SharedString address) {
    if (!LanAvailable()) {
      main->set_lan_endpoint_error(UiText(lan_error_.empty() ? "Busy" : lan_error_));
      return false;
    }
    try {
      lan_->identity().SelectAddress(std::string(address));
      const auto port =
          UiText(std::to_string(lan_->PortFor(std::string(address))));
      main->set_lan_listener_ip(address);
      main->set_lan_listener_ipv6(std::string(address).find(':') !=
                                  std::string::npos);
      main->set_lan_listener_port(port);
      main->set_lan_local_port(port);
      main->set_lan_port_dirty(false);
      main->set_lan_endpoint_error("");
      return true;
    } catch (const std::exception& error) {
      main->set_lan_endpoint_error(UiText(error.what()));
      return false;
    }
  });
  main->on_lan_configure([this, main](slint::SharedString address,
                                      slint::SharedString port) {
    if (!LanAvailable()) {
      main->set_lan_endpoint_error(UiText(lan_error_.empty() ? "Busy" : lan_error_));
      return false;
    }
    try {
      const auto port_number = lan::ParsePort(std::string(port));
      lan_->Configure(std::string(address), port_number);
      const auto normalized_port = UiText(std::to_string(port_number));
      main->set_lan_listener_ip(address);
      main->set_lan_listener_ipv6(std::string(address).find(':') !=
                                  std::string::npos);
      main->set_lan_listener_port(normalized_port);
      main->set_lan_local_port(normalized_port);
      main->set_lan_port_dirty(false);
      lan_error_.clear();
      main->set_lan_endpoint_error("");
      return true;
    } catch (const std::exception& error) {
      main->set_lan_endpoint_error(UiText(error.what()));
      return false;
    }
  });
  main->on_lan_reset_password([this] {
    if (LanAvailable()) {
      lan_error_.clear();
      lan_->ResetPassword();
    }
  });
  main->on_lan_copy_text([this](slint::SharedString value) {
    if (!SDL_SetClipboardText(std::string(value).c_str())) {
      lan_error_ = "Cannot copy text";
      return false;
    }
    return true;
  });
  main->on_lan_prepare_connect([this, main, gallery_window](slint::SharedString endpoint, bool use_saved_password) {
    if (ui_->Window(!gallery_window)->get_lan_open() || lan_connecting_)
      return UiText("Busy");
    try {
      const auto [address, port] = lan::ParseEndpoint(Trim(std::string(endpoint)), 52888);
      if (!LanAvailable()) return UiText(lan_error_.empty() ? "Busy" : lan_error_);
      lan_expected_key_.clear();
      lan_saved_password_ = false;
      main->set_lan_key_change("");
      main->set_lan_prompt_endpoint(UiText(lan::FormatEndpoint(address, port)));
      main->set_lan_remote_address(UiText(address));
      main->set_lan_remote_port(UiText(std::to_string(port)));
      main->set_lan_retry_after(lan_->RetryAfter(address, port));
      // History is newest first. Match both address and port, and only use
      // the latest matching record when an endpoint has been reused.
      for (const auto& [_, recent] : recent_connections_) {
        if (recent.lan.address != address ||
            recent.lan.port != port)
          continue;
        lan_expected_key_ = recent.lan.fingerprint;
        const auto origin = gallery_window ? Thumbnail::ConnectionOrigin::Background
                                           : Thumbnail::ConnectionOrigin::Foreground;
        const auto password = use_saved_password && recent.remember_password
            ? thumbnail_->LoadConnectionPassword(recent.remote_id, origin, lan_expected_key_) : "";
        if (!password.empty()) {
          lan_saved_password_ = true;
          main->set_lan_access_password(UiText(password));
          main->set_lan_remember_password(true);
        }
        break;
      }
      lan_error_.clear();
      main->set_lan_message("");
      return slint::SharedString{};
    } catch (const std::exception& error) {
      return UiText(error.what());
    }
  });
  main->on_lan_cancel_connect([this, main] {
    if (lan_ && lan_connecting_) lan_->Close(lan_connecting_);
    lan_connecting_.reset();
    main->set_lan_connecting(false);
    lan_error_.clear();
    main->set_lan_message("");
  });
  main->on_lan_connect([this, main](slint::SharedString address,
                              slint::SharedString port,
                              slint::SharedString password, bool remember) {
    try {
      ConnectLan(std::string(address), lan::ParsePort(std::string(port)),
                 std::string(password), remember, main->get_gallery_mode());
      if (lan_connecting_) main->set_lan_key_change("");
    } catch (const std::exception& error) {
      lan_error_ = error.what();
    }
    main->set_lan_connecting(lan_connecting_ != nullptr);
    main->set_lan_message(UiText(lan_error_));
  });
  main->on_connect_requested(
      [this](slint::SharedString id) { ConnectFromUi(std::string(id)); });
  main->on_open_address_book([this] { OpenAddressBookWindow(); });
  main->on_format_remote_id([](slint::SharedString value) {
    return UiText(FormatRemotePeerIdInput(std::string_view(value)));
  });
  main->on_recent_connect(
      [this](slint::SharedString id) { ConnectFromUi(std::string(id)); });
  main->on_recent_disconnect([this](slint::SharedString id) {
    const std::string remote_id(id);
    if (auto props = FindRemoteSession(remote_id);
        props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !props->closing_) {
      DisconnectSession(props->remote_id_);
      SyncMainWindow();
    }
  });
  main->on_recent_edit_alias(
      [this](slint::SharedString id, slint::SharedString alias) {
        const std::string remote_id(id);
        const std::string trimmed = Trim(std::string(alias));
        if (trimmed.empty()) {
          settings_.EraseRecentConnectionAlias(remote_id);
        } else {
          settings_.SetRecentConnectionAlias(remote_id, trimmed);
        }
        settings_.SaveRecentConnectionAliases();
        reload_recent_connections_ = true;
        ui_->gallery_synced = {};
      });
  main->on_save_recent_password([this](slint::SharedString id, bool lock_screen,
                                       slint::SharedString input) -> slint::SharedString {
    const auto error = [this](const char* message) {
      return UiText(localization::Literal(message, localization_language_index_));
    };
    const std::string remote_id(id);
    const auto row = std::find_if(recent_connections_.begin(), recent_connections_.end(),
        [&](const auto& entry) {
          return entry.second.remote_id == remote_id && entry.second.controller_id.empty();
        });
    if (!thumbnail_ || row == recent_connections_.end())
      return error("无法保存密码，请检查系统凭据库后重试。");
    unlock::Secret password;
    password.text.assign(input.data(), input.size());
    if (lock_screen) {
      if ((row->second.platform != HostPlatform::Windows && row->second.platform != HostPlatform::Linux &&
           row->second.platform != HostPlatform::Unknown) ||
          !unlock::EditPassword(thumbnail_->UnlockHistoryKey(remote_id), password))
        return error("无法保存密码，请检查系统凭据库后重试。");
    } else {
      if (!row->second.lan.address.empty() && !lan::ValidPassword(password.text))
        return error("访问密码必须为 6 位英文字母或数字，区分大小写。");
      if (password.text.empty() || password.text.size() > 32 ||
          password.text.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != std::string::npos)
        return error("请输入 1–6 位英文字母或数字密码");
      const auto result = thumbnail_->EditConnectionPassword(remote_id, password.text);
      if (result == Thumbnail::PasswordEditResult::MissingFingerprint)
        return error("请先通过此域名连接并勾选「保存密码」，以确认设备身份。");
      if (result != Thumbnail::PasswordEditResult::Saved)
        return error("无法保存密码，请检查系统凭据库后重试。");
      ReloadRecentConnections();
    }
    return {};
  });
  main->on_recent_delete([this](slint::SharedString id) {
    const std::string remote_id(id);
    const auto connection = std::find_if(
        recent_connections_.begin(), recent_connections_.end(),
        [&](const auto& entry) { return entry.second.remote_id == remote_id; });
    if (connection != recent_connections_.end()) {
      if (thumbnail_->DeleteThumbnail(connection->first) != 0) return;
      if (ui_->gallery.HasAssignments(remote_id) && !ui_->gallery.Contains(remote_id)) {
        auto updated = ui_->gallery;
        updated.Forget(remote_id);
        if (updated.Save(ui_->gallery_path)) ui_->gallery = std::move(updated);
      }
      settings_.EraseRecentConnectionAlias(remote_id);
      settings_.SaveRecentConnectionAliases();
      reload_recent_connections_ = true;
    }
  });
  main->on_browse_save_path([this, main, gallery_window] {
    const auto& title =
        localization::file_transfer_save_path[localization_language_index_];
#if _WIN32
    if (exit_ || ui_->file_dialog_open) return;
    const HWND owner = main->window().win32_hwnd();
    if (!owner) return;
    try {
      std::stop_source stop;
      std::packaged_task<std::string()> select(
          [owner, title, initial_folder = std::string(main->get_file_save_path()),
           token = stop.get_token()] {
            return ChooseWindowsFolder(owner, title, initial_folder, token);
          });
      auto result = select.get_future();
      std::thread(std::move(select)).detach();
      ui_->receive_folder_dialog.emplace(gallery_window, std::move(stop),
                                         std::move(result));
      main->set_receive_folder_pending(true);
      ui_->file_dialog_open = true;
    } catch (const std::system_error& error) {
      LOG_WARN("Failed to start the Windows folder picker: {}", error.what());
    }
#else
    (void)gallery_window;
    const char* folder = tinyfd_selectFolderDialog(
        title.c_str(),
        file_transfer_save_path_buf_[0] ? file_transfer_save_path_buf_
                                        : nullptr);
    if (folder) {
      main->set_file_save_path(folder);
    }
#endif
  });
  BindTrustedDeviceCallbacks(gallery_window);
  main->on_toggle_host_autostart([this, main](bool enabled) {
#if !defined(__OHOS__)
    if (!config_center_) return;
#ifdef _WIN32
    std::string autostart_error;
    const bool ok = SetGuiAutostart(enabled, autostart_error);
#else
    const bool ok = config_center_->SetAutostart(enabled) == 0;
#endif
    enable_autostart_ = config_center_->IsEnableAutostart();
    enable_autostart_last_ = enable_autostart_;
    for (const auto& window : {ui_->main, ui_->wall}) {
      window->set_autostart_enabled(enable_autostart_);
    }
    if (!ok) {
#ifdef _WIN32
      const auto& translated = localization::Literal(autostart_error, localization_language_index_);
      main->set_autostart_warning(UiText(translated.empty() ? autostart_error : translated));
#else
      main->set_autostart_warning(UiText(
          localization::Literal("保存失败，请重试", localization_language_index_)));
#endif
    } else {
      main->set_autostart_warning("");
    }
#else
    (void)enabled;
    (void)main;
#endif
  });
  main->on_save_settings([this, main] {
    return SaveSettingsFromUi(main->get_gallery_mode());
  });
  main->on_cancel_settings([this, main] {
    ResetSettingsUi(main->get_gallery_mode());
  });
#if defined(__OHOS__)
  main->on_refresh_autostart_status([] { RefreshHarmonyAutostartStatus(); });
#endif
  main->on_save_self_hosted_settings([this, main] {
    // Stage the endpoint until the surrounding settings dialog is confirmed.
    return ValidateSelfHostedSettingsFromUi(main->get_gallery_mode());
  });
  main->on_cancel_self_hosted_settings([this, main] {
    main->set_self_host_settings_error("");
    const std::string host = config_center_->GetSignalServerHost();
    main->set_server_host(UiText(host));
    const int signal_port = config_center_->GetSignalServerPort();
    main->set_server_port(signal_port > 0
                                   ? UiText(std::to_string(signal_port))
                                   : slint::SharedString{});
  });
  main->on_cancel_update([this] {
#if CROSSDESK_HAS_UPDATER
    if (updater_ && updater_->busy()) updater_->Cancel();
#endif
  });
  main->on_open_manual_download([this] {
    const auto& latest = update_checker_->latest();
    OpenUrl(latest && !latest->download_url.empty()
                ? latest->download_url
                : "https://github.com/torobyte/torobyte-remote/releases");
  });
  main->on_open_download([this, main] {
#if CROSSDESK_HAS_UPDATER
    const auto& latest = update_checker_->latest();
    if (updater_ && updater_->busy()) return;
    if (updater_ && latest && updater_->Available(latest->update_envelope)) {
      main->set_about_open(false);
      main->set_update_open(true);
      main->set_update_confirm_open(true);
      return;
    }
#endif
    main->invoke_open_manual_download();
  });
  main->on_confirm_update([this, main] {
    if (!main->get_update_confirm_open()) return;
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_update_confirm_open(false);
#if CROSSDESK_HAS_UPDATER
    const auto& latest = update_checker_->latest();
    if (!updater_ || updater_->busy() || !latest ||
        !updater_->Available(latest->update_envelope)) return;
    updater_->Start(latest->update_envelope);
    // Disable both windows immediately, before the next polling tick.
    for (const auto& window : {ui_->main, ui_->wall}) {
      window->set_update_install_busy(updater_->busy());
      window->set_update_install_failed(
          updater_->state() == updater::Controller::State::Failed);
      window->set_update_install_status("");
    }
#endif
  });
  about::Populate(ui_->Window(gallery_window));
  main->on_open_about_link([this](slint::SharedString url) {
    const std::string link(url);
    if (link.starts_with("https://")) OpenUrl(link);
  });
  main->on_open_website([this] { OpenUrl("https://github.com/torobyte/torobyte-remote"); });
  main->on_open_vb_cable_website([this] { OpenUrl("https://vb-audio.com/Cable/"); });
  main->on_open_feedback_github([this, main] {
    if (!OpenUrl("https://github.com/torobyte/torobyte-remote/issues/new/choose")) {
      main->set_feedback_succeeded(false);
      main->set_feedback_status(UiText(localization::Literal(
          "无法打开浏览器，请访问 GitHub 项目页面。", localization_language_index_)));
    }
  });
  main->on_export_diagnostic_logs([this] { ExportDiagnosticLogs(); });
  main->on_open_afdian_sponsor([this] {
    OpenUrl("https://afdian.com/a/kunkundi");
  });
  main->on_open_github_sponsor([this] {
    OpenUrl("https://github.com/sponsors/kunkundi");
  });
  main->on_open_kofi_sponsor([this] {
    OpenUrl("https://ko-fi.com/kunkundi");
  });
  main->on_dismiss_release_welcome([this] {
    ui_->main->set_release_welcome_open(false);
    // Retry if the initial write failed while the dialog was on screen.
    if (config_center_->GetLastPresentedRelease() != CROSSDESK_VERSION &&
        config_center_->SetLastPresentedRelease(CROSSDESK_VERSION) != 0) {
      LOG_WARN("Could not persist the displayed release version");
    }
  });
  main->on_check_for_updates([this] {
    update_checker_->RequestCheck();
    SyncMainWindow();
  });
  main->on_connection_cancel([this] {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    if (!props) {
      show_connection_status_window_ = false;
      return;
    }
    DisconnectSession(props->remote_id_);
    re_enter_remote_id_ = true;
    show_connection_status_window_ = false;
  });
  main->on_connection_acknowledge([this] {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    if (props) {
      const MiniRtcConnectionStatus status = props->connection_status_.load();
      if (status == MiniRtcConnectionStatus::MiniRtcConnectionNoSuchTransmissionId ||
          status == MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable) {
        DisconnectSession(props->remote_id_);
        re_enter_remote_id_ = true;
      }
    }
    show_connection_status_window_ = false;
  });
  main->on_connection_submit_password([this](slint::SharedString value,
                                             bool remember) {
    const auto props = FindRemoteSession(ui_->connection_dialog_remote_id);
    const std::string password(value);
    if (!props || password.empty() || password.size() > 32) {
      return;
    }
    if (!props->connection_auth_.Begin(password)) return;
    std::memset(props->remote_password_, 0, sizeof(props->remote_password_));
    std::memcpy(props->remote_password_, password.data(), password.size());
    props->remember_password_ = remember;
    props->rejoin_ = true;
    need_to_rejoin_ = true;
  });
  main->on_open_permissions([this, main] {
#ifdef __APPLE__
    mac_permission_dialog_dismissed_ = false;
    mac_permission_dialog_requested_ = true;
    show_request_permission_window_ = true;
    if (main->get_gallery_mode()) ShowMainWindow();
#endif
  });
  main->on_dismiss_permissions([this] {
#ifdef __APPLE__
    mac_permission_dialog_dismissed_ = true;
    mac_permission_dialog_requested_ = false;
    show_request_permission_window_ = false;
#endif
  });
  main->on_retry_permission_migration([this] {
#ifdef __APPLE__
    StartMacPermissionMigration(true);
#endif
  });
  main->on_request_screen_recording_permission([this] {
#ifdef __APPLE__
    OpenScreenRecordingPreferences();
    mac_screen_recording_permission_requested_ = true;
    RefreshMacPermissionStatus(true);
#endif
  });
  main->on_install_virtual_microphone([this] {
#ifdef __APPLE__
    OpenMacMicrophoneInstaller();
#endif
  });
  main->on_request_accessibility_permission([this] {
#ifdef __APPLE__
    OpenAccessibilityPreferences();
    mac_accessibility_permission_requested_ = true;
    RefreshMacPermissionStatus(true);
#endif
  });
  main->on_open_portable_service([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    if (portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::installing) return;
    JoinPortableWindowsServiceInstallThread();
    portable_service_prompt_checked_ = false;
    CheckPortableWindowsService();
    portable_service_needs_repair_ =
        portable_service_needs_repair_ || portable_service_installed_;
    portable_service_install_state_.store(PortableServiceInstallState::idle,
                                          std::memory_order_release);
    show_portable_service_install_window_ = true;
    ShowMainWindow();
#endif
  });
  main->on_install_portable_service([this, main] {
#if _WIN32 && CROSSDESK_PORTABLE
    portable_service_do_not_remind_ = false;
    main->set_portable_service_do_not_remind(false);
    if (main->get_gallery_mode()) ui_->main->show();
    StartPortableWindowsServiceInstall();
#endif
  });
  main->on_cancel_portable_service([this, main] {
#if _WIN32 && CROSSDESK_PORTABLE
    if (portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::installing) {
      return;
    }
    portable_service_do_not_remind_ =
        main->get_portable_service_do_not_remind();
    if (portable_service_do_not_remind_ && !portable_service_needs_repair_) {
      portable_service_prompt_suppressed_ = true;
      config_center_->SetPortableServicePromptSuppressed(true);
      show_portable_service_prompt_suppressed_window_ = true;
    }
    show_portable_service_install_window_ = false;
#endif
  });
  main->on_acknowledge_portable_service([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    show_portable_service_install_window_ = false;
    portable_service_installed_ =
        portable_service_install_state_.load(std::memory_order_acquire) ==
        PortableServiceInstallState::succeeded;
    JoinPortableWindowsServiceInstallThread();
#endif
  });
  main->on_acknowledge_portable_service_suppressed([this] {
#if _WIN32 && CROSSDESK_PORTABLE
    show_portable_service_prompt_suppressed_window_ = false;
#endif
  });
}

bool GuiApplication::SaveClipboardSyncSetting(bool enabled) {
  if (config_center_->IsClipboardSyncEnabled() == enabled) return true;
  if (config_center_->SetClipboardSyncEnabled(enabled) != 0) return false;
  clipboard_.SetSyncEnabled(enabled);
  for (const auto& window : {ui_->main, ui_->wall})
    window->set_clipboard_sync_enabled(enabled);
  for (auto& [_, view] : ui_->streams) {
    view.window->set_clipboard_globally_enabled(enabled);
    view.window->set_clipboard_save_error("");
  }
  return true;
}

void GuiApplication::SyncMacosModifierSwapSetting() {
  const bool saved = config_center_->IsSwapMacosCtrlCmd();
  for (const auto& main : {ui_->main, ui_->wall})
    main->invoke_sync_swap_macos_ctrl_cmd(saved);
  for (auto& [_, view] : ui_->streams)
    view.window->set_swap_macos_ctrl_cmd(saved);
}

void GuiApplication::BindStreamCallbacks(StreamView& view) {
  auto& stream = view.window;
  stream->set_session_unlock_can_save(unlock::VaultAvailable());
  stream->on_submit_session_unlock([this, &view](slint::SharedString text, bool remember) {
    if (text.size() > 1024) return;
    auto password = std::make_shared<unlock::Secret>();
    password->text.assign(text.data(), text.size());
    SubmitSessionUnlock(view.session, std::move(password), remember);
  });
  stream->on_cancel_session_unlock([&view] {
    auto& state = view.session->unlock_;
    std::lock_guard lock(state.mutex);
    state.to_save.reset();
    state.saved.reset();
    state.step = unlock::Step::done;
    state.notice.clear();
  });
#if defined(__APPLE__)
  stream->on_fullscreen_video_inset([&view](float width, float height) {
    return StreamWindowVideoTransitionInset(view.window->window().appkit_view(), width, height);
  });
#endif
#ifndef __OHOS__
  stream->set_sensitivity_capture_enabled(true);
  stream->on_toggle_game_mode([this, &view] {
    if (view.window->get_game_mode_enabled()) {
      EndGameMouse(view);
      return;
    }
    if (!view.session->relative_mouse_supported_ || !AcceptStreamInput(view)) return;
    ReleasePressedMouseButtons();
    view.window->invoke_reset_pressed_input();
    keyboard_.TakeEscapePress();
    ResetPointerMotion();
    view.window->set_game_mode_enabled(true);
  });
  stream->on_capture_game_mouse([this, &view](float x, float y) {
    if (!AcceptStreamInput(view) || !view.window->get_game_mode_enabled() ||
        !view.session->relative_mouse_supported_) return;
    // Capture begins over the actual video, even with custom desktop pointer gain.
    if (!MapRemotePointer(*view.session, x, y, false)) return;
    if (!view.window->window().set_relative_mouse_capture(true)) {
      EndGameMouse(view);
      view.window->invoke_show_drop_error(UiText(localization::Literal(
          "无法捕获游戏鼠标", localization_language_index_)));
      return;
    }
    view.game_motion = {};
    view.window->set_game_mouse_active(true);
  });
#endif
  stream->on_pointer_left_video([&view] {
    using Capture = StreamView::SensitivityCapture;
    if (view.sensitivity_capture == Capture::Unavailable ||
        view.sensitivity_capture == Capture::HandoffInside) {
      view.sensitivity_capture = Capture::Ready;
      view.sensitivity_motion = {};
    }
  });
  stream->on_native_cursor_changed([&view] { view.SyncNativeCursor(); });
  stream->on_place_control_pointer([&view](float x, float y) {
    return PlaceStreamControlPointer(view.window->window(), x, y);
  });
  stream->set_clipboard_globally_enabled(config_center_->IsClipboardSyncEnabled());
  stream->set_clipboard_enabled(view.session->clipboard_sync_enabled_.load());
  const auto populate_printers = [this, &view]() {
    const bool english = localization_language_index_ == 1;
    const auto printers = RemotePrintManager::ListLocalPrinters();
    const std::string saved_printer =
        config_center_ ? config_center_->GetDefaultLocalPrinter() : std::string();
    std::vector<slint::SharedString> labels;
    labels.push_back(UiText(english ? "Default printer" : "Impresora predeterminada"));
    labels.push_back(UiText(english ? "Open preview / print dialog" : "Abrir vista previa / diálogo"));
    int current_index = (saved_printer == "__preview__") ? 1 : 0;
    for (size_t i = 0; i < printers.size(); ++i) {
      labels.push_back(UiText(printers[i]));
      if (!saved_printer.empty() && saved_printer == printers[i]) {
        current_index = static_cast<int>(i) + 2;
      }
    }
    {
      std::lock_guard lock(view.session->remote_print_mutex_);
      view.session->remote_print_printers_ = printers;
      view.session->remote_print_target_index_ = current_index;
    }
    view.window->set_remote_print_targets(
        std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(labels)));
    view.window->set_remote_print_target_index(current_index);
  };
  stream->set_is_english(localization_language_index_ == 1);
  stream->set_remote_print_enabled(view.session->remote_print_enabled_.load());
  populate_printers();
  LoadPeerChatHistoryIntoSession(view.session);
  stream->on_toggle_remote_print([&view](bool enabled) {
    view.session->remote_print_enabled_.store(enabled);
  });
  stream->on_select_remote_print_target([this, &view](int index) {
    const int safe_idx = index >= 0 ? index : 0;
    std::string chosen;
    {
      std::lock_guard lock(view.session->remote_print_mutex_);
      view.session->remote_print_target_index_ = safe_idx;
      if (safe_idx == 1) {
        chosen = "__preview__";
      } else if (safe_idx >= 2 &&
                 static_cast<size_t>(safe_idx - 2) < view.session->remote_print_printers_.size()) {
        chosen = view.session->remote_print_printers_[static_cast<size_t>(safe_idx - 2)];
      }
    }
    if (config_center_) {
      config_center_->SetDefaultLocalPrinter(chosen);
    }
    // Keep Settings and any other open stream windows in sync with the new default.
    if (ui_) {
      int main_idx = (chosen == "__preview__") ? 1 : 0;
      if (!chosen.empty() && chosen != "__preview__") {
        for (size_t i = 0; i < ui_->local_printer_names.size(); ++i) {
          if (ui_->local_printer_names[i] == chosen) {
            main_idx = static_cast<int>(i) + 2;
            break;
          }
        }
      }
      ui_->main->set_local_printer_index(main_idx);
      for (auto& [_, sv] : ui_->streams) {
        if (!sv.session || sv.session == view.session) continue;
        int other_idx = (chosen == "__preview__") ? 1 : 0;
        {
          std::lock_guard lock(sv.session->remote_print_mutex_);
          if (!chosen.empty() && chosen != "__preview__") {
            for (size_t i = 0; i < sv.session->remote_print_printers_.size(); ++i) {
              if (sv.session->remote_print_printers_[i] == chosen) {
                other_idx = static_cast<int>(i) + 2;
                break;
              }
            }
          }
          sv.session->remote_print_target_index_ = other_idx;
        }
        sv.window->set_remote_print_target_index(other_idx);
      }
    }
  });
  stream->on_refresh_remote_printers([this, &view, populate_printers] {
    populate_printers();
    SendSessionControlJson(view.session, {{"type", "torobyte_query_printer"}});
  });
  stream->on_install_remote_printer([this, &view] {
    {
      std::lock_guard lock(view.session->remote_print_mutex_);
      view.session->remote_printer_installing_ = true;
    }
    SendSessionControlJson(view.session, {{"type", "torobyte_install_printer"}});
  });
  stream->on_toggle_remote_wallpaper([this, &view](bool enabled) {
    view.session->remote_wallpaper_hidden_.store(enabled);
    SendSessionControlJson(view.session, {{"type", "torobyte_wallpaper"}, {"hidden", enabled}});
  });
  stream->on_send_chat_message([this, &view](slint::SharedString value) {
    SendControllerChatMessage(view.session, std::string(value));
  });
  stream->on_mark_chat_read([&view] {
    std::lock_guard lock(view.session->chat_mutex_);
    view.session->chat_unread_count_ = 0;
  });
  stream->on_start_voice_call([this, &view] {
    StartControllerSupportCall(view.session, false);
  });
  stream->on_start_video_call([this, &view] {
    StartControllerSupportCall(view.session, true);
  });
  stream->on_accept_call([this, &view](bool with_video) {
    AcceptControllerSupportCall(view.session, with_video);
  });
  stream->on_end_call([this, &view] {
    EndControllerSupportCall(view.session, true);
  });
  stream->on_toggle_call_mic([&view] {
    view.session->support_call_.SetMicEnabled(!view.session->support_call_.IsMicEnabled());
  });
  stream->on_toggle_call_cam([&view] {
    const bool want = !view.session->support_call_.IsCamEnabled();
    if (!view.session->support_call_.SetCamEnabled(want)) {
      std::lock_guard lock(view.session->call_ui_mutex_);
      view.session->call_status_text_ = view.session->support_call_.LastError();
    }
  });
  stream->on_set_call_bg_mode([this, &view](int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    if (config_center_) config_center_->SetCallBgMode(clamped);
    if (ui_) ui_->main->set_call_bg_mode(clamped);
    view.session->support_call_.SetVideoBgMode(static_cast<VideoBgMode>(clamped));
  });
  stream->on_pick_call_bg_image([this, session = view.session] {
    OpenFileDialog(
        localization_language_index_ == 1 ? "Select camera background image"
                                          : "Seleccionar imagen de fondo para cámara",
        [this, session](std::string path) {
          if (path.empty() || !thumbnail_) return;
          std::vector<unsigned char> rgba;
          int w = 0, h = 0;
          if (thumbnail_->DecodeImage(std::filesystem::path(path), 192, 144, &rgba, &w, &h) &&
              session->support_call_.SetCustomBackgroundRgba(w, h, rgba.data())) {
            if (config_center_) {
              config_center_->SetCallBgImagePath(path);
              config_center_->SetCallBgMode(2);
            }
            if (ui_ && ui_->account_session) {
              const auto [host, port] = ActiveAccountServer();
              const std::string token = ui_->account_session->token;
              std::thread([host, port, token, path] {
                try {
                  std::ifstream in(std::filesystem::path(path), std::ios::binary);
                  std::string bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
                  if (!bytes.empty() && bytes.size() <= 3 * 1024 * 1024) {
                    static constexpr char kB64[] =
                        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                    std::string b64;
                    b64.reserve(((bytes.size() + 2) / 3) * 4);
                    size_t i = 0;
                    while (i < bytes.size()) {
                      uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
                      bool h2 = i < bytes.size();
                      if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
                      bool h3 = i < bytes.size();
                      if (h3) v |= static_cast<unsigned char>(bytes[i++]);
                      b64.push_back(kB64[(v >> 18) & 63]);
                      b64.push_back(kB64[(v >> 12) & 63]);
                      b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
                      b64.push_back(h3 ? kB64[v & 63] : '=');
                    }
                    account::SaveUserPreferences(
                        host, port, token,
                        {{"call_bg_mode", 2},
                         {"call_bg_image_name", std::filesystem::path(path).filename().string()},
                         {"call_bg_image_b64", b64}});
                  }
                } catch (...) {}
              }).detach();
            }
            if (ui_) {
              ui_->main->set_call_bg_mode(2);
              ui_->main->set_call_bg_image_name(
                  UiText(std::filesystem::path(path).filename().string()));
            }
            std::lock_guard lock(session->call_ui_mutex_);
            session->call_status_text_ =
                localization_language_index_ == 1 ? "Custom camera background applied"
                                                  : "Fondo personalizado aplicado";
          } else {
            std::lock_guard lock(session->call_ui_mutex_);
            session->call_status_text_ =
                localization_language_index_ == 1 ? "Unsupported image format (use PNG or JPG)"
                                                  : "Formato no compatible (usa PNG o JPG)";
          }
        });
  });
  stream->on_remote_system_action([this, &view](slint::SharedString action) {
    SendRemoteSystemAction(view.session, std::string(action));
  });
  stream->on_submit_win_logon([this, &view](slint::SharedString user,
                                            slint::SharedString pass) {
    const auto props = view.session;
    const std::string username(user);
    const std::string password(pass);
    if (!props || password.empty()) return;
    // If native Windows unlock offer is active and no alternate username was specified,
    // use the native crossdesk_unlock.dll Credential Provider directly.
    if (username.empty()) {
      bool has_unlock_offer = false;
      {
        std::lock_guard lock(props->unlock_.mutex);
        has_unlock_offer = (props->unlock_.step == unlock::Step::prompt);
      }
      if (has_unlock_offer) {
        auto secret = std::make_shared<unlock::Secret>();
        secret->text = password;
        SubmitSessionUnlock(props, std::move(secret), false);
        return;
      }
    }
    // Otherwise: send Ctrl+Alt+Del (SAS) to lift the Windows Server reception curtain,
    // then inject credentials directly into winsta0\Winlogon via the session helper.
    SendRemoteSystemAction(props, "send_sas");
    {
      std::lock_guard lock(props->call_ui_mutex_);
      props->action_feedback_text_ = localization_language_index_ == 1
          ? "Sending Ctrl+Alt+Del and Windows credentials…"
          : "Enviando Ctrl+Alt+Supr y credenciales de Windows…";
    }
    std::weak_ptr<RemoteSession> weak_props = props;
    std::thread([this, weak_props, username, password] {
      auto send_action = [&](const std::shared_ptr<RemoteSession>& s, const RemoteAction& ra) {
        if (!s || s->closing_.load() ||
            s->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          return false;
        }
        const std::string wire = ra.to_json();
        if (auto parsed = nlohmann::json::parse(wire, nullptr, false); !parsed.is_discarded()) {
          SendSessionControlJson(s, parsed);
          return true;
        }
        return false;
      };
      auto send_key = [&](const std::shared_ptr<RemoteSession>& s, int vk) {
        RemoteAction down{};
        down.type = ControlType::keyboard;
        down.k.flag = KeyFlag::key_down;
        down.k.key_value = vk;
        send_action(s, down);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        RemoteAction up{};
        up.type = ControlType::keyboard;
        up.k.flag = KeyFlag::key_up;
        up.k.key_value = vk;
        send_action(s, up);
      };
      auto send_text = [&](const std::shared_ptr<RemoteSession>& s, const std::string& txt) {
        RemoteAction ta{};
        ta.type = ControlType::text_input;
        ta.text = txt;
        send_action(s, ta);
      };
      // Wait for Windows Server LogonUI to finish lifting the lock curtain after SAS.
      std::this_thread::sleep_for(std::chrono::milliseconds(900));
      auto s = weak_props.lock();
      if (!s || s->closing_.load()) return;
      if (!username.empty()) {
        send_text(s, username);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        send_key(s, 0x09);  // VK_TAB
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
      }
      send_text(s, password);
      std::this_thread::sleep_for(std::chrono::milliseconds(80));
      send_key(s, 0x0D);  // VK_RETURN
    }).detach();
  });
  stream->on_capture_screenshot([this, &view] {
    std::vector<unsigned char> nv12;
    int width = 0, height = 0;
    if (auto renderer = view.session->GetVideoRenderer();
        renderer && renderer->CopyLatestNv12(view.session->remote_id_, &nv12, &width, &height) &&
        width > 0 && height > 0) {
      // captured from native renderer
    } else {
      std::lock_guard lock(view.session->video_frame_mutex_);
      if (view.session->front_frame_ && !view.session->front_frame_->empty() &&
          view.session->video_width_ > 0 && view.session->video_height_ > 0) {
        nv12 = *view.session->front_frame_;
        width = view.session->video_width_;
        height = view.session->video_height_;
      }
    }
    const bool english = localization_language_index_ == 1;
    if (nv12.empty() || width <= 0 || height <= 0) {
      std::lock_guard lock(view.session->call_ui_mutex_);
      view.session->action_feedback_text_ = english ? "No video frame available yet" : "Aún no hay imagen disponible";
      return;
    }
    std::vector<uint8_t> bgr(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
    const uint8_t* y_plane = nv12.data();
    const uint8_t* uv_plane = nv12.data() + static_cast<size_t>(width) * static_cast<size_t>(height);
    if (libyuv::NV12ToRGB24(y_plane, width, uv_plane, width, bgr.data(), width * 3, width, height) != 0) {
      return;
    }
    std::filesystem::path save_dir;
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE"); up && *up) {
      save_dir = std::filesystem::path(up) / "Downloads";
    }
#else
    if (const char* home = std::getenv("HOME"); home && *home) {
      save_dir = std::filesystem::path(home) / "Downloads";
    }
#endif
    if (save_dir.empty()) save_dir = std::filesystem::temp_directory_path();
    std::error_code ec;
    std::filesystem::create_directories(save_dir, ec);
    const auto ts = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto out_path = save_dir / ("Torobyte_Captura_" + view.session->remote_id_ + "_" + std::to_string(ts) + ".bmp");
    const uint32_t row_stride = static_cast<uint32_t>((width * 3 + 3) & ~3);
    const uint32_t img_bytes = row_stride * static_cast<uint32_t>(height);
    const uint32_t file_size = 54 + img_bytes;
    unsigned char hdr[54]{};
    hdr[0] = 'B'; hdr[1] = 'M';
    std::memcpy(hdr + 2, &file_size, 4);
    const uint32_t offset = 54;
    std::memcpy(hdr + 10, &offset, 4);
    const uint32_t info_size = 40;
    std::memcpy(hdr + 14, &info_size, 4);
    const int32_t w32 = width;
    const int32_t h32 = -height;  // top-down DIB
    std::memcpy(hdr + 18, &w32, 4);
    std::memcpy(hdr + 22, &h32, 4);
    const uint16_t planes = 1, bpp = 24;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &img_bytes, 4);
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (out) {
      out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
      std::vector<uint8_t> pad(row_stride - static_cast<uint32_t>(width * 3), 0);
      for (int y = 0; y < height; ++y) {
        out.write(reinterpret_cast<const char*>(bgr.data() + static_cast<size_t>(y) * width * 3), width * 3);
        if (!pad.empty()) out.write(reinterpret_cast<const char*>(pad.data()), static_cast<std::streamsize>(pad.size()));
      }
      out.close();
      std::lock_guard lock(view.session->call_ui_mutex_);
      view.session->action_feedback_text_ =
          (english ? "Saved to Downloads: " : "Guardada en Descargas: ") + out_path.filename().string();
      view.window->invoke_show_drop_error(UiText(view.session->action_feedback_text_));
    }
  });
  stream->on_toggle_clipboard([this, &view] {
    if (view.session->view_only_ || !config_center_->IsClipboardSyncEnabled()) return;
    const auto& device = view.session->device_preference_key_;
    const bool enabled = !view.session->clipboard_sync_enabled_.load();
    if (config_center_->SetDeviceClipboardSyncEnabled(device, enabled) != 0) {
      view.window->set_clipboard_save_error(UiText(
          localization::Literal("保存失败，请重试", localization_language_index_)));
      return;
    }
    clipboard_.SetDeviceSyncEnabled(device, enabled);
    for (auto& [_, other] : ui_->streams) {
      if (other.session->device_preference_key_ == device) {
        other.window->set_clipboard_enabled(enabled);
        other.window->set_clipboard_save_error("");
      }
    }
  });
  stream->set_mouse_sensitivity_percent(config_center_->GetMouseSensitivityPercent());
  stream->set_wheel_sensitivity_percent(
      config_center_->GetWheelSensitivityPercent(view.session->device_preference_key_));
  stream->on_save_input_sensitivity([this, &view](int mouse, int wheel) {
    auto& window = view.window;
    const int old_mouse = config_center_->GetMouseSensitivityPercent();
    const auto& device = view.session->device_preference_key_;
    const int old_wheel = config_center_->GetWheelSensitivityPercent(device);
    if (mouse == old_mouse && wheel == old_wheel) return;
    if (config_center_->SetInputSensitivity(device, mouse, wheel) != 0) {
      window->set_mouse_sensitivity_percent(old_mouse);
      window->set_wheel_sensitivity_percent(old_wheel);
      window->set_sensitivity_error(UiText(localization::Literal(
          "保存失败，请重试", localization_language_index_)));
      return;
    }
    for (auto& [_, other] : ui_->streams) {
      if (mouse != old_mouse) other.window->set_mouse_sensitivity_percent(mouse);
      if (other.session->device_preference_key_ == device) {
        other.window->set_wheel_sensitivity_percent(wheel);
        other.window->set_sensitivity_error("");
      }
    }
    if (mouse != old_mouse) ResetPointerMotion();
  });
  stream->set_swap_macos_ctrl_cmd(config_center_->IsSwapMacosCtrlCmd());
  stream->on_save_swap_macos_ctrl_cmd([this, &view](bool enabled) {
    auto& window = view.window;
    const bool previous = config_center_->IsSwapMacosCtrlCmd();
    if (enabled == previous) return;
    if (config_center_->SetSwapMacosCtrlCmd(enabled) != 0) {
      window->set_swap_macos_ctrl_cmd(previous);
      window->set_sensitivity_error(UiText(localization::Literal(
          "保存失败，请重试", localization_language_index_)));
      return;
    }
    window->set_sensitivity_error("");
    SyncMacosModifierSwapSetting();
  });
  stream->on_dismiss_remote_update([&view] {
    std::lock_guard lock(view.session->remote_version_mutex_);
    view.session->remote_update_dismissed_ = true;
  });
  const auto close_window = [this, &view] {
    const auto& props = view.session;
    if (props->wall_managed_) {
      if (ui_->gallery_control_id.empty() && controlled_remote_id_ == props->remote_id_)
        ReleaseControl();
      if (microphone_target_ == props) StopMicrophone();
      props->stream_window_open_ = false;
    } else if (FindRemoteSession(props->remote_id_) == props ||
               (ui_ && ui_->auto_reconnects.contains(props->remote_id_))) {
      DisconnectSession(props->remote_id_);
    }
  };
  stream->window().on_close_requested([close_window] {
    close_window();
    // The next UI tick detaches the renderer and native chrome before hiding.
    return slint::CloseRequestResponse::KeepWindowShown;
  });
  stream->on_close_stream_window(close_window);
  stream->on_stream_title_drag([&view](int phase, float x, float y) {
    DragWindow(view.window, phase, x, y, view.drag);
  });
  stream->on_minimize_stream_window([&view] {
    view.ObserveWindowState();
#if defined(__APPLE__)
    MinimizeMacStreamWindow(view.window->window().appkit_view());
#else
    view.window->window().set_minimized(true);
#endif
  });
  stream->on_toggle_maximize_stream_window([&view] {
    view.ObserveWindowState();
    auto& window = view.window->window();
    const bool maximize = !window.is_maximized();
    view.window->set_window_maximized(maximize);
    window.set_maximized(maximize);
  });
  stream->on_open_display_window([this, &view](int tab) {
    const auto& session = view.session;
    if (tab < 0 || size_t(tab) >= view.tab_displays.size() || view.tab_displays.size() < 2 ||
        !session->display_windows_supported_ || session->closing_ ||
        session->connection_status_ != MiniRtcConnectionConnected) return;
    const int slot = view.tab_displays[tab];
    if (slot >= kMaxResolutionDisplays || view.display_windows.contains(slot)) return;
    if (slot == session->selected_display_) {
      const int next = view.tab_displays[tab == 0 ? 1 : tab - 1];
      if (!SwitchStreamDisplay(view, next)) return;
    }
    auto& display = view.display_windows[slot];
    display.frame = session->display_windows_.Open(slot);
    BindDisplayWindowInput(view, slot);
    display.window->window().set_minimized(false);
    display.window->show();
#if defined(__APPLE__)
    MacActivateWindow(display.window->window().appkit_view());
#elif defined(_WIN32)
    SetForegroundWindow(display.window->window().win32_hwnd());
#elif defined(__linux__) && !defined(__OHOS__)
    auto& native = display.window->window();
    if (native.wayland_surface()) {
      platform::ActivateWaylandWindow(native.wayland_display(), native.wayland_surface(), {});
    }
#endif
    SyncDisplayWindows(view);
  });
  stream->on_open_all_displays([this, &view] {
    if (!ui_ || !view.session || !view.session->display_windows_supported_ ||
        view.session->closing_) return;
    const int total = static_cast<int>(view.display_tab_model->row_count());
    const int active = view.window->get_selected_display();
    for (int i = 0; i < total; ++i) {
      if (i != active) {
        view.window->invoke_open_display_window(i);
      }
    }
  });
  stream->on_switch_display([this, &view](int tab) {
    if (tab >= 0 && size_t(tab) < view.tab_displays.size())
      SwitchStreamDisplay(view, view.tab_displays[tab]);
  });
  const auto send_privacy = [this, &view](bool relock) {
    const auto& props = view.session;
    if (!props->peer_ || props->view_only_ || (!relock && !props->control_mouse_) ||
        props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected) return;
    RemoteAction action{};
    action.type = ControlType::privacy_command;
    {
      std::lock_guard lock(props->privacy_status_mutex_);
      const auto& status = props->privacy_status_;
      const uint64_t now = SDL_GetTicks();
      const auto controls = GetPrivacyControlState(
          status, props->privacy_status_received_, props->privacy_command_pending_,
          now - props->privacy_status_tick_, now - props->privacy_command_tick_);
      const bool can_lock = props->privacy_status_received_ && status.supported &&
          now - props->privacy_status_tick_ <= 5000 &&
          (!props->privacy_command_pending_ || now - props->privacy_command_tick_ >= 15000);
      if (!props->privacy_desktop_available_ || !(relock ? can_lock : controls.can_toggle)) return;
      action.pc.flag = relock ? PrivacyCommandFlag::lock
          : controls.active ? PrivacyCommandFlag::disable : PrivacyCommandFlag::enable;
      action.pc.block_local_input = true;
      props->privacy_command_pending_ = true;
      props->privacy_command_tick_ = now;
      props->privacy_request_revision_ = status.revision;
    }
    // Always push the technician's latest privacy preferences (including custom image) right before enabling.
    if (config_center_ && action.pc.flag != PrivacyCommandFlag::disable) {
      const auto pmode = config_center_->GetPrivacyScreenMode();
      std::string tech_name;
      if (ui_ && ui_->account_session) {
        const auto& u = ui_->account_session->user;
        tech_name = u.display_name.empty() ? u.username : u.display_name;
      }
      SendSessionControlJson(props, {
          {"type", "torobyte_privacy_config"},
          {"show_text", config_center_->IsPrivacyShowText()},
          {"show_image", config_center_->IsPrivacyShowImage()},
          {"show_timer", config_center_->IsPrivacyShowTimer()},
          {"theme", config_center_->GetPrivacyTheme()},
          {"show_technician", config_center_->IsPrivacyShowTechnician()},
          {"technician_name", tech_name},
          {"allow_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
          {"custom_text", config_center_->GetPrivacyCustomText()},
          {"black_screen", pmode == PrivacyScreenMode::black},
          {"display_off", pmode == PrivacyScreenMode::display_off},
      });
      const std::string img_path = config_center_->GetPrivacyCustomImage();
      if (!img_path.empty()) {
        try {
          std::ifstream in(std::filesystem::path(img_path), std::ios::binary);
          std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
          if (!bytes.empty() && bytes.size() <= 3 * 1024 * 1024) {
            static constexpr char kB64[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string b64;
            b64.reserve(((bytes.size() + 2) / 3) * 4);
            size_t i = 0;
            while (i < bytes.size()) {
              uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
              bool h2 = i < bytes.size();
              if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
              bool h3 = i < bytes.size();
              if (h3) v |= static_cast<unsigned char>(bytes[i++]);
              b64.push_back(kB64[(v >> 18) & 63]);
              b64.push_back(kB64[(v >> 12) & 63]);
              b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
              b64.push_back(h3 ? kB64[v & 63] : '=');
            }
            const std::string fname = std::filesystem::path(img_path).filename().string();
            constexpr size_t kChunk = 32768;
            const int total = static_cast<int>((b64.size() + kChunk - 1) / kChunk);
            for (int idx = 0; idx < total; ++idx) {
              const size_t off = static_cast<size_t>(idx) * kChunk;
              const size_t len = std::min(kChunk, b64.size() - off);
              SendSessionControlJson(props, {
                  {"type", "torobyte_privacy_image_chunk"},
                  {"name", fname},
                  {"idx", idx},
                  {"total", total},
                  {"data", b64.substr(off, len)},
              });
            }
          }
        } catch (...) {}
      }
    }
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                              props->control_data_label_.c_str()) != 0) {
      std::lock_guard lock(props->privacy_status_mutex_);
      props->privacy_command_pending_ = false;
      if (!relock) props->privacy_status_received_ = false;
      LOG_WARN("Privacy command send failed");
    }
  };
  stream->on_toggle_privacy([send_privacy] { send_privacy(false); });
  stream->on_lock_privacy([send_privacy] { send_privacy(true); });
  stream->on_update_privacy_option([this, &view](slint::SharedString key_s, bool val) {
    if (!config_center_ || !ui_) return;
    const std::string key(key_s);
    bool push_image = false;
    if (key == "show_text") {
      config_center_->SetPrivacyShowText(val);
      ui_->main->set_privacy_show_text(val);
    } else if (key == "show_image") {
      config_center_->SetPrivacyShowImage(val);
      ui_->main->set_privacy_show_image(val);
      push_image = val;
    } else if (key == "show_timer") {
      config_center_->SetPrivacyShowTimer(val);
      ui_->main->set_privacy_show_timer(val);
    } else if (key == "show_technician") {
      config_center_->SetPrivacyShowTechnician(val);
      ui_->main->set_privacy_show_technician(val);
    } else if (key == "local_unlock") {
      config_center_->SetPrivacyLocalUnlock(val);
      ui_->main->set_privacy_local_unlock_allowed(val);
    } else if (key == "black_mode") {
#if defined(_WIN32) || defined(__APPLE__)
      config_center_->SetPrivacyScreenMode(val ? PrivacyScreenMode::black : PrivacyScreenMode::cover);
      ui_->main->set_privacy_mode_index(val ? 1 : 0);
      push_image = !val;
#endif
    }
    ui_->main->invoke_apply_privacy_settings();
    if (push_image && view.session && !view.session->closing_ && view.session->connection_established_) {
      const std::string img_path = config_center_->GetPrivacyCustomImage();
      if (!img_path.empty()) {
        try {
          std::ifstream in(std::filesystem::path(img_path), std::ios::binary);
          std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
          if (!bytes.empty() && bytes.size() <= 3 * 1024 * 1024) {
            static constexpr char kB64[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string b64;
            b64.reserve(((bytes.size() + 2) / 3) * 4);
            size_t i = 0;
            while (i < bytes.size()) {
              uint32_t v = static_cast<unsigned char>(bytes[i++]) << 16;
              bool h2 = i < bytes.size();
              if (h2) v |= static_cast<unsigned char>(bytes[i++]) << 8;
              bool h3 = i < bytes.size();
              if (h3) v |= static_cast<unsigned char>(bytes[i++]);
              b64.push_back(kB64[(v >> 18) & 63]);
              b64.push_back(kB64[(v >> 12) & 63]);
              b64.push_back(h2 ? kB64[(v >> 6) & 63] : '=');
              b64.push_back(h3 ? kB64[v & 63] : '=');
            }
            const std::string fname = std::filesystem::path(img_path).filename().string();
            constexpr size_t kChunk = 32768;
            const int total = static_cast<int>((b64.size() + kChunk - 1) / kChunk);
            for (int idx = 0; idx < total; ++idx) {
              const size_t off = static_cast<size_t>(idx) * kChunk;
              const size_t len = std::min(kChunk, b64.size() - off);
              SendSessionControlJson(view.session, {
                  {"type", "torobyte_privacy_image_chunk"},
                  {"name", fname},
                  {"idx", idx},
                  {"total", total},
                  {"data", b64.substr(off, len)},
              });
            }
          }
        } catch (...) {}
      }
    }
  });
  stream->on_select_privacy_theme([this](int theme_idx) {
    if (!config_center_ || !ui_) return;
    config_center_->SetPrivacyTheme(theme_idx);
    ui_->main->set_privacy_theme_index(theme_idx);
    ui_->main->invoke_apply_privacy_settings();
  });
  stream->on_set_privacy_image_opacity([this](int pct) {
    if (!config_center_ || !ui_) return;
    config_center_->SetPrivacyImageOpacity(pct);
    ui_->main->set_privacy_image_opacity(pct);
    ui_->main->invoke_apply_privacy_settings();
  });
  stream->on_pick_privacy_image([this] {
    if (ui_) ui_->main->invoke_pick_privacy_custom_image();
  });
  stream->on_dismiss_privacy_unlock([&view] {
    std::lock_guard lock(view.session->privacy_status_mutex_);
    view.session->privacy_unlock_notice_ = false;
  });
  stream->on_toggle_mouse_control([this, &view] {
    const auto& props = view.session;
    if (!props->connection_established_) {
      return;
    }
    if (ui_ && ui_->account_session && ui_->account_session->user.role == "viewer") {
      props->view_only_ = true;
      props->control_mouse_ = false;
      props->enable_mouse_control_ = false;
      return;
    }
    const bool view_only = props->control_mouse_;
    if (controlled_remote_id_ == props->remote_id_ || !gallery_group_control_id_.empty())
      ReleaseControl();
    if (view_only) {
      if (microphone_target_ == props) StopMicrophone();
      props->clipboard_focused_ = false;
    }
    props->view_only_ = view_only;
    if (view_only) clipboard_.RevokeSessionFileOffers(props->remote_id_);
    props->control_mouse_ = !view_only;
    props->enable_mouse_control_ = props->control_mouse_;
    SetStreamKeyboardFocus(view, true);
  });
  stream->on_toggle_remote_input_block([this, &view] {
    const auto& props = view.session;
    if (!props || !props->connection_established_) return;
    if (ui_ && ui_->account_session && ui_->account_session->user.role == "viewer") return;
    const bool next = !props->remote_input_blocked_.load();
    props->remote_input_blocked_.store(next);
    SendSessionControlJson(props, {{"type", "torobyte_block_input"}, {"blocked", next}});
    std::lock_guard lock(props->call_ui_mutex_);
    props->action_feedback_text_ =
        localization_language_index_ == 1
            ? (next ? "Remote keyboard & mouse locked" : "Remote keyboard & mouse unlocked")
            : (next ? "Entrada del usuario remoto bloqueada" : "Entrada del usuario remoto desbloqueada");
  });
  stream->on_open_diagnostics([this, &view] {
    if (!ui_ || !view.session) return;
    const std::string peer = StripNineDigits(view.session->remote_id_);
    if (peer.size() != 9) return;
    const std::string dname = SessionDisplayName(view.session->remote_id_);
    ui_->main->set_settings_open(false);
    ui_->main->set_address_book_open(true);
    ui_->main->show();
    ui_->main->invoke_ab_open_diag_device(UiText(peer), UiText(dname));
  });
  stream->on_submit_saved_win_logon([this, &view] {
    if (!ui_ || !view.session) return;
    const std::string rid = view.session->remote_id_;
    const std::string peer9 = StripNineDigits(rid);
    const std::string lan_ip = rid.find(':') != std::string::npos ? rid.substr(0, rid.find(':')) : rid;
    for (const auto& f : ui_->account_folders) {
      for (const auto& d : f.devices) {
        if ((!peer9.empty() && peer9.size() == 9 && StripNineDigits(d.device_id) == peer9) ||
            (!d.ip_local.empty() && d.ip_local == lan_ip)) {
          if (!d.win_password.empty()) {
            view.window->invoke_submit_win_logon(UiText(d.win_username), UiText(d.win_password));
          }
          return;
        }
      }
    }
  });
  stream->on_open_session_diagnostics([this, &view] {
    if (!ui_ || !view.session) return;
    const std::string rid = view.session->remote_id_;
    std::string peer = StripNineDigits(rid);
    std::string dname = SessionDisplayName(rid);
    if (peer.size() != 9) {
      const std::string lan_ip = rid.find(':') != std::string::npos ? rid.substr(0, rid.find(':')) : rid;
      for (const auto& f : ui_->account_folders) {
        for (const auto& d : f.devices) {
          if (!d.ip_local.empty() && d.ip_local == lan_ip) {
            peer = StripNineDigits(d.device_id);
            if (!d.name.empty()) dname = d.name;
            break;
          }
        }
        if (peer.size() == 9) break;
      }
    }
    if (peer.size() != 9) return;
    ui_->main->invoke_ab_open_diag_device(UiText(peer), UiText(dname));
    // Keep the main-window modal hidden so Diagnostics renders cleanly over the remote session.
    ui_->main->set_ab_diag_modal_open(false);
  });
  stream->on_run_diag_command([this, &view](slint::SharedString dev_id,
                                            slint::SharedString cmd_type,
                                            slint::SharedString cmd_arg) {
    if (!ui_) return;
    const auto stream_title = view.window->get_diag_exec_title();
    if (!stream_title.empty()) {
      ui_->main->set_ab_diag_exec_title(stream_title);
    } else {
      ui_->main->set_ab_diag_exec_title(UiText(
          FriendlyDiagCommandName(std::string(cmd_type), std::string(cmd_arg))));
    }
    ui_->main->invoke_ab_run_diag_command(dev_id, cmd_type, cmd_arg);
  });
  stream->on_diag_copy_output([this] {
    if (!ui_) return;
    ui_->main->invoke_ab_diag_copy_output();
  });
  stream->on_diag_filter_changed([this](int cat_idx, slint::SharedString query) {
    if (!ui_) return;
    ui_->main->invoke_ab_diag_filter_changed(cat_idx, query);
  });
  stream->on_run_session_diag([this, &view](slint::SharedString action_id, slint::SharedString label) {
    if (!ui_ || !ui_->account_session || !view.session) return;
    const std::string peer = StripNineDigits(view.session->remote_id_);
    if (peer.size() != 9) return;
    const std::string act(action_id);
    const std::string lbl(label);
    const bool is_mac = (view.session->remote_platform_ == HostPlatform::MacOS);
    std::string cmd_type = act;
    std::string cmd_arg;
    if (act == "frozen_list") {
      cmd_type = is_mac ? "bash" : "powershell";
      cmd_arg = is_mac
          ? "ps -axo pid,stat,pcpu,pmem,comm | awk 'NR==1{printf \"%-7s %-9s %-6s %s\\n\",\"PID\",\"ESTADO\",\"CPU%\",\"PROGRAMA\"; next} $5 ~ /\\.app\\/Contents\\/MacOS\\// || $2 ~ /[TUZ]/ { n=$5; sub(/^.*\\//,\"\",n); st=($2 ~ /[TUZ]/ || $3+0>=95)?\"CONGELADO\":\"OK\"; printf \"%-7s %-9s %-6s %s\\n\",$1,st,$3,n }' | head -n 16"
          : "$ps=Get-Process | Where-Object {$_.MainWindowHandle -ne 0} | Sort-Object @{E={$_.Responding}},@{E={$_.WS};Descending=$true} | Select-Object -First 15; $ps | Select-Object Id,ProcessName,@{N='Estado';E={if($_.Responding){'OK'}else{'CONGELADO'}}} | Format-Table -AutoSize";
    } else if (act == "unfreeze_apps") {
      cmd_type = is_mac ? "bash" : "powershell";
      cmd_arg = is_mac
          ? "HUNG=$(ps -axo pid,stat,comm | awk '$2 ~ /[TU]/ && $3 ~ /\\.app\\/Contents\\/MacOS\\// {print $1 \"|\" $3}'); if [ -z \"$HUNG\" ]; then echo '[OK] Sin apps congeladas.'; else echo \"$HUNG\" | while IFS='|' read -r P C; do kill -9 \"$P\" 2>/dev/null; APP=$(echo \"$C\" | sed 's/\\.app\\/.*/.app/'); [ -d \"$APP\" ] && open \"$APP\"; echo \"[OK] Reiniciado: $(basename \"$C\")\"; done; fi"
          : "$h=@(Get-Process | Where-Object {$_.MainWindowHandle -ne 0 -and -not $_.Responding}); if($h.Count -eq 0){Write-Output '[OK] Sin programas congelados.'}else{foreach($p in $h){$e='';try{$e=$p.Path}catch{}; Stop-Process -Id $p.Id -Force -EA SilentlyContinue; Start-Sleep -Milliseconds 600; if($e -and (Test-Path $e)){Start-Process $e -EA SilentlyContinue}; Write-Output \"[OK] Reiniciado: $($p.ProcessName)\"}}";
    } else if (act == "flush_dns") {
      cmd_type = is_mac ? "bash" : "shell";
      cmd_arg = is_mac ? "dscacheutil -flushcache && echo '[OK] Caché DNS vaciada.'" : "ipconfig /flushdns";
    } else if (act == "restart_spooler") {
      cmd_type = is_mac ? "bash" : "powershell";
      cmd_arg = is_mac ? "lpstat -p 2>&1" : "Restart-Service -Name Spooler -Force; Write-Output '[OK] Spooler reiniciado.'";
    } else if (act == "restart_shell") {
      cmd_type = is_mac ? "bash" : "powershell";
      cmd_arg = is_mac ? "killall Finder Dock 2>/dev/null; echo '[OK] Finder y Dock reiniciados.'" : "Stop-Process -Name explorer -Force; Start-Process explorer; Write-Output '[OK] Explorador reiniciado.'";
    }
    const auto [host, port] = ActiveAccountServer();
    const std::string token = ui_->account_session->token;
    auto alive = ui_->account_alive;
    auto win = view.window;
    win->set_session_diag_busy(true);
    win->set_session_diag_title(UiText(lbl));
    win->set_session_diag_output(UiText("Ejecutando «" + lbl + "» en segundo plano…"));
    std::thread([alive, win, host, port, token, peer, cmd_type, cmd_arg, lbl] {
      auto q = account::EnqueueRemoteCommand(host, port, token, peer, cmd_type, cmd_arg);
      if (!q.ok) {
        slint::invoke_from_event_loop([alive, win, msg = q.error.message] {
          if (!alive->load()) return;
          win->set_session_diag_busy(false);
          win->set_session_diag_output(UiText(
              "Error: " + (msg.empty() ? std::string("No se pudo enviar el comando.") : msg)));
        });
        return;
      }
      const int64_t target_id = q.created_id;
      for (int attempt = 0; attempt < 120 && alive->load(); ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        auto cmds = account::FetchDeviceCommands(host, port, token, peer);
        for (const auto& c : cmds) {
          if ((target_id <= 0 || c.id == target_id) &&
              (c.status == "completed" || c.status == "failed")) {
            std::string clean_out = c.output;
            const auto jpos = clean_out.find("TOROBYTE_MAINT_JSON:");
            if (jpos != std::string::npos) clean_out = clean_out.substr(0, jpos);
            if (clean_out.size() > 600) clean_out = clean_out.substr(0, 600) + "…";
            slint::invoke_from_event_loop([alive, win, clean_out, ok = (c.status == "completed"), lbl] {
              if (!alive->load()) return;
              win->set_session_diag_busy(false);
              win->set_session_diag_output(UiText(clean_out.empty() ? (ok ? "[OK] " + lbl + " completado." : "Error ejecutando comando.") : clean_out));
            });
            return;
          }
        }
      }
      slint::invoke_from_event_loop([alive, win] {
        if (!alive->load()) return;
        win->set_session_diag_busy(false);
        win->set_session_diag_output(UiText("Tiempo de espera agotado."));
      });
    }).detach();
  });
  stream->on_toggle_recording([this, &view] {
    const auto& props = view.session;
    if (!props || !props->recorder_) return;
    if (props->recorder_->IsRecording()) {
      const std::string saved = props->recorder_->Stop();
      std::lock_guard lock(props->call_ui_mutex_);
      props->action_feedback_text_ =
          (localization_language_index_ == 1 ? "Recording saved: " : "Grabación guardada: ") +
          std::filesystem::path(saved).filename().string();
    } else {
      const auto disp = SessionDisplayName(props->remote_id_);
      if (props->recorder_->Start(props->remote_id_, disp)) {
        std::lock_guard lock(props->call_ui_mutex_);
        props->action_feedback_text_ =
            localization_language_index_ == 1
                ? "Recording session to Videos/TorobyteRemoto..."
                : "Grabando sesión en Videos/TorobyteRemoto...";
      }
    }
  });
  stream->on_change_video_settings([&view](int quality, int frame_rate_index,
                                          int preference) {
    const auto& props = view.session;
    if (!props->peer_ ||
        props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
      return;
    RemoteAction action{};
    action.type = ControlType::video_settings;
    if (frame_rate_index < 0 || frame_rate_index >= int(kVideoFrameRates.size())) return;
    // When switching to High quality, prefer MaintainResolution (1 = Calidad) so
    // desktop text stays razor-sharp instead of downscaling during bitrate dips.
    int effective_preference = preference;
    {
      std::lock_guard lock(props->video_settings_mutex_);
      if (quality == static_cast<int>(MiniRtcVideoQuality::MiniRtcVideoQualityHigh) &&
          props->video_settings_.quality != quality &&
          preference == static_cast<int>(MiniRtcVideoDegradationPreference::Balanced)) {
        effective_preference =
            static_cast<int>(MiniRtcVideoDegradationPreference::MaintainResolution);
      }
    }
    action.vs = {quality, kVideoFrameRates[frame_rate_index], effective_preference};
    if (!ValidVideoSettings(action.vs) ||
        (action.vs.frame_rate > 60 && !props->high_frame_rate_supported_))
      return;
    {
      std::lock_guard lock(props->video_settings_mutex_);
      if (!props->video_settings_supported_) return;
      action.vs.request_id = props->video_settings_.request_id + 1;
      const auto message = action.to_json();
      if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                props->control_data_label_.c_str()) != 0)
        return;
      props->video_settings_ = action.vs;
      props->video_settings_pending_ = true;
      props->video_settings_failed_ = false;
      props->video_settings_request_tick_ = SDL_GetTicks();
    }
  });
  stream->on_change_remote_resolution([this, &view](int index) {
    const auto& props = view.session;
    if (!props->peer_ || props->closing_ || props->view_only_ || index < 0 ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected ||
        view.resolution_choices.display_id != props->selected_display_ ||
        index >= int(view.resolution_choices.modes.size())) return;
    RemoteAction action;
    action.type = ControlType::display_resolution;
    {
      std::lock_guard lock(props->display_resolution_mutex_);
      auto& state = props->display_resolution_;
      const DisplayResolutionChange selection{props->selected_display_,
          view.resolution_choices.display_key, view.resolution_choices.modes[index]};
      // Explicitly choosing the current mode also establishes a preference.
      const auto current = std::find_if(state.displays.begin(), state.displays.end(),
          [&](const auto& display) {
            return SupportsDisplayResolution(display, selection) &&
                   display.current == selection.resolution;
          });
      if (!state.pending && current != state.displays.end()) {
        if (!remote_resolutions_.Remember(props->device_preference_key_,
                current->CurrentPreference()))
          LOG_WARN("Could not save remote display resolution");
        return;
      }
      if (!state.Begin(selection, SDL_GetTicks())) return;
      action.resolution_change = state.requested;
    }
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                    props->control_data_label_.c_str()) != 0) {
      std::lock_guard lock(props->display_resolution_mutex_);
      if (props->display_resolution_.requested.request_id == action.resolution_change.request_id) {
        props->display_resolution_.pending = false;
        props->display_resolution_.failed = true;
      }
    }
  });
  stream->on_toggle_audio([this, &view] {
    const auto& props = view.session;
    if (!props->connection_established_) {
      return;
    }
    if (props->audio_capture_button_pressed_)
      MuteRemoteAudio(props);
    else
      UnmuteRemoteAudio(props);
    SyncAudioPlayback();
  });
  stream->on_toggle_microphone([this, &view] { ToggleMicrophone(view.session); });
  stream->on_select_file([this, &view] {
    OpenFileManager(view.session->remote_id_);
  });
#ifndef __OHOS__
  struct DropBatch {
    int x, y;
    std::vector<std::string> paths;
  };
  stream->window().on_file_dropped(
      [this, window = slint::ComponentWeakHandle(stream), session = view.session,
       pending = std::weak_ptr<DropBatch>{}](const slint::SharedString& path) mutable {
        const auto target = window.lock();
        if (!target || (*target)->get_modal_visible() || (*target)->get_fullscreen_transitioning() ||
            !session->stream_window_open_ || session->view_only_ ||
            session->closing_ ||
            session->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          return;
        const auto& stream = *target;
        const auto local = FileDropPosition(stream->window());
        if (!local) return;
        const float y = local->y - stream->get_video_area_top();
        if (stream->invoke_is_local_control_area(local->x, y)) return;
        std::optional<VideoPoint> point;
        {
          std::lock_guard lock(session->video_frame_mutex_);
          point = MapVideoPoint(local->x, y, stream->get_video_area_width(),
              stream->get_video_area_height(), session->video_width_, session->video_height_);
        }
        if (!point) return;
        const auto message = UiText(localization::Literal(
            "无法发送到此位置，请在文件管理器中选择目标目录。", localization_language_index_));
        int screen_x, screen_y;
        {
          std::lock_guard lock(session->remote_version_mutex_);
          const int index = session->selected_display_;
          if (index < 0 || index >= static_cast<int>(session->display_info_list_.size())) {
            stream->invoke_show_drop_error(message);
            return;
          }
          const auto& d = session->display_info_list_[index];
          if (d.width <= 0 || d.height <= 0) return;
          screen_x = d.left + std::min(static_cast<int>(point->x * d.width), d.width - 1);
          screen_y = d.top + std::min(static_cast<int>(point->y * d.height), d.height - 1);
        }
        // Winit delivers one event per path. Resolve the destination once for
        // all paths in this native drop, independent of later pointer motion.
        auto batch = pending.lock();
        if (!batch || batch->x != screen_x || batch->y != screen_y) {
          batch = std::make_shared<DropBatch>(DropBatch{screen_x, screen_y, {}});
          pending = batch;
          slint::invoke_from_event_loop([this, window, session, batch, message] {
            if (session->closing_ || session->view_only_ || !session->stream_window_open_ || !window.lock() ||
                FindRemoteSession(session->remote_id_) != session) return;
            const auto error = [window, message] {
              slint::invoke_from_event_loop([window, message] {
                if (const auto target = window.lock()) (*target)->invoke_show_drop_error(message);
              });
            };
            if (!transfers_.CopyToPoint(session->remote_id_, std::move(batch->paths),
                                                  batch->x, batch->y, error)) error();
          });
        }
        batch->paths.emplace_back(std::string(path));
      });
#endif
  stream->on_toggle_stats([&view] {
    view.session->net_traffic_stats_button_pressed_ =
        !view.session->net_traffic_stats_button_pressed_;
  });
  stream->on_toggle_fullscreen([this, &view] {
#if defined(__APPLE__)
    if (IsStreamWindowFullscreenTransitioning(view.window->window().appkit_view())) return;
#endif
    EndSensitivityCapture(view);
    view.sensitivity_capture = StreamView::SensitivityCapture::Ready;
    auto& stream = view.window;
    view.ObserveWindowState();
    const bool enter_fullscreen = !stream->get_fullscreen_enabled();
#if !defined(__APPLE__)
    stream->set_fullscreen_enabled(enter_fullscreen);
#endif
    auto& window = stream->window();
    window.request_redraw();
#if defined(_WIN32)
    if (!enter_fullscreen)
      stream->set_fullscreen_top_padding(view.windows_fullscreen.Update(window.win32_hwnd(), false));
#endif
    window.set_fullscreen(enter_fullscreen);
#if defined(_WIN32)
    if (enter_fullscreen)
      stream->set_fullscreen_top_padding(view.windows_fullscreen.Update(window.win32_hwnd(), true));
#endif
#if defined(__APPLE__)
    NotifyVideoFrameReady(*view.session);
#endif
    // When entering fullscreen, automatically select the best matching remote resolution
    // for the local monitor so the remote desktop fills the screen crisply.
    if (enter_fullscreen && !view.resolution_choices.modes.empty()) {
      int local_w = 0, local_h = 0;
#if defined(_WIN32)
      local_w = GetSystemMetrics(SM_CXSCREEN);
      local_h = GetSystemMetrics(SM_CYSCREEN);
#elif defined(__APPLE__)
      const auto main_display = CGMainDisplayID();
      local_w = static_cast<int>(CGDisplayPixelsWide(main_display));
      local_h = static_cast<int>(CGDisplayPixelsHigh(main_display));
#endif
      if (local_w > 0 && local_h > 0) {
        const double target_aspect = static_cast<double>(local_w) / static_cast<double>(local_h);
        int best_idx = -1;
        double best_score = 1e18;
        for (int i = 0; i < static_cast<int>(view.resolution_choices.modes.size()); ++i) {
          const auto& m = view.resolution_choices.modes[i];
          if (m.width <= 0 || m.height <= 0) continue;
          if (m.width == local_w && m.height == local_h) {
            best_idx = i;
            break;
          }
          const double aspect_diff = std::abs(
              (static_cast<double>(m.width) / static_cast<double>(m.height)) - target_aspect);
          const double size_diff =
              std::abs(m.width - local_w) / static_cast<double>(local_w) +
              std::abs(m.height - local_h) / static_cast<double>(local_h);
          // Strongly prefer matching aspect ratio and higher resolutions close to local monitor.
          const double score = aspect_diff * 4.0 + size_diff;
          if (score < best_score) {
            best_score = score;
            best_idx = i;
          }
        }
        if (best_idx >= 0) {
          stream->invoke_change_remote_resolution(best_idx);
        }
      }
    }
  });
  stream->on_disconnect([this, &view] {
    if (FindRemoteSession(view.session->remote_id_) == view.session ||
        (ui_ && ui_->auto_reconnects.contains(view.session->remote_id_)))
      DisconnectSession(view.session->remote_id_);
  });
  stream->on_pointer_input([this, &view](slint::PointerEventButton button,
                                        slint::PointerEventKind kind, float x,
                                        float y) {
    if (kind == slint::PointerEventKind::Cancel) {
      // Pointer capture can end while the same window still owns the keyboard.
      if (ui_->input_display < 0 && ui_->gallery_control_id.empty() &&
          controlled_remote_id_ == view.session->remote_id_) {
        ReleasePressedMouseButtons(view.window->get_game_mouse_active());
      }
      return;
    }
    const auto mouse_button = static_cast<int>(button);
    const bool relative = view.window->get_game_mouse_active();
    const bool accepted = AcceptStreamInput(view);
    bool send = false;
    if (accepted && relative) {
      send = kind != slint::PointerEventKind::Move && FlushGameMouseMotion(view);
    } else if (accepted && view.sensitivity_capture == StreamView::SensitivityCapture::Active) {
      send = kind != slint::PointerEventKind::Move && FlushSensitivityCapture(view);
    } else if (accepted) {
      send = kind == slint::PointerEventKind::Up ||
          PrepareSensitivityCapture(view, {x, y}, kind == slint::PointerEventKind::Down);
    }
    if (send) {
      SendPointerInput(mouse_button, static_cast<int>(kind), x, y,
                       view.window->get_pointer_shift(), relative);
    }
    // A down over a letterbox or an inactive window never starts a remote drag.
    if (kind == slint::PointerEventKind::Down &&
        (!accepted || !ui_->pressed_mouse_buttons.count(mouse_button))) {
      view.window->invoke_set_remote_button(button, false);
    }
  });
  stream->on_scroll_input([this, &view](float dx, float dy, float x, float y) {
    const bool relative = view.window->get_game_mouse_active();
    if (!AcceptStreamInput(view)) return;
    const bool send = relative ? FlushGameMouseMotion(view)
        : view.sensitivity_capture == StreamView::SensitivityCapture::Active
            ? FlushSensitivityCapture(view)
            : !view.WaitingForSensitivityReentry();
    if (send)
      SendScrollInput(dx, dy, x, y, view.window->get_pointer_shift(),
                      IsPreciseScrollEvent(view.window->window()), relative);
  });
  stream->on_key_input([this, &view](slint::SharedString text, bool pressed,
                              bool control, bool alt, bool shift, bool meta) {
    if (!AcceptStreamInput(view) || !UpdateStreamKeyboardCapture(view)) return;
    SendKeyInput(std::string(text), pressed, control, alt, shift, meta);
  });
  stream->on_keyboard_focus_changed([this, &view](bool focused) {
    SetStreamKeyboardFocus(view, focused);
  });
  stream->on_keyboard_pointer_changed([this, &view] { UpdateStreamKeyboardCapture(view); });
}

void GuiApplication::UpdateTickInterval() {
  const auto visible = [](const auto& window) {
    return window->window().is_visible() && !window->window().is_minimized();
  };
  const bool active = exit_ || visible(ui_->main) || visible(ui_->wall) ||
      !ui_->streams.empty() || !ui_->file_browsers.empty() ||
      !ui_->batch_operations.empty() || show_connection_status_window_ ||
      !session_cleanup_tasks_.empty() || !controller_cleanup_tasks_.empty() ||
      connection_peer_cleanup_.valid() || HasActiveSession();
  // Tray actions, instance activation and incoming LAN requests are polled here.
  const auto interval = active ? 16ms : 100ms;
  if (ui_->timer.interval() != interval)
    ui_->timer.start(slint::TimerMode::Repeated, interval, [this] { Tick(); });
}

void GuiApplication::Tick() {
#if _WIN32
  if (ui_) {
    ui_->session_end.Start();  // Retry a transient native-window creation failure.
    if (ui_->session_end.Ending()) {
      exit_lock::MarkAuthorizedExit();
      exit_ = true;
    }
  }
#endif
  if (exit_) {
    UpdateTickInterval();
    BeginShutdown();
    if (ShutdownDrained()) slint::quit_event_loop();
    return;
  }
  PollDiagnosticExport();
#ifdef _WIN32
  PollReceiveFolderDialog();
  TickLocalHost();
#endif
  TickLan();
  TickControllerTrust();
  TickMicrophone();
  auto& lan_dialog = ui_->Window(ui_->wall->get_lan_open());
  if (LanAvailable()) {
    const auto address = lan_->identity().settings().value("address", "");
    ui_->main->set_lan_listen_all(lan_->identity().listen_all());
    ui_->main->set_lan_password_pending(lan_->password_pending());
    ui_->main->set_lan_listening(lan_->listening());
    if (lan_connecting_ && lan_connecting_->authorized) {
      lan_dialog->set_lan_open(false);
      lan_fallback_remote_id_.clear();
      lan_fallback_password_.clear();
      lan_connecting_.reset();
    } else if (lan_connecting_ && lan_connecting_->closing) {
      const std::string fallback_id = std::exchange(lan_fallback_remote_id_, {});
      const std::string fallback_pw = std::exchange(lan_fallback_password_, {});
      if (!fallback_id.empty()) {
        LOG_INFO("Auto-LAN did not complete ({}), falling back to cloud ID {}",
                 lan_connecting_->error, fallback_id);
        lan_connecting_.reset();
        lan_error_.clear();
        ConnectTo(fallback_id, fallback_pw.c_str(), !fallback_pw.empty());
      } else {
        const auto& observed = lan_connecting_->observed_host_key;
        if (!observed.empty()) {
          lan_dialog->set_lan_key_change(
              UiText(lan_expected_key_ + "\n↓\n" + observed));
          lan_dialog->set_lan_access_password("");
          lan_expected_key_ = observed;
          lan_saved_password_ = false;
          lan_error_ = "HostKeyChanged";
        }
        lan_connecting_.reset();
      }
    }
    lan_dialog->set_lan_connecting(lan_connecting_ != nullptr);
    int retry_after = 0;
    if (lan_dialog->get_lan_open()) {
      try {
        retry_after = lan_->RetryAfter(
            std::string(lan_dialog->get_lan_remote_address()),
            lan::ParsePort(std::string(lan_dialog->get_lan_remote_port())));
      } catch (const std::exception&) {
        // An incomplete address has no cooldown; input validation handles it.
      }
    }
    lan_dialog->set_lan_retry_after(retry_after);
    if (auto password = lan_->TakeNewPassword(); !password.empty())
      ui_->main->set_lan_new_password(UiText(password));
    const auto& available_interfaces = lan_->interfaces();
    const auto previous = ui_->main->get_lan_interfaces();
    bool changed = !previous || previous->row_count() != available_interfaces.size();
    for (size_t i = 0; !changed && i < available_interfaces.size(); ++i)
      changed = std::string_view(previous->row_data(i).value()) !=
                available_interfaces[i].address;
    if (changed) {
      std::vector<slint::SharedString> addresses;
      addresses.reserve(available_interfaces.size());
      std::vector<slint::SharedString> labels;
      labels.reserve(available_interfaces.size());
      for (const auto& network_interface : available_interfaces) {
        const auto& ip = network_interface.address;
        addresses.push_back(UiText(ip));
        labels.push_back(
            UiText(ip.find(':') == std::string::npos ? ip : "[" + ip + "]"));
      }
      ui_->main->set_lan_interface_labels(
          std::make_shared<slint::VectorModel<slint::SharedString>>(
              std::move(labels)));
      ui_->main->set_lan_interfaces(
          std::make_shared<slint::VectorModel<slint::SharedString>>(std::move(addresses)));
    }
    // Keep the current displayed address while it remains available, including
    // when a previously missing preferred address returns during a port edit.
    const auto previous_address = std::string(ui_->main->get_lan_listener_ip());
    auto display_address = previous_address.empty() ? address : previous_address;
    int interface_index = -1;
    for (size_t i = 0; i < available_interfaces.size(); ++i)
      if (available_interfaces[i].address == display_address) {
        interface_index = static_cast<int>(i);
        break;
      }
    if (interface_index < 0) {
      interface_index = available_interfaces.empty() ? -1 : 0;
      display_address = interface_index == 0
          ? available_interfaces.front().address : "";
    }
    const auto port =
        UiText(std::to_string(lan_->PortFor(display_address)));
    if (previous_address != display_address) {
      // A disappearing address must not transfer its unfinished port edit to
      // another interface. Explicit selection commits the old edit first.
      if (!previous_address.empty() && ui_->main->get_lan_port_dirty()) {
        ui_->main->set_lan_access_warning_endpoint(UiText(previous_address));
        ui_->main->set_lan_access_warning("Selected LAN interface is unavailable");
      }
      ui_->main->set_lan_port_dirty(false);
      ui_->main->set_lan_endpoint_error("");
      ui_->main->set_lan_local_port(port);
    }
    ui_->main->set_lan_listener_ip(UiText(display_address));
    ui_->main->set_lan_listener_ipv6(display_address.find(':') !=
                                     std::string::npos);
    ui_->main->set_lan_listener_port(port);
    ui_->main->set_lan_interface_index(interface_index);
    ui_->main->set_lan_interface_draft_index(interface_index);
    if (!ui_->main->get_lan_port_editing() && !ui_->main->get_lan_port_dirty())
      ui_->main->set_lan_local_port(port);
    ui_->main->set_lan_listener_error(UiText(
        display_address.empty() && !lan_->identity().listen_all()
                                ? "Selected LAN interface is unavailable"
                                : lan_->ListenerError(display_address)));
    // Show failures one address at a time, without interrupting edits or another
    // dialog. A working listener must not clear another address's error.
    if (ui_->main->get_lan_mode() && ui_->main->get_can_show_release_welcome() &&
        !ui_->main->get_lan_port_editing() && !ui_->main->get_lan_port_dirty()) {
      if (auto issue = lan_->TakeListenerWarning()) {
        ui_->main->set_lan_access_warning_endpoint(
            UiText(lan::FormatEndpoint(issue->address, issue->port)));
        ui_->main->set_lan_access_warning(UiText(issue->error));
      }
    }
  }
  const auto lan_message = lan_error_.rfind("ConnectionFailed", 0) == 0
                               ? std::string("ConnectionFailed")
                               : lan_error_;
  lan_dialog->set_lan_message(UiText(lan_message));
  PollUpdateCheck();
  HandleSessionCleanup();
  HandlePasswordChangeResult();
  HandlePersonalPasswordChangeResult();
  HandleCredentialRecovery();
  if (!managed_host_frontend_) {
    PollRemotePrintSpool();
  }
  SyncHostWallpaperState();
  SyncHostInputBlockState();
  // Handle headless remote update request queued from Portal Técnico
  if (remote_update_requested_.exchange(false)) {
#if CROSSDESK_HAS_UPDATER
    if (update_checker_) {
      const auto& latest = update_checker_->latest();
      if (updater_ && !updater_->busy() && latest &&
          updater_->Available(latest->update_envelope)) {
        updater_->Start(latest->update_envelope);
      } else {
        CheckUpdate();
      }
    }
#endif
  }
  // Periodic lightweight agent telemetry & headless command poll (every 25s)
  if (ui_ && (!managed_host_frontend_ || DetachedHostFrontend())) {
    std::string my_id9 = StripNineDigits(std::string(client_id_));
    if (my_id9.size() != 9) {
      std::string active_id = settings_.ActiveIdentity();
      if (auto at = active_id.find('@'); at != std::string::npos) {
        active_id = active_id.substr(0, at);
      }
      my_id9 = StripNineDigits(active_id);
    }
    // Real-time long-polling worker for instant File Explorer & Shell commands (< 200 ms)
    static std::atomic<bool> rt_cmd_worker_started{false};
    if (my_id9.size() == 9 && !rt_cmd_worker_started.exchange(true)) {
      const auto [host, port] = ActiveAccountServer();
      auto alive = ui_->account_alive;
      std::thread([this, alive, host, port, my_id9]() {
        while (alive->load()) {
          const auto cmds = account::WaitForPendingCommands(host, port, my_id9, 20);
          if (!alive->load()) break;
          if (cmds.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            continue;
          }
          auto run_cmd_with_client_ui = [&](const account::PendingRemoteCommand& cmd) {
            const auto ui_info = telemetry::DescribeCommandForClientUi(
                cmd.command_type, cmd.command_arg);
            const bool is_silent_bg = ui_info.silent;
            uint64_t gen = 0;
            auto done_flag = std::make_shared<std::atomic<bool>>(false);
            auto prompt_choice = std::make_shared<std::atomic<int>>(0); // 0=wait, 1=close_browsers, 2=keep_open
            std::string exec_arg = (cmd.command_type == "maint_full") ? std::string() : cmd.command_arg;
            const bool ask_browsers = (!is_silent_bg && cmd.command_type == "maint_full");
            if (!is_silent_bg && alive->load() && ui_) {
              gen = ++ui_->maint_popup_gen;
              const std::string heading = ui_info.heading;
              const std::string sub = ui_info.subtitle;
              const std::string s1 = ui_info.step1;
              const std::string s2 = ui_info.step2;
              const std::string s3 = ui_info.step3;
              const std::string s4 = ui_info.step4;
              slint::invoke_from_event_loop([this, alive, gen, heading, sub, s1, s2, s3, s4, ask_browsers, prompt_choice] {
                if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen) return;
                if (!ui_->maintenance_progress_popup) {
                  ui_->maintenance_progress_popup.emplace(ui::MaintenanceProgressWindow::create());
                  auto& mp = *ui_->maintenance_progress_popup;
                  RegisterFontAwesome(mp->window());
                  mp->on_minimize_requested([this] {
                    if (ui_ && ui_->maintenance_progress_popup) {
                      (*ui_->maintenance_progress_popup)->window().hide();
                    }
                  });
                }
                auto& mp = *ui_->maintenance_progress_popup;
                mp->on_prompt_close_browsers([mp, prompt_choice] {
                  prompt_choice->store(1);
                  mp->set_prompt_mode(false);
                });
                mp->on_prompt_keep_open([mp, prompt_choice] {
                  prompt_choice->store(2);
                  mp->set_prompt_mode(false);
                });
                mp->set_brand_name(UiText("Torobyte Remoto"));
                mp->set_heading_text(UiText(heading));
                mp->set_subtitle_text(UiText(sub));
                mp->set_step1_label(UiText(s1));
                mp->set_step2_label(UiText(s2));
                mp->set_step3_label(UiText(s3));
                mp->set_step4_label(UiText(s4));
                mp->set_current_task_text(UiText(s1));
                mp->set_tasks_counter_text(UiText("1 de 4 tareas"));
                mp->set_active_step(0);
                mp->set_progress_percent(18);
                mp->set_prompt_mode(ask_browsers);
                mp->set_prompt_countdown(15);
                mp->show();
                auto center_mp = [mp]() {
#ifdef _WIN32
                  if (HWND h = mp->window().win32_hwnd()) {
                    RECT wa{};
                    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
                      wa.left = 0; wa.top = 0;
                      wa.right = GetSystemMetrics(SM_CXSCREEN);
                      wa.bottom = GetSystemMetrics(SM_CYSCREEN);
                    }
                    RECT rc{};
                    GetWindowRect(h, &rc);
                    const float sf = std::max(1.0f, mp->window().scale_factor());
                    const int ww = (rc.right > rc.left) ? (rc.right - rc.left) : static_cast<int>(520.0f * sf);
                    const int wh = (rc.bottom > rc.top) ? (rc.bottom - rc.top) : static_cast<int>(418.0f * sf);
                    const int x = wa.left + std::max(0, (static_cast<int>(wa.right - wa.left) - ww) / 2);
                    const int y = wa.top + std::max(0, (static_cast<int>(wa.bottom - wa.top) - wh) / 2);
                    SetWindowPos(h, HWND_TOPMOST, x, y, 0, 0,
                                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    ShowWindow(h, SW_SHOWNOACTIVATE);
                  }
#else
                  SDL_Rect wa{};
                  if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &wa)) {
                    const float x = static_cast<float>(wa.x) + std::max(0.0f, (static_cast<float>(wa.w) - 520.0f) * 0.5f);
                    const float y = static_cast<float>(wa.y) + std::max(0.0f, (static_cast<float>(wa.h) - 418.0f) * 0.5f);
                    mp->window().set_position(slint::LogicalPosition(slint::Point<float>{x, y}));
                  }
#endif
                };
                center_mp();
                slint::Timer::single_shot(std::chrono::milliseconds(60), center_mp);
              });
              if (ask_browsers) {
                for (int sec = 15; sec > 0 && prompt_choice->load() == 0 && alive->load(); --sec) {
                  slint::invoke_from_event_loop([this, alive, gen, sec] {
                    if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen ||
                        !ui_->maintenance_progress_popup) return;
                    (*ui_->maintenance_progress_popup)->set_prompt_countdown(sec);
                  });
                  for (int k = 0; k < 10 && prompt_choice->load() == 0 && alive->load(); ++k) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                  }
                }
                if (prompt_choice->load() == 1) exec_arg = "__CLOSE_BROWSERS__";
                slint::invoke_from_event_loop([this, alive, gen] {
                  if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen ||
                      !ui_->maintenance_progress_popup) return;
                  (*ui_->maintenance_progress_popup)->set_prompt_mode(false);
                });
              }
              std::thread([this, alive, gen, done_flag, s2, s3, s4] {
                const int pcts[3] = {48, 74, 90};
                const int steps[3] = {1, 2, 3};
                const char* ctrs[3] = {"2 de 4 tareas", "3 de 4 tareas", "4 de 4 tareas"};
                const std::string lbls[3] = {s2, s3, s4};
                for (int i = 0; i < 3; ++i) {
                  for (int w = 0; w < 18 && !done_flag->load() && alive->load(); ++w) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(150));
                  }
                  if (done_flag->load() || !alive->load()) return;
                  slint::invoke_from_event_loop([this, alive, gen, pct = pcts[i], st = steps[i],
                                                 ctr = std::string(ctrs[i]), lbl = lbls[i]] {
                    if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen ||
                        !ui_->maintenance_progress_popup) return;
                    auto& mp = *ui_->maintenance_progress_popup;
                    mp->set_active_step(st);
                    mp->set_current_task_text(UiText(lbl));
                    mp->set_tasks_counter_text(UiText(ctr));
                    mp->set_progress_percent(pct);
                  });
                }
              }).detach();
            }
            const auto res = telemetry::ExecuteHeadlessCommand(cmd.command_type, exec_arg);
            done_flag->store(true);
            if (!is_silent_bg && gen > 0 && alive->load()) {
              const std::string done_msg = ui_info.done_text;
              slint::invoke_from_event_loop([this, alive, gen, done_msg] {
                if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen ||
                    !ui_->maintenance_progress_popup) return;
                auto& mp = *ui_->maintenance_progress_popup;
                mp->set_active_step(4);
                mp->set_current_task_text(UiText(done_msg));
                mp->set_tasks_counter_text(UiText("4 de 4 tareas"));
                mp->set_progress_percent(100);
              });
              std::thread([this, alive, gen] {
                std::this_thread::sleep_for(std::chrono::milliseconds(2200));
                slint::invoke_from_event_loop([this, alive, gen] {
                  if (!alive->load() || !ui_ || ui_->maint_popup_gen.load() != gen ||
                      !ui_->maintenance_progress_popup) return;
                  (*ui_->maintenance_progress_popup)->window().hide();
                });
              }).detach();
            }
            return res;
          };
          for (const auto& cmd : cmds) {
            if (cmd.command_type == "remote_update") {
              remote_update_requested_.store(true);
              account::ReportCommandResult(
                  host, port, cmd.id, my_id9, "completed",
                  "Actualización remota solicitada en Torobyte Remoto v" +
                      std::string(CROSSDESK_VERSION) + ".",
                  0);
            } else {
              const auto res = run_cmd_with_client_ui(cmd);
              account::ReportCommandResult(host, port, cmd.id, my_id9,
                                           res.status, res.output, res.exit_code);
            }
          }
        }
      }).detach();
    }
    const auto now_t = std::chrono::steady_clock::now();
    if (ui_->account_session.has_value() && ui_->main->get_address_book_open() &&
        !ui_->main->get_ab_busy() &&
        (ui_->last_ab_auto_poll == std::chrono::steady_clock::time_point{} ||
         now_t - ui_->last_ab_auto_poll >= std::chrono::seconds(12))) {
      ui_->last_ab_auto_poll = now_t;
      RefreshAddressBook();
    }
    if (my_id9.size() == 9 &&
        (ui_->last_telemetry_poll == std::chrono::steady_clock::time_point{} ||
         now_t - ui_->last_telemetry_poll >= std::chrono::seconds(15)) &&
        !ui_->telemetry_in_flight.exchange(true)) {
      ui_->last_telemetry_poll = now_t;
      const auto [host, port] = ActiveAccountServer();
      auto alive = ui_->account_alive;
      std::thread([this, alive, host, port, my_id9]() {
        const auto payload = telemetry::CollectSystemTelemetry(my_id9, CROSSDESK_VERSION);
        const auto cmds = account::SendTelemetryHeartbeat(host, port, payload);
        for (const auto& cmd : cmds) {
          if (cmd.command_type == "remote_update") {
            remote_update_requested_.store(true);
            account::ReportCommandResult(
                host, port, cmd.id, my_id9, "completed",
                "Actualización remota solicitada en Torobyte Remoto v" +
                    std::string(CROSSDESK_VERSION) + ".",
                0);
          } else {
            const auto res = telemetry::ExecuteHeadlessCommand(
                cmd.command_type, cmd.command_arg);
            account::ReportCommandResult(host, port, cmd.id, my_id9,
                                         res.status, res.output, res.exit_code);
          }
        }
        if (alive->load() && ui_) ui_->telemetry_in_flight.store(false);
      }).detach();
    }
#ifdef _WIN32
    // Mirror maintenance progress popup when TorobyteRemoteService (local_host_application)
    // executes a remote maintenance/diagnostic command in the background on Windows.
    static auto last_service_maint_poll = std::chrono::steady_clock::time_point{};
    static uint64_t last_service_maint_gen = 0;
    static bool last_service_maint_hidden = false;
    static int last_service_maint_step = -1;
    if (now_t - last_service_maint_poll >= std::chrono::milliseconds(300)) {
      last_service_maint_poll = now_t;
      try {
        wchar_t pd[MAX_PATH]{};
        std::filesystem::path state_path =
            (GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH) > 0)
                ? (std::filesystem::path(pd) / L"TorobyteRemoto" / L"maint_ui_state.json")
                : std::filesystem::path(L"C:\\ProgramData\\TorobyteRemoto\\maint_ui_state.json");
        std::error_code ec;
        if (std::filesystem::exists(state_path, ec)) {
          std::ifstream in(state_path, std::ios::binary);
          auto j = nlohmann::json::parse(in, nullptr, false);
          if (j.is_object()) {
            const uint64_t gen = j.value("gen", uint64_t{0});
            const int64_t ts = j.value("ts", int64_t{0});
            const int64_t age = static_cast<int64_t>(std::time(nullptr)) - ts;
            const bool active = j.value("active", false);
            const bool completed = j.value("completed", false);
            const int step = j.value("step", 0);
            if (gen != last_service_maint_gen) {
              last_service_maint_gen = gen;
              last_service_maint_hidden = false;
              last_service_maint_step = -1;
            }
            if ((active && age <= 180) || (completed && age <= 3)) {
              if (!last_service_maint_hidden && step != last_service_maint_step) {
                last_service_maint_step = step;
                if (!ui_->maintenance_progress_popup) {
                  ui_->maintenance_progress_popup.emplace(ui::MaintenanceProgressWindow::create());
                  auto& mp = *ui_->maintenance_progress_popup;
                  RegisterFontAwesome(mp->window());
                  mp->on_minimize_requested([this] {
                    last_service_maint_hidden = true;
                    if (ui_ && ui_->maintenance_progress_popup) {
                      (*ui_->maintenance_progress_popup)->window().hide();
                    }
                  });
                }
                auto& mp = *ui_->maintenance_progress_popup;
                mp->set_brand_name(UiText("Torobyte Remoto"));
                mp->set_heading_text(UiText(j.value("heading", std::string("Mantenimiento en curso"))));
                mp->set_subtitle_text(UiText(j.value("subtitle", std::string("Estamos optimizando tu equipo de forma remota."))));
                mp->set_step1_label(UiText(j.value("s1", std::string("Verificando el sistema"))));
                mp->set_step2_label(UiText(j.value("s2", std::string("Limpiando archivos temporales"))));
                mp->set_step3_label(UiText(j.value("s3", std::string("Optimizando el sistema"))));
                mp->set_step4_label(UiText(j.value("s4", std::string("Verificación final"))));
                mp->set_current_task_text(UiText(j.value("task", std::string("Ejecutando…"))));
                mp->set_tasks_counter_text(UiText(j.value("counter", std::string("1 de 4 tareas"))));
                mp->set_active_step(step);
                mp->set_progress_percent(j.value("pct", 25));
                mp->show();
                auto center_mp = [mp]() {
                  if (HWND h = mp->window().win32_hwnd()) {
                    RECT wa{};
                    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
                      wa.left = 0; wa.top = 0;
                      wa.right = GetSystemMetrics(SM_CXSCREEN);
                      wa.bottom = GetSystemMetrics(SM_CYSCREEN);
                    }
                    RECT rc{};
                    GetWindowRect(h, &rc);
                    const float sf = std::max(1.0f, mp->window().scale_factor());
                    const int ww = (rc.right > rc.left) ? (rc.right - rc.left) : static_cast<int>(520.0f * sf);
                    const int wh = (rc.bottom > rc.top) ? (rc.bottom - rc.top) : static_cast<int>(418.0f * sf);
                    const int x = wa.left + std::max(0, (static_cast<int>(wa.right - wa.left) - ww) / 2);
                    const int y = wa.top + std::max(0, (static_cast<int>(wa.bottom - wa.top) - wh) / 2);
                    SetWindowPos(h, HWND_TOPMOST, x, y, 0, 0,
                                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    ShowWindow(h, SW_SHOWNOACTIVATE);
                  }
                };
                center_mp();
                slint::Timer::single_shot(std::chrono::milliseconds(60), center_mp);
              }
            } else if (ui_->maintenance_progress_popup && last_service_maint_step >= 0 && !last_service_maint_hidden) {
              last_service_maint_hidden = true;
              (*ui_->maintenance_progress_popup)->window().hide();
            }
          }
        }
      } catch (...) {}
    }
#endif
  }
  if (!peer_ && (managed_host_frontend_ || IdConnectionsAllowed())) {
    signal_connection_indicator_.Reset();
    CreateConnectionPeer();
  }
  TickSignalReconnect();
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().Poll(
      signal_connected_.load(),
      [this](const std::string& password) { RequestPasswordChange(password); },
      [this] {
        const auto password = GenerateRandomPassword(password_saved_);
        if (password) RequestPasswordChange(*password);
        else HeadlessConsole::Instance().NotifyKey("console_random_failed");
      },
      [this] { exit_ = true; });
#endif

  auto clipboard_update = ClipboardController::LocalUpdate::Poll;
  SDL_Event event;
#if defined(__APPLE__)
  // Slint's winit backend owns the macOS AppKit event loop. SDL_PollEvent()
  // implicitly pumps Cocoa events, so calling it from this Slint timer would
  // re-enter winit's event handler and abort the process. Only drain events
  // that are already in SDL's queue; clipboard changes are polled below and
  // tray/window actions use direct Slint callbacks on macOS.
  while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                        SDL_EVENT_LAST) > 0) {
#else
  while (SDL_PollEvent(&event)) {
#endif
    if (event.type == SDL_EVENT_QUIT) {
      if (config_center_ && config_center_->IsExitLockEnabled()) {
        ShowMainWindow();
        if (ui_) {
          ui_->main->set_exit_lock_prompt_input("");
          ui_->main->set_exit_lock_prompt_error("");
          ui_->main->set_exit_lock_prompt_open(true);
        }
      } else {
        exit_lock::MarkAuthorizedExit();
        exit_ = true;
      }
#ifndef __OHOS__
    } else if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) {
      HandleMicrophoneDeviceRemoved(event.adevice.which);
#endif
    } else if (event.type == SDL_EVENT_CLIPBOARD_UPDATE) {
#ifdef __OHOS__
      // Harmony's pasteboard reports content changes without an SDL owner.
      clipboard_update = ClipboardController::LocalUpdate::ExternalChange;
#else
      if (!event.clipboard.owner)
        clipboard_update = ClipboardController::LocalUpdate::ExternalChange;
      else if (clipboard_update == ClipboardController::LocalUpdate::Poll)
        clipboard_update = ClipboardController::LocalUpdate::Check;
#endif
    }
  }
  clipboard_.HandleLocalUpdate(clipboard_update);
  clipboard_.ApplyPendingRemoteText();
  ProcessAutomationRequests();
#ifndef __OHOS__
  std::string activation_token;
  bool activation_requested =
      ui_->activation_receiver && ui_->activation_receiver->TakeRequest(&activation_token);
#ifdef __APPLE__
  if (ui_->tray) {
    const auto reopen = ui_->tray->TakeReopenRequest();
    if (reopen == MacTray::ReopenRequest::MainWindow) activation_requested = true;
    if (reopen == MacTray::ReopenRequest::Dock && !activation_requested)
      ShowWindowForDockReopen();
  }
#endif
  if (activation_requested) ShowMainWindow(activation_token);
#endif
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  if (ui_->main_activation_attempts > 0) {
    --ui_->main_activation_attempts;
    const auto& window = ui_->main->window();
    if (window.wayland_surface()) {
      if (platform::ActivateWaylandWindow(window.wayland_display(),
              window.wayland_surface(), ui_->main_activation_token))
        ui_->main_activation_attempts = 0;
    } else {
      if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
      if (X11ActivateWindow(ui_->x11_focus_display, "CrossDesk"))
        ui_->main_activation_attempts = 0;
    }
    if (ui_->main_activation_attempts == 0) ui_->main_activation_token.clear();
  }
  if (ui_->tray) {
    ui_->tray->ProcessEvents();
  }
#elif defined(_WIN32)
  if (ui_->tray) {
    ui_->tray->ProcessEvents();
  }
#endif
  if (ui_->login_launch_tray.pending()) {
    bool tray_ready_now = false;
#if _WIN32
    tray_ready_now = ui_->tray && ui_->tray->IsReady();
#endif
    const auto poll_time = std::chrono::steady_clock::now();
    if (ui_->login_launch_tray.Poll(poll_time, tray_ready_now) ==
        LoginLaunchTrayPolicy::Action::kRetryMinimizeToTray) {
      if (ui_->login_launch_tray.CompleteRetry(MinimizeMainWindowToTray(),
                                               poll_time) ==
          LoginLaunchTrayPolicy::Action::kShowMainWindow) {
        LOG_WARN(
            "System tray did not become ready during login startup; showing "
            "main window");
        PresentInitialMainWindow();
      }
    }
  }
  const auto now = std::chrono::steady_clock::now();

  if (need_to_rejoin_ && now - last_rejoin_check_time_ >= 1s) {
    last_rejoin_check_time_ = now;
    HandlePendingRejoins();
  }

#ifdef __APPLE__
  if (!ui_->keychain_preparation_started && ui_->main->window().is_visible() &&
      !ui_->main->window().is_minimized()) {
    ui_->keychain_preparation_started = true;
    std::vector<std::string> remembered;
    for (const auto& [_, record] : recent_connections_)
      if (record.remember_password && record.controller_id.empty()) remembered.push_back(record.remote_id);
    ui_->keychain_preparation = std::async(std::launch::async,
        [store = thumbnail_, cache = cache_path_, ids = std::move(remembered)] {
          return store->PrepareMacKeychain(cache, ids);
        });
  }
  if (ui_->keychain_preparation.valid() && ui_->keychain_preparation.wait_for(0ms) ==
      std::future_status::ready && ui_->keychain_preparation.get())
    reload_recent_connections_ = true;
#endif
  const bool was_reloading_recent_connections = reload_recent_connections_;
  HandleRecentConnections();
  if (was_reloading_recent_connections && !reload_recent_connections_) {
    ui_->recent_model_signature.clear();
    ui_->recent_preview_images.clear();
  }
  HandleConnectionStatusChange();
  HandlePendingPresenceProbe();
  HandlePresenceProbeTimeout();
  HandlePrivacy();
  if (privacy_settings_changed_) {
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_privacy_local_unlock_allowed(config_center_->IsPrivacyLocalUnlockAllowed());
    privacy_settings_changed_ = false;
  }
  HandleScreenLock();
  HandleWindowsServiceIntegration();
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  SyncXWaylandWindowActivation();
#else
  SyncStreamKeyboardFocus();
#endif
  auto* focused_stream = focus_on_stream_window_ ? FindStreamView(controlled_remote_id_) : nullptr;
  if (focused_stream) UpdateStreamKeyboardCapture(*focused_stream);
  if (devices_.TakeFullscreenToggle() && focused_stream && ui_->gallery_control_id.empty()) {
    if (ui_->input_display < 0) {
      focused_stream->window->invoke_toggle_fullscreen();
    } else {
      auto& window = focused_stream->display_windows.at(ui_->input_display).window->window();
      window.set_fullscreen(!window.is_fullscreen());
    }
  }
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  devices_.SetLayoutTextEnabled(start_keyboard_capturer_ && UseLocalKeyboardLayout());
#endif
  devices_.UpdateInteractions(WindowFullscreenKeyDown());
  if (devices_.TakeLocalMuteFailure())
    ui_->main->set_offline_warning(UiText(localization::mute_local_audio_failed[localization_language_index_]));
  if (!ui_->gallery_control_id.empty()) keyboard_.SendHeartbeat(false);
  ShareLocalCursorState();

  CloseDisconnectedSessions();
  UpdateLocalization();
  SyncMainWindow();
  SyncGallery();
  SyncConnectionDialog();
  SyncPlatformDialogs();
  // Suppress automatic release-notes modal after updates.
  if (ui_->main->get_release_welcome_pending()) {
    ui_->main->set_release_welcome_pending(false);
    config_center_->SetLastPresentedRelease(CROSSDESK_VERSION);
  }
  SyncStreamWindows();
  SyncSessionVideoStats();
  UpdateVideoFrameScheduler();
  SyncIncomingControllers();
  SyncTrustedDevices();
  for (auto it = ui_->file_browsers.begin(); it != ui_->file_browsers.end();) {
    if (!it->second->Tick()) it = ui_->file_browsers.erase(it);
    else {
      if (it->second->Visible())
        it->second->SetPeerName(SessionDisplayName(it->first));
      ++it;
    }
  }
  SyncClipboardNotification();
  SyncFileTransferNotifications();
#if defined(__APPLE__)
  // Native hide/show may complete after its callback. Re-evaluate after all
  // session windows have been synchronized, including the last session close.
  if (ui_->tray) ui_->tray->SyncDockVisibility();
#endif
  UpdateTickInterval();
}

void GuiApplication::PollUpdateCheck() {
#if CROSSDESK_HAS_UPDATER
  if (updater_) {
    // The event loop is running and initialization has completed.
    static bool startup_confirmed = false;
    if (!startup_confirmed) {
      updater_->ConfirmStartup();
      startup_confirmed = true;
    }
    if (updater_->Poll()) {
      exit_lock::MarkAuthorizedExit();
      exit_ = true;
      return;
    }
    const auto& latest = update_checker_->latest();
    const bool can_install = latest && updater_->Available(latest->update_envelope);
    const bool failed = updater_->state() == updater::Controller::State::Failed;
    const int language = localization::detail::ClampLanguageIndex(localization_language_index_);
    std::string status;
    if (updater_->busy()) {
      status = localization::update_preparing[language];
      if (updater_->state() == updater::Controller::State::Downloading)
        status += " " + std::to_string(updater_->progress()) + "%";
    } else if (failed) {
      status = (can_install ? localization::update_install_failed[language]
                            : localization::update_install_failed_manual[language]) +
               "\n" + updater_->error();
    }
    for (const auto& main : {ui_->main, ui_->wall}) {
      main->set_update_install_available(can_install);
      main->set_update_install_busy(updater_->busy());
      main->set_update_install_failed(failed);
      main->set_update_install_status(UiText(status));
    }
  }
#endif
  // The first tick runs after show()/event-loop startup. Poll never waits for
  // networking and all application/model changes remain on this UI thread.
  if (!update_checker_->Poll() ||
      (update_checker_->status() != UpdateChecker::Status::Available &&
       update_checker_->status() != UpdateChecker::Status::UpToDate)) {
    return;
  }
  const auto& info = *update_checker_->latest();
  latest_version_ = "v" + info.version;
  release_name_ = info.release_name;
  release_notes_ = info.release_notes;
  release_date_ = info.release_date;
  update_available_ = update_checker_->update_available();
  std::vector<ui::ReleaseNoteBlock> blocks;
  for (const auto& parsed : release_notes_text::Parse(release_notes_)) {
    ui::ReleaseNoteBlock block;
    block.content = parsed.content;
    block.section_gap = parsed.section_gap;
    blocks.push_back(std::move(block));
  }
  ui_->release_note_blocks_model->set_vector(std::move(blocks));
}

void GuiApplication::ShareLocalCursorState() {
  constexpr auto kCursorEchoSuppressionInterval = 300ms;
  constexpr auto kCursorStateHeartbeatInterval = 500ms;
  constexpr auto kCursorPositionShareInterval = 16ms;
  constexpr float kCursorPositionEpsilon = 0.00005f;

  struct Controller {
    std::string id;
    uint64_t epoch;
    bool supports_bitmap;
  };
  std::vector<Controller> connected_controllers;
  {
    std::shared_lock lock(connection_status_mutex_);
    connected_controllers.reserve(connection_status_.size());
    for (const auto& [remote_id, status] : connection_status_) {
      if (managed_host_frontend_ && remote_id.rfind("lan/", 0) != 0) continue;
      if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        const auto epoch = controller_connection_epochs_.find(remote_id);
        if (epoch != controller_connection_epochs_.end())
          connected_controllers.push_back({remote_id, epoch->second,
                                           cursor_image_controllers_.contains(remote_id)});
      }
    }
  }
  if (!is_server_mode_ || connected_controllers.empty()) {
    cursor_delivery_states_.clear();
    return;
  }

  CursorState sampled{};
  std::shared_ptr<const CapturedCursorImage> bitmap;
  const bool needs_bitmap = std::any_of(connected_controllers.begin(), connected_controllers.end(),
                                       [](const auto& controller) { return controller.supports_bitmap; });
  const bool sample_ok = cursor_state_provider_.Sample(
      devices_.display_info_list(), selected_display_, &sampled, needs_bitmap ? &bitmap : nullptr);
  if (!sample_ok) {
    sampled.render_mode = CursorRenderMode::unknown;
    if (sampled.hidden_reason == CursorHiddenReason::unspecified) {
      sampled.hidden_reason = CursorHiddenReason::sampling_failed;
    }
  } else if (sampled.render_mode == CursorRenderMode::legacy) {
    // Providers without platform-specific presentation metadata only need to
    // sample visible/shape; normalize that common case once for every peer.
    sampled.render_mode = sampled.visible ? CursorRenderMode::separate
                                          : CursorRenderMode::hidden;
    sampled.hidden_reason = sampled.visible ? CursorHiddenReason::unspecified
                                            : CursorHiddenReason::system_hidden;
  }

  const std::string* encoded_image = nullptr;
  if (sample_ok && sampled.visible && sampled.render_mode == CursorRenderMode::separate && bitmap) {
    if (last_captured_cursor_image_ != bitmap) {
      last_captured_cursor_image_ = bitmap;
      last_captured_cursor_image_id_ = CursorImageId(*bitmap);
    }
    const auto id = last_captured_cursor_image_id_;
    if (!encoded_cursor_images_.Touch(id))
      encoded_cursor_images_.Insert(id, EncodeCursorImage(*bitmap, id));
    encoded_image = encoded_cursor_images_.Find(id);
    if (!encoded_image->empty()) sampled.image_id = id;
  }

  const auto now = std::chrono::steady_clock::now();

  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      last_input_times;
  {
    std::lock_guard lock(remote_pointer_input_mutex_);
    for (const auto& controller : connected_controllers) {
      const auto& remote_id = controller.id;
      const auto input_it = last_remote_pointer_input_time_.find(remote_id);
      if (input_it != last_remote_pointer_input_time_.end()) {
        last_input_times.emplace(remote_id, input_it->second);
      }
    }
  }

  std::unordered_set<std::string> connected_ids;
  for (const auto& controller : connected_controllers) connected_ids.insert(controller.id);
  std::erase_if(cursor_delivery_states_, [&](const auto& entry) {
    return connected_ids.find(entry.first) == connected_ids.end();
  });

  struct CursorRecipient {
    std::string remote_id;
    bool include_position = true;
    uint64_t image_id = 0;
  };
  std::vector<CursorRecipient> recipients;
  for (const auto& [remote_id, epoch, supports_bitmap] : connected_controllers) {
    auto& delivery = cursor_delivery_states_[remote_id];
    if (delivery.connection_epoch != epoch) {
      delivery = {};
      delivery.connection_epoch = epoch;
    }
    const auto input_it = last_input_times.find(remote_id);
    const bool suppress_position =
        input_it != last_input_times.end() &&
        input_it->second != std::chrono::steady_clock::time_point{} &&
        now - input_it->second < kCursorEchoSuppressionInterval;
    delivery.feedback_pending =
        delivery.feedback_pending || suppress_position;

    const auto image_id = supports_bitmap ? sampled.image_id : 0;
    const CursorState& previous = delivery.last_sent;
    const bool shape_changed =
        image_id != previous.image_id ||
        !delivery.has_sent || sampled.render_mode != previous.render_mode ||
        sampled.hidden_reason != previous.hidden_reason ||
        (sample_ok &&
         (sampled.visible != previous.visible || sampled.shape != previous.shape ||
          std::abs(sampled.visual_offset_x - previous.visual_offset_x) >
              kCursorPositionEpsilon ||
          std::abs(sampled.visual_offset_y - previous.visual_offset_y) >
              kCursorPositionEpsilon));
    // Preserve sub-point cursor motion. At 10x client zoom, the old roughly
    // one-logical-pixel threshold became several visible phone points.
    const bool position_changed =
        sample_ok &&
        (!delivery.has_sent || sampled.position_valid != previous.position_valid ||
         sampled.display_id != previous.display_id ||
         (sampled.position_valid && previous.position_valid &&
          (std::abs(sampled.x - previous.x) > kCursorPositionEpsilon ||
           std::abs(sampled.y - previous.y) > kCursorPositionEpsilon)));
    const bool position_update_due =
        position_changed &&
        (delivery.last_sent_time.time_since_epoch().count() == 0 ||
         now - delivery.last_sent_time >= kCursorPositionShareInterval);
    const bool heartbeat_due =
        delivery.last_sent_time.time_since_epoch().count() == 0 ||
        now - delivery.last_sent_time >= kCursorStateHeartbeatInterval;
    // Position feedback waits for a good sample and the echo-suppression
    // interval. Appearance changes and heartbeats are independent of both.
    const bool include_position = sample_ok && !suppress_position;
    if (shape_changed || heartbeat_due ||
        (include_position && (delivery.feedback_pending || position_update_due))) {
      recipients.push_back({remote_id, include_position, image_id});
    }
  }
  if (recipients.empty()) return;

  sampled.seq = ++cursor_state_sequence_;
  for (const auto& recipient : recipients) {
    auto& delivery = cursor_delivery_states_[recipient.remote_id];
    CursorState outgoing = sampled;
    outgoing.image_id = recipient.image_id;
    if (!sample_ok) {
      // Explicitly report unknown to new receivers, but retain the last
      // presentation for peers that only understand visible/shape.
      outgoing = delivery.has_sent ? delivery.last_sent : CursorState{};
      if (!delivery.has_sent) {
        outgoing.visible = true;
        outgoing.shape = RemoteCursorShape::default_cursor;
      }
      outgoing.seq = sampled.seq;
      outgoing.image_id = 0;
      outgoing.render_mode = sampled.render_mode;
      outgoing.hidden_reason = sampled.hidden_reason;
    }
    outgoing.position_update = recipient.include_position;
    if (!recipient.include_position) {
      // Keep legacy receivers at their last acknowledged position as well.
      // New receivers honor position_update=false and leave their optimistic
      // local position untouched.
      outgoing.position_valid =
          delivery.has_sent && delivery.last_sent.position_valid;
      outgoing.x = delivery.has_sent ? delivery.last_sent.x : 0.5f;
      outgoing.y = delivery.has_sent ? delivery.last_sent.y : 0.5f;
      outgoing.display_id = delivery.has_sent
                                ? delivery.last_sent.display_id
                                : -1;
    }

    if (outgoing.image_id != 0 && !delivery.sent_images.Find(outgoing.image_id)) {
      const int result = SendControllerData(recipient.remote_id, encoded_image->data(),
                                            encoded_image->size(), kCursorImageStream);
      if (result == 0) {
        delivery.sent_images.Insert(outgoing.image_id, true);
        LOG_DEBUG("Sent cursor image: id={}, bytes={}", outgoing.image_id, encoded_image->size());
      } else {
        LOG_WARN("Send cursor image failed, ret={}", result);
        outgoing.image_id = 0;
      }
    }

    RemoteAction action{};
    action.type = ControlType::cursor_state;
    action.cs = outgoing;
    const std::string message = action.to_json();
    const int result = SendControllerData(recipient.remote_id, message.c_str(),
                                          message.size(), mouse_label_.c_str());
    if (result != 0) {
      LOG_WARN("Send cursor state failed, ret={}", result);
      continue;
    }

    if (!delivery.has_sent ||
        delivery.last_sent.render_mode != outgoing.render_mode ||
        delivery.last_sent.hidden_reason != outgoing.hidden_reason) {
      LOG_INFO("Send cursor presentation: mode={}, reason={}",
               static_cast<int>(outgoing.render_mode),
               static_cast<int>(outgoing.hidden_reason));
    }
    delivery.last_sent = outgoing;
    delivery.has_sent = true;
    if (recipient.include_position) {
      delivery.feedback_pending = false;
    }
    delivery.last_sent_time = now;
  }
}

bool GuiApplication::RequestPasswordChange(const std::string &password,
                                           bool is_auto_rotation) {
  if (!IdConnectionsAllowed()) return false;
  if (is_auto_rotation) {
    if (!ConnectedControllers().empty()) return false;
    if (ui_ && !ui_->controller_ids.empty()) return false;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [id, sess] : remote_sessions_) {
        if (sess && !sess->closing_.load()) return false;
      }
    }
  }
#ifdef _WIN32
  if (managed_host_frontend_) {
    if (password.size() < 6 || password.size() > 32 || password.find_first_not_of(
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != std::string::npos)
      return false;
    if (!SendLocalHostCommand({{"op", "password"},
                               {"password", password},
                               {"auto", is_auto_rotation}})) {
      offline_warning_text_ = service_host_in_other_session_
          ? localization::host_other_session[localization_language_index_]
          : localization::signal_disconnected[localization_language_index_];
      show_offline_warning_window_ = true;
    }
    return true;
  }
#endif
  const auto notify = [](const std::string& message) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey(message.c_str());
#else
    (void)message;
#endif
  };
  if (password.size() < 6 || password.size() > 32 ||
      password.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") !=
          std::string::npos) {
    notify("console_password_invalid");
    return false;
  }

  if (!peer_ || !signal_connected_) {
    offline_warning_text_ =
        localization::signal_disconnected[localization_language_index_];
    show_offline_warning_window_ = true;
    notify("console_password_offline");
    return true;
  }

  std::string request_id;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    if (password_change_pending_) {
      notify("console_password_pending");
      return true;
    }
    request_id =
        CreatePasswordChangeRequestId(++next_password_change_request_id_);
    password_change_pending_ = true;
    password_change_result_ready_ = false;
    password_change_succeeded_ = false;
    password_change_result_uncertain_ = false;
    password_change_recovery_ = false;
    password_change_requested_at_ = std::chrono::steady_clock::now();
    pending_password_change_request_id_ = request_id;
    pending_local_password_ = password;
    password_change_error_.clear();
  }

  const bool self_hosted = config_center_->IsSelfHosted();
  const std::string server_host =
      self_hosted ? config_center_->GetSignalServerHost()
                  : config_center_->GetDefaultServerHost();
  const int server_port =
      self_hosted ? config_center_->GetSignalServerPort()
                  : config_center_->GetDefaultSignalServerPort();
  const std::string pending_identity = std::string(client_id_) + "@" + password;
  if (!settings_.StagePendingPasswordChange(
          pending_identity, self_hosted, server_host, server_port, request_id)) {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    password_change_pending_ = false;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
    password_change_error_.clear();
    offline_warning_text_ = localization::failed[localization_language_index_];
    show_offline_warning_window_ = true;
    LOG_ERROR("Could not durably stage password change");
    notify("console_password_stage_failed");
    return true;
  }

  const nlohmann::json request = {{"type", "change_password"},
                                {"request_id", request_id},
                                {"new_password", password}};
  const std::string message = request.dump();
  if (PeerSendSignalMessage(peer_, message.data(), message.size()) != 0) {
    {
      std::lock_guard<std::mutex> lock(password_change_mutex_);
      password_change_pending_ = false;
      pending_password_change_request_id_.clear();
      pending_local_password_.clear();
      offline_warning_text_ =
          localization::signal_disconnected[localization_language_index_];
      show_offline_warning_window_ = true;
    }
    if (!settings_.ClearPendingPasswordChange()) {
      LOG_WARN("Could not clear unsent pending password change");
    }
    notify("console_password_send_failed");
  } else {
    notify("console_password_submitted");
  }
  return true;
}

void GuiApplication::HandlePasswordChangeResult() {
  if (managed_host_frontend_ || !IdConnectionsAllowed()) return;
  bool succeeded = false;
  bool uncertain = false;
  std::string error;

  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    if (password_change_pending_ && !password_change_result_ready_ &&
        std::chrono::steady_clock::now() - password_change_requested_at_ >=
            std::chrono::seconds(10)) {
      password_change_result_ready_ = true;
      password_change_succeeded_ = false;
      password_change_result_uncertain_ = true;
      password_change_error_ = "Server did not respond";
    }

    if (!password_change_result_ready_) {
      return;
    }

    succeeded = password_change_succeeded_;
    uncertain = password_change_result_uncertain_;
    error = password_change_error_;
    password_change_pending_ = false;
    password_change_result_ready_ = false;
    password_change_succeeded_ = false;
    password_change_result_uncertain_ = false;
    password_change_recovery_ = false;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
    password_change_error_.clear();
  }

  if (!succeeded) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey(
        uncertain ? "console_password_uncertain" : "console_password_rejected");
#endif
    if (uncertain) {
      LOG_WARN("Password change outcome is unknown; re-authenticating");
    } else {
      LOG_WARN("Password change failed");
      if (!settings_.ClearPendingPasswordChange()) {
        LOG_WARN("Could not clear rejected pending password change");
      }
    }
    offline_warning_text_ = localization::failed[localization_language_index_];
    if (!error.empty()) {
      offline_warning_text_ += ": " + error;
    }
    show_offline_warning_window_ = true;
    if (uncertain && peer_) {
      CloseConnectionPeer();
    }
    return;
  }

  if (!settings_.PromotePendingPasswordChange()) {
    // The pending credential was persisted before the request was sent, so it
    // remains sufficient for recovery even when promotion cannot be written.
    LOG_WARN("Password changed on server; pending recovery record retained");
  }

  LOG_INFO("Password changed successfully");
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().NotifyKey("console_password_confirmed");
#endif
  if (peer_) {
    CloseConnectionPeer();
  }
}

bool GuiApplication::RequestPersonalPasswordChange(
    const std::string& personal_password) {
  if (!IdConnectionsAllowed()) return false;
  const bool valid_personal =
      personal_password.empty() ||
      (personal_password.size() >= 6 && personal_password.size() <= 32 &&
       std::all_of(personal_password.begin(), personal_password.end(),
                   [](unsigned char ch) { return ch >= 0x21 && ch <= 0x7E; }));
  if (!valid_personal) {
    return false;
  }
#ifdef _WIN32
  if (managed_host_frontend_) {
    if (!SendLocalHostCommand(
            {{"op", "personal_password"}, {"password", personal_password}})) {
      if (service_host_in_other_session_) {
        const auto reply = nlohmann::json::parse(
            QueryCrossDeskService("set_personal_password:" + personal_password, 3000),
            nullptr, false);
        if (reply.is_object() && reply.value("ok", false)) {
          {
            std::lock_guard<std::mutex> lock(password_change_mutex_);
            has_personal_password_ = !personal_password.empty();
            personal_password_pending_ = false;
          }
          if (config_center_) {
            config_center_->SetHasPersonalPassword(!personal_password.empty());
          }
          return true;
        }
      }
      offline_warning_text_ = service_host_in_other_session_
          ? localization::host_other_session[localization_language_index_]
          : localization::signal_disconnected[localization_language_index_];
      show_offline_warning_window_ = true;
    }
    return true;
  }
#endif
  if (!peer_ || !signal_connected_) {
    offline_warning_text_ =
        localization::signal_disconnected[localization_language_index_];
    show_offline_warning_window_ = true;
    return true;
  }

  std::string request_id;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    // Sync the same personal password to Direct IP (LAN) mode so ID & Local IP share credentials
  if (lan_ && !personal_password.empty() && personal_password.size() >= 6) {
    try {
      lan_->SetPassword(personal_password);
      lan_personal_pw_synced_.store(true);
      std::error_code ec;
      const auto dir = LanDirectory();
      std::filesystem::create_directories(dir, ec);
      std::ofstream flag(dir / "personal_synced.flag", std::ios::binary | std::ios::trunc);
      if (flag) flag << "1";
    } catch (...) {}
  }
  if (personal_password_pending_) {
      return true;
    }
    request_id =
        CreatePasswordChangeRequestId(++next_password_change_request_id_);
    personal_password_pending_ = true;
    personal_password_result_ready_ = false;
    personal_password_succeeded_ = false;
    personal_password_result_has_password_ = !personal_password.empty();
    personal_password_requested_at_ = std::chrono::steady_clock::now();
    pending_personal_password_request_id_ = request_id;
    personal_password_error_.clear();
  }

  const nlohmann::json request = {
      {"type", "set_personal_password"},
      {"request_id", request_id},
      {"personal_password", personal_password}};
  const std::string message = request.dump();
  if (PeerSendSignalMessage(peer_, message.data(), message.size()) != 0) {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    personal_password_pending_ = false;
    pending_personal_password_request_id_.clear();
    offline_warning_text_ =
        localization::signal_disconnected[localization_language_index_];
    show_offline_warning_window_ = true;
  }
  return true;
}

void GuiApplication::HandlePersonalPasswordChangeResult() {
  if (managed_host_frontend_ || !IdConnectionsAllowed()) return;
  bool succeeded = false;
  bool has_pw = false;
  std::string error;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    if (personal_password_pending_ && !personal_password_result_ready_ &&
        std::chrono::steady_clock::now() - personal_password_requested_at_ >=
            std::chrono::seconds(10)) {
      personal_password_result_ready_ = true;
      personal_password_succeeded_ = false;
      personal_password_error_ =
          localization_language_index_ == 1
              ? "Server did not respond"
              : "El servidor no respondió";
    }
    if (!personal_password_result_ready_) {
      return;
    }
    succeeded = personal_password_succeeded_;
    has_pw = personal_password_result_has_password_;
    error = personal_password_error_;
    personal_password_pending_ = false;
    personal_password_result_ready_ = false;
    personal_password_succeeded_ = false;
    pending_personal_password_request_id_.clear();
    personal_password_error_.clear();
    if (succeeded) {
      has_personal_password_ = has_pw;
    }
  }

  if (!succeeded) {
    LOG_WARN("Personal password update failed: {}", error);
    offline_warning_text_ = localization::failed[localization_language_index_];
    if (!error.empty()) {
      offline_warning_text_ += ": " + error;
    }
    show_offline_warning_window_ = true;
    return;
  }

  if (config_center_) {
    config_center_->SetHasPersonalPassword(has_pw);
  }
  LOG_INFO("Personal password updated successfully (active={})", has_pw);
}

void GuiRuntime::PollRemotePrintSpool() {
  const auto controllers = ConnectedControllers();
  if (controllers.empty()) return;
  const auto jobs = remote_print_.PollReadyHostJobs();
  for (const auto& staged_path : jobs) {
    const auto u8 = staged_path.u8string();
    const std::string path_str(u8.begin(), u8.end());
    for (size_t i = 0; i < controllers.size(); ++i) {
      const bool is_last = (i + 1 == controllers.size());
      transfers_.SendRemotePrintFile(path_str, file_label_, controllers[i], is_last);
    }
  }
}

void GuiRuntime::HandleIncomingRemotePrint(const std::string& remote_id,
                                           const std::string& wire_name,
                                           const std::string& received_path) {
  const auto props = FindRemoteSession(remote_id);
  const bool english = localization_language_index_ == 1;
  const auto path = PathFromUtf8(received_path);
  if (!props || !props->remote_print_enabled_.load()) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (props) {
      std::lock_guard lock(props->remote_print_mutex_);
      props->remote_print_status_ =
          english ? "Remote printing is disabled" : "Impresión remota desactivada";
    }
    return;
  }

  RemotePrintManager::PrintMode mode = RemotePrintManager::PrintMode::DefaultPrinter;
  std::string printer_name;
  {
    std::lock_guard lock(props->remote_print_mutex_);
    const int idx = props->remote_print_target_index_;
    if (idx == 1) {
      mode = RemotePrintManager::PrintMode::PreviewDialog;
    } else if (idx >= 2 &&
               static_cast<size_t>(idx - 2) < props->remote_print_printers_.size()) {
      mode = RemotePrintManager::PrintMode::SpecificPrinter;
      printer_name = props->remote_print_printers_[static_cast<size_t>(idx - 2)];
    }
  }

  const std::string status = RemotePrintManager::DispatchIncomingPrintJob(
      path, wire_name, mode, printer_name, english);
  {
    std::lock_guard lock(props->remote_print_mutex_);
    props->remote_print_status_ = status;
  }
  LOG_INFO("RemotePrint: {}", status);
}

namespace {
int64_t NowChatEpoch() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string StripNineDigits(const std::string& raw) {
  std::string digits;
  digits.reserve(raw.size());
  for (unsigned char c : raw) {
    if (c >= '0' && c <= '9') digits.push_back(static_cast<char>(c));
  }
  return digits;
}

std::string FormatChatEpoch(int64_t epoch) {
  const std::time_t t = epoch > 0 ? static_cast<std::time_t>(epoch)
                                  : std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  const std::time_t now_t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm msg_tm{}, now_tm{};
#ifdef _WIN32
  localtime_s(&msg_tm, &t);
  localtime_s(&now_tm, &now_t);
#else
  localtime_r(&t, &msg_tm);
  localtime_r(&now_t, &now_tm);
#endif
  char buf[32]{};
  if (msg_tm.tm_year == now_tm.tm_year && msg_tm.tm_yday == now_tm.tm_yday) {
    std::snprintf(buf, sizeof(buf), "%02d:%02d", msg_tm.tm_hour, msg_tm.tm_min);
  } else {
    std::snprintf(buf, sizeof(buf), "%02d/%02d %02d:%02d",
                  msg_tm.tm_mday, msg_tm.tm_mon + 1, msg_tm.tm_hour, msg_tm.tm_min);
  }
  return buf;
}

std::string CurrentChatTimestamp() {
  return FormatChatEpoch(NowChatEpoch());
}

std::pair<std::string, int> ChatRelayEndpoint(ConfigCenter* cfg) {
  const bool self_hosted = cfg && cfg->IsSelfHosted();
  std::string host = self_hosted ? cfg->GetSignalServerHost() : "";
  int port = self_hosted ? cfg->GetSignalServerPort() : 0;
  if (host.empty()) host = cfg ? cfg->GetDefaultServerHost() : "remoto.torobyte.com";
  if (port <= 0 || port > 65535) port = cfg ? cfg->GetDefaultSignalServerPort() : 9099;
  return {host, port};
}
}  // namespace

void GuiRuntime::SyncHostWallpaperState() {
  if (cache_path_.empty() || !config_center_) return;
  const auto controllers = ConnectedControllers();
  if (controllers.empty()) {
    {
      std::lock_guard lock(host_wallpaper_mutex_);
      wallpaper_override_controllers_.clear();
      wallpaper_override_mode_controllers_.clear();
    }
    if (wallpaper_.IsHidden()) {
      wallpaper_.SetHidden(false, std::filesystem::path(cache_path_));
    }
    return;
  }
  int want_mode = config_center_->IsHideWallpaperOnConnect() ? 1 : 0;
  std::string custom_img_path;
  {
    std::lock_guard lock(host_wallpaper_mutex_);
    custom_img_path = remote_support_wallpaper_path_;
    for (auto it = wallpaper_override_mode_controllers_.begin();
         it != wallpaper_override_mode_controllers_.end();) {
      if (std::find(controllers.begin(), controllers.end(), it->first) == controllers.end()) {
        it = wallpaper_override_mode_controllers_.erase(it);
      } else {
        ++it;
      }
    }
    if (!wallpaper_override_mode_controllers_.empty()) {
      int highest = -1;
      for (const auto& [_, ov] : wallpaper_override_mode_controllers_) {
        if (ov > highest) highest = ov;
      }
      if (highest >= 0) want_mode = highest;
    }
  }
  wallpaper_.SetMode(want_mode, std::filesystem::path(cache_path_),
                     std::filesystem::path(custom_img_path));
}

void GuiRuntime::SetHostWallpaperOverride(const std::string& remote_id, bool hidden) {
  SetHostWallpaperMode(remote_id, hidden ? 1 : 0);
}

void GuiRuntime::SetHostWallpaperMode(const std::string& remote_id, int mode) {
  {
    std::lock_guard lock(host_wallpaper_mutex_);
    wallpaper_override_mode_controllers_[remote_id] = std::clamp(mode, 0, 2);
  }
  SyncHostWallpaperState();
}

void GuiRuntime::SetRemoteSupportWallpaperPath(const std::string& path) {
  {
    std::lock_guard lock(host_wallpaper_mutex_);
    remote_support_wallpaper_path_ = path;
  }
}

void GuiRuntime::SetHostInputBlocked(const std::string& remote_id, bool blocked) {
  {
    std::lock_guard lock(host_wallpaper_mutex_);
    if (blocked) input_blocked_controllers_.insert(remote_id);
    else input_blocked_controllers_.erase(remote_id);
  }
  SyncHostInputBlockState();
}

#ifdef _WIN32
namespace {
std::atomic<bool> g_local_input_hook_active{false};
std::atomic<DWORD> g_local_input_hook_tid{0};
std::mutex g_local_input_hook_mu;
std::thread g_local_input_hook_thread;

LRESULT CALLBACK TorobyteBlockKbProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && g_local_input_hook_active.load()) {
    const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    // Allow synthetic/injected input from the remote technician; block physical user input.
    if (kb && (kb->flags & LLKHF_INJECTED) == 0) {
      return 1;
    }
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK TorobyteBlockMouseProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && g_local_input_hook_active.load()) {
    const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
    // Allow synthetic/injected input from the remote technician; block physical user mouse.
    if (ms && (ms->flags & LLMHF_INJECTED) == 0) {
      return 1;
    }
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

void SetWindowsLocalOnlyInputBlock(bool enable) {
  std::lock_guard<std::mutex> lk(g_local_input_hook_mu);
  if (enable) {
    if (g_local_input_hook_active.exchange(true)) return;
    if (g_local_input_hook_thread.joinable()) g_local_input_hook_thread.join();
    g_local_input_hook_thread = std::thread([] {
      g_local_input_hook_tid.store(GetCurrentThreadId());
      HHOOK kb = SetWindowsHookExW(WH_KEYBOARD_LL, TorobyteBlockKbProc, nullptr, 0);
      HHOOK ms = SetWindowsHookExW(WH_MOUSE_LL, TorobyteBlockMouseProc, nullptr, 0);
      MSG msg{};
      while (g_local_input_hook_active.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_QUIT) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (kb) UnhookWindowsHookEx(kb);
      if (ms) UnhookWindowsHookEx(ms);
      g_local_input_hook_tid.store(0);
    });
  } else {
    g_local_input_hook_active.store(false);
    const DWORD tid = g_local_input_hook_tid.load();
    if (tid != 0) PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (g_local_input_hook_thread.joinable()) g_local_input_hook_thread.join();
    BlockInput(FALSE);
  }
}
}  // namespace
#endif

void GuiRuntime::SyncHostInputBlockState() {
  const auto active = ConnectedControllers();
  std::unordered_set<std::string> active_set(active.begin(), active.end());
  bool want_block = false;
  {
    std::lock_guard lock(host_wallpaper_mutex_);
    for (auto it = input_blocked_controllers_.begin();
         it != input_blocked_controllers_.end();) {
      if (!active_set.contains(*it)) it = input_blocked_controllers_.erase(it);
      else ++it;
    }
    want_block = !input_blocked_controllers_.empty();
  }
  const bool prev = host_input_currently_blocked_.exchange(want_block);
  if (prev != want_block) {
#ifdef _WIN32
    SetWindowsLocalOnlyInputBlock(want_block);
    LOG_INFO("Host remote input block (local user only) -> {}", want_block ? "LOCKED" : "UNLOCKED");
#elif defined(__APPLE__)
    SetMacLocalOnlyInputBlock(want_block);
    LOG_INFO("Host remote input block macOS (local user only) -> {}", want_block ? "LOCKED" : "UNLOCKED");
#endif
  }
}

void GuiRuntime::SendSessionControlJson(const std::shared_ptr<RemoteSession>& props,
                                        const nlohmann::json& payload) {
  if (!props || props->closing_) return;
  MiniRtcPeerPtr* peer = nullptr;
  std::shared_ptr<PeerEventHandler> events;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    peer = props->peer_;
    events = props->peer_events_;
  }
  if (!peer || !events) return;
  auto cb = events->EnterCallback();
  if (!cb || !events->DataAllowed()) return;
  const std::string dumped = payload.dump();
  const std::string wire = events->WireId(props->remote_id_);
  PeerSendReliableDataFrameToPeer(peer, dumped.data(), dumped.size(),
                                  props->control_data_label_.c_str(),
                                  wire.data(), wire.size());
}

bool GuiRuntime::IsSoporteRapidoControllerApproved(const std::string& remote_id) const {
  std::lock_guard lock(sr_mutex_);
  if (!sr_config_.active) return true;
  return sr_approved_controllers_.contains(remote_id);
}

void GuiRuntime::PersistChatHistoryEntry(const std::string& raw_peer_id,
                                         const std::string& raw_sender_id,
                                         const std::string& raw_recipient_id,
                                         const std::string& sender_name,
                                         const std::string& text,
                                         int64_t created_at,
                                         int64_t server_id) {
  static std::mutex history_io_mutex;
  std::lock_guard io_lock(history_io_mutex);
  const std::string peer_id = StripNineDigits(raw_peer_id);
  if (peer_id.size() != 9 || text.empty() || cache_path_.empty()) return;
  if (text.rfind("__TB_CALL__:", 0) == 0 || text.rfind("__TB_CALL_END__:", 0) == 0) return;
  auto history = account::LoadLocalChatHistory(cache_path_, peer_id);
  const std::string sender_id = StripNineDigits(raw_sender_id);
  const std::string recipient_id = StripNineDigits(raw_recipient_id);
  const int64_t ts_epoch = created_at > 0 ? created_at : NowChatEpoch();
  for (auto& existing : history) {
    if (server_id > 0 && existing.id == server_id) return;
    if (existing.sender_id == sender_id && existing.text == text &&
        std::abs(existing.created_at - ts_epoch) <= 15) {
      if (existing.id == 0 && server_id > 0) {
        existing.id = server_id;
        account::SaveLocalChatHistory(cache_path_, peer_id, history);
      }
      return;
    }
  }
  account::RelayChatMessage rec;
  rec.id = server_id;
  rec.sender_id = sender_id;
  rec.recipient_id = recipient_id;
  rec.sender_name = sender_name;
  rec.text = text;
  rec.created_at = ts_epoch;
  history.push_back(std::move(rec));
  account::SaveLocalChatHistory(cache_path_, peer_id, history);
}

void GuiRuntime::LoadPeerChatHistoryIntoSession(
    const std::shared_ptr<RemoteSession>& props) {
  if (!props || cache_path_.empty()) return;
  const std::string peer_id = StripNineDigits(props->remote_id_);
  if (peer_id.size() != 9) return;
  const auto history = account::LoadLocalChatHistory(cache_path_, peer_id);
  if (history.empty()) return;
  const std::string my_id = StripNineDigits(std::string(client_id_));
  const bool english = localization_language_index_ == 1;
  std::lock_guard lock(props->chat_mutex_);
  if (!props->chat_messages_.empty()) return;
  for (const auto& m : history) {
    if (m.text.rfind("__TB_CALL__:", 0) == 0 || m.text.rfind("__TB_CALL_END__:", 0) == 0) continue;
    const bool from_local = (!my_id.empty() && m.sender_id == my_id);
    const std::string label = from_local
                                  ? (english ? "You" : "Tú")
                                  : (m.sender_name.empty() ? FormatPeerId(peer_id) : m.sender_name);
    props->chat_messages_.push_back({label, m.text, FormatChatEpoch(m.created_at), from_local});
  }
  ++props->chat_revision_;
}

void GuiRuntime::HandleIncomingChat(const std::string& remote_id,
                                    bool is_controller_side,
                                    const std::string& sender,
                                    const std::string& text,
                                    const std::string& timestamp) {
  const std::string ts = timestamp.empty() ? CurrentChatTimestamp() : timestamp;
  const bool english = localization_language_index_ == 1;
  const std::string peer_digits = StripNineDigits(remote_id);
  const std::string my_digits = StripNineDigits(std::string(client_id_));
  const int64_t now_epoch = NowChatEpoch();
  if (peer_digits.size() == 9) {
    PersistChatHistoryEntry(peer_digits, peer_digits, my_digits,
                            sender.empty() ? FormatPeerId(peer_digits) : sender,
                            text, now_epoch, 0);
  }
  if (is_controller_side) {
    const auto props = FindRemoteSession(remote_id);
    if (!props) return;
    std::lock_guard lock(props->chat_mutex_);
    props->chat_messages_.push_back({
        sender.empty() ? (english ? "Remote user" : "Usuario remoto") : sender,
        text, ts, false});
    ++props->chat_unread_count_;
    ++props->chat_revision_;
  } else {
    std::lock_guard lock(host_chat_mutex_);
    if (host_chat_peer_id_ != peer_digits && peer_digits.size() == 9) {
      host_chat_peer_id_ = peer_digits;
      host_chat_peer_name_ = sender;
      host_chat_messages_.clear();
      for (const auto& m : account::LoadLocalChatHistory(cache_path_, peer_digits)) {
        const bool from_local = (!my_digits.empty() && m.sender_id == my_digits);
        host_chat_messages_.push_back({
            from_local ? (english ? "You" : "Tú")
                       : (m.sender_name.empty() ? (english ? "Technician" : "Técnico") : m.sender_name),
            m.text, FormatChatEpoch(m.created_at), from_local, m.id, m.created_at});
      }
    } else {
      host_chat_peer_id_ = peer_digits.empty() ? remote_id : peer_digits;
      if (!sender.empty()) host_chat_peer_name_ = sender;
      host_chat_messages_.push_back({
          sender.empty() ? (english ? "Technician" : "Técnico") : sender,
          text, ts, false, 0, now_epoch});
    }
    host_chat_open_requested_ = true;
    ++host_chat_revision_;
  }
}

void GuiRuntime::SendControllerChatMessage(
    const std::shared_ptr<RemoteSession>& props, const std::string& text) {
  if (!props || text.empty()) return;
  const bool english = localization_language_index_ == 1;
  const std::string ts = CurrentChatTimestamp();
  const std::string sender = english ? "Technician" : "Técnico";
  const int64_t now_epoch = NowChatEpoch();
  const std::string peer_digits = StripNineDigits(props->remote_id_);
  const std::string my_digits = StripNineDigits(std::string(client_id_));
  {
    std::lock_guard lock(props->chat_mutex_);
    props->chat_messages_.push_back({english ? "You" : "Tú", text, ts, true});
    ++props->chat_revision_;
  }
  if (peer_digits.size() == 9) {
    const auto [host, port] = ChatRelayEndpoint(config_center_.get());
    const std::string cache_dir = cache_path_;
    std::thread([this, cache_dir, host, port, my_digits, peer_digits, sender, text, now_epoch]() {
      PersistChatHistoryEntry(peer_digits, my_digits, peer_digits, sender, text, now_epoch, 0);
      if (my_digits.size() == 9) {
        account::SendChatRelay(host, port, my_digits, peer_digits, sender, text);
      }
    }).detach();
  }
  SendSessionControlJson(props, {{"type", "torobyte_chat"},
                                 {"sender", sender},
                                 {"text", text},
                                 {"ts", ts}});
}

void GuiRuntime::SendHostChatMessage(const std::string& text) {
  if (text.empty()) return;
  const bool english = localization_language_index_ == 1;
  const std::string ts = CurrentChatTimestamp();
  const int64_t now_epoch = NowChatEpoch();
  std::string target;
  {
    std::lock_guard lock(host_chat_mutex_);
    target = host_chat_peer_id_;
    if (target.empty()) {
      const auto controllers = ConnectedControllers();
      if (!controllers.empty()) target = controllers.front();
    }
    host_chat_messages_.push_back({english ? "You" : "Tú", text, ts, true, 0, now_epoch});
    ++host_chat_revision_;
  }
  if (target.empty()) return;
  const std::string target_digits = StripNineDigits(target);
  const std::string my_digits = StripNineDigits(std::string(client_id_));
  const auto controllers = ConnectedControllers();
  const bool active_controller =
      std::find(controllers.begin(), controllers.end(), target) != controllers.end();
  const std::string sender_label =
      active_controller ? (english ? "Remote user" : "Usuario remoto")
                        : (my_digits.size() == 9 ? FormatPeerId(my_digits)
                                                 : (english ? "Support" : "Soporte"));
  if (active_controller) {
    const std::string dumped = nlohmann::json{
        {"type", "torobyte_chat"},
        {"sender", sender_label},
        {"text", text},
        {"ts", ts}}.dump();
    SendControllerData(target, dumped.data(), dumped.size(), control_data_label_.c_str());
  }
  // Persist locally & relay through server off the UI thread so typing/sending is instant!
  if (target_digits.size() == 9) {
    const auto [host, port] = ChatRelayEndpoint(config_center_.get());
    std::thread([this, host, port, my_digits, target_digits, sender_label, text, now_epoch]() {
      PersistChatHistoryEntry(target_digits, my_digits, target_digits, sender_label, text, now_epoch, 0);
      if (my_digits.size() == 9 && my_digits != target_digits) {
        account::SendChatRelay(host, port, my_digits, target_digits, sender_label, text);
      }
    }).detach();
  }
}

void GuiRuntime::HandleRemotePrinterCommand(const std::string& remote_id,
                                            const std::string& op) {
  if (op == "torobyte_query_printer") {
    const bool installed = RemotePrintManager::IsVirtualPrinterInstalled();
    const std::string dumped = nlohmann::json{
        {"type", "torobyte_printer_status"},
        {"installed", installed},
        {"message", ""}}.dump();
    SendControllerData(remote_id, dumped.data(), dumped.size(), control_data_label_.c_str());
    return;
  }
  if (op == "torobyte_install_printer") {
    std::thread([this, remote_id]() {
      std::string err;
      const bool ok = RemotePrintManager::RequestInstallVirtualPrinterElevated(&err);
      const std::string dumped = nlohmann::json{
          {"type", "torobyte_printer_status"},
          {"installed", ok},
          {"message", ok ? "Torobyte Remote Printer instalada ✓" : err}}.dump();
      SendControllerData(remote_id, dumped.data(), dumped.size(), control_data_label_.c_str());
    }).detach();
  }
}

void GuiRuntime::HandleRemotePrinterStatus(const std::string& remote_id,
                                           bool installed,
                                           const std::string& message) {
  const auto props = FindRemoteSession(remote_id);
  if (!props) return;
  std::lock_guard lock(props->remote_print_mutex_);
  props->remote_printer_installed_known_ = true;
  props->remote_printer_installed_ = installed;
  props->remote_printer_installing_ = false;
  if (!message.empty()) props->remote_print_status_ = message;
}

void GuiRuntime::SendRemoteSystemAction(const std::shared_ptr<RemoteSession>& props,
                                        const std::string& action) {
  if (!props || !props->peer_ || action.empty()) return;
  if (action == "send_sas" || action == "lock_screen") {
    RemoteAction ra{};
    ra.type = ControlType::service_command;
    ra.c.flag = (action == "send_sas") ? ServiceCommandFlag::send_sas
                                       : ServiceCommandFlag::lock_workstation;
    const std::string wire = ra.to_json();
    if (auto parsed = nlohmann::json::parse(wire, nullptr, false); !parsed.is_discarded()) {
      SendSessionControlJson(props, parsed);
    }
  }
  SendSessionControlJson(props, {{"type", "torobyte_sys_action"}, {"action", action}});
}

void GuiRuntime::HandleIncomingSystemAction(const std::string& remote_id,
                                            const std::string& action) {
  (void)remote_id;
  LOG_INFO("Torobyte remote system action requested: {}", action);
#ifdef _WIN32
  if (action == "send_sas") {
    pending_windows_service_sas_.store(true, std::memory_order_relaxed);
    return;
  }
  if (action == "lock_screen") {
    LockWorkStation();
    return;
  }
  if (action == "task_manager") {
    ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
    return;
  }
  if (action == "open_terminal") {
    ShellExecuteW(nullptr, L"open", L"cmd.exe", nullptr, nullptr, SW_SHOWNORMAL);
    return;
  }
  if (action == "show_desktop") {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = 'D';
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = 'D'; inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = VK_LWIN; inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
    return;
  }
  if (action == "open_run") {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD; inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD; inputs[1].ki.wVk = 'R';
    inputs[2].type = INPUT_KEYBOARD; inputs[2].ki.wVk = 'R'; inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD; inputs[3].ki.wVk = VK_LWIN; inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
    return;
  }
  if (action == "reboot") {
    ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/r /t 3 /f", nullptr, SW_HIDE);
    return;
  }
  if (action == "shutdown") {
    ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/s /t 3 /f", nullptr, SW_HIDE);
    return;
  }
  if (action == "install_remote_host" || action == "install_remote_full") {
    const bool want_host = (action == "install_remote_host");
    std::thread([want_host]() {
      const std::string filter = want_host
          ? "$_.name -match 'Host.*x64.*\\.exe$' -or $_.name -match 'Host.*\\.exe$'"
          : "$_.name -match '(Torobyte|CrossDesk).*x64.*\\.exe$' -and $_.name -notmatch 'Host|QuickSupport|QS|Portable'";
      const std::string ps =
          "$ErrorActionPreference='Stop';"
          "$r=Invoke-RestMethod -Uri 'https://api.github.com/repos/torobyte/torobyte-remote/releases/latest' -Headers @{'User-Agent'='TorobyteRemote'};"
          "$a=$r.assets | Where-Object { " + filter + " } | Select-Object -First 1;"
          "if(-not $a){ $a=$r.assets | Where-Object { $_.name -like '*.exe' -and $_.name -notlike '*QS*' } | Select-Object -First 1 };"
          "if($a){ $dst=Join-Path $env:TEMP $a.name; Invoke-WebRequest -Uri $a.browser_download_url -OutFile $dst; Start-Process -FilePath $dst -Verb RunAs }";
      std::wstring wps(ps.begin(), ps.end());
      std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -Command \"" + wps + L"\"";
      ShellExecuteW(nullptr, L"open", L"powershell.exe", args.c_str(), nullptr, SW_HIDE);
    }).detach();
    return;
  }
#elif defined(__APPLE__)
  auto run_bg = [](const char* cmd) {
    std::thread([c = std::string(cmd)]() {
      const int rc = std::system(c.c_str());
      (void)rc;
    }).detach();
  };
  if (action == "lock_screen") {
    run_bg("/usr/bin/pmset displaysleepnow");
  } else if (action == "task_manager") {
    run_bg("/usr/bin/open -a 'Activity Monitor'");
  } else if (action == "open_terminal") {
    run_bg("/usr/bin/open -a Terminal");
  } else if (action == "show_desktop") {
    run_bg("/usr/bin/osascript -e 'tell application \"System Events\" to key code 103'");
  } else if (action == "open_run") {
    run_bg("/usr/bin/osascript -e 'tell application \"System Events\" to keystroke space using command down'");
  } else if (action == "reboot") {
    run_bg("/usr/bin/osascript -e 'tell application \"System Events\" to restart'");
  } else if (action == "shutdown") {
    run_bg("/usr/bin/osascript -e 'tell application \"System Events\" to shut down'");
  } else if (action == "install_remote_host" || action == "install_remote_full") {
    const bool want_host = (action == "install_remote_host");
    std::thread([want_host]() {
      const char* arch_pat =
#if defined(__aarch64__) || defined(__arm64__)
          "arm64";
#else
          "x64";
#endif
      const std::string cmd =
          std::string("python3 -c \"import json,urllib.request,subprocess,os; "
          "rel=json.loads(urllib.request.urlopen(urllib.request.Request('https://api.github.com/repos/torobyte/torobyte-remote/releases/latest',headers={'User-Agent':'TorobyteRemote'})).read()); "
          "assets=[a for a in rel.get('assets',[]) if a['name'].endswith('.dmg') and '") + arch_pat + "' in a['name'].lower()]; "
          "cand=[a for a in assets if " + (want_host ? "'host' in a['name'].lower()" : "'host' not in a['name'].lower()") + "]; "
          "a=(cand or assets)[0]; dst='/tmp/'+a['name']; "
          "urllib.request.urlretrieve(a['browser_download_url'],dst); subprocess.Popen(['open',dst])\" &";
      const int rc = std::system(cmd.c_str());
      (void)rc;
    }).detach();
  }
#else
  (void)action;
#endif
}

void GuiRuntime::SendHostCallJson(const nlohmann::json& payload) {
  std::string target;
  {
    std::lock_guard lock(host_call_mutex_);
    target = host_call_peer_id_;
  }
  if (target.empty()) {
    std::lock_guard lock(host_chat_mutex_);
    target = host_chat_peer_id_;
  }
  if (target.empty()) {
    const auto controllers = ConnectedControllers();
    if (!controllers.empty()) target = controllers.front();
  }
  if (target.empty()) return;
  const std::string dumped = payload.dump();
  SendControllerData(target, dumped.data(), dumped.size(), control_data_label_.c_str());
}

void GuiRuntime::ApplySavedCallVideoConfig(SupportCallManager& mgr) {
  if (!config_center_) return;
  mgr.SetPreferredDevices(
      config_center_->GetCallMicDevice(),
      config_center_->GetCallSpeakerDevice(),
      config_center_->GetCallCameraDevice());
  const std::string bg_path = config_center_->GetCallBgImagePath();
  if (!bg_path.empty() && thumbnail_) {
    std::vector<unsigned char> rgba;
    int w = 0, h = 0;
    if (thumbnail_->DecodeImage(std::filesystem::path(bg_path), 192, 144, &rgba, &w, &h)) {
      mgr.SetCustomBackgroundRgba(w, h, rgba.data());
    }
  }
  const int mode = std::clamp(config_center_->GetCallBgMode(), 0, 2);
  mgr.SetVideoBgMode(static_cast<VideoBgMode>(mode));
}

namespace {
std::string UrlEncodeCallParam(const std::string& raw) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(raw.size() * 2);
  for (unsigned char c : raw) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

std::string MakeCallRoomId(const std::string& a, const std::string& b) {
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
  std::string sa, sb;
  for (char c : a) if (std::isalnum(static_cast<unsigned char>(c))) sa.push_back(c);
  for (char c : b) if (std::isalnum(static_cast<unsigned char>(c))) sb.push_back(c);
  if (sa.size() > 9) sa.resize(9);
  if (sb.size() > 9) sb.resize(9);
  return "tb_" + (sa.empty() ? "a" : sa) + "_" + (sb.empty() ? "b" : sb) + "_" +
         std::to_string(ms % 100000000LL);
}

void OpenHdWebRtcCallBrowser(const std::string& server_host,
                             const std::string& room_id, bool with_video,
                             const std::string& display_name) {
  std::string host = server_host;
  if (host.empty()) host = "remoto.torobyte.com";
  auto p = host.find("://");
  if (p != std::string::npos) host = host.substr(p + 3);
  auto sl = host.find('/');
  if (sl != std::string::npos) host = host.substr(0, sl);
  const std::string url = "https://" + host + "/call/?room=" +
                          UrlEncodeCallParam(room_id) + "&mode=" +
                          (with_video ? "video" : "audio") + "&name=" +
                          UrlEncodeCallParam(display_name.empty() ? "Participante" : display_name);
#ifdef _WIN32
  std::wstring wurl(url.begin(), url.end());
  ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
  std::string cmd = "open \"" + url + "\" >/dev/null 2>&1 &";
  std::system(cmd.c_str());
#else
  std::string cmd = "xdg-open \"" + url + "\" >/dev/null 2>&1 &";
  std::system(cmd.c_str());
#endif
}

std::string DesktopBase64Encode(const uint8_t* data, size_t len) {
  static constexpr char kT[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  size_t i = 0;
  while (i + 3 <= len) {
    uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                 (static_cast<uint32_t>(data[i + 1]) << 8) | data[i + 2];
    out.push_back(kT[(v >> 18) & 63]);
    out.push_back(kT[(v >> 12) & 63]);
    out.push_back(kT[(v >> 6) & 63]);
    out.push_back(kT[v & 63]);
    i += 3;
  }
  if (len - i == 1) {
    uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    out.push_back(kT[(v >> 18) & 63]);
    out.push_back(kT[(v >> 12) & 63]);
    out.push_back('=');
    out.push_back('=');
  } else if (len - i == 2) {
    uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                 (static_cast<uint32_t>(data[i + 1]) << 8);
    out.push_back(kT[(v >> 18) & 63]);
    out.push_back(kT[(v >> 12) & 63]);
    out.push_back(kT[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

std::vector<uint8_t> DesktopBase64Decode(const std::string& input) {
  auto val = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::vector<uint8_t> out;
  out.reserve((input.size() * 3) / 4);
  uint32_t acc = 0;
  int bits = 0;
  for (unsigned char c : input) {
    if (std::isspace(c)) continue;
    if (c == '=') break;
    int d = val(c);
    if (d < 0) break;
    acc = (acc << 6) | static_cast<uint32_t>(d);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

std::string FormatShortBytes(int64_t bytes) {
  char buf[32]{};
  if (bytes >= 1024LL * 1024LL) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024LL) {
    std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
  } else {
    std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
  }
  return std::string(buf);
}

std::string FormatShortEpoch(int64_t ts) {
  if (ts <= 0) return "—";
  std::time_t tt = static_cast<std::time_t>(ts);
  std::tm tm_val{};
#ifdef _WIN32
  localtime_s(&tm_val, &tt);
#else
  localtime_r(&tt, &tm_val);
#endif
  char buf[32]{};
  std::strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M", &tm_val);
  return std::string(buf);
}
}  // namespace

void GuiRuntime::StartControllerSupportCall(const std::shared_ptr<RemoteSession>& props,
                                            bool with_video) {
  if (!props) return;
  ApplySavedCallVideoConfig(props->support_call_);
  props->call_stop_pending_.store(false);
  const bool started = props->support_call_.Start(true, with_video);
  const std::string err = props->support_call_.LastError();
  {
    std::lock_guard lock(props->call_ui_mutex_);
    props->call_state_ = started ? 2 : 0;
    props->call_incoming_video_ = with_video;
    props->call_status_text_ = started ? "" : (err.empty() ? "No se pudo iniciar la llamada." : err);
  }
  if (!started) return;
  SendSessionControlJson(props, {
      {"type", "torobyte_call_ctrl"},
      {"action", with_video ? "start_video" : "start_voice"},
      {"cam", with_video},
  });
}

void GuiRuntime::AcceptControllerSupportCall(const std::shared_ptr<RemoteSession>& props,
                                             bool with_video) {
  if (!props) return;
  ApplySavedCallVideoConfig(props->support_call_);
  props->call_stop_pending_.store(false);
  const bool started = props->support_call_.Start(true, with_video);
  const std::string err = props->support_call_.LastError();
  {
    std::lock_guard lock(props->call_ui_mutex_);
    props->call_state_ = started ? 2 : 0;
    props->call_incoming_video_ = with_video;
    props->call_status_text_ = started ? "" : (err.empty() ? "No se pudo aceptar la llamada." : err);
  }
  if (!started) return;
  SendSessionControlJson(props, {
      {"type", "torobyte_call_ctrl"},
      {"action", "accept"},
      {"cam", with_video},
  });
}

void GuiRuntime::EndControllerSupportCall(const std::shared_ptr<RemoteSession>& props,
                                          bool notify_peer) {
  if (!props) return;
  // Notify the remote peer FIRST while the reliable data channel is active,
  // before spending time tearing down local SDL camera/audio handles.
  if (notify_peer) {
    SendSessionControlJson(props, {{"type", "torobyte_call_ctrl"}, {"action", "end"}});
    LOG_INFO("SupportCall: controller sent call end to {}", props->remote_id_);
  }
  props->call_stop_pending_.store(false);
  props->support_call_.Stop();
  {
    std::lock_guard lock(props->call_ui_mutex_);
    props->call_state_ = 0;
    props->call_incoming_video_ = false;
    props->call_status_text_.clear();
  }
}

void GuiRuntime::StartHostSupportCall(bool with_video) {
  ApplySavedCallVideoConfig(host_support_call_);
  host_call_stop_pending_.store(false);
  const bool started = host_support_call_.Start(true, with_video);
  const std::string err = host_support_call_.LastError();
  {
    std::lock_guard lock(host_call_mutex_);
    host_call_state_ = started ? 2 : 0;
    host_call_incoming_video_ = with_video;
    host_call_status_text_ = started ? "" : (err.empty() ? "No se pudo iniciar la llamada." : err);
  }
  if (!started) return;
  SendHostCallJson({
      {"type", "torobyte_call_ctrl"},
      {"action", with_video ? "start_video" : "start_voice"},
      {"cam", with_video},
  });
}

void GuiRuntime::AcceptHostSupportCall(bool with_video) {
  ApplySavedCallVideoConfig(host_support_call_);
  host_call_stop_pending_.store(false);
  const bool started = host_support_call_.Start(true, with_video);
  const std::string err = host_support_call_.LastError();
  {
    std::lock_guard lock(host_call_mutex_);
    host_call_state_ = started ? 2 : 0;
    host_call_incoming_video_ = with_video;
    host_call_status_text_ = started ? "" : (err.empty() ? "No se pudo aceptar la llamada." : err);
  }
  if (!started) return;
  SendHostCallJson({
      {"type", "torobyte_call_ctrl"},
      {"action", "accept"},
      {"cam", with_video},
  });
}

void GuiRuntime::EndHostSupportCall(bool notify_peer) {
  // Notify connected controller(s) FIRST before tearing down local SDL media.
  if (notify_peer) {
    const nlohmann::json end_msg = {{"type", "torobyte_call_ctrl"}, {"action", "end"}};
    const std::string dumped = end_msg.dump();
    std::string target;
    {
      std::lock_guard lock(host_call_mutex_);
      target = host_call_peer_id_;
    }
    const auto controllers = ConnectedControllers();
    bool sent_to_target = false;
    if (!target.empty()) {
      for (const auto& cid : controllers) {
        if (cid == target) {
          SendControllerData(cid, dumped.data(), dumped.size(), control_data_label_.c_str());
          sent_to_target = true;
          break;
        }
      }
    }
    if (!sent_to_target) {
      for (const auto& cid : controllers) {
        SendControllerData(cid, dumped.data(), dumped.size(), control_data_label_.c_str());
      }
    }
    LOG_INFO("SupportCall: host sent call end (controllers={})", controllers.size());
  }
  host_call_stop_pending_.store(false);
  host_support_call_.Stop();
  {
    std::lock_guard lock(host_call_mutex_);
    host_call_state_ = 0;
    host_call_incoming_video_ = false;
    host_call_status_text_.clear();
    host_call_peer_id_.clear();
  }
}

void GuiRuntime::HandleIncomingCallControl(const std::string& remote_id,
                                           bool is_controller_side,
                                           const nlohmann::json& msg) {
  const std::string action = msg.value("action", std::string{});
  if (is_controller_side) {
    const auto props = FindRemoteSession(remote_id);
    if (!props) return;
    if (action == "start_voice" || action == "start_video") {
      std::lock_guard lock(props->call_ui_mutex_);
      props->call_room_ = msg.value("room", std::string{});
      if (props->call_state_ == 0) {
        props->call_state_ = 1;
        props->call_incoming_video_ = (action == "start_video");
      }
      if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
    } else if (action == "end") {
      // Never close SDL camera/audio off the UI thread (MiniRTC callback thread).
      // Mark state idle immediately and let the UI thread call support_call_.Stop().
      {
        std::lock_guard lock(props->call_ui_mutex_);
        props->call_state_ = 0;
        props->call_incoming_video_ = false;
        props->call_status_text_.clear();
      }
      props->call_stop_pending_.store(true);
      if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
      LOG_INFO("SupportCall: controller received call end from {}", remote_id);
    }
    return;
  }
  // Host side: auto-deploy bottom-right support chat window on incoming call!
  if (action == "start_voice" || action == "start_video") {
    host_call_stop_pending_.store(false);
    {
      std::lock_guard lock(host_call_mutex_);
      host_call_peer_id_ = remote_id;
      host_call_room_ = msg.value("room", std::string{});
      if (host_call_state_ == 0) {
        host_call_state_ = 1;
        host_call_incoming_video_ = (action == "start_video");
      }
    }
    {
      std::lock_guard lock(host_chat_mutex_);
      host_chat_peer_id_ = remote_id;
      host_chat_open_requested_ = true;
    }
    if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
  } else if (action == "end") {
    {
      std::lock_guard lock(host_call_mutex_);
      host_call_state_ = 0;
      host_call_incoming_video_ = false;
      host_call_status_text_.clear();
      host_call_peer_id_.clear();
    }
    host_call_stop_pending_.store(true);
    if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
    LOG_INFO("SupportCall: host received call end from {}", remote_id);
  }
}

void GuiRuntime::HandleIncomingCallAudio(const std::string& remote_id,
                                         bool is_controller_side,
                                         const std::string& b64_ulaw) {
  if (is_controller_side) {
    if (auto props = FindRemoteSession(remote_id)) {
      props->support_call_.OnRemoteAudioPacket(b64_ulaw);
    }
  } else {
    host_support_call_.OnRemoteAudioPacket(b64_ulaw);
  }
}

void GuiRuntime::HandleIncomingCallVideo(const std::string& remote_id,
                                         bool is_controller_side,
                                         int width, int height,
                                         const std::string& b64_qoi) {
  if (is_controller_side) {
    if (auto props = FindRemoteSession(remote_id)) {
      props->support_call_.OnRemoteVideoPacket(width, height, b64_qoi);
    }
  } else {
    host_support_call_.OnRemoteVideoPacket(width, height, b64_qoi);
  }
}

void GuiApplication::HandleCredentialRecovery() {
  if (managed_host_frontend_ || !IdConnectionsAllowed()) return;
  CredentialRecoveryAction action;
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    action = std::exchange(credential_recovery_action_, CredentialRecoveryAction::Idle);
    if (action == CredentialRecoveryAction::RetryActive) {
      credential_recovery_attempt_pending_ = false;
    }
  }

  if (action == CredentialRecoveryAction::ResumePending) {
    // Key authentication proves device ownership, not which password committed.
    // Replay the durable request and promote only its successful server reply.
    const bool self_hosted = config_center_->IsSelfHosted();
    std::string request_id;
    const auto identity = settings_.PendingPasswordChangeIdentity(self_hosted,
        self_hosted ? config_center_->GetSignalServerHost() : config_center_->GetDefaultServerHost(),
        self_hosted ? config_center_->GetSignalServerPort() : config_center_->GetDefaultSignalServerPort(),
        &request_id);
    const auto at = identity.find('@');
    if (!peer_ || !signal_connected_ || at == std::string::npos || request_id.empty() ||
        identity.substr(0, at) != client_id_) return;
    const auto password = identity.substr(at + 1);
    {
      std::lock_guard lock(password_change_mutex_);
      if (password_change_pending_) return;
      password_change_pending_ = true;
      password_change_result_ready_ = false;
      password_change_succeeded_ = false;
      password_change_result_uncertain_ = false;
      password_change_recovery_ = true;
      password_change_requested_at_ = std::chrono::steady_clock::now();
      pending_password_change_request_id_ = request_id;
      pending_local_password_ = password;
      password_change_error_.clear();
    }
    const auto message = nlohmann::json{{"type", "change_password"},
        {"request_id", request_id}, {"new_password", password}}.dump();
    if (PeerSendSignalMessage(peer_, message.data(), message.size()) != 0) {
      std::lock_guard lock(password_change_mutex_);
      password_change_result_ready_ = true;
      password_change_result_uncertain_ = true;
      password_change_error_ = "Password recovery connection unavailable";
    }
    return;
  }

  if (action == CredentialRecoveryAction::RetryActive) {
    LOG_INFO("Pending credential was not accepted; retrying active credential");
    if (peer_) {
      CloseConnectionPeer();
    }
    return;
  }

  if (action == CredentialRecoveryAction::PromotePending) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey("console_password_recovered");
#endif
    if (!settings_.PromotePendingPasswordChange()) {
      LOG_WARN("Recovered credential is active but promotion remains pending");
    } else {
      LOG_INFO("Recovered password change with pending credential");
    }
  } else if (action == CredentialRecoveryAction::ClearPending) {
#if defined(__linux__) && !defined(__OHOS__)
    HeadlessConsole::Instance().NotifyKey("console_password_retained");
#endif
    if (!settings_.ClearPendingPasswordChange()) {
      LOG_WARN("Active credential recovered but pending record could not be "
               "cleared");
    } else {
      LOG_INFO("Password change was not committed; retained active credential");
    }
  } else {
    return;
  }

  std::lock_guard<std::mutex> lock(password_change_mutex_);
  credential_recovery_in_progress_ = false;
  credential_recovery_attempt_pending_ = false;
}

void GuiApplication::UpdateLocalization() {
  const int language =
      localization::detail::ClampLanguageIndex(localization_language_index_);
  if (!ui_ || ui_->localized_language == language) {
    return;
  }
  const auto& locale = localization::GetSupportedLanguages()[language].code;
#if _WIN32
  ConfigureWindowsSlintFontFallback(locale);
  const bool available = SupportsServiceAutostart();
  for (const auto& main : {ui_->main, ui_->wall}) {
    main->set_service_autostart_platform(true);
    main->set_autostart_available(available);
    main->set_service_autostart_hint(UiText(localization::Literal(available
        ? "开机后无需登录即可连接；登录后继续使用同一 ID、密码和完整功能。建议为无人值守设备开启“连接断开后锁屏”。"
        : "开机自启需要安装版 Release；便携版和 Debug 不支持无人值守服务。", language)));
  }
#endif
  about::SetInstalledReleaseNotes(ui_->main, locale);
  ui_localization::ApplyMainWindowStrings(ui_->main, language);
  ui_localization::ApplyServerStrings(ui_->main, language);
  ui_localization::ApplyStreamWindowStrings(ui_->main, language);
  ui_localization::ApplyMainWindowStrings(ui_->wall, language);
  ui_localization::ApplyStreamWindowStrings(ui_->wall, language);
  for (auto& [_, view] : ui_->streams)
    ui_localization::ApplyStreamWindowStrings(view.window, language);
  for (auto& [_, browser] : ui_->file_browsers)
    browser->UpdateActionLabels(language);
  ui_->localized_language = language;
}

void GuiApplication::SyncAnnouncements() {
  if (IdConnectionsAllowed() && signal_connected_) {
    announcements_.Configure(params_.signal_server_ip,
                             params_.signal_server_port, client_id_);
  }
  const auto request = announcements_.TakePendingRequest();
  if (!request.is_null()) {
    const auto payload = request.dump();
    if (!IdConnectionsAllowed() || !peer_ ||
        PeerSendSignalMessage(peer_, payload.data(), payload.size()) != 0)
      announcements_.Failed(request["request_id"]);
  }
  if (ui_->announcement_version == announcements_.Version()) return;
  const auto state = announcements_.Get();
  ui_->announcement_version = state.version;
  for (const auto& main : {ui_->main, ui_->wall}) {
    main->set_announcement_unread(state.unread);
    main->set_announcement_total(state.total);
    main->set_announcement_loading(state.loading);
    main->set_announcement_failed(state.failed);
    main->set_announcement_read_save_failed(state.read_save_failed);
    main->set_announcement_delete_failed(state.delete_failed);
    main->set_announcement_loaded(state.loaded);
    std::vector<ui::AnnouncementItem> rows;
    bool selected_found = false;
    for (const auto& item : state.items) {
      ui::AnnouncementItem row;
      const auto id = std::to_string(item["id"].get<int64_t>());
      const auto revision = std::to_string(item["revision"].get<int64_t>());
      row.id = UiText(id);
      row.revision = UiText(revision);
      row.title = UiText(item["title"].get<std::string>());
      row.date = LocalDateTime(item["updated_at"].get<int64_t>());
      row.read = item["read"].get<bool>();
      if (id == ui_->announcement_selected_id &&
          revision == ui_->announcement_selected_revision) {
        selected_found = true;
        main->set_announcement_selected_id(row.id);
        main->set_announcement_selected_revision(row.revision);
        main->set_announcement_selected_title(row.title);
        main->set_announcement_selected_body(
            announcement_text::Format(item["body"].get<std::string>()));
        main->set_announcement_selected_date(row.date);
        main->set_announcement_selected_read(row.read);
      }
      rows.push_back(std::move(row));
    }
    if (!selected_found) {
      ui_->announcement_selected_id.clear();
      main->set_announcement_selected_id("");
      main->set_announcement_selected_revision("");
      main->set_announcement_selected_body(slint::StyledText{});
    }
    main->set_announcements(
        std::make_shared<slint::VectorModel<ui::AnnouncementItem>>(
            std::move(rows)));
  }
}

void GuiApplication::SyncMainWindow() {
  if (!ui_) {
    return;
  }
  SyncAnnouncements();
#if _WIN32
  ConfigureWindowsWindowIcons(ui_->main->window().win32_hwnd());
#endif
#if defined(__APPLE__)
  if (ui_->main_native_titlebar_attempts > 0) {
    if (ConfigureMainWindowChrome(ui_->main->window().appkit_view())) {
      ui_->main_native_titlebar_attempts = 0;
    } else {
      --ui_->main_native_titlebar_attempts;
    }
  }
  if (ui_->gallery_native_titlebar_attempts > 0) {
    if (ConfigureMainWindowChrome(ui_->wall->window().appkit_view(), true))
      ui_->gallery_native_titlebar_attempts = 0;
    else
      --ui_->gallery_native_titlebar_attempts;
  }
#endif
  if (re_enter_remote_id_) {
    ui_->main->invoke_reset_remote_id();
    re_enter_remote_id_ = false;
  }
  ui_->main->set_local_id(UiText(FormatPeerId(client_id_)));
  ui_->main->set_local_password(password_saved_);
  ui_->main->set_password_visible(show_password_);
  // Automatically rotate random password every 5 minutes ONLY when idle (no active
  // incoming or outgoing remote sessions, since password change re-authenticates the peer).
  {
    const auto now_pw = std::chrono::steady_clock::now();
    const bool has_inbound_controller = !ConnectedControllers().empty() || !ui_->controller_ids.empty();
    if (has_inbound_controller && !ui_->prev_had_inbound_controller) {
      if (ui_->main->window().is_visible() && !ui_->main->window().is_minimized()) {
        ui_->main->window().set_minimized(true);
      }
    }
    ui_->prev_had_inbound_controller = has_inbound_controller;
    bool has_active_session = has_inbound_controller;
    if (!has_active_session) {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [id, sess] : remote_sessions_) {
        if (sess && !sess->closing_.load()) {
          has_active_session = true;
          break;
        }
      }
    }
    if (password_saved_[0] != '\0' && signal_connected_ && IdConnectionsAllowed() && !has_active_session) {
      if (!ui_->random_password_rotation_armed) {
        ui_->last_random_password_rotation = now_pw;
        ui_->random_password_rotation_armed = true;
      } else if (now_pw - ui_->last_random_password_rotation >= std::chrono::minutes(5)) {
        bool pending = false;
        {
          std::lock_guard<std::mutex> lock(password_change_mutex_);
          pending = password_change_pending_;
        }
        if (!pending) {
          if (const auto next_pw = GenerateRandomPassword(password_saved_)) {
            ui_->last_random_password_rotation = now_pw;
            LOG_INFO("Auto-rotating random access password (5-minute interval, idle)");
            RequestPasswordChange(*next_pw, true);
          }
        }
      }
    }
  }
  RefreshPublicBranding(false);
  // Direct passwordless access request popup (Permitir / Rechazar on client PC)
  {
    bool show_ar = false;
    bool bring_front = false;
    std::string ar_name;
    std::string ar_id;
    const auto active_controllers = ConnectedControllers();
    {
      std::lock_guard lock(access_request_mutex_);
      if (incoming_access_request_.active) {
        const auto age = std::chrono::steady_clock::now() - incoming_access_request_.received_at;
        const std::string req_digits = StripNineDigits(incoming_access_request_.from_id);
        bool already_connected = false;
        for (const auto& cid : active_controllers) {
          if (cid == incoming_access_request_.from_id ||
              (!req_digits.empty() && StripNineDigits(cid) == req_digits) ||
              (!req_digits.empty() && cid.find(req_digits) != std::string::npos)) {
            already_connected = true;
            break;
          }
        }
#ifdef _WIN32
        if (!already_connected && managed_host_frontend_ &&
            local_host_status_.values.contains("controllers") &&
            local_host_status_.values.at("controllers").is_object()) {
          for (const auto& [cid, _] : local_host_status_.values.at("controllers").items()) {
            if (cid == incoming_access_request_.from_id ||
                (!req_digits.empty() && StripNineDigits(cid) == req_digits) ||
                (!req_digits.empty() && cid.find(req_digits) != std::string::npos)) {
              already_connected = true;
              break;
            }
          }
        }
#endif
        if (age > std::chrono::seconds(90) || already_connected) {
          incoming_access_request_ = {};
        } else {
          show_ar = true;
          ar_name = incoming_access_request_.requester_name;
          ar_id = incoming_access_request_.from_id;
          if (!incoming_access_request_.presented) {
            incoming_access_request_.presented = true;
            bring_front = true;
          }
        }
      }
    }
    ui_->main->set_access_request_open(show_ar);
    if (!show_ar) {
      if (ui_->access_request_popup) {
        (*ui_->access_request_popup)->window().hide();
      }
    } else {
      ui_->main->set_access_request_name(UiText(ar_name));
      ui_->main->set_access_request_id(UiText(FormatPeerId(ar_id)));
      if (bring_front) {
        bool main_on_screen = ui_->main->window().is_visible() && !ui_->main->window().is_minimized();
#ifdef _WIN32
        if (main_on_screen) {
          if (const HWND mhwnd = ui_->main->window().win32_hwnd()) {
            if (IsIconic(mhwnd) || !IsWindowVisible(mhwnd)) main_on_screen = false;
          }
        }
#endif
        if (!main_on_screen) {
          // App is minimized or hidden to tray: show ONLY our standalone Torobyte-branded
          // floating popup without bringing the full main window to the screen.
          if (!ui_->access_request_popup) {
            ui_->access_request_popup.emplace(ui::AccessRequestPopupWindow::create());
            auto& pop = *ui_->access_request_popup;
            pop->global<ui::UiSurface>().invoke_apply_dark_mode(ui_->current_dark_mode);
            pop->on_approve_requested([this] {
              if (ui_) {
                if (ui_->access_request_popup) (*ui_->access_request_popup)->window().hide();
                ui_->main->invoke_approve_access_request();
              }
            });
            pop->on_reject_requested([this] {
              if (ui_) {
                if (ui_->access_request_popup) (*ui_->access_request_popup)->window().hide();
                ui_->main->invoke_reject_access_request();
              }
            });
          }
          auto& pop = *ui_->access_request_popup;
          pop->global<ui::UiSurface>().invoke_apply_dark_mode(ui_->current_dark_mode);
          const bool en = (localization_language_index_ == 1);
          pop->set_heading(UiText(en ? "Incoming connection request" : "Solicitud de conexión entrante"));
          pop->set_requester_name(UiText(ar_name.empty() ? FormatPeerId(ar_id) : ar_name));
          pop->set_requester_id(UiText(FormatPeerId(ar_id)));
          pop->set_message(UiText(en
              ? "A technician is requesting remote access to this computer."
              : "Un técnico solicita acceso remoto a este equipo."));
          pop->set_allow_label(UiText(en ? "Allow access" : "Permitir acceso"));
          pop->set_reject_label(UiText(en ? "Reject" : "Rechazar"));
          auto& win = pop->window();
          // Position bottom-right on primary display
          if (const SDL_DisplayID did = SDL_GetPrimaryDisplay()) {
            SDL_Rect bounds{};
            if (SDL_GetDisplayUsableBounds(did, &bounds)) {
              const float scale = std::max(1.0f, SDL_GetDisplayContentScale(did));
              const int pw = static_cast<int>(420.0f * scale);
              const int ph = static_cast<int>(224.0f * scale);
              const int margin = static_cast<int>(20.0f * scale);
              win.set_position(slint::PhysicalPosition(
                  {bounds.x + bounds.w - pw - margin, bounds.y + bounds.h - ph - margin}));
            }
          }
          pop->show();
#if defined(__APPLE__)
          ShowFileTransferNotification(win.appkit_view(), [&win] { win.show(); });
#elif defined(_WIN32)
          if (const HWND hwnd = win.win32_hwnd()) {
            SetWindowLongPtr(hwnd, GWL_EXSTYLE,
                (GetWindowLongPtr(hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW);
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
          }
#endif
        }
      }
    }
  }
  ui_->main->set_is_english(localization_language_index_ == 1);
  if (config_center_) {
    const bool dh = config_center_->IsDeskHubEnabled();
    ui_->main->set_deskhub_enabled(dh);
    if (!dh && ui_->main->get_settings_tab() == 1) {
      ui_->main->set_settings_tab(0);
    }
    // Live real-time sync of technician account preferences (privacy switches, text & background image) every 4s
    const auto now_prefs = std::chrono::steady_clock::now();
    if (ui_->account_session && !ui_->prefs_poll_in_flight &&
        now_prefs - ui_->last_prefs_poll >= std::chrono::seconds(4) &&
        now_prefs - ui_->local_prefs_saved_at >= std::chrono::seconds(5)) {
      ui_->last_prefs_poll = now_prefs;
      ui_->prefs_poll_in_flight = true;
      const auto [phost, pport] = ActiveAccountServer();
      const std::string ptok = ui_->account_session->token;
      const std::string prev_sig = ui_->last_synced_prefs_sig;
      const std::string prev_img_sig = ui_->last_synced_priv_img_sig;
      auto palive = ui_->account_alive;
      std::thread([this, palive, phost, pport, ptok, prev_sig, prev_img_sig] {
        auto prefs = account::FetchUserPreferences(phost, pport, ptok);
        if (!prefs.ok) {
          slint::invoke_from_event_loop([this, palive] {
            if (palive->load() && ui_) ui_->prefs_poll_in_flight = false;
          });
          return;
        }
        const std::string img_sig = prefs.privacy_custom_image_name + "#" +
            std::to_string(prefs.privacy_custom_image_b64.size()) + "#" +
            (prefs.privacy_custom_image_b64.size() > 32
                 ? prefs.privacy_custom_image_b64.substr(0, 32)
                 : prefs.privacy_custom_image_b64);
        const std::string sig =
            std::to_string(prefs.show_wol ? 1 : 0) + "|" +
            std::to_string(prefs.has_app_settings ? 1 : 0) + "|" +
            std::to_string(prefs.theme_mode) + "|" +
            std::to_string(prefs.language) + "|" +
            std::to_string(prefs.notify_device_status ? 1 : 0) + "|" +
            std::to_string(prefs.save_remote_previews ? 1 : 0) + "|" +
            std::to_string(prefs.show_recent_connections ? 1 : 0) + "|" +
            std::to_string(prefs.ip_direct_enabled ? 1 : 0) + "|" +
            std::to_string(prefs.deskhub_enabled ? 1 : 0) + "|" +
            std::to_string(prefs.video_codec) + "|" +
            std::to_string(prefs.desktop_realtime_rate_control ? 1 : 0) + "|" +
            std::to_string(prefs.force_relay ? 1 : 0) + "|" +
            std::to_string(prefs.clipboard_sync ? 1 : 0) + "|" +
            std::to_string(prefs.use_remote_cursor ? 1 : 0) + "|" +
            std::to_string(prefs.pause_video_when_minimized ? 1 : 0) + "|" +
            std::to_string(prefs.swap_macos_ctrl_cmd ? 1 : 0) + "|" +
            std::to_string(prefs.mute_local_audio ? 1 : 0) + "|" +
            std::to_string(prefs.auto_record_sessions ? 1 : 0) + "|" +
            std::to_string(prefs.auto_virtual_display ? 1 : 0) + "|" +
            std::to_string(prefs.macos_immersive_fullscreen ? 1 : 0) + "|" +
            std::to_string(prefs.trusted_devices_only ? 1 : 0) + "|" +
            std::to_string(prefs.has_privacy_flags ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_on_connect ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_mode) + "|" +
            std::to_string(prefs.privacy_theme) + "|" +
            std::to_string(prefs.privacy_show_text ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_show_image ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_show_timer ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_show_technician ? 1 : 0) + "|" +
            std::to_string(prefs.privacy_image_opacity) + "|" +
            std::to_string(prefs.privacy_local_unlock ? 1 : 0) + "|" +
            std::to_string(prefs.lock_on_disconnect ? 1 : 0) + "|" +
            prefs.privacy_custom_text + "|" + img_sig + "|" +
            std::to_string(prefs.call_bg_mode) + "|" + prefs.call_bg_image_name + "|" +
            std::to_string(prefs.wallpaper_mode) + "|" + prefs.wallpaper_custom_image_name + "|" +
            std::to_string(prefs.wallpaper_custom_image_b64.size());
        if (sig == prev_sig) {
          slint::invoke_from_event_loop([this, palive] {
            if (palive->load() && ui_) ui_->prefs_poll_in_flight = false;
          });
          return;
        }
        auto decode_b64_to_file = [&](const std::string& b64, const std::string& fname) -> std::string {
          if (b64.empty() || fname.empty()) return "";
          static const int kDec[256] = {
              -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
              -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
              -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
              -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1};
          std::string raw;
          raw.reserve((b64.size() * 3) / 4);
          int val = 0, valb = -8;
          for (unsigned char c : b64) {
            if (c >= 128 || kDec[c] == -1) continue;
            val = (val << 6) + kDec[c];
            valb += 6;
            if (valb >= 0) {
              raw.push_back(static_cast<char>((val >> valb) & 0xFF));
              valb -= 8;
            }
          }
          if (raw.empty()) return "";
          try {
            std::filesystem::path dir = std::filesystem::path(cache_path_).parent_path() / "cloud_assets";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::filesystem::path dst = dir / fname;
            std::ofstream out(dst, std::ios::binary | std::ios::trunc);
            out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
            return dst.string();
          } catch (...) { return ""; }
        };
        const bool img_changed = (img_sig != prev_img_sig);
        const std::string priv_path = img_changed
            ? decode_b64_to_file(prefs.privacy_custom_image_b64, prefs.privacy_custom_image_name)
            : std::string{};
        const std::string call_path = decode_b64_to_file(
            prefs.call_bg_image_b64, prefs.call_bg_image_name);
        slint::invoke_from_event_loop([this, palive, prefs, sig, img_sig, img_changed, priv_path, call_path] {
          if (!palive->load() || !ui_) return;
          ui_->prefs_poll_in_flight = false;
          if (!config_center_) return;
          // Ignore stale poll if user saved locally while poll was in flight
          if (std::chrono::steady_clock::now() - ui_->local_prefs_saved_at < std::chrono::seconds(5)) return;
          ui_->last_synced_prefs_sig = sig;
          ui_->last_synced_priv_img_sig = img_sig;
          ui_->main->set_ab_show_wol(prefs.show_wol);
          if (prefs.has_app_settings) {
            if (config_center_->GetThemeMode() != prefs.theme_mode) {
              config_center_->SetThemeMode(prefs.theme_mode);
              ui_->theme_initialized = false;
            }
            const auto target_lang = (prefs.language == 1)
                ? ConfigCenter::LANGUAGE::ENGLISH
                : ConfigCenter::LANGUAGE::SPANISH;
            if (config_center_->GetLanguage() != target_lang) {
              config_center_->SetLanguage(target_lang);
              language_button_value_ = (prefs.language == 1)
                  ? localization::kEnglishLanguage
                  : localization::kSpanishLanguage;
              localization_language_ = target_lang;
              localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
            }
            config_center_->SetNotifyDeviceStatus(prefs.notify_device_status);
            config_center_->SetSaveRemotePreviews(prefs.save_remote_previews);
            config_center_->SetShowRecentConnections(prefs.show_recent_connections);
            ui_->main->set_show_recent_connections(prefs.show_recent_connections);
            if (config_center_->IsIpDirectEnabled() != prefs.ip_direct_enabled &&
                !config_center_->IsIpDirectOnly()) {
              SaveNetworkAccess(prefs.ip_direct_enabled, false);
              for (const auto& w : {ui_->main, ui_->wall})
                w->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
              ApplyLanSettings();
            }
            config_center_->SetDeskHubEnabled(prefs.deskhub_enabled);
            if (prefs.video_codec >= 0 &&
                prefs.video_codec < static_cast<int>(ConfigCenter::kVideoEncodeFormats.size())) {
              config_center_->SetVideoEncodeFormat(ConfigCenter::kVideoEncodeFormats[prefs.video_codec]);
              video_encode_format_button_value_ = prefs.video_codec;
            }
            config_center_->SetDesktopRealtimeRateControl(prefs.desktop_realtime_rate_control);
            config_center_->SetForceRelay(prefs.force_relay);
            config_center_->SetClipboardSyncEnabled(prefs.clipboard_sync);
            config_center_->SetUseRemoteCursor(prefs.use_remote_cursor);
            config_center_->SetPauseVideoWhenMinimized(prefs.pause_video_when_minimized);
            config_center_->SetSwapMacosCtrlCmd(prefs.swap_macos_ctrl_cmd);
            SyncMacosModifierSwapSetting();
            config_center_->SetMuteLocalAudio(prefs.mute_local_audio);
            config_center_->SetAutoRecordSessions(prefs.auto_record_sessions);
            if (trusted_devices_ || !prefs.trusted_devices_only) {
              config_center_->SetTrustedDevicesOnly(prefs.trusted_devices_only);
            }
#ifdef __APPLE__
            config_center_->SetAutoVirtualDisplay(prefs.auto_virtual_display);
            if (config_center_->IsMacosImmersiveFullscreenEnabled() != prefs.macos_immersive_fullscreen) {
              config_center_->SetMacosImmersiveFullscreen(prefs.macos_immersive_fullscreen);
              SetMacStreamImmersiveFullscreen(prefs.macos_immersive_fullscreen);
            }
#endif
            ui_->main->set_deskhub_enabled(prefs.deskhub_enabled);
            ui_->main->set_notify_device_status_enabled(prefs.notify_device_status);
            ui_->main->set_force_relay_enabled(prefs.force_relay);
            settings_.ApplyPreviewPreference();
            if (!ui_->main->get_settings_open()) ResetSettingsUi(false);
            if (!ui_->wall->get_settings_open()) ResetSettingsUi(true);
          }
          if (prefs.has_privacy_flags) {
            config_center_->SetPrivacyScreen(prefs.privacy_on_connect);
            config_center_->SetPrivacyShowText(prefs.privacy_show_text);
            config_center_->SetPrivacyShowImage(prefs.privacy_show_image);
            config_center_->SetPrivacyShowTimer(prefs.privacy_show_timer);
            config_center_->SetPrivacyTheme(prefs.privacy_theme);
            config_center_->SetPrivacyShowTechnician(prefs.privacy_show_technician);
            config_center_->SetPrivacyImageOpacity(prefs.privacy_image_opacity);
            config_center_->SetPrivacyLocalUnlock(prefs.privacy_local_unlock);
            config_center_->SetLockOnDisconnect(prefs.lock_on_disconnect);
            ui_->main->set_privacy_on_connect_enabled(prefs.privacy_on_connect);
            ui_->main->set_privacy_show_text(prefs.privacy_show_text);
            ui_->main->set_privacy_show_image(prefs.privacy_show_image);
            ui_->main->set_privacy_show_timer(prefs.privacy_show_timer);
            ui_->main->set_privacy_theme_index(prefs.privacy_theme);
            ui_->main->set_privacy_show_technician(prefs.privacy_show_technician);
            ui_->main->set_privacy_image_opacity(prefs.privacy_image_opacity);
            ui_->main->set_privacy_local_unlock_allowed(prefs.privacy_local_unlock);
            ui_->main->set_lock_on_disconnect_enabled(prefs.lock_on_disconnect);
#if defined(_WIN32) || defined(__APPLE__)
            const auto& modes = kPrivacyScreenModes;
            if (prefs.privacy_mode >= 0 &&
                prefs.privacy_mode < static_cast<int>(std::size(modes))) {
              config_center_->SetPrivacyScreenMode(modes[prefs.privacy_mode]);
              ui_->main->set_privacy_mode_index(prefs.privacy_mode);
            }
#endif
          }
          if (!prefs.privacy_custom_text.empty()) {
            config_center_->SetPrivacyCustomText(prefs.privacy_custom_text);
            ui_->main->set_privacy_custom_text(UiText(prefs.privacy_custom_text));
          }
          if (img_changed) {
            if (!priv_path.empty()) {
              config_center_->SetPrivacyCustomImage(priv_path);
              ui_->main->set_privacy_custom_image_name(UiText(prefs.privacy_custom_image_name));
            } else if (prefs.privacy_custom_image_name.empty()) {
              config_center_->SetPrivacyCustomImage("");
              ui_->main->set_privacy_custom_image_name("");
            }
          }
          config_center_->SetCallBgMode(prefs.call_bg_mode);
          ui_->main->set_call_bg_mode(prefs.call_bg_mode);
          if (!call_path.empty()) {
            config_center_->SetCallBgImagePath(call_path);
            ui_->main->set_call_bg_image_name(UiText(prefs.call_bg_image_name));
          } else if (prefs.call_bg_image_name.empty()) {
            config_center_->SetCallBgImagePath("");
            ui_->main->set_call_bg_image_name("");
          }
          SyncPrivacyScreenSettings();
          PublishSharedIdentity(true);
          // Push updated privacy config (+ image if changed) to ALL active remote sessions in real time!
          const auto pmode = config_center_->GetPrivacyScreenMode();
          std::string tech_name;
          if (ui_->account_session) {
            const auto& u = ui_->account_session->user;
            tech_name = u.display_name.empty() ? u.username : u.display_name;
          }
          nlohmann::json cfg_msg = {
              {"type", "torobyte_privacy_config"},
              {"show_text", config_center_->IsPrivacyShowText()},
              {"show_image", config_center_->IsPrivacyShowImage()},
              {"show_timer", config_center_->IsPrivacyShowTimer()},
              {"theme", config_center_->GetPrivacyTheme()},
              {"show_technician", config_center_->IsPrivacyShowTechnician()},
              {"technician_name", tech_name},
              {"allow_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
              {"custom_text", config_center_->GetPrivacyCustomText()},
              {"black_screen", pmode == PrivacyScreenMode::black},
              {"display_off", pmode == PrivacyScreenMode::display_off},
          };
          if (img_changed && prefs.privacy_custom_image_name.empty()) {
            cfg_msg["image_clear"] = true;
          }
          std::vector<std::shared_ptr<RemoteSession>> active_sessions;
          {
            std::shared_lock lock(remote_sessions_mutex_);
            for (const auto& [_, sess] : remote_sessions_) {
              if (sess && !sess->closing_ && sess->connection_established_) {
                active_sessions.push_back(sess);
              }
            }
          }
          // Sync online desktop wallpaper mode (0=normal, 1=solid black, 2=custom support image)
          int prev_wp_mode = 0;
          std::string prev_wp_b64;
          {
            std::lock_guard lock(host_wallpaper_mutex_);
            prev_wp_mode = synced_wallpaper_mode_;
            prev_wp_b64 = synced_wallpaper_b64_;
            synced_wallpaper_mode_ = std::clamp(prefs.wallpaper_mode, 0, 2);
            synced_wallpaper_name_ = prefs.wallpaper_custom_image_name;
            synced_wallpaper_b64_ = prefs.wallpaper_custom_image_b64;
          }
          config_center_->SetHideWallpaperOnConnect(prefs.wallpaper_mode != 0);
          if (ui_) {
            ui_->main->set_hide_wallpaper_on_connect(prefs.wallpaper_mode != 0);
          }
          const bool wp_changed = (prev_wp_mode != prefs.wallpaper_mode) ||
                                  (prev_wp_b64 != prefs.wallpaper_custom_image_b64);
          for (const auto& sess : active_sessions) {
            SendSessionControlJson(sess, cfg_msg);
            if (img_changed && !prefs.privacy_custom_image_b64.empty()) {
              constexpr size_t kChunk = 32768;
              const int total = static_cast<int>((prefs.privacy_custom_image_b64.size() + kChunk - 1) / kChunk);
              for (int idx = 0; idx < total; ++idx) {
                const size_t off = static_cast<size_t>(idx) * kChunk;
                const size_t len = std::min(kChunk, prefs.privacy_custom_image_b64.size() - off);
                SendSessionControlJson(sess, {
                    {"type", "torobyte_privacy_image_chunk"},
                    {"name", prefs.privacy_custom_image_name},
                    {"idx", idx},
                    {"total", total},
                    {"data", prefs.privacy_custom_image_b64.substr(off, len)},
                });
              }
            }
            if (wp_changed) {
              if (prefs.wallpaper_mode == 2 && !prefs.wallpaper_custom_image_b64.empty()) {
                constexpr size_t kChunk = 32768;
                const int total = static_cast<int>((prefs.wallpaper_custom_image_b64.size() + kChunk - 1) / kChunk);
                for (int idx = 0; idx < total; ++idx) {
                  const size_t off = static_cast<size_t>(idx) * kChunk;
                  const size_t len = std::min(kChunk, prefs.wallpaper_custom_image_b64.size() - off);
                  SendSessionControlJson(sess, {
                      {"type", "torobyte_wallpaper_image_chunk"},
                      {"name", prefs.wallpaper_custom_image_name},
                      {"idx", idx},
                      {"total", total},
                      {"data", prefs.wallpaper_custom_image_b64.substr(off, len)},
                  });
                }
              }
              SendSessionControlJson(sess, {
                  {"type", "torobyte_wallpaper"},
                  {"hidden", prefs.wallpaper_mode != 0},
                  {"mode", prefs.wallpaper_mode},
              });
            }
          }
        });
      }).detach();
    }
    // Poll OS dark/light theme every 2.5s when set to Automatic (0).
    const auto now_tp = std::chrono::steady_clock::now();
    if (!ui_->theme_initialized || now_tp - ui_->last_theme_poll >= std::chrono::milliseconds(2500)) {
      ui_->last_theme_poll = now_tp;
      const int mode = config_center_->GetThemeMode();
      bool want_dark = (mode == 2);
      if (mode == 0) {
#ifdef _WIN32
        DWORD light_val = 1;
        DWORD cb = sizeof(light_val);
        if (RegGetValueW(HKEY_CURRENT_USER,
                         L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light_val, &cb) == ERROR_SUCCESS) {
          want_dark = (light_val == 0);
        }
#elif defined(__APPLE__)
        FILE* pipe = popen("/usr/bin/defaults read -g AppleInterfaceStyle 2>/dev/null", "r");
        if (pipe) {
          char buf[64]{};
          if (fgets(buf, sizeof(buf), pipe) != nullptr) {
            want_dark = (std::string(buf).find("Dark") != std::string::npos);
          }
          pclose(pipe);
        }
#endif
      }
      if (!ui_->theme_initialized || want_dark != ui_->current_dark_mode) {
        ui_->theme_initialized = true;
        ui_->current_dark_mode = want_dark;
        ui_->main->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        ui_->wall->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        for (auto& [_, sv] : ui_->streams) {
          sv.window->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        }
        for (auto& [_, fb] : ui_->file_browsers) {
          if (fb) fb->SetDarkMode(want_dark);
        }
        if (ui_->transfer_window) {
          (*ui_->transfer_window)->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        }
        if (ui_->clipboard_notification) {
          (*ui_->clipboard_notification)->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        }
        if (ui_->remote_chat) {
          (*ui_->remote_chat)->global<ui::UiSurface>().invoke_apply_dark_mode(want_dark);
        }
#ifdef __APPLE__
        SetMacAppDarkAppearance(want_dark);
#elif defined(_WIN32)
        auto apply_win_dark = [want_dark](HWND hwnd) {
          if (!hwnd) return;
          BOOL val = want_dark ? TRUE : FALSE;
          if (FAILED(DwmSetWindowAttribute(hwnd, 20, &val, sizeof(val)))) {
            DwmSetWindowAttribute(hwnd, 19, &val, sizeof(val));
          }
        };
        apply_win_dark(ui_->main->window().win32_hwnd());
        apply_win_dark(ui_->wall->window().win32_hwnd());
        for (auto& [_, sv] : ui_->streams) {
          apply_win_dark(sv.window->window().win32_hwnd());
        }
        if (ui_->remote_chat) {
          apply_win_dark((*ui_->remote_chat)->window().win32_hwnd());
        }
#endif
      }
    }
    if (ui_->main->get_settings_open() &&
        now_tp - ui_->last_printer_poll >= std::chrono::seconds(2)) {
      ui_->last_printer_poll = now_tp;
      ui_->main->set_local_remote_printer_installed(
          RemotePrintManager::IsVirtualPrinterInstalled());
    }
  }
  // Soporte Rápido portable auto-linking + Permitir/Rechazar gate
  {
    account::SoporteRapidoRuntimeConfig sr_copy;
    std::string sr_status;
    std::string sr_folder;
    std::string sr_logo_path;
    bool sr_logo_dirty = false;
    std::string sr_client_name_copy;
    std::string sr_client_desc_copy;
    std::string pending_ctrl;
    bool need_checkin = false;
    {
      std::lock_guard lock(sr_mutex_);
      sr_copy = sr_config_;
      sr_status = sr_status_text_;
      sr_folder = sr_folder_name_;
      sr_logo_path = sr_logo_file_path_;
      sr_logo_dirty = sr_logo_dirty_;
      sr_logo_dirty_ = false;
      sr_client_name_copy = sr_client_name_;
      sr_client_desc_copy = sr_client_description_;
      if (sr_config_.active && signal_connected_ &&
          StripNineDigits(std::string(client_id_)).size() == 9 &&
          password_saved_[0] != '\0' &&
          (sr_last_checkin_pw_ != std::string(password_saved_) || sr_force_recheckin_) &&
          !sr_checkin_in_flight_.load()) {
        need_checkin = true;
        sr_force_recheckin_ = false;
      }
      if (sr_config_.active) {
        const auto ctrls = ConnectedControllers();
        // Clean approvals for disconnected controllers
        for (auto it = sr_approved_controllers_.begin(); it != sr_approved_controllers_.end();) {
          if (std::find(ctrls.begin(), ctrls.end(), *it) == ctrls.end()) {
            it = sr_approved_controllers_.erase(it);
          } else {
            ++it;
          }
        }
        sr_pending_controller_id_.clear();
        for (const auto& cid : ctrls) {
          if (!sr_approved_controllers_.contains(cid)) {
            sr_pending_controller_id_ = cid;
            break;
          }
        }
        pending_ctrl = sr_pending_controller_id_;
      }
    }
    auto parse_hex_color = [](const std::string& hex, uint8_t dr, uint8_t dg, uint8_t db) {
      if (hex.size() == 7 && hex[0] == '#') {
        auto hval = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          return -1;
        };
        int r1 = hval(hex[1]), r2 = hval(hex[2]);
        int g1 = hval(hex[3]), g2 = hval(hex[4]);
        int b1 = hval(hex[5]), b2 = hval(hex[6]);
        if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
          return slint::Color::from_rgb_uint8(
              static_cast<uint8_t>((r1 << 4) | r2),
              static_cast<uint8_t>((g1 << 4) | g2),
              static_cast<uint8_t>((b1 << 4) | b2));
        }
      }
      return slint::Color::from_rgb_uint8(dr, dg, db);
    };
    ui_->main->set_sr_mode_active(sr_copy.active);
    ui_->main->set_sr_technician_name(UiText(sr_copy.technician));
    ui_->main->set_sr_status_text(UiText(sr_status));
    if (sr_copy.active) {
      ui_->main->set_sr_window_title(UiText(sr_copy.window_title.empty() ? "Mi QuickSupport" : sr_copy.window_title));
      ui_->main->set_sr_welcome_text(UiText(sr_copy.welcome));
      ui_->main->set_sr_header_color(parse_hex_color(sr_copy.accent_color, 2, 132, 199));
      ui_->main->set_sr_bg_color(parse_hex_color(sr_copy.bg_color, 255, 255, 255));
      ui_->main->set_sr_text_color(parse_hex_color(sr_copy.text_color, 30, 41, 59));
      std::string web_disp = sr_copy.website_url;
      if (web_disp.rfind("https://", 0) == 0) web_disp = web_disp.substr(8);
      else if (web_disp.rfind("http://", 0) == 0) web_disp = web_disp.substr(7);
      ui_->main->set_sr_website_url(UiText(web_disp.empty() ? "remoto.torobyte.com" : web_disp));
      ui_->main->set_sr_allow_description(sr_copy.allow_description);
      ui_->main->set_sr_disclaimer_text(UiText(sr_copy.disclaimer_enabled ? sr_copy.disclaimer_text : ""));
      ui_->main->set_sr_folder_name(UiText(sr_folder));
      if (sr_logo_dirty && !sr_logo_path.empty()) {
        auto img = slint::Image::load_from_path(slint::SharedString(sr_logo_path));
        if (img.size().width > 0 && img.size().height > 0) {
          ui_->main->set_sr_logo_image(img);
          ui_->main->set_sr_has_logo(true);
        }
      }
    }
    if (!pending_ctrl.empty()) {
      ui_->main->set_sr_approval_controller(UiText(FormatPeerId(pending_ctrl)));
      if (!ui_->main->get_sr_approval_open()) {
        ui_->main->set_sr_approval_open(true);
        ui_->main->show();
      }
    } else if (ui_->main->get_sr_approval_open()) {
      ui_->main->set_sr_approval_open(false);
    }
    if (need_checkin && !sr_checkin_in_flight_.exchange(true)) {
      const auto [host, port] = ActiveAccountServer();
      const std::string dev_id = StripNineDigits(std::string(client_id_));
      const std::string pw(password_saved_);
      std::string host_name = "Equipo Cliente";
#ifdef _WIN32
      char hbuf[256]{};
      DWORD hlen = sizeof(hbuf);
      if (GetComputerNameA(hbuf, &hlen) && hlen > 0) host_name = hbuf;
      const std::string plat = "Windows";
#elif defined(__APPLE__)
      char hbuf[256]{};
      if (gethostname(hbuf, sizeof(hbuf) - 1) == 0 && hbuf[0]) host_name = hbuf;
      const std::string plat = "macOS";
#else
      const std::string plat = "Linux";
#endif
      std::string display_name = sr_client_name_copy;
      while (!display_name.empty() && std::isspace(static_cast<unsigned char>(display_name.front()))) display_name.erase(display_name.begin());
      while (!display_name.empty() && std::isspace(static_cast<unsigned char>(display_name.back()))) display_name.pop_back();
      if (display_name.empty()) {
        display_name = host_name;
      } else if (!host_name.empty() && display_name != host_name) {
        display_name += " (" + host_name + ")";
      }
      const std::string tok = sr_copy.token;
      const std::string desc = sr_client_desc_copy;
      std::thread([this, host, port, tok, dev_id, display_name, pw, plat, desc]() {
        std::string tech_name;
        std::string folder_name;
        const bool ok = account::CheckinSoporteRapido(
            host, port, tok, dev_id, display_name, "", plat, desc, &tech_name, &folder_name);
        {
          std::lock_guard lock(sr_mutex_);
          if (ok) {
            sr_last_checkin_pw_ = pw;
            if (!tech_name.empty()) sr_config_.technician = tech_name;
            if (!folder_name.empty()) sr_folder_name_ = folder_name;
            sr_status_text_ = "Listo para conectar (conexión segura)";
          } else {
            sr_status_text_ = "No se pudo validar el código de Soporte Rápido.";
          }
        }
        sr_checkin_in_flight_.store(false);
      }).detach();
    }
  }
  {
    if (ui_ && !ui_->mascot_gif_frames.empty() && ui_->main->get_brand_show_mascot()) {
      const auto now_gif = std::chrono::steady_clock::now();
      if (now_gif >= ui_->mascot_gif_next_tick) {
        ui_->mascot_gif_idx = (ui_->mascot_gif_idx + 1) % ui_->mascot_gif_frames.size();
        ui_->main->set_brand_mascot_image(ui_->mascot_gif_frames[ui_->mascot_gif_idx]);
        const int dms = ui_->mascot_gif_idx < ui_->mascot_gif_delays_ms.size()
                            ? ui_->mascot_gif_delays_ms[ui_->mascot_gif_idx]
                            : 100;
        ui_->mascot_gif_next_tick = now_gif + std::chrono::milliseconds(dms);
      }
    }
    PollChatRelayIfNeeded();
    bool open_remote_chat = false;
    std::string chat_peer_id;
    std::string chat_peer_name;
    {
      std::lock_guard lock(host_chat_mutex_);
      chat_peer_id = host_chat_peer_id_;
      chat_peer_name = host_chat_peer_name_;
      if (host_chat_open_requested_) {
        host_chat_open_requested_ = false;
        open_remote_chat = true;
      }
      if (ui_->host_chat_revision != host_chat_revision_) {
        ui_->host_chat_revision = host_chat_revision_;
        const size_t prev_count = ui_->support_chat_model->row_count();
        const size_t next_count = host_chat_messages_.size();
        bool append_only = ui_->host_chat_model_bound && next_count >= prev_count && prev_count > 0;
        if (append_only) {
          const auto first_existing = ui_->support_chat_model->row_data(0);
          const auto last_existing = ui_->support_chat_model->row_data(prev_count - 1);
          if (!first_existing || !last_existing ||
              std::string(first_existing->text) != host_chat_messages_.front().text ||
              std::string(last_existing->text) != host_chat_messages_[prev_count - 1].text) {
            append_only = false;
          }
        }
        if (append_only) {
          for (size_t i = prev_count; i < next_count; ++i) {
            const auto& m = host_chat_messages_[i];
            ui_->host_chat_model->push_back(ui::HostChatEntry{
                UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
            ui_->support_chat_model->push_back(ui::SupportChatEntry{
                UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
          }
        } else {
          std::vector<ui::HostChatEntry> entries;
          std::vector<ui::SupportChatEntry> support_entries;
          entries.reserve(next_count);
          support_entries.reserve(next_count);
          for (const auto& m : host_chat_messages_) {
            entries.push_back(ui::HostChatEntry{
                UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
            support_entries.push_back(ui::SupportChatEntry{
                UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
          }
          ui_->host_chat_model->set_vector(std::move(entries));
          ui_->support_chat_model->set_vector(std::move(support_entries));
        }
        if (!ui_->host_chat_model_bound) {
          ui_->host_chat_model_bound = true;
          ui_->main->set_host_chat_messages(ui_->host_chat_model);
        }
        ui_->main->set_host_chat_scroll_seq(ui_->main->get_host_chat_scroll_seq() + 1);
        if (ui_->remote_chat) {
          (*ui_->remote_chat)->set_chat_scroll_seq(
              (*ui_->remote_chat)->get_chat_scroll_seq() + 1);
        }
      }
    }
    int host_call_state = 0;
    bool host_call_incoming_video = false;
    std::string host_call_status;
    {
      std::lock_guard lock(host_call_mutex_);
      host_call_state = host_call_state_;
      host_call_incoming_video = host_call_incoming_video_;
      host_call_status = host_call_status_text_;
    }
    const bool has_standalone_call =
        ui_ && (ui_->standalone_call_active.load() || !ui_->standalone_call_room.empty());
    if (host_call_stop_pending_.exchange(false) ||
        (host_call_state == 0 && host_support_call_.IsActive()) ||
        (host_call_state != 0 && !has_standalone_call && ConnectedControllers().empty())) {
      if (ui_) ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
      EndHostSupportCall(false);
      host_call_state = 0;
      host_call_incoming_video = false;
      host_call_status.clear();
    }
    const bool call_just_started = (host_call_state != 0 && ui_->last_host_call_state == 0);
    ui_->last_host_call_state = host_call_state;
    if (open_remote_chat || call_just_started) {
      if (!ui_->remote_chat) {
        auto chat_win = ui::RemoteSupportChatWindow::create();
        chat_win->global<ui::UiSurface>().invoke_apply_dark_mode(ui_->current_dark_mode);
        chat_win->set_messages(ui_->support_chat_model);
        chat_win->on_send_message([this](slint::SharedString value) {
          SendHostChatMessage(std::string(value));
        });
        auto start_chat_call = [this](bool with_video) {
          if (!ConnectedControllers().empty()) {
            StartHostSupportCall(with_video);
            return;
          }
          std::string peer;
          {
            std::lock_guard lock(host_chat_mutex_);
            peer = StripNineDigits(host_chat_peer_id_);
          }
          if (peer.size() != 9 || !ui_) return;
          if (auto sess = FindRemoteSession(peer)) {
            if (sess->connection_status_.load() ==
                MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
              for (auto& [_, sv] : ui_->streams) {
                if (sv.session == sess) {
                  sv.window->set_chat_sidebar_open(true);
                  sv.window->show();
                  break;
                }
              }
              StartControllerSupportCall(sess, with_video);
              return;
            }
          }
          // Native WebRTC standalone audio/video call (Opus 48kHz + H.264 640x480 over UDP/TURN — NO remote desktop, NO browser!)
          const std::string my_id = StripNineDigits(std::string(client_id_));
          if (my_id.size() != 9) return;
          ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
          const std::string room = "tbc_" + my_id + "_" + peer + "_" + std::to_string(std::time(nullptr));
          ui_->standalone_call_room = room;
          ui_->standalone_call_peer_id = peer;
          ui_->standalone_call_active.store(true);
          const uint64_t gen = ++ui_->standalone_call_gen;
          ApplySavedCallVideoConfig(host_support_call_);
          host_support_call_.StartRtc(true, with_video);
          {
            std::lock_guard lock(host_call_mutex_);
            host_call_state_ = 2;
            host_call_incoming_video_ = with_video;
            host_call_peer_id_ = peer;
            host_call_status_text_ =
                localization_language_index_ == 1
                    ? (with_video ? "Calling (video)..." : "Calling (audio)...")
                    : (with_video ? "Llamando por video…" : "Llamando por voz…");
          }
          const auto [host, port] = ActiveAccountServer();
          const std::string sender_name =
              (ui_->account_session && !ui_->account_session->user.display_name.empty())
                  ? ui_->account_session->user.display_name
                  : (ui_->account_session ? ui_->account_session->user.username : FormatPeerId(my_id));
          auto alive = ui_->account_alive;
          std::thread([host, port, my_id, peer, sender_name, room, with_video] {
            account::SendChatRelay(host, port, my_id, peer, sender_name,
                                   "__TB_CALL__:" + room + ":" + (with_video ? "1" : "0"));
          }).detach();
          std::thread([this, alive, host, port, room, my_id, gen] {
            int64_t seq = 0;
            while (alive->load() && ui_ && ui_->standalone_call_active.load() &&
                   ui_->standalone_call_gen.load() == gen) {
              auto evs = account::PollCallRoomEvents(host, port, room, my_id, seq, &seq);
              for (const auto& ev : evs) {
                if (ev.from_peer == my_id) continue;
                if (ev.kind == "rtc_ready") {
                  const std::string tid = ev.payload.value("tid", std::string{});
                  if (!tid.empty()) {
                    slint::invoke_from_event_loop([this, alive, tid, room, my_id, host, port, gen] {
                      if (!alive->load() || !ui_ || !ui_->standalone_call_active.load() ||
                          ui_->standalone_call_gen.load() != gen) return;
                      ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
                      auto ctx = std::make_shared<SlintUi::StandaloneRtcCall>();
                      ctx->is_host = false;
                      ctx->local_user_id = "C-CALL-" + my_id + "-" + std::to_string(std::time(nullptr) % 10000);
                      ctx->join_target = tid;
                      ctx->room = room;
                      ctx->my_id = my_id;
                      ctx->server_host = host;
                      ctx->server_port = port;
                      ctx->call_mgr = &host_support_call_;
                      ctx->on_connected = [this, alive] {
                        if (!alive->load()) return;
                        {
                          std::lock_guard lock(host_call_mutex_);
                          host_call_state_ = 2;
                          host_call_status_text_ = "En llamada (HD)";
                        }
                        if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                      };
                      ctx->on_remote_end = [this, alive] {
                        if (!alive->load() || !ui_) return;
                        ui_->standalone_call_active.store(false);
                        {
                          std::lock_guard lock(host_call_mutex_);
                          host_call_state_ = 0;
                          host_call_status_text_.clear();
                        }
                        host_call_stop_pending_.store(true);
                        if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                      };
                      std::memcpy(&ctx->rtc_params, &params_, sizeof(MiniRtcParams));
                      ctx->rtc_params.user_id = ctx->local_user_id.c_str();
                      ctx->rtc_params.native_video_output = false;
                      ctx->rtc_params.hardware_acceleration = true;
                      ctx->rtc_params.enable_srtp = true;
                      ctx->rtc_params.turn_mode = MiniRtcTurnMode::MiniRtcTurnAutoUdpTcp;
                      ctx->rtc_params.direct_start_bitrate_bps = 2'500'000;
                      ctx->rtc_params.relay_start_bitrate_bps = 1'500'000;
                      ctx->rtc_params.disable_receiver_padding_probing = true;
                      ctx->rtc_params.video_content_type = MiniRtcVideoContentType::RealtimeVideo;
                      ctx->rtc_params.video_quality = MiniRtcVideoQuality::MiniRtcVideoQualityHigh;
                      ctx->rtc_params.video_frame_rate = 24;
                      ctx->rtc_params.video_degradation_preference =
                          MiniRtcVideoDegradationPreference::MaintainFrameRate;
                      ctx->rtc_params.on_signal_status = SlintUi::StandaloneRtcCall::OnSignalStatus;
                      ctx->rtc_params.on_signal_message = nullptr;
                      ctx->rtc_params.on_signal_exchange = nullptr;
                      ctx->rtc_params.on_connection_status = SlintUi::StandaloneRtcCall::OnConnectionStatus;
                      ctx->rtc_params.on_net_status_report = nullptr;
                      ctx->rtc_params.on_receive_audio_buffer = SlintUi::StandaloneRtcCall::OnReceiveAudio;
                      ctx->rtc_params.on_receive_video_frame = SlintUi::StandaloneRtcCall::OnReceiveVideo;
                      ctx->rtc_params.on_receive_video_buffer = nullptr;
                      ctx->rtc_params.on_receive_data_buffer = SlintUi::StandaloneRtcCall::OnReceiveData;
                      ctx->rtc_params.user_data = ctx.get();
                      ctx->peer = MiniRtcCreatePeerWithSignalingProxy(
                          &ctx->rtc_params, dll_log_path_.c_str(), MiniRtcVideoCodec::H264,
                          config_center_->GetSignalingProxy().c_str());
                      if (ctx->peer) {
                        MiniRtcAddVideoStream(ctx->peer, "call_cam");
                        MiniRtcAddAudioStreamWithContentType(ctx->peer, "call_voice",
                                                             MiniRtcAudioContentType::Speech);
                        MiniRtcAddDataStream(ctx->peer, "call_ctrl", true);
                        ui_->standalone_rtc_call = ctx;
                        MiniRtcInit(ctx->peer);
                      }
                    });
                  }
                } else if (ev.kind == "accept") {
                  {
                    std::lock_guard lock(host_call_mutex_);
                    host_call_state_ = 2;
                    host_call_status_text_ = "Conectando audio y video…";
                  }
                  if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                } else if (ev.kind == "end") {
                  ui_->standalone_call_active.store(false);
                  {
                    std::lock_guard lock(host_call_mutex_);
                    host_call_state_ = 0;
                    host_call_status_text_.clear();
                  }
                  host_call_stop_pending_.store(true);
                  if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                  return;
                } else if (ev.kind == "audio") {
                  host_support_call_.OnRemoteAudioPacket(ev.payload.value("d", std::string{}));
                } else if (ev.kind == "video") {
                  host_support_call_.OnRemoteVideoPacket(
                      ev.payload.value("w", 0), ev.payload.value("h", 0),
                      ev.payload.value("d", std::string{}));
                }
              }
            }
          }).detach();
        };
        chat_win->on_start_voice_call([start_chat_call] { start_chat_call(false); });
        chat_win->on_start_video_call([start_chat_call] { start_chat_call(true); });
        chat_win->on_accept_call([this](bool with_video) {
          if (ui_ && !ui_->standalone_call_room.empty()) {
            const std::string room = ui_->standalone_call_room;
            const std::string my_id = StripNineDigits(std::string(client_id_));
            const auto [host, port] = ActiveAccountServer();
            ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
            ui_->standalone_call_active.store(true);
            const uint64_t gen = ++ui_->standalone_call_gen;
            ApplySavedCallVideoConfig(host_support_call_);
            host_support_call_.StartRtc(true, with_video);
            {
              std::lock_guard lock(host_call_mutex_);
              host_call_state_ = 2;
              host_call_status_text_ = "Conectando audio y video…";
            }
            auto alive = ui_->account_alive;
            // Spin up native WebRTC host peer (Opus 48kHz + H.264 640x480 over UDP/TURN)
            auto ctx = std::make_shared<SlintUi::StandaloneRtcCall>();
            ctx->is_host = true;
            const std::string pin = std::to_string(100000 + (std::time(nullptr) * 7919 + std::rand()) % 899999);
            ctx->local_user_id = "CALLH-" + room + "@" + pin;
            ctx->room = room;
            ctx->my_id = my_id;
            ctx->server_host = host;
            ctx->server_port = port;
            ctx->with_video = with_video;
            ctx->call_mgr = &host_support_call_;
            ctx->on_connected = [this, alive] {
              if (!alive->load()) return;
              {
                std::lock_guard lock(host_call_mutex_);
                host_call_state_ = 2;
                host_call_status_text_ = "En llamada (HD)";
              }
              if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
            };
            ctx->on_remote_end = [this, alive] {
              if (!alive->load() || !ui_) return;
              ui_->standalone_call_active.store(false);
              {
                std::lock_guard lock(host_call_mutex_);
                host_call_state_ = 0;
                host_call_status_text_.clear();
              }
              host_call_stop_pending_.store(true);
              if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
            };
            std::memcpy(&ctx->rtc_params, &params_, sizeof(MiniRtcParams));
            ctx->rtc_params.user_id = ctx->local_user_id.c_str();
            ctx->rtc_params.native_video_output = false;
            ctx->rtc_params.hardware_acceleration = true;
            ctx->rtc_params.enable_srtp = true;
            ctx->rtc_params.turn_mode = MiniRtcTurnMode::MiniRtcTurnAutoUdpTcp;
            ctx->rtc_params.direct_start_bitrate_bps = 2'500'000;
            ctx->rtc_params.relay_start_bitrate_bps = 1'500'000;
            ctx->rtc_params.disable_receiver_padding_probing = true;
            ctx->rtc_params.video_content_type = MiniRtcVideoContentType::RealtimeVideo;
            ctx->rtc_params.video_quality = MiniRtcVideoQuality::MiniRtcVideoQualityHigh;
            ctx->rtc_params.video_frame_rate = 24;
            ctx->rtc_params.video_degradation_preference =
                MiniRtcVideoDegradationPreference::MaintainFrameRate;
            ctx->rtc_params.on_signal_status = SlintUi::StandaloneRtcCall::OnSignalStatus;
            ctx->rtc_params.on_signal_message = nullptr;
            ctx->rtc_params.on_signal_exchange = nullptr;
            ctx->rtc_params.on_connection_status = SlintUi::StandaloneRtcCall::OnConnectionStatus;
            ctx->rtc_params.on_net_status_report = nullptr;
            ctx->rtc_params.on_receive_audio_buffer = SlintUi::StandaloneRtcCall::OnReceiveAudio;
            ctx->rtc_params.on_receive_video_frame = SlintUi::StandaloneRtcCall::OnReceiveVideo;
            ctx->rtc_params.on_receive_video_buffer = nullptr;
            ctx->rtc_params.on_receive_data_buffer = SlintUi::StandaloneRtcCall::OnReceiveData;
            ctx->rtc_params.user_data = ctx.get();
            ctx->peer = MiniRtcCreatePeerWithSignalingProxy(
                &ctx->rtc_params, dll_log_path_.c_str(), MiniRtcVideoCodec::H264,
                config_center_->GetSignalingProxy().c_str());
            if (ctx->peer) {
              MiniRtcAddVideoStream(ctx->peer, "call_cam");
              MiniRtcAddAudioStreamWithContentType(ctx->peer, "call_voice",
                                                   MiniRtcAudioContentType::Speech);
              MiniRtcAddDataStream(ctx->peer, "call_ctrl", true);
              ui_->standalone_rtc_call = ctx;
              MiniRtcInit(ctx->peer);
            }
            std::thread([host, port, room, my_id, with_video] {
              account::PostCallRoomSignal(host, port, room, my_id, "accept", {{"video", with_video}});
            }).detach();
            std::thread([this, alive, host, port, room, my_id, gen] {
              int64_t seq = 0;
              while (alive->load() && ui_ && ui_->standalone_call_active.load() &&
                     ui_->standalone_call_gen.load() == gen) {
                auto evs = account::PollCallRoomEvents(host, port, room, my_id, seq, &seq);
                for (const auto& ev : evs) {
                  if (ev.from_peer == my_id) continue;
                  if (ev.kind == "end") {
                    ui_->standalone_call_active.store(false);
                    {
                      std::lock_guard lock(host_call_mutex_);
                      host_call_state_ = 0;
                      host_call_status_text_.clear();
                    }
                    host_call_stop_pending_.store(true);
                    if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                    return;
                  } else if (ev.kind == "audio") {
                    host_support_call_.OnRemoteAudioPacket(ev.payload.value("d", std::string{}));
                  } else if (ev.kind == "video") {
                    host_support_call_.OnRemoteVideoPacket(
                        ev.payload.value("w", 0), ev.payload.value("h", 0),
                        ev.payload.value("d", std::string{}));
                  }
                }
              }
            }).detach();
            return;
          }
          AcceptHostSupportCall(with_video);
        });
        chat_win->on_end_call([this] {
          if (ui_ && (!ui_->standalone_call_room.empty() || ui_->standalone_call_active.load())) {
            const std::string room = ui_->standalone_call_room;
            const std::string peer = ui_->standalone_call_peer_id;
            const std::string my_id = StripNineDigits(std::string(client_id_));
            const auto [host, port] = ActiveAccountServer();
            ui_->standalone_call_active.store(false);
            ++ui_->standalone_call_gen;
            ui_->standalone_call_room.clear();
            ui_->standalone_call_peer_id.clear();
            ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, true);
            host_support_call_.Stop();
            {
              std::lock_guard lock(host_call_mutex_);
              host_call_state_ = 0;
              host_call_incoming_video_ = false;
              host_call_status_text_.clear();
              host_call_peer_id_.clear();
            }
            if (!room.empty() && my_id.size() == 9) {
              std::thread([host, port, room, my_id, peer] {
                account::PostCallRoomSignal(host, port, room, my_id, "end", nlohmann::json::object());
                if (peer.size() == 9) {
                  account::SendChatRelay(host, port, my_id, peer, "", "__TB_CALL_END__:" + room);
                }
              }).detach();
            }
            return;
          }
          EndHostSupportCall(true);
        });
        chat_win->on_toggle_mic([this] {
          host_support_call_.SetMicEnabled(!host_support_call_.IsMicEnabled());
        });
        chat_win->on_toggle_cam([this] {
          const bool next = !host_support_call_.IsCamEnabled();
          host_support_call_.SetCamEnabled(next);
          std::lock_guard lock(host_call_mutex_);
          host_call_status_text_ = host_support_call_.LastError();
        });
        chat_win->on_set_call_bg_mode([this](int mode) {
          const int clamped = std::clamp(mode, 0, 2);
          if (config_center_) config_center_->SetCallBgMode(clamped);
          if (ui_) ui_->main->set_call_bg_mode(clamped);
          host_support_call_.SetVideoBgMode(static_cast<VideoBgMode>(clamped));
        });
        chat_win->on_pick_call_bg_image([this] {
          OpenFileDialog(
              localization_language_index_ == 1 ? "Select camera background image"
                                                : "Seleccionar imagen de fondo para cámara",
              [this](std::string path) {
                if (path.empty() || !thumbnail_) return;
                std::vector<unsigned char> rgba;
                int w = 0, h = 0;
                if (thumbnail_->DecodeImage(std::filesystem::path(path), 192, 144, &rgba, &w, &h) &&
                    host_support_call_.SetCustomBackgroundRgba(w, h, rgba.data())) {
                  if (config_center_) {
                    config_center_->SetCallBgImagePath(path);
                    config_center_->SetCallBgMode(2);
                  }
                  if (ui_) {
                    ui_->main->set_call_bg_mode(2);
                    ui_->main->set_call_bg_image_name(
                        UiText(std::filesystem::path(path).filename().string()));
                  }
                  std::lock_guard lock(host_call_mutex_);
                  host_call_status_text_ =
                      localization_language_index_ == 1 ? "Custom camera background applied"
                                                        : "Fondo personalizado aplicado";
                } else {
                  std::lock_guard lock(host_call_mutex_);
                  host_call_status_text_ =
                      localization_language_index_ == 1 ? "Unsupported image format (use PNG or JPG)"
                                                        : "Formato no compatible (usa PNG o JPG)";
                }
              });
        });
        chat_win->on_connect_peer([this] {
          std::string peer;
          {
            std::lock_guard lock(host_chat_mutex_);
            peer = host_chat_peer_id_;
          }
          if (peer.empty()) return;
          if (ui_) {
            for (const auto& folder : ui_->account_folders) {
              for (const auto& dev : folder.devices) {
                if (StripNineDigits(dev.device_id) == peer) {
                  ConnectFromAddressBook(dev.id);
                  return;
                }
              }
            }
          }
          ConnectFromUi(peer);
        });
        chat_win->on_close_chat([this] {
          int st = 0;
          {
            std::lock_guard lock(host_call_mutex_);
            st = host_call_state_;
          }
          if (st != 0 || host_support_call_.IsActive()) {
            EndHostSupportCall(true);
          }
          if (ui_ && ui_->remote_chat) {
            (*ui_->remote_chat)->hide();
            ui_->remote_chat_visible = false;
          }
        });
        chat_win->window().on_close_requested([this] {
          int st = 0;
          {
            std::lock_guard lock(host_call_mutex_);
            st = host_call_state_;
          }
          if (st != 0 || host_support_call_.IsActive()) {
            EndHostSupportCall(true);
          }
          if (ui_) ui_->remote_chat_visible = false;
          return slint::CloseRequestResponse::HideWindow;
        });
        ui_->remote_chat = std::move(chat_win);
      }
      if (!ui_->remote_chat_visible || open_remote_chat || call_just_started) {
        (*ui_->remote_chat)->show();
        (*ui_->remote_chat)->set_chat_scroll_seq(
            (*ui_->remote_chat)->get_chat_scroll_seq() + 1);
        ui_->remote_chat_visible = true;
        ui_->remote_chat_position_attempts = 6;
      }
    }
    if (ui_->remote_chat) {
      auto& chat_win = *ui_->remote_chat;
      const bool eng = localization_language_index_ == 1;
      const bool has_host_ctrl = !ConnectedControllers().empty();
      const bool has_outgoing_sess = !chat_peer_id.empty() && FindRemoteSession(chat_peer_id) != nullptr;
      const std::string title_text =
          !chat_peer_name.empty()
              ? chat_peer_name
              : (!chat_peer_id.empty() ? FormatPeerId(chat_peer_id)
                                       : (eng ? "Torobyte Support" : "Soporte Torobyte"));
      const std::string subtitle_text =
          (has_host_ctrl || has_outgoing_sess)
              ? (eng ? "Active session · 15-day history" : "Sesión activa · Historial 15 días")
              : (eng ? "Online · 15-day history" : "En línea · Historial 15 días");
      chat_win->set_is_english(eng);
      chat_win->set_peer_title(UiText(title_text));
      chat_win->set_peer_subtitle(UiText(subtitle_text));
      chat_win->set_call_controls_enabled(
          has_host_ctrl || has_outgoing_sess ||
          (!chat_peer_id.empty() && !ui_->main->get_host_only_mode()));
      chat_win->set_show_connect_button(
          !has_host_ctrl && !has_outgoing_sess && !chat_peer_id.empty() &&
          !ui_->main->get_host_only_mode());
      chat_win->set_call_state(host_call_state);
      chat_win->set_call_incoming_video(host_call_incoming_video);
      chat_win->set_call_mic_enabled(host_support_call_.IsMicEnabled());
      chat_win->set_call_mic_level(host_support_call_.GetMicLevel());
      chat_win->set_call_cam_enabled(host_support_call_.IsCamEnabled());
      chat_win->set_call_bg_mode(static_cast<int>(host_support_call_.GetVideoBgMode()));
      chat_win->set_call_status_text(UiText(host_call_status));
      if (host_support_call_.IsActive()) {
        if (host_support_call_.IsRtcMode()) {
          auto rtc = ui_->standalone_rtc_call;
          if (rtc && rtc->connected.load()) {
            host_support_call_.PollRtc(
                [rtc](const int16_t* pcm, size_t samples) {
                  std::lock_guard lk(rtc->peer_mu);
                  if (!rtc->peer || !rtc->connected.load()) return;
                  MiniRtcAudioFrame af{};
                  af.data = reinterpret_cast<const char*>(pcm);
                  af.size = samples * sizeof(int16_t);
                  af.captured_timestamp = 0;
                  MiniRtcSendAudioFrame(rtc->peer, &af, "call_voice");
                },
                [rtc](const uint8_t* nv12, size_t size, int w, int h) {
                  std::lock_guard lk(rtc->peer_mu);
                  if (!rtc->peer || !rtc->connected.load()) return;
                  MiniRtcVideoFrame vf{};
                  vf.data = reinterpret_cast<const char*>(nv12);
                  vf.size = size;
                  vf.width = static_cast<uint32_t>(w);
                  vf.height = static_cast<uint32_t>(h);
                  MiniRtcSendVideoFrame(rtc->peer, &vf, "call_cam");
                });
          } else {
            // Keep local camera preview smooth while ringing / connecting WebRTC
            host_support_call_.PollRtc(nullptr, nullptr);
          }
        } else {
        host_support_call_.Poll([this](const std::string& payload) {
          if (ui_ && ui_->standalone_call_active.load() && !ui_->standalone_call_room.empty()) {
            auto parsed = nlohmann::json::parse(payload, nullptr, false);
            if (!parsed.is_object()) return;
            const std::string t = parsed.value("type", std::string{});
            if (t == "torobyte_call_audio") {
              {
                std::lock_guard<std::mutex> lk(ui_->standalone_call_send_mu);
                if (ui_->standalone_call_audio_q.size() > 24) ui_->standalone_call_audio_q.pop_front();
                ui_->standalone_call_audio_q.emplace_back(std::move(parsed));
              }
              if (!ui_->standalone_call_audio_sender_running.exchange(true)) {
                const auto [host, port] = ActiveAccountServer();
                const std::string room = ui_->standalone_call_room;
                const std::string my_id = StripNineDigits(std::string(client_id_));
                auto alive = ui_->account_alive;
                std::thread([this, alive, host, port, room, my_id] {
                  while (alive->load() && ui_ && ui_->standalone_call_active.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(35));
                    nlohmann::json batch_items = nlohmann::json::array();
                    {
                      std::lock_guard<std::mutex> lk(ui_->standalone_call_send_mu);
                      if (ui_->standalone_call_audio_q.empty()) {
                        ui_->standalone_call_audio_sender_running.store(false);
                        return;
                      }
                      while (!ui_->standalone_call_audio_q.empty() && batch_items.size() < 8) {
                        batch_items.push_back({{"kind", "audio"}, {"payload", std::move(ui_->standalone_call_audio_q.front())}});
                        ui_->standalone_call_audio_q.pop_front();
                      }
                    }
                    if (batch_items.size() == 1) {
                      account::PostCallRoomSignal(host, port, room, my_id, "audio", batch_items[0]["payload"]);
                    } else if (batch_items.size() > 1) {
                      account::PostCallRoomSignal(host, port, room, my_id, "batch", {{"items", std::move(batch_items)}});
                    }
                  }
                  if (alive->load() && ui_) ui_->standalone_call_audio_sender_running.store(false);
                }).detach();
              }
            } else if (t == "torobyte_call_video") {
              // Latest-frame-only video lane: overwrites any unsent stale frame so video NEVER lags behind!
              {
                std::lock_guard<std::mutex> lk(ui_->standalone_call_video_mu);
                ui_->standalone_call_latest_video = std::move(parsed);
              }
              if (!ui_->standalone_call_video_sender_running.exchange(true)) {
                const auto [host, port] = ActiveAccountServer();
                const std::string room = ui_->standalone_call_room;
                const std::string my_id = StripNineDigits(std::string(client_id_));
                auto alive = ui_->account_alive;
                std::thread([this, alive, host, port, room, my_id] {
                  while (alive->load() && ui_ && ui_->standalone_call_active.load()) {
                    std::optional<nlohmann::json> frame;
                    {
                      std::lock_guard<std::mutex> lk(ui_->standalone_call_video_mu);
                      if (!ui_->standalone_call_latest_video.has_value()) {
                        ui_->standalone_call_video_sender_running.store(false);
                        return;
                      }
                      frame = std::move(ui_->standalone_call_latest_video);
                      ui_->standalone_call_latest_video.reset();
                    }
                    if (frame.has_value()) {
                      account::PostCallRoomSignal(host, port, room, my_id, "video", *frame);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(15));
                  }
                  if (alive->load() && ui_) ui_->standalone_call_video_sender_running.store(false);
                }).detach();
              }
            }
            return;
          }
          std::string target;
          {
            std::lock_guard lock(host_call_mutex_);
            target = host_call_peer_id_;
          }
          if (target.empty()) {
            std::lock_guard lock(host_chat_mutex_);
            target = host_chat_peer_id_;
          }
          if (target.empty()) {
            const auto controllers = ConnectedControllers();
            if (!controllers.empty()) target = controllers.front();
          }
          if (!target.empty()) {
            SendControllerData(target, payload.data(), payload.size(), control_data_label_.c_str());
          }
        });
        }
        auto rgb_to_img = [](const WebcamFrameRgb& f) -> slint::Image {
          if (f.width <= 0 || f.height <= 0 ||
              f.rgb.size() < static_cast<size_t>(f.width) * static_cast<size_t>(f.height) * 3) {
            return slint::Image();
          }
          slint::SharedPixelBuffer<slint::Rgb8Pixel> buf(
              static_cast<uint32_t>(f.width), static_cast<uint32_t>(f.height));
          std::memcpy(buf.begin(), f.rgb.data(),
                      static_cast<size_t>(f.width) * static_cast<size_t>(f.height) * 3);
          return slint::Image(buf);
        };
        WebcamFrameRgb local_f;
        if (host_support_call_.CopyLatestLocalFrame(local_f, ui_->host_local_cam_seq)) {
          chat_win->set_call_local_frame(rgb_to_img(local_f));
          chat_win->set_call_has_local_video(!local_f.rgb.empty());
        } else if (!host_support_call_.IsCamEnabled()) {
          chat_win->set_call_has_local_video(false);
        }
        WebcamFrameRgb remote_f;
        if (host_support_call_.CopyLatestRemoteFrame(remote_f, ui_->host_remote_cam_seq)) {
          chat_win->set_call_remote_frame(rgb_to_img(remote_f));
          chat_win->set_call_has_remote_video(!remote_f.rgb.empty());
        }
      } else {
        chat_win->set_call_has_local_video(false);
        chat_win->set_call_has_remote_video(false);
        chat_win->set_call_local_frame(slint::Image{});
        chat_win->set_call_remote_frame(slint::Image{});
        ui_->host_local_cam_seq = 0;
        ui_->host_remote_cam_seq = 0;
      }
      if (ui_->remote_chat_position_attempts > 0 && NativeWindowReady(chat_win->window())) {
#ifdef __APPLE__
        if (PositionMacBottomRightWindow(chat_win->window().appkit_view())) {
          ui_->remote_chat_position_attempts = 0;
        } else {
          --ui_->remote_chat_position_attempts;
        }
#elif defined(_WIN32)
        HWND hwnd = chat_win->window().win32_hwnd();
        if (hwnd) {
          BOOL dark_val = ui_->current_dark_mode ? TRUE : FALSE;
          if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark_val, sizeof(dark_val)))) {
            DwmSetWindowAttribute(hwnd, 19, &dark_val, sizeof(dark_val));
          }
          RECT wa{};
          if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            RECT wr{};
            GetWindowRect(hwnd, &wr);
            int w = (wr.right - wr.left) > 100 ? (wr.right - wr.left) : 420;
            int h = (wr.bottom - wr.top) > 100 ? (wr.bottom - wr.top) : 500;
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetWindowPos(hwnd, HWND_TOPMOST, wa.right - w - 16, wa.bottom - h - 16, 0, 0,
                         SWP_NOSIZE | SWP_SHOWWINDOW);
            BringWindowToTop(hwnd);
            if (host_call_state == 1) {
              SetForegroundWindow(hwnd);
              FlashWindow(hwnd, TRUE);
            }
            ui_->remote_chat_position_attempts = 0;
          } else {
            --ui_->remote_chat_position_attempts;
          }
        }
#else
        ui_->remote_chat_position_attempts = 0;
#endif
      }
    }
  }
  if (ui_->settings_cam_preview.IsActive()) {
    if (!ui_->main->get_settings_open()) {
      ui_->settings_cam_preview.Stop();
      ui_->settings_preview_cam_seq = 0;
      ui_->settings_preview_last_cam.clear();
      ui_->main->set_call_preview_active(false);
      ui_->main->set_call_preview_has_frame(false);
      ui_->main->set_call_preview_frame(slint::Image{});
      ui_->main->set_call_preview_status("");
    } else {
      auto pick_dev = [](const std::vector<std::string>& vec, int idx) -> std::string {
        return (idx >= 0 && static_cast<size_t>(idx) < vec.size()) ? vec[static_cast<size_t>(idx)] : "";
      };
      const std::string cur_cam = pick_dev(ui_->call_cam_names, ui_->main->get_call_cam_index());
      if (cur_cam != ui_->settings_preview_last_cam) {
        ui_->settings_preview_last_cam = cur_cam;
        ui_->settings_cam_preview.SetPreferredDevices(
            pick_dev(ui_->call_mic_names, ui_->main->get_call_mic_index()),
            pick_dev(ui_->call_speaker_names, ui_->main->get_call_speaker_index()),
            cur_cam);
      }
      ui_->settings_cam_preview.Poll({});
      WebcamFrameRgb prev_f;
      if (ui_->settings_cam_preview.CopyLatestLocalFrame(prev_f, ui_->settings_preview_cam_seq)) {
        if (prev_f.width > 0 && prev_f.height > 0 &&
            prev_f.rgb.size() >= static_cast<size_t>(prev_f.width) *
                                     static_cast<size_t>(prev_f.height) * 3) {
          slint::SharedPixelBuffer<slint::Rgb8Pixel> buf(
              static_cast<uint32_t>(prev_f.width), static_cast<uint32_t>(prev_f.height));
          std::memcpy(buf.begin(), prev_f.rgb.data(),
                      static_cast<size_t>(prev_f.width) * static_cast<size_t>(prev_f.height) * 3);
          ui_->main->set_call_preview_frame(slint::Image(buf));
          ui_->main->set_call_preview_has_frame(true);
        }
      }
      const std::string prev_err = ui_->settings_cam_preview.LastError();
      if (!prev_err.empty()) {
        ui_->main->set_call_preview_status(UiText(prev_err));
      }
    }
  }
  {
    std::lock_guard<std::mutex> lock(password_change_mutex_);
    ui_->main->set_password_change_pending(password_change_pending_);
    ui_->main->set_personal_password_pending(personal_password_pending_);
    const bool has_personal = managed_host_frontend_
        ? has_personal_password_
        : (has_personal_password_ ||
           (config_center_ && config_center_->HasPersonalPassword()));
    ui_->main->set_has_personal_password(has_personal);
  }
  SyncIpOnlyPolicyUi();
  const bool signal_online = IdConnectionsAllowed() && signal_connected_.load();
#ifdef _WIN32
  auto host_presence = ui::HostPresence::Unused;
  if (managed_host_frontend_) {
    const auto online = local_host_ && local_host_->Connected() && local_host_status_.values.contains("online")
        ? std::optional<bool>(signal_online) : service_host_online_;
    host_presence = !online ? ui::HostPresence::Checking
                            : *online ? ui::HostPresence::Online : ui::HostPresence::Offline;
  }
#endif
  const bool identity_rejected = CanRegisterDevice();
  const bool signal_reconnecting = signal_connection_indicator_.Update(signal_online);
  for (const auto& main : {ui_->main, ui_->wall}) {
#if defined(__OHOS__)
    // Only the operating system owns this setting. Never bind it to the local
    // saved checkbox or wait for an ArkTS request in this 16 ms GUI tick.
    switch (GetHarmonyAutostartStatus()) {
      case HarmonyAutostartStatus::checking: main->set_autostart_status(ui::AutostartStatus::Checking); break;
      case HarmonyAutostartStatus::enabled: main->set_autostart_status(ui::AutostartStatus::Enabled); break;
      case HarmonyAutostartStatus::disabled: main->set_autostart_status(ui::AutostartStatus::Disabled); break;
      case HarmonyAutostartStatus::unsupported: main->set_autostart_status(ui::AutostartStatus::Unsupported); break;
      case HarmonyAutostartStatus::failed: main->set_autostart_status(ui::AutostartStatus::Failed); break;
    }
#endif
#ifdef _WIN32
    main->set_host_presence(host_presence);
#endif
    main->set_signal_connected(signal_online);
    main->set_identity_rejected(identity_rejected);
    main->set_signal_reconnecting(signal_reconnecting);
    main->set_signal_tls_error(signal_status_ ==
                                    MiniRtcSignalStatus::MiniRtcSignalTlsCertError);
    main->set_update_available(update_available_);
    switch (update_checker_->status()) {
      case UpdateChecker::Status::Idle:
        main->set_update_check_status(ui::UpdateCheckStatus::Idle);
        break;
      case UpdateChecker::Status::Checking:
        main->set_update_check_status(ui::UpdateCheckStatus::Checking);
        break;
      case UpdateChecker::Status::UpToDate:
        main->set_update_check_status(ui::UpdateCheckStatus::UpToDate);
        break;
      case UpdateChecker::Status::Available:
        main->set_update_check_status(ui::UpdateCheckStatus::Available);
        break;
      case UpdateChecker::Status::Failed:
        main->set_update_check_status(ui::UpdateCheckStatus::Failed);
        break;
      case UpdateChecker::Status::CertificateError:
        main->set_update_check_status(ui::UpdateCheckStatus::CertificateError);
        break;
    }
    main->set_current_version(CROSSDESK_VERSION);
    main->set_latest_version(UiText(latest_version_));
    main->set_release_name(UiText(release_name_));
    main->set_release_date(UiText(release_date_));
    main->set_settings_session_active(HasActiveSession());
  }
  if (show_offline_warning_window_) {
    ui_->main->set_offline_warning(UiText(offline_warning_text_));
    show_offline_warning_window_ = false;
  }

  // Keep this filter separate from DeskHub's current group, keyed by name so
  // adding/removing groups does not silently select a different one by index.
  const auto tr_group = [this](const char* zh) {
    return UiText(localization::Literal(zh, localization_language_index_).c_str());
  };
  std::vector<slint::SharedString> recent_groups{
      tr_group("全部设备"),
      tr_group("未分组")};
  const bool lan_mode = ui_->main->get_lan_mode();
  const bool incoming = ui_->main->get_recent_incoming();
  int recent_group_index = 0;
  if (!lan_mode && ui_->recent_group_filter) {
    if (ui_->recent_group_filter->empty()) recent_group_index = 1;
    else {
      const auto found = std::find(ui_->gallery.groups.begin(),
                                  ui_->gallery.groups.end(), *ui_->recent_group_filter);
      if (found == ui_->gallery.groups.end()) ui_->recent_group_filter.reset();
      else recent_group_index = int(found - ui_->gallery.groups.begin()) + 2;
    }
  }
  ui_->recent_filter_groups = ui_->gallery.groups;
  for (const auto& group : ui_->recent_filter_groups)
    recent_groups.push_back(UiText(group));
  const auto old_recent_groups = ui_->main->get_recent_groups();
  bool recent_groups_changed = !old_recent_groups ||
      old_recent_groups->row_count() != recent_groups.size();
  if (!recent_groups_changed)
    for (size_t i = 0; i < recent_groups.size(); ++i)
      recent_groups_changed |= old_recent_groups->row_data(i) != recent_groups[i];
  if (recent_groups_changed) {
    ui_->main->set_recent_groups(
        std::make_shared<slint::VectorModel<slint::SharedString>>(recent_groups));
    for (const auto& window : {ui_->main, ui_->wall}) {
      if (!window->get_rename_group_open()) continue;
      const std::string target(window->get_rename_group_target());
      if (!target.empty() && !ui_->gallery.HasGroup(target)) {
        window->invoke_invalidate_group_rename(tr_group(
            GroupNameErrorMessage(gallery::Workspace::GroupNameError::kNotFound)));
      }
    }
  }
  ui_->main->set_recent_group_index(recent_group_index);

  // Derive group labels from the shared workspace, including devices with
  // multiple memberships. No separate grouping metadata is stored in history.
  std::unordered_map<std::string, std::string> group_labels;
  for (const auto& member : ui_->gallery.members) {
    if (member.group.empty()) continue;
    auto& label = group_labels[member.id];
    if (!label.empty()) label += " · ";
    label += member.group;
  }
  const auto is_connected = [this](const std::string& id) {
    const auto props = FindRemoteSession(id);
    return props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
           !props->closing_;
  };
  const auto preview_size = ui_->recent_preview_resolution.Update(
      gallery::PreviewResolution::Viewport(
          ui_->main->get_recent_preview_width(),
          ui_->main->get_recent_preview_height(),
          ui_->main->window().scale_factor()),
      gallery::PreviewResolutionDebouncer::Clock::now());
  const bool save_previews = config_center_->IsSaveRemotePreviews();
  if (!(preview_size == ui_->recent_preview_size) || !save_previews) {
    ui_->recent_preview_size = preview_size;
    ui_->recent_preview_images.clear();
  }
  const bool favorites_only = ui_->main->get_recent_favorites_only();
  const auto matches_view = [&](const Thumbnail::RecentConnection& connection) {
    const bool is_lan = connection.incoming_lan || !connection.lan.address.empty();
    const bool fav_ok = !favorites_only ||
        (config_center_ && config_center_->IsFavoriteDeviceId(connection.remote_id));
    return fav_ok && lan_mode == is_lan && incoming == !connection.controller_id.empty() &&
           (incoming || lan_mode ||
            ui_->gallery.MatchesGroup(connection.remote_id, ui_->recent_group_filter));
  };
  std::ostringstream signature_builder;
  signature_builder << save_previews << '\n'
                    << preview_size.width << ':' << preview_size.height << '\n'
                    << lan_mode << ':' << incoming << ':' << favorites_only << '\n'
                    << bool(ui_->recent_group_filter) << '\0'
                    << ui_->recent_group_filter.value_or("") << '\n';
  for (const auto& [key, connection] : recent_connections_) {
    if (!matches_view(connection)) continue;
    const bool is_fav = config_center_ && config_center_->IsFavoriteDeviceId(connection.remote_id);
    signature_builder << key << '\0' << connection.remote_id << '\0' << is_fav << '\0'
                      << connection.lan.address << ':' << connection.lan.port << '\0'
                      << connection.remote_host_name << '\0'
                      << static_cast<int>(connection.platform) << '\0'
                      << settings_.RecentConnectionDisplayName(connection) << '\0';
    if (incoming) {
      signature_builder << connection.controller_id << '\0' << connection.connected_at << '\n';
      continue;
    }
    signature_builder << group_labels[connection.remote_id] << '\0'
                      << device_presence_cache_.IsOnline(connection.remote_id)
                      << '\0' << is_connected(connection.remote_id)
                      << '\n';
  }
  const std::string signature = signature_builder.str();
  if (ui_->recent_model_signature == signature) {
    return;
  }
  ui_->recent_model_signature = signature;

  std::vector<ui::RecentConnection> model;
  model.reserve(recent_connections_.size());
  for (const auto& [_, connection] : recent_connections_) {
    if (!matches_view(connection)) continue;
    // Slint-generated scalar fields have no defaults. With no image,
    // has_thumbnail must remain false so the remote platform is rendered.
    ui::RecentConnection item{};
    item.remote_id = UiText(connection.remote_id);
    item.host_name = UiText(connection.remote_host_name);
    item.display_name = UiText(settings_.RecentConnectionDisplayName(connection));
    item.platform = UiText(HostPlatformName(connection.platform));
    item.lan = lan_mode;
    item.incoming = incoming;
    item.is_favorite = config_center_ && config_center_->IsFavoriteDeviceId(connection.remote_id);
    if (incoming) {
      item.source = UiText(connection.controller_id);
      item.last_connected = LocalDateTime(connection.connected_at);
      model.push_back(std::move(item));
      continue;
    }
    item.group_names = UiText(group_labels[connection.remote_id]);
    if (item.lan)
      item.endpoint = UiText(lan::FormatEndpoint(connection.lan.address,
                                                 connection.lan.port));
    item.online =
        !item.lan && device_presence_cache_.IsOnline(connection.remote_id);
    item.connected = is_connected(connection.remote_id);
    if (save_previews && !connection.image_path.empty()) {
      const auto path = connection.image_path.string();
      auto cached = ui_->recent_preview_images.find(path);
      if (cached == ui_->recent_preview_images.end()) {
        std::vector<unsigned char> rgba;
        int image_width = 0, image_height = 0;
        if (thumbnail_->DecodeImage(connection.image_path, preview_size.width,
                                    preview_size.height, &rgba, &image_width,
                                    &image_height)) {
          slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(image_width,
                                                           image_height);
          std::memcpy(pixels.begin(), rgba.data(), rgba.size());
          cached = ui_->recent_preview_images.emplace(
              path, slint::Image(std::move(pixels))).first;
        }
      }
      if (cached != ui_->recent_preview_images.end()) {
        item.thumbnail = cached->second;
        item.has_thumbnail = true;
      }
    }
    model.push_back(std::move(item));
  }
  // LoadThumbnail already orders connections by last update time. Keep that
  // order within each presence group while placing online devices first.
  std::stable_partition(
      model.begin(), model.end(),
      [](const ui::RecentConnection& connection) { return connection.online; });
  ui_->recent_model->set_vector(std::move(model));
}

void GuiApplication::SyncConnectionDialog() {
  const bool gallery_dialog = !ui_->gallery_auth_id.empty();
  const auto props = show_connection_status_window_
      ? FindRemoteSession(gallery_dialog ? ui_->gallery_auth_id : connection_dialog_target_)
      : nullptr;
  if (!props || props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected ||
      (ui_->auto_reconnects.contains(props->remote_id_) &&
       props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword)) {
    if (props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      ui_->gallery_auth_id.clear();
    }
    show_connection_status_window_ = false;
    for (const auto& window : {ui_->main, ui_->wall}) {
      window->set_connection_pending(false);
      window->set_connection_dialog_open(false);
    }
    if (ui_->access_request_state == 1 && !ui_->access_request_sent_target.empty()) {
      MiniRtcPeerPtr* cancel_peer = (peer_ && signal_connected_) ? peer_ : nullptr;
      if (!cancel_peer) {
        std::shared_lock lock(remote_sessions_mutex_);
        if (auto it = remote_sessions_.find(ui_->access_request_sent_target);
            it != remote_sessions_.end() && it->second && it->second->peer_) {
          cancel_peer = it->second->peer_;
        }
      }
      if (cancel_peer) {
        const std::string cancel_payload = nlohmann::json{
            {"type", "access_request_cancel"},
            {"target_id", ui_->access_request_sent_target},
            {"request_id", ui_->access_request_id}}.dump();
        PeerSendSignalMessage(cancel_peer, cancel_payload.data(), cancel_payload.size());
      }
    }
    ui_->connection_password_initialized = false;
    ui_->access_request_sent_target.clear();
    ui_->access_request_id.clear();
    ui_->access_request_state = 0;
    return;
  }

  if (ui_->connection_dialog_gallery != gallery_dialog ||
      ui_->connection_dialog_remote_id != props->remote_id_)
    ui_->connection_password_initialized = false;
  ui_->connection_dialog_gallery = gallery_dialog;
  ui_->connection_dialog_remote_id = props->remote_id_;
  auto& dialog = ui_->Window(gallery_dialog);
  auto& other = ui_->Window(!gallery_dialog);
  other->set_connection_pending(false);
  other->set_connection_dialog_open(false);
  const MiniRtcConnectionStatus status = props->connection_status_.load();
  const auto auth = props->connection_auth_.Get();
  const bool password_required = auth.password_required ||
      (status == MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword && auth.validating);
  const bool pending = !password_required &&
      (status == MiniRtcConnectionStatus::MiniRtcConnectionConnecting || status == MiniRtcConnectionStatus::MiniRtcConnectionGathering);
  if ((password_required || (pending && props->remote_password_[0] == '\0')) &&
      !auth.validating && !props->lan_session_) {
    // Automatically notify the remote client immediately so macOS/Windows shows
    // the "Permitir / Rechazar" popup right away. Fallback to props->peer_ when
    // Windows managed_host_frontend_ does not hold a direct host peer_.
    MiniRtcPeerPtr* signal_peer =
        (peer_ && signal_connected_) ? peer_
        : (props->peer_ && props->signal_connected_) ? props->peer_
        : peer_;
    if (ui_->access_request_sent_target != props->remote_id_ && signal_peer) {
      const std::string candidate_req_id =
          "ar-" + std::to_string(ui_->access_request_seq + 1);
      std::string req_name;
      if (ui_->account_session.has_value()) {
        const auto& u = ui_->account_session->user;
        req_name = u.display_name.empty() ? u.username : u.display_name;
      }
      if (req_name.empty()) {
        req_name = localization_language_index_ == 1
            ? ("Device " + FormatPeerId(client_id_))
            : ("Técnico " + FormatPeerId(client_id_));
      }
      const std::string payload = nlohmann::json{
          {"type", "access_request"},
          {"target_id", props->remote_id_},
          {"request_id", candidate_req_id},
          {"requester_name", req_name}}.dump();
      if (PeerSendSignalMessage(signal_peer, payload.data(), payload.size()) == 0) {
        ++ui_->access_request_seq;
        ui_->access_request_sent_target = props->remote_id_;
        ui_->access_request_id = candidate_req_id;
        ui_->access_request_state = 1;
      }
    }
    // Check if the remote client clicked Permitir or Rechazar.
    PendingAccessResponse resp{};
    {
      std::lock_guard lock(access_request_mutex_);
      if (pending_access_response_.ready &&
          pending_access_response_.request_id == ui_->access_request_id) {
        resp = pending_access_response_;
        pending_access_response_ = {};
      }
    }
    if (resp.ready) {
      if (resp.accepted && !resp.password.empty() && resp.password.size() <= 32) {
        if (props->connection_auth_.Begin(resp.password)) {
          std::memset(props->remote_password_, 0, sizeof(props->remote_password_));
          std::memcpy(props->remote_password_, resp.password.data(), resp.password.size());
          props->remember_password_ = false;
          props->rejoin_ = true;
          need_to_rejoin_ = true;
          ui_->access_request_state = 0;
        }
      } else {
        ui_->access_request_state = 2;
      }
    }
  }
  std::string text;
  if (password_required) {
    if (auth.validating) {
      text = localization::validate_password[localization_language_index_];
    } else if (auth.incorrect_password) {
      text = localization::reinput_password[localization_language_index_];
    } else if (!props->lan_session_ && ui_->access_request_state == 1) {
      text = localization_language_index_ == 1
          ? "Approval popup sent to remote PC (they can click Allow).\nOr enter the password below:"
          : "Se envió aviso al cliente para permitir sin clave.\nTambién puedes ingresar la contraseña:";
    } else if (!props->lan_session_ && ui_->access_request_state == 2) {
      text = localization_language_index_ == 1
          ? "Remote user declined the request.\nYou can still enter the password below:"
          : "El cliente rechazó la solicitud.\nPuedes ingresar la contraseña manualmente:";
    } else {
      text = localization::input_password[localization_language_index_];
    }
  } else if (auth.unresponsive) {
    text = localization::join_unresponsive[localization_language_index_];
  } else if (pending && auth.checking_delivery) {
    text = localization::join_checking[localization_language_index_];
  } else if (pending && auth.received) {
    text = localization::join_received[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::Throttled) {
    text = localization::connection_auth_throttled[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::Busy) {
    text = localization::connection_service_busy[localization_language_index_];
  } else if (auth.error == MiniRtcJoinFailureKind::NotAuthenticated) {
    text = localization::connection_not_authenticated[localization_language_index_];
  } else {
    text = props->lan_session_ && !props->lan_session_->error.empty()
               ? props->lan_session_->error
               : ConnectionStatusText(status, localization_language_index_);
  }
  if (auth.retry_after > 0) {
    char retry_text[256];
    std::snprintf(retry_text, sizeof(retry_text),
        localization::connection_retry_after[localization_language_index_].c_str(),
        auth.retry_after);
    text += "\n" + std::string(retry_text);
  }

  dialog->set_connection_dialog_open(true);
  dialog->set_connection_status_text(UiText(text));
  dialog->set_connection_pending(pending);
  dialog->set_connection_password_required(password_required);
  dialog->set_connection_validating(auth.validating);
  if (password_required && !auth.validating &&
      !ui_->connection_password_initialized) {
    dialog->set_connection_password(props->remote_password_);
    dialog->set_connection_remember_password(props->remember_password_);
    ui_->connection_password_initialized = true;
  } else if (!password_required) {
    ui_->connection_password_initialized = false;
  }
}

void GuiApplication::SyncPlatformDialogs() {
#if _WIN32 && CROSSDESK_PORTABLE
  CheckPortableWindowsService();
  const PortableServiceInstallState state =
      portable_service_install_state_.load(std::memory_order_acquire);
  if (state == PortableServiceInstallState::succeeded) {
    portable_service_installed_ = true;
  }
  ui_->main->set_portable_service_settings_visible(true);
  ui_->main->set_portable_service_dialog_open(
      show_portable_service_install_window_);
  ui_->main->set_portable_service_suppressed_notice_open(
      show_portable_service_prompt_suppressed_window_);
  ui_->main->set_portable_service_installed(portable_service_installed_);
  ui_->wall->set_portable_service_settings_visible(true);
  ui_->wall->set_portable_service_installed(portable_service_installed_);
  ui_->main->set_portable_service_needs_repair(portable_service_needs_repair_);
  ui_->wall->set_portable_service_needs_repair(portable_service_needs_repair_);
  ui_->wall->set_portable_service_installing(
      state == PortableServiceInstallState::installing);
  ui_->main->set_portable_service_installing(
      state == PortableServiceInstallState::installing);
  ui_->main->set_portable_service_succeeded(
      state == PortableServiceInstallState::succeeded);
  const std::string* status = nullptr;
  if (state == PortableServiceInstallState::installing) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repairing
                   : localization::installing_windows_service)[localization_language_index_];
  } else if (state == PortableServiceInstallState::succeeded) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repair_success
                   : localization::windows_service_install_success)[localization_language_index_];
  } else if (state == PortableServiceInstallState::failed) {
    status = &(portable_service_needs_repair_
                   ? localization::windows_service_repair_failed
                   : localization::windows_service_install_failed)[localization_language_index_];
  }
  ui_->main->set_portable_service_status(status ? UiText(*status)
                                                : slint::SharedString{});
  if (show_portable_service_install_window_) {
    if (!ui_->portable_service_dialog_initialized) {
      ui_->main->set_portable_service_do_not_remind(
          portable_service_do_not_remind_);
      ui_->portable_service_dialog_initialized = true;
    }
  } else {
    ui_->portable_service_dialog_initialized = false;
  }
#else
  ui_->main->set_portable_service_settings_visible(false);
  ui_->main->set_portable_service_dialog_open(false);
  ui_->main->set_portable_service_suppressed_notice_open(false);
#endif
#ifdef __APPLE__
  RefreshMacPermissionStatus(false);
  const bool migration_running = mac_permission_migration_task_.valid();
  const bool permissions_pending = migration_running ||
      mac_permission_migration_failed_ || !mac_screen_recording_permission_granted_ ||
      !mac_accessibility_permission_granted_ || mac_microphone_state_ != MacMicrophoneState::ready;
  show_request_permission_window_ = !mac_permission_dialog_dismissed_ &&
      (mac_permission_dialog_requested_ || permissions_pending);
  ui_->main->set_microphone_installer_available(mac_microphone_installer_available_);
  ui_->main->set_microphone_installed(mac_microphone_state_ != MacMicrophoneState::missing);
  ui_->main->set_microphone_restart_required(mac_microphone_state_ == MacMicrophoneState::restart_required);
  ui_->main->set_mac_permission_settings_visible(true);
  ui_->wall->set_mac_permission_settings_visible(true);
  ui_->main->set_permission_migration_running(migration_running);
  ui_->main->set_permission_migration_failed(mac_permission_migration_failed_);
  ui_->main->set_permission_dialog_open(show_request_permission_window_);
  ui_->main->set_screen_recording_granted(
      mac_screen_recording_permission_granted_);
  ui_->main->set_accessibility_granted(mac_accessibility_permission_granted_);
#else
  ui_->main->set_permission_dialog_open(false);
#endif
}

#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
void GuiApplication::SyncXWaylandWindowActivation() {
  if (!use_xwayland_gui_) {
    SyncStreamKeyboardFocus();
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  if (now - ui_->last_x11_activation_poll < 100ms) {
    return;
  }
  ui_->last_x11_activation_poll = now;

  if (!ui_->x11_focus_display) {
    ui_->x11_focus_display = XOpenDisplay(nullptr);
  }
  Display* display = ui_->x11_focus_display;
  const ::Window active_window = X11GetActiveWindow(display);
  const auto pid = active_window ? X11GetWindowProcessId(display, active_window) : std::nullopt;
  const auto title = active_window && (!pid || *pid == static_cast<unsigned long>(getpid()))
                         ? X11WindowTitle(display, active_window) : std::string{};
  ui_->main->set_window_active(title == "CrossDesk");
  const bool wall_active = title == std::string(ui_->wall->get_window_title());
  ui_->wall->set_window_active(wall_active);
  if (!wall_active && !ui_->gallery_control_id.empty()) ReleaseControl();
  for (auto& [_, view] : ui_->streams) {
    const bool active = view.Visible() && title == std::string(view.window->get_session_title());
    view.window->set_window_active(active);
    SetStreamKeyboardFocus(view, active);
    for (auto& [slot, display] : view.display_windows) {
      const bool active_display = title == std::string(display.window->get_display_title());
      display.window->set_window_active(active_display);
      SetStreamKeyboardFocus(view, active_display, slot);
    }
  }
}
#endif

void GuiApplication::SetStreamKeyboardFocus(StreamView& view, bool focused, int slot) {
  if (ui_->releasing_input) return;
  const auto& props = view.session;
  const auto& id = props->remote_id_;
  ui::DisplayWindow* display = nullptr;
  if (slot >= 0) {
    const auto it = view.display_windows.find(slot);
    if (it == view.display_windows.end()) return;
    display = &*it->second.window;
  }
  auto& window = display ? display->window() : view.window->window();
  const bool visible = window.is_visible() && !window.is_minimized();
  const bool local_ui = !display && view.window->get_local_input_active();
  focused = focused && visible && props->stream_window_open_ && !props->closing_ && !local_ui &&
      props->connection_status_ == MiniRtcConnectionConnected &&
      (!display || (display->get_control_enabled() &&
                    props->control_mouse_ && !props->view_only_));
#if defined(__APPLE__)
  const bool active = visible && IsStreamWindowActive(window.appkit_view());
#elif defined(_WIN32)
  const auto hwnd = visible ? window.win32_hwnd() : nullptr;
  const bool active = hwnd && GetForegroundWindow() == hwnd;
#endif
#if defined(__APPLE__) || defined(_WIN32)
  if (!display) view.window->set_window_active(active);
  focused = focused && active;
#elif defined(__OHOS__)
  focused = focused && IsHarmonyWindowActive(window);
#else
  focused = focused && (display
      ? display->get_window_active() && display->get_video_input_focused()
      : view.window->get_window_active() && view.window->get_video_input_focused());
#endif
  const bool owns_input = ui_->gallery_control_id.empty() && controlled_remote_id_ == id &&
                          ui_->input_display == slot;
  if (!focused) {
    if (owns_input) {
      UpdateStreamKeyboardFocus(false, local_ui, focus_on_stream_window_,
          [this](bool preserve_local_ui) { ReleaseControl(preserve_local_ui); });
    }
    return;
  }
  if (focus_on_stream_window_ && owns_input) return;
  if (!controlled_remote_id_.empty()) ReleaseControl();
  if (!props->display_input_supported_ && props->peer_ &&
      (display || props->legacy_display_input_.Target() >= 0) &&
      !props->legacy_display_input_.Select(props->peer_, display ? slot : props->selected_display_.load()))
    return;
  controlled_remote_id_ = id;
  ui_->input_display = slot;
  focus_on_stream_window_ = true;
#if defined(_WIN32) || defined(__APPLE__)
  // The hook may see the next shortcut before Slint dispatches a pointer leave.
  const auto target = StreamKeyboardTarget(window);
  devices_.SetKeyboardCaptureFilter(target);
  if (display) display->on_keyboard_pointer_inside(target);
  else view.window->on_keyboard_pointer_inside(target);
#endif
  UpdateStreamKeyboardCapture(view);
#if defined(__linux__) && !defined(__OHOS__)
  keyboard_.SetWaylandSurface(window.wayland_surface());
  if (!keyboard_.UsesWaylandWindow() && IsWaylandSession()) {
    if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
    const auto xid = ActiveX11StreamWindow(ui_->x11_focus_display, window);
    if (xid && X11WindowTitle(ui_->x11_focus_display, xid) ==
                   std::string(display ? display->get_display_title() : view.window->get_session_title())) {
      devices_.SetXWaylandKeyboardWindow(xid);
    }
  }
#endif
  {
    std::unique_lock lock(remote_sessions_mutex_);
    for (const auto& [_, session] : remote_sessions_)
      session->last_focused_stream_ = session == props;
    props->clipboard_focused_ = props->control_mouse_;
  }
  if (props->control_mouse_) clipboard_.HandleLocalUpdate();
}

bool GuiApplication::UpdateStreamKeyboardCapture(StreamView& view) {
  if (!focus_on_stream_window_ || controlled_remote_id_ != view.session->remote_id_)
    return false;
  const bool inside = ui_->input_display < 0 ? view.window->invoke_keyboard_pointer_inside()
      : view.display_windows.at(ui_->input_display).window->invoke_keyboard_pointer_inside();
  const bool capture = view.session->control_mouse_ && inside;
  if (std::exchange(start_keyboard_capturer_, capture) && !capture) {
    devices_.StopKeyboardCapturer();
    keyboard_.ForceReleasePressedKeys();
  }
  return capture;
}

bool GuiApplication::AcceptStreamInput(StreamView& view, int slot) {
  SetStreamKeyboardFocus(view, true, slot);
  return !ui_->releasing_input && focus_on_stream_window_ && ui_->input_display == slot &&
         view.session->control_mouse_ && !view.session->view_only_ &&
         controlled_remote_id_ == view.session->remote_id_;
}

bool GuiApplication::RequestWindowFullscreen(StreamView& view) {
  // A shortcut can be the first input after switching between session windows.
  SetStreamKeyboardFocus(view, true);
  if (ui_->releasing_input || !focus_on_stream_window_ || ui_->input_display >= 0 || !ui_->gallery_control_id.empty() ||
      controlled_remote_id_ != view.session->remote_id_ || view.window->get_local_input_active() ||
      !view.window->invoke_keyboard_pointer_inside() ||
      (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_)) return false;
  devices_.RequestFullscreenToggle();
  return true;
}

bool GuiApplication::WindowFullscreenKeyDown() {
#if defined(_WIN32) || defined(__APPLE__)
  auto* view = FindStreamView(controlled_remote_id_);
  if (!view || !ui_->gallery_control_id.empty()) return false;
#if defined(_WIN32)
  return ui_->window_shortcut.InProgress(view->window->window().win32_hwnd());
#else
  return IsStreamWindowFullscreenKeyDown(view->window->window().appkit_view());
#endif
#else
  return false;
#endif
}

void GuiApplication::SyncStreamKeyboardFocus() {
#if defined(__OHOS__)
  ui_->main->set_window_active(IsHarmonyWindowActive(ui_->main->window()));
  ui_->wall->set_window_active(IsHarmonyWindowActive(ui_->wall->window()));
#endif
  if (!ui_->gallery_control_id.empty()) {
#if defined(__APPLE__)
    if (!IsGalleryWindowActive()) ReleaseControl();
#elif defined(_WIN32)
    if (GetForegroundWindow() != ui_->wall->window().win32_hwnd()) ReleaseControl();
#elif defined(__OHOS__)
    if (!IsHarmonyWindowActive(ui_->wall->window())) ReleaseControl();
#endif
  }
  for (auto& [_, view] : ui_->streams) {
#if defined(__OHOS__)
    view.window->set_window_active(IsHarmonyWindowActive(view.window->window()));
#endif
    SetStreamKeyboardFocus(view, true);
    for (auto& [slot, display] : view.display_windows) SetStreamKeyboardFocus(view, true, slot);
  }
}

GuiApplication::StreamView* GuiApplication::FindStreamView(const std::string& id) {
  if (!ui_) return nullptr;
  auto it = ui_->streams.find(id);
  return it == ui_->streams.end() ? nullptr : &it->second;
}

void GuiApplication::SyncStreamCursor(StreamView& view) {
  auto& stream = view.window;
  const auto& props = view.session;
  HostPlatform platform;
  int cursor_space_width = 0;
  int cursor_space_height = 0;
  {
    std::lock_guard lock(props->remote_version_mutex_);
    platform = props->remote_platform_;
    const auto& displays = props->display_info_list_;
    if (props->selected_display_ >= 0 &&
        props->selected_display_ < static_cast<int>(displays.size())) {
      cursor_space_width = displays[props->selected_display_].width;
      cursor_space_height = displays[props->selected_display_].height;
    }
  }
  const bool use_remote_cursor = config_center_->UseRemoteCursor();
  auto shape = RemoteCursorShape::default_cursor;
  bool active = false;
  bool suppressed = false;
  uint64_t id = 0;
  std::shared_ptr<const CapturedCursorImage> bitmap;
  {
    std::lock_guard lock(props->remote_cursor_state_mutex_);
    if (props->connection_status_ == MiniRtcConnectionConnected &&
        props->control_mouse_ && props->remote_cursor_state_received_) {
      const auto& state = props->remote_cursor_state_;
      active = use_remote_cursor;
      if (active) shape = props->cursor_presentation_.Resolve(SDL_GetTicks(), platform);
      suppressed = CursorPresentation::SuppressCursor(state, shape);
      if (active && !suppressed && state.visible &&
          (state.render_mode == CursorRenderMode::separate ||
           state.render_mode == CursorRenderMode::legacy)) {
        id = state.image_id;
        if (const auto* image = props->cursor_images_.Find(id)) bitmap = *image;
      }
    }
  }
  view.native_cursor_bitmap = bitmap;
  view.native_cursor_image_id = id;
  if (props->connection_status_ == MiniRtcConnectionConnected) {
    view.UpdateNativeCursorWindow();
  } else {
    view.DetachNativeCursor();
  }
  stream->set_use_remote_cursor(use_remote_cursor);
  stream->set_remote_cursor_active(active);
  stream->set_remote_cursor_shape(static_cast<int>(shape));
  stream->set_remote_cursor_suppressed(suppressed);
  const bool was_bitmap = stream->get_remote_cursor_use_bitmap();

  int frame_width, frame_height;
  {
    std::lock_guard lock(props->video_frame_mutex_);
    frame_width = props->video_width_;
    frame_height = props->video_height_;
  }
  stream->set_remote_cursor_frame_width(frame_width);
  stream->set_remote_cursor_frame_height(frame_height);
  stream->set_remote_cursor_scale_factor(
      bitmap ? std::max(bitmap->scale_factor, 0.01f) : 1.0f);
  stream->set_remote_cursor_display_width(cursor_space_width);
  stream->set_remote_cursor_display_height(cursor_space_height);

  if (bitmap && bitmap != view.stream_cursor_pixels.lock()) {
    const auto* texture = view.cursor_textures.Find(id);
    if (!texture || texture->pixels.lock() != bitmap) {
      slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(bitmap->width, bitmap->height);
      std::memcpy(pixels.begin(), bitmap->rgba.data(), bitmap->rgba.size());
      view.cursor_textures.Insert(id, {bitmap, slint::Image(std::move(pixels))});
      texture = view.cursor_textures.Find(id);
    } else {
      view.cursor_textures.Touch(id);
    }
    stream->set_remote_cursor_image(texture->image);
    stream->set_remote_cursor_image_width(bitmap->width);
    stream->set_remote_cursor_image_height(bitmap->height);
    stream->set_remote_cursor_hotspot_x(bitmap->hotspot_x);
    stream->set_remote_cursor_hotspot_y(bitmap->hotspot_y);
    view.stream_cursor_pixels = bitmap;
  } else if (!bitmap && was_bitmap) {
    stream->set_remote_cursor_image({});
    view.stream_cursor_pixels.reset();
  }
  stream->set_remote_cursor_use_bitmap(bool(bitmap));
  view.SyncNativeCursor();
}

void GuiApplication::SyncStreamWindows() {
  std::map<std::string, std::shared_ptr<RemoteSession>> open;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, session] : remote_sessions_)
      if (!session->closing_ && session->stream_window_open_ && session->was_connected_)
        open.emplace(id, session);
  }
  for (auto it = ui_->streams.begin(); it != ui_->streams.end();) {
    auto session = open.find(it->first);
    if (session != open.end() && session->second == it->second.session) {
      ++it;
      continue;
    }
    // Keep the stream window open while seamless auto-reconnect is running
    // (Windows Server logon session handoff or temporary internet drop).
    if (ui_->auto_reconnects.contains(it->first)) {
      const bool replacement_connected =
          session != open.end() &&
          session->second != it->second.session &&
          session->second->connection_status_.load() ==
              MiniRtcConnectionStatus::MiniRtcConnectionConnected;
      if (!replacement_connected) {
        SyncStreamWindow(it->second);
        ++it;
        continue;
      }
    }
    if (ui_->gallery_control_id.empty() && controlled_remote_id_ == it->first)
      ReleaseControl();
    if (!it->second.display_windows.empty()) {
      for (auto& [_, display] : it->second.display_windows) display.window->hide();
      SyncDisplayWindows(it->second);
    }
    if (it->second.session) {
      auto& sess = it->second.session;
      if (sess->recorder_ && sess->recorder_->IsRecording()) {
        sess->recorder_->Stop();
      }
      if (sess->remote_input_blocked_.exchange(false)) {
        SendSessionControlJson(sess, {{"type", "torobyte_block_input"}, {"blocked", false}});
      }
      std::string uid_to_end;
      int64_t elapsed_sec = 0;
      {
        std::lock_guard lock(sess->report_mutex_);
        if (sess->report_started_ && !sess->report_session_uid_.empty()) {
          uid_to_end = sess->report_session_uid_;
          sess->report_session_uid_.clear();
          elapsed_sec = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - sess->report_started_at_)
                            .count();
        }
      }
      if (!uid_to_end.empty() && ui_->account_session) {
        const auto [host, port] = ActiveAccountServer();
        const std::string tok = ui_->account_session->token;
        std::thread([host, port, tok, uid_to_end, elapsed_sec]() {
          account::ReportSessionEnd(host, port, tok, uid_to_end,
                                    std::max<int64_t>(1, elapsed_sec));
        }).detach();
      }
    }
    it->second.SaveSize(*config_center_);
    it = ui_->streams.erase(it);
  }
  for (const auto& [id, session] : open) {
    if (auto rc_it = ui_->auto_reconnects.find(id); rc_it != ui_->auto_reconnects.end()) {
      // Wait until the replacement session is actually connected before swapping
      // the existing stream window so the reconnecting overlay never flickers.
      if (auto existing = ui_->streams.find(id);
          existing != ui_->streams.end() && existing->second.session != session &&
          session->connection_status_.load() !=
              MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        continue;
      }
    }
    auto [it, created] = ui_->streams.try_emplace(id, session);
    if (created) {
      it->second.authenticated_technician = ui_->account_session.has_value();
      if (auto rc_it = ui_->auto_reconnects.find(id); rc_it != ui_->auto_reconnects.end()) {
        if (rc_it->second.original_connected_since != std::chrono::steady_clock::time_point{}) {
          it->second.session_connected_since = rc_it->second.original_connected_since;
        }
        if (rc_it->second.saved_authenticated_technician) {
          it->second.authenticated_technician = true;
        }
        if (rc_it->second.has_saved_size && rc_it->second.saved_width >= 480 &&
            rc_it->second.saved_height >= 360) {
          it->second.normal_size = {rc_it->second.saved_width, rc_it->second.saved_height};
        }
        if (session->connection_status_.load() ==
                MiniRtcConnectionStatus::MiniRtcConnectionConnected ||
            rc_it->second.handoff_ready) {
          if (!session->view_only_) {
            session->control_mouse_ = true;
          }
          ui_->auto_reconnects.erase(rc_it);
        }
      }
      InitializeStreamWindow(it->second);
    } else if (auto rc_it = ui_->auto_reconnects.find(id);
               rc_it != ui_->auto_reconnects.end() &&
               session->connection_status_.load() ==
                   MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      if (!session->view_only_) {
        session->control_mouse_ = true;
      }
      ui_->auto_reconnects.erase(rc_it);
    }
    SyncStreamWindow(it->second);
  }
}

void GuiApplication::InitializeStreamWindow(StreamView& view) {
  auto& stream = view.window;
  // A DeskHub preview starts without input. Opening its control window
  // promotes it to interactive use unless the user chose view-only mode.
  if (view.session->wall_managed_ && !view.session->view_only_) {
    view.session->control_mouse_ = true;
    view.session->enable_mouse_control_ = true;
    if (ui_->gallery_control_id == view.session->remote_id_)
      ui_->gallery_previous_mouse_control = true;
  }
  if (const auto& direct = view.session->lan_session_) {
    view.endpoint = lan::FormatEndpoint(direct->target.address, direct->target.port);
    // LAN permits simultaneous connections to the same address. Give each
    // window a stable title even when the other connection closes first.
    for (const auto& [_, other] : ui_->streams)
      if (&view != &other && other.endpoint == view.endpoint)
        view.endpoint_window_number = std::max(view.endpoint_window_number,
                                               other.endpoint_window_number + 1);
  } else {
    view.endpoint = FormatPeerId(view.session->remote_id_.c_str());
  }
#if defined(__linux__) && !defined(__OHOS__)
  stream->window().set_xdg_app_id("crossdesk-remote-control");
  stream->set_custom_titlebar(ui_->main->get_custom_titlebar());
#endif
#if defined(_WIN32)
  stream->set_windows_titlebar(true);
  stream->set_fullscreen_shortcut_label("Ctrl+Alt+F");
#elif defined(__APPLE__)
  stream->set_fullscreen_shortcut_label("Globe+F");
#endif
  stream->set_control_hand_cursor_supported(SupportsControlHandCursor(ui_->main->window()));
  RegisterFontAwesome(stream->window());
  ui_localization::ApplyStreamWindowStrings(stream, localization_language_index_);
  stream->set_display_full_names(view.display_model);
  stream->set_displays(view.display_tab_model);
  stream->set_remote_resolutions(view.resolution_model);
  stream->set_stats_rows(view.stats_model);
  stream->set_native_cursor_supported(kHasNativeStreamCursor);
  BindStreamCallbacks(view);
  {
    std::lock_guard lock(view.session->remote_cursor_state_mutex_);
    view.session->refresh_cursor_image_ =
        [this, weak = slint::ComponentWeakHandle(stream), id = view.session->remote_id_] {
          slint::invoke_from_event_loop([this, weak, id] {
            if (auto handle = weak.lock()) {
              if (auto* stream_view = FindStreamView(id);
                  stream_view && &*stream_view->window == &**handle)
                SyncStreamCursor(*stream_view);
            }
          });
        };
  }
  view.presenter.PrepareWindow(stream, [this, &view] {
    NotifyVideoFrameReady(*view.session);
  });
  view.session->SetVideoRenderer(view.renderer);
  if (stream->get_custom_titlebar()) view.normal_size.height += kStreamTitlebarLogicalHeight;
  if (auto saved = config_center_->GetStreamWindowSize(view.session->device_preference_key_))
    view.normal_size = *saved;
  stream->window().set_size(slint::LogicalSize({
      static_cast<float>(view.normal_size.width), static_cast<float>(view.normal_size.height)}));
}

void GuiApplication::SyncSessionUnlock(StreamView& view) {
  using unlock::Step;
  auto& state = view.session->unlock_;
  std::shared_ptr<unlock::Secret> automatic;
  bool prompt = false, linux_host = false;
  std::string confirm_account, notice;
  {
    std::lock_guard lock(state.mutex);
    linux_host = state.offer.IsLinux();
    if (!view.session->CanPromptForSessionUnlock() ||
        ((state.step == Step::loading || state.step == Step::prompt || state.step == Step::submitted) &&
          unlock::Clock::now() >= state.deadline)) {
      if (state.step != Step::idle) state.step = Step::done;
      state.to_save.reset();
    }
    if (state.step == Step::offered && !view.unlock_lookup.valid()) {
      state.step = Step::loading;
      view.lookup_nonce = state.offer.nonce;
      const auto history = view.session->history_store_->UnlockHistoryKey(view.session->DeviceRecordId());
      std::packaged_task<std::shared_ptr<unlock::SavedPassword>()> task([history, target = state.target] {
        return unlock::LookupPassword(history, target);
      });
      view.unlock_lookup = task.get_future();
      std::thread(std::move(task)).detach();
    }
    if (view.unlock_lookup.valid() && view.unlock_lookup.wait_for(0ms) == std::future_status::ready) {
      auto value = view.unlock_lookup.get();
      if (state.step == Step::loading && state.offer.nonce == view.lookup_nonce) {
        state.step = Step::prompt;
        state.saved = std::move(value);
        if (!state.saved->confirm && !state.saved->password.text.empty()) {
          automatic = std::make_shared<unlock::Secret>();
          automatic->text = state.saved->password.text;
        }
      }
    }
    if (state.step == Step::accepted || state.step == Step::rejected) {
      const bool accepted = state.step == Step::accepted;
      if (state.saved && (state.to_save || !state.saved->password.text.empty())) {
        std::packaged_task<bool()> task([saved = state.saved, value = std::move(state.to_save), accepted] {
          return unlock::FinishPassword(*saved, accepted, value.get());
        });
        view.unlock_saved = task.get_future();
        std::thread(std::move(task)).detach();
      }
      state.to_save.reset();
      if (!accepted) state.notice = linux_host ? "Linux 拒绝了密码，请在远端登录界面重试。"
                                             : "Windows 拒绝了密码，请在远端登录界面重试。";
      state.step = Step::done;
    }
    if (view.unlock_saved.valid() && view.unlock_saved.wait_for(0ms) == std::future_status::ready &&
        !view.unlock_saved.get()) state.notice = "无法保存密码，请检查系统凭据库后重试。";
    prompt = state.step == Step::prompt && !automatic;
    if (prompt && state.saved && state.saved->confirm) {
      const auto& account = state.offer.account;
      confirm_account = linux_host ? account.substr(account.find(':', 6) + 1) : account;
    }
    if (state.step == Step::done) state.saved.reset();
    notice = state.notice;
  }
  if (automatic) SubmitSessionUnlock(view.session, std::move(automatic), false);
  auto window = view.window;
  if (prompt || !notice.empty()) {
    window->set_session_unlock_confirm_label(UiText(localization::Literal(linux_host ? "确认使用已填写的密码解锁此 Linux 账号" : "确认使用已填写的密码解锁此 Windows 账号", localization_language_index_)));
    window->set_session_unlock_password_label(UiText(localization::Literal(linux_host ? "Linux 账号密码" : "Windows 账号密码", localization_language_index_)));
    window->set_session_unlock_title(UiText(localization::Literal(linux_host ? "远端 Linux 已锁屏" : "远端 Windows 已锁屏", localization_language_index_)));
    window->set_session_unlock_remember_label(UiText(localization::Literal("下次直接登录", localization_language_index_)));
    window->set_session_unlock_submit_label(UiText(localization::Literal("解锁", localization_language_index_)));
  }
  window->set_session_unlock_notice(notice.empty() ? slint::SharedString{} :
      UiText(localization::Literal(notice.c_str(), localization_language_index_)));
  window->set_session_unlock_confirm_account(UiText(confirm_account));
  window->set_session_unlock_prompt(prompt);
}

void GuiApplication::BindDisplayWindowInput(StreamView& view, int slot) {
  auto& window = view.display_windows.at(slot).window;
  window->on_keyboard_focus_changed([this, &view, slot](bool focused) {
    SetStreamKeyboardFocus(view, focused, slot);
  });
  window->on_pointer_input([this, &view, slot](slint::PointerEventButton button,
      slint::PointerEventKind kind, float x, float y, bool shift) {
    if (kind == slint::PointerEventKind::Cancel) {
      if (controlled_remote_id_ == view.session->remote_id_ && ui_->input_display == slot)
        ReleasePressedMouseButtons();
    } else if (AcceptStreamInput(view, slot)) {
      SendPointerInput(static_cast<int>(button), static_cast<int>(kind), x, y, shift);
    }
  });
  window->on_scroll_input([this, &view, slot](float dx, float dy, float x, float y, bool shift) {
    if (AcceptStreamInput(view, slot))
      SendScrollInput(dx, dy, x, y, shift,
                      IsPreciseScrollEvent(view.display_windows.at(slot).window->window()));
  });
  window->on_key_input([this, &view, slot](slint::SharedString text, bool pressed,
      bool control, bool alt, bool shift, bool meta) {
    if (AcceptStreamInput(view, slot) && UpdateStreamKeyboardCapture(view))
      SendKeyInput(std::string(text), pressed, control, alt, shift, meta);
  });
}

bool GuiApplication::SwitchStreamDisplay(StreamView& view, int slot) {
  const auto& props = view.session;
  if (!props->peer_ || props->closing_ ||
      props->connection_status_ != MiniRtcConnectionConnected || slot < 0) return false;
  bool reliable;
  {
    std::lock_guard lock(props->remote_version_mutex_);
    if (slot >= static_cast<int>(props->display_info_list_.size()) || view.display_windows.contains(slot)) return false;
    // Legacy hosts announce their displays and receive display_id on "data".
    reliable = props->remote_host_info_received_;
  }
  if (controlled_remote_id_ == props->remote_id_) ReleasePressedInput();
  RemoteAction action{};
  action.type = ControlType::display_id;
  action.d = slot;
  const auto& channel = reliable ? props->control_data_label_ : props->data_label_;
  const auto send = reliable ? MiniRtcSendReliableDataFrame : MiniRtcSendDataFrame;
  if (!props->display_input_supported_ && props->legacy_display_input_.Target() >= 0) {
    if (!props->legacy_display_input_.Select(props->peer_, slot)) return false;
  } else {
    const auto message = action.to_json();
    if (send(props->peer_, message.data(), message.size(), channel.c_str()) != 0) return false;
  }
  LOG_DEBUG("Requested display {} for {} on {}", slot + 1, props->remote_id_, channel);
  props->selected_display_ = slot;
  view.resolution_choices = {};
  view.window->global<ui::RemoteCursor>().invoke_reset();
  if (controlled_remote_id_ == props->remote_id_) ui_->pointer_motion = {};
  {
    std::lock_guard lock(props->remote_cursor_state_mutex_);
    props->cursor_presentation_ = {};
  }
  return true;
}

void GuiApplication::SyncDisplayWindows(StreamView& view) {
  auto& session = *view.session;
  const bool available = session.display_windows_supported_ && !session.closing_ &&
      session.connection_status_ == MiniRtcConnectionConnected;
  auto& legacy_input = session.legacy_display_input_;
  const bool reset = session.display_subscription_reset_.exchange(false);
  if (legacy_input.Target() >= 0 && (!available || session.display_input_supported_ || reset))
    legacy_input.Reset();
  if (reset) {
    view.subscribed_displays.clear();
    if (view.display_windows.empty()) session.display_windows_.Reset();
  }
  if (view.display_windows.empty() && view.subscribed_displays.empty() && legacy_input.Target() < 0) return;
  const auto now = std::chrono::steady_clock::now();
  size_t count;
  {
    std::lock_guard lock(session.remote_version_mutex_);
    count = session.display_info_list_.size();
  }
  const int active = session.selected_display_.load();
  const int selected = active < int(count) ? active : 0;
  std::vector<int> requested;
  for (auto it = view.display_windows.begin(); it != view.display_windows.end();) {
    const auto slot = it->first;
    auto& display = it->second;
    if (!available || size_t(slot) >= count || slot == selected ||
        !display.window->window().is_visible()) {
      if (controlled_remote_id_ == session.remote_id_ && ui_->input_display == slot)
        ReleaseControl();
      display.window->hide();
      session.display_windows_.Close(slot);
      it = view.display_windows.erase(it);
      continue;
    }
    ++it;
    auto& frame = *display.frame;
    const bool visible = !display.window->window().is_minimized();
    frame.visible.store(visible, std::memory_order_relaxed);
    display.window->set_control_enabled(visible &&
        session.control_mouse_ && !session.view_only_ && display.window->get_status().empty() &&
        display.window->get_frame().size().width > 0);
    if (!visible) continue;
    requested.push_back(slot);
    std::unique_lock lock(frame.mutex, std::try_to_lock);
    if (!lock) continue;
    if (frame.dirty) {
      slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(frame.width, frame.height);
      std::memcpy(pixels.begin(), frame.rgba.data(), frame.rgba.size());
      frame.dirty = false;
      lock.unlock();
      display.window->set_frame(slint::Image(std::move(pixels)));
      display.window->set_status("");
    } else if (now - frame.updated > std::chrono::seconds(4)) {
      display.window->set_status(UiText(localization::receiving_screen[localization_language_index_]));
    }
  }
  if (legacy_input.Target() >= 0 && session.peer_) {
    const bool owns_input = controlled_remote_id_ == session.remote_id_ && ui_->gallery_control_id.empty();
    const int target = owns_input && ui_->input_display >= 0 && session.control_mouse_ && !session.view_only_
        ? ui_->input_display : selected;
    legacy_input.Select(session.peer_, target);
    if (!session.control_mouse_ || session.view_only_) legacy_input.DiscardPending();
    legacy_input.Flush(session.peer_);
    if (view.display_windows.empty() && legacy_input.Ready()) legacy_input.Reset();
  }
  // The old host's primary capture follows input focus. Keep the main
  // window's video subscribed when a detached screen becomes that capture.
  if (!session.display_input_supported_ && !requested.empty() && view.Visible() &&
      selected >= 0 && selected < int(count) && selected < kMaxResolutionDisplays)
    requested.insert(std::lower_bound(requested.begin(), requested.end(), selected), selected);
  if (!available) {
    view.subscribed_displays.clear();
    session.display_windows_.Reset();
  } else if (requested != view.subscribed_displays && session.peer_ &&
             now >= view.retry_display_subscription) {
    RemoteAction action{};
    action.type = ControlType::display_windows;
    action.window_displays = requested;
    const auto message = action.to_json();
    if (MiniRtcSendReliableDataFrame(session.peer_, message.data(), message.size(),
                                     session.control_data_label_.c_str()) == 0)
      view.subscribed_displays = std::move(requested);
    else
      view.retry_display_subscription = now + std::chrono::milliseconds(250);
  }
}

void GuiApplication::SyncStreamDisplayTabs(StreamView& view, bool connected) {
  auto& stream = view.window;
  const auto& props = view.session;
  std::vector<slint::SharedString> displays;
  std::vector<slint::SharedString> tab_labels;
  view.tab_displays.clear();
  int selected = -1;
  {
    std::lock_guard lock(props->remote_version_mutex_);
    const char* reason = props->display_windows_reported_ ? "设备不支持" : "被控端版本过低，请升级到最新版本。";
    if (!connected || props->closing_) reason = "未连接";
    stream->set_display_window_disabled_hint(UiText(localization::Literal(reason, localization_language_index_)));
    if (props->selected_display_ >= int(props->display_info_list_.size())) props->selected_display_ = 0;
    displays.reserve(props->display_info_list_.size());
    tab_labels.reserve(props->display_info_list_.size());
    for (size_t index = 0; index < props->display_info_list_.size(); ++index) {
      const auto& name = props->display_info_list_[index].name;
      auto full_name = UiText(localization::FormatDisplayLabel(index, name, localization_language_index_));
      if (auto detached = view.display_windows.find(int(index)); detached != view.display_windows.end()) {
        auto& window = detached->second.window;
        auto title = full_name + " — " + stream->get_session_title();
        if (!props->control_mouse_ || props->view_only_)
          title = title + " · " + stream->global<ui::StreamStrings>().get_view_only();
        window->set_display_title(title);
        continue;
      }
      if (props->selected_display_ == int(index)) selected = int(view.tab_displays.size());
      view.tab_displays.push_back(int(index));
      const auto& type = name == kCrossDeskVirtualDisplayName
          ? localization::Literal("虚拟屏", localization_language_index_)
          : localization::display_screen[localization_language_index_];
      tab_labels.emplace_back(UiText(type + " " + std::to_string(index + 1)));
      displays.emplace_back(std::move(full_name));
    }
  }
  const bool can_open = connected && !props->closing_ && props->display_windows_supported_ &&
                        view.tab_displays.size() > 1;
  stream->set_display_windows_supported(can_open);
#if defined(__APPLE__)
  auto* metal = dynamic_cast<MacMetalVideoRenderer*>(view.renderer.get());
  const bool native_tabs = metal && metal->IsAttached();
  if (native_tabs && (!view.titlebar_labels.empty() || !stream->get_native_display_tabs())) {
    // Displays now live inside the unified Torobyte top toolbar; keep the native
    // macOS titlebar clean without duplicate "Pantalla N" tabs.
    view.titlebar_labels.clear();
    view.titlebar_full_names.clear();
    view.titlebar_selection = 0;
    metal->SetDisplayTabs({}, {}, 0, false, "", "", nullptr);
  }
  stream->set_native_display_hint_x(0);
  stream->set_native_display_hint_y(0);
  stream->set_native_display_hint_label(-1);
  stream->set_native_display_tabs(native_tabs);
#endif
  ui::UpdateModelRows(*view.display_model, std::move(displays));
  ui::UpdateModelRows(*view.display_tab_model, std::move(tab_labels));
  stream->set_selected_display(selected);
}

void GuiApplication::SyncStreamWindow(StreamView& view) {
  SyncSessionUnlock(view);
  auto& stream = view.window;
  const auto& props = view.session;
  const auto name = SessionDisplayName(props->remote_id_);
  auto title = "Torobyte Remote — " + (name.empty() ? view.endpoint : name + " (" + view.endpoint + ")");
  if (view.endpoint_window_number > 1) title += " #" + std::to_string(view.endpoint_window_number);
  stream->set_session_title(UiText(title));
  stream->set_is_english(localization_language_index_ == 1);
  if (ui_) {
    const int want_dark = ui_->current_dark_mode ? 1 : 0;
    if (view.applied_dark_mode != want_dark) {
      view.applied_dark_mode = want_dark;
      stream->global<ui::UiSurface>().invoke_apply_dark_mode(ui_->current_dark_mode);
#ifdef _WIN32
      if (HWND hwnd = stream->window().win32_hwnd()) {
        BOOL dark_val = ui_->current_dark_mode ? TRUE : FALSE;
        if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark_val, sizeof(dark_val)))) {
          DwmSetWindowAttribute(hwnd, 19, &dark_val, sizeof(dark_val));
        }
      }
#endif
    }
  }
  {
    int call_state = 0;
    bool call_incoming_video = false;
    std::string call_status;
    std::string action_feedback;
    {
      std::lock_guard lock(props->call_ui_mutex_);
      call_state = props->call_state_;
      call_incoming_video = props->call_incoming_video_;
      call_status = props->call_status_text_;
      action_feedback = props->action_feedback_text_;
    }
    if (props->call_stop_pending_.exchange(false) ||
        (call_state == 0 && props->support_call_.IsActive())) {
      props->support_call_.Stop();
    }
    stream->set_call_state(call_state);
    stream->set_call_incoming_video(call_incoming_video);
    stream->set_call_mic_enabled(props->support_call_.IsMicEnabled());
    stream->set_call_cam_enabled(props->support_call_.IsCamEnabled());
    stream->set_call_bg_mode(static_cast<int>(props->support_call_.GetVideoBgMode()));
    stream->set_call_status_text(UiText(call_status));
    stream->set_action_feedback_text(UiText(action_feedback));
    if (call_state == 1 && !stream->get_chat_sidebar_open()) {
      stream->set_chat_sidebar_open(true);
    }
    if (props->support_call_.IsActive()) {
      props->support_call_.Poll([this, props](const std::string& payload) {
        if (!props || props->closing_) return;
        MiniRtcPeerPtr* peer = nullptr;
        std::shared_ptr<PeerEventHandler> events;
        {
          std::shared_lock lock(remote_sessions_mutex_);
          peer = props->peer_;
          events = props->peer_events_;
        }
        if (!peer || !events) return;
        auto cb = events->EnterCallback();
        if (!cb || !events->DataAllowed()) return;
        const std::string wire = events->WireId(props->remote_id_);
        PeerSendReliableDataFrameToPeer(peer, payload.data(), payload.size(),
                                        props->control_data_label_.c_str(),
                                        wire.data(), wire.size());
      });
      auto rgb_to_img = [](const WebcamFrameRgb& f) -> slint::Image {
        if (f.width <= 0 || f.height <= 0 ||
            f.rgb.size() < static_cast<size_t>(f.width) * static_cast<size_t>(f.height) * 3) {
          return slint::Image();
        }
        slint::SharedPixelBuffer<slint::Rgb8Pixel> buf(
            static_cast<uint32_t>(f.width), static_cast<uint32_t>(f.height));
        std::memcpy(buf.begin(), f.rgb.data(),
                    static_cast<size_t>(f.width) * static_cast<size_t>(f.height) * 3);
        return slint::Image(buf);
      };
      WebcamFrameRgb local_f;
      if (props->support_call_.CopyLatestLocalFrame(local_f, view.local_cam_seq)) {
        stream->set_call_local_frame(rgb_to_img(local_f));
        stream->set_call_has_local_video(!local_f.rgb.empty());
      } else if (!props->support_call_.IsCamEnabled()) {
        stream->set_call_has_local_video(false);
      }
      WebcamFrameRgb remote_f;
      if (props->support_call_.CopyLatestRemoteFrame(remote_f, view.remote_cam_seq)) {
        stream->set_call_remote_frame(rgb_to_img(remote_f));
        stream->set_call_has_remote_video(!remote_f.rgb.empty());
      }
    } else {
      stream->set_call_has_local_video(false);
      stream->set_call_has_remote_video(false);
      stream->set_call_local_frame(slint::Image{});
      stream->set_call_remote_frame(slint::Image{});
      view.local_cam_seq = 0;
      view.remote_cam_seq = 0;
    }
  }
  if (!view.printer_queried &&
      props->connection_status_.load() == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    view.printer_queried = true;
    SendSessionControlJson(props, {{"type", "torobyte_query_printer"}});
  }
  if (ui_ && props->connection_status_.load() == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    const std::string peer9 = StripNineDigits(props->remote_id_);
    auto it_call = ui_->pending_auto_calls.find(peer9);
    if (it_call != ui_->pending_auto_calls.end()) {
      const bool with_video = it_call->second;
      ui_->pending_auto_calls.erase(it_call);
      {
        std::lock_guard lock(host_call_mutex_);
        host_call_status_text_.clear();
      }
      stream->set_chat_sidebar_open(true);
      StartControllerSupportCall(props, with_video);
    }
  }
  {
    std::lock_guard lock(props->remote_print_mutex_);
    stream->set_remote_print_status(UiText(props->remote_print_status_));
    stream->set_remote_printer_installed_known(props->remote_printer_installed_known_);
    stream->set_remote_printer_installed(props->remote_printer_installed_);
    stream->set_remote_printer_installing(props->remote_printer_installing_);
  }
  stream->set_remote_wallpaper_hidden(props->remote_wallpaper_hidden_.load());
  {
    const bool viewer_locked =
        (ui_ && ui_->account_session && ui_->account_session->user.role == "viewer");
    if (viewer_locked && (!props->view_only_ || props->control_mouse_)) {
      props->view_only_ = true;
      props->control_mouse_ = false;
      props->enable_mouse_control_ = false;
    }
    stream->set_viewer_role_locked(viewer_locked);
    stream->set_remote_input_blocked(props->remote_input_blocked_.load());
    if (props->recorder_) {
      if (props->connection_status_.load() ==
              MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
          !props->auto_record_attempted_ && config_center_ &&
          config_center_->IsAutoRecordSessions()) {
        props->auto_record_attempted_ = true;
        if (!props->recorder_->IsRecording()) {
          props->recorder_->Start(props->remote_id_, SessionDisplayName(props->remote_id_));
        }
      }
      const bool rec = props->recorder_->IsRecording();
      stream->set_recording_active(rec);
      if (rec) {
        const int64_t s = props->recorder_->ElapsedSeconds();
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld",
                      static_cast<long long>(s / 60),
                      static_cast<long long>(s % 60));
        stream->set_recording_duration_text(UiText(buf));
      } else {
        stream->set_recording_duration_text("");
      }
    }
    // Automatic Session Report Start when connected as authenticated technician
    if (ui_ && ui_->account_session &&
        props->connection_status_.load() ==
            MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      bool should_start = false;
      {
        std::lock_guard lock(props->report_mutex_);
        if (!props->report_started_) {
          props->report_started_ = true;
          props->report_started_at_ = std::chrono::steady_clock::now();
          should_start = true;
        }
      }
      if (should_start) {
        const auto [host, port] = ActiveAccountServer();
        const std::string tok = ui_->account_session->token;
        const std::string dev_id = StripNineDigits(props->remote_id_);
        const std::string dev_name = SessionDisplayName(props->remote_id_);
        std::string folder_name;
        for (const auto& f : ui_->account_folders) {
          for (const auto& d : f.devices) {
            if (StripNineDigits(d.device_id) == dev_id) {
              folder_name = f.name;
              break;
            }
          }
          if (!folder_name.empty()) break;
        }
        const bool vo = props->view_only_;
        std::weak_ptr<RemoteSession> weak_sess = props;
        std::thread([host, port, tok, dev_id, dev_name, folder_name, vo, weak_sess]() {
          const std::string uid = account::ReportSessionStart(
              host, port, tok, dev_id, dev_name, folder_name, vo);
          if (uid.empty()) return;
          if (auto s = weak_sess.lock()) {
            std::lock_guard lock(s->report_mutex_);
            s->report_session_uid_ = uid;
          }
        }).detach();
      }
    }
  }
  {
    std::lock_guard lock(props->chat_mutex_);
    stream->set_chat_unread_count(props->chat_unread_count_);
    if (!view.chat_model_bound) {
      view.chat_model_bound = true;
      stream->set_chat_messages(view.chat_model);
    }
    if (view.chat_revision != props->chat_revision_) {
      view.chat_revision = props->chat_revision_;
      const size_t prev_count = view.chat_model->row_count();
      const size_t next_count = props->chat_messages_.size();
      bool append_only = next_count >= prev_count && prev_count > 0;
      if (append_only) {
        const auto first_existing = view.chat_model->row_data(0);
        const auto last_existing = view.chat_model->row_data(prev_count - 1);
        if (!first_existing || !last_existing ||
            std::string(first_existing->text) != props->chat_messages_.front().text ||
            std::string(last_existing->text) != props->chat_messages_[prev_count - 1].text) {
          append_only = false;
        }
      }
      if (append_only) {
        for (size_t i = prev_count; i < next_count; ++i) {
          const auto& m = props->chat_messages_[i];
          view.chat_model->push_back(ui::ChatEntry{
              UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
        }
      } else {
        std::vector<ui::ChatEntry> entries;
        entries.reserve(next_count);
        for (const auto& m : props->chat_messages_) {
          entries.push_back(ui::ChatEntry{
              UiText(m.sender), UiText(m.text), UiText(m.timestamp), m.from_local});
        }
        view.chat_model->set_vector(std::move(entries));
      }
      stream->set_chat_scroll_seq(stream->get_chat_scroll_seq() + 1);
    }
  }
  const float current_sidebar_inset = stream->get_chat_sidebar_inset();
  if (view.last_chat_sidebar_inset >= 0.0f &&
      std::abs(current_sidebar_inset - view.last_chat_sidebar_inset) > 0.5f) {
    view.presenter.Invalidate();
    NotifyVideoFrameReady(*props);
  }
  view.last_chat_sidebar_inset = current_sidebar_inset;
#if _WIN32
  ConfigureWindowsStreamTaskbar(stream->window().win32_hwnd());
  ConfigureWindowsWindowIcons(stream->window().win32_hwnd());
#elif defined(__APPLE__)
  if (view.chrome_attempts > 0) {
    if (ConfigureStreamWindowLiveResize(stream->window().appkit_view(),
            [weak = slint::ComponentWeakHandle(stream), session = std::weak_ptr(props)](bool active) {
              if (auto handle = weak.lock()) {
                (*handle)->set_fullscreen_transitioning(active);
                if (!active) {
                  StreamView::ApplyMacWindowState(**handle);
                  if (auto props = session.lock()) props->frame_dirty_.store(true);
                }
                return (*handle)->get_native_video_enabled();
              }
              return false;
            }, [this, id = props->remote_id_] {
              auto* view = FindStreamView(id);
              return view && RequestWindowFullscreen(*view);
            })) {
      view.chrome_attempts = 0;
    } else {
      --view.chrome_attempts;
    }
  }
#endif
  const bool attached_now = view.presenter.EnsureAttached();
#if defined(__APPLE__)
  if (attached_now) stream->set_native_display_tabs(false);
#endif
  const MiniRtcConnectionStatus status = props->connection_status_.load();
  // Seamless auto-reconnect banner inside the open StreamWindow.
  const auto rc_it = ui_ ? ui_->auto_reconnects.find(props->remote_id_)
                         : std::unordered_map<std::string, SlintUi::AutoReconnectEntry>::iterator{};
  const bool is_reconnecting = (ui_ && rc_it != ui_->auto_reconnects.end());
  stream->set_reconnecting_active(is_reconnecting);
  if (is_reconnecting) {
    const bool eng = (localization_language_index_ == 1);
    const bool net_down = !signal_connected_.load();
    stream->set_reconnecting_title(UiText(
        net_down
            ? (eng ? "Internet connection lost..." : "Sin conexión a internet...")
            : (eng ? "Reconnecting to remote device..." : "Reconectando con el equipo remoto...")));
    const int attempt_num = std::max(1, rc_it->second.attempts_made);
    const int total_attempts = rc_it->second.attempts_made + rc_it->second.attempts_left;
    const std::string detail = net_down
        ? (eng ? "Waiting for internet connection to recover automatically..."
               : "Esperando a que vuelva la conexión a internet para reconectar automáticamente...")
        : (eng ? ("Waiting for Windows sign-in or network recovery... (attempt " +
                  std::to_string(attempt_num) + "/" + std::to_string(std::max(attempt_num, total_attempts)) + ")")
               : ("Esperando inicio de sesión de Windows o restablecimiento de red... (intento " +
                  std::to_string(attempt_num) + "/" + std::to_string(std::max(attempt_num, total_attempts)) + ")"));
    stream->set_reconnecting_detail(UiText(detail));
  }
  // Live session elapsed timer (MM:SS or HH:MM:SS) visible in the remote stream window.
  if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected || is_reconnecting) {
    const auto now_tp = std::chrono::steady_clock::now();
    if (view.session_connected_since == std::chrono::steady_clock::time_point{}) {
      view.session_connected_since = now_tp;
    }
    const int64_t total_sec = std::max<int64_t>(
        0, std::chrono::duration_cast<std::chrono::seconds>(
               now_tp - view.session_connected_since).count());
    const int64_t hrs = total_sec / 3600;
    const int64_t mins = (total_sec % 3600) / 60;
    const int64_t secs = total_sec % 60;
    char tbuf[32]{};
    if (hrs > 0) {
      std::snprintf(tbuf, sizeof(tbuf), "%02lld:%02lld:%02lld",
                    static_cast<long long>(hrs), static_cast<long long>(mins),
                    static_cast<long long>(secs));
    } else {
      std::snprintf(tbuf, sizeof(tbuf), "%02lld:%02lld",
                    static_cast<long long>(mins), static_cast<long long>(secs));
    }
    stream->set_session_duration_text(UiText(tbuf));
  } else {
    view.session_connected_since = {};
    view.win_auto_unlock_dispatched = false;
    stream->set_session_duration_text("");
  }
  if (props->lan_session_ != nullptr) {
    stream->set_is_lan_connection(true);
    stream->set_connection_route_kind(2);
  }
  if (ui_) {
    const account::DeviceInfo* matched_dev = nullptr;
    const std::string rid = props->remote_id_;
    const std::string peer9 = StripNineDigits(rid);
    const std::string lan_ip = rid.find(':') != std::string::npos ? rid.substr(0, rid.find(':')) : rid;
    for (const auto& f : ui_->account_folders) {
      for (const auto& d : f.devices) {
        if ((!peer9.empty() && peer9.size() == 9 && StripNineDigits(d.device_id) == peer9) ||
            (!d.ip_local.empty() && d.ip_local == lan_ip)) {
          matched_dev = &d;
          break;
        }
      }
      if (matched_dev) break;
    }
    stream->set_has_saved_win_creds(matched_dev && !matched_dev->win_password.empty());
    stream->set_saved_win_user(UiText(matched_dev ? matched_dev->win_username : ""));
    if (matched_dev && matched_dev->win_auto_unlock && !matched_dev->win_password.empty() &&
        !view.win_auto_unlock_dispatched &&
        status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      const auto ustate = GetRemoteUnlockState(*props);
      if (ustate == RemoteUnlockState::lock_screen ||
          ustate == RemoteUnlockState::credential_ui ||
          ustate == RemoteUnlockState::secure_desktop) {
        view.win_auto_unlock_dispatched = true;
        stream->invoke_submit_win_logon(UiText(matched_dev->win_username),
                                        UiText(matched_dev->win_password));
      }
    }
    if (stream->get_diag_menu_open()) {
      auto& m = ui_->main;
      stream->set_diag_device_id(m->get_ab_diag_device_id());
      stream->set_diag_device_name(m->get_ab_diag_device_name());
      stream->set_diag_tab_equipo_enabled(m->get_ab_diag_tab_equipo_enabled());
      stream->set_diag_tab_procesos_enabled(m->get_ab_diag_tab_procesos_enabled());
      stream->set_diag_tab_red_enabled(m->get_ab_diag_tab_red_enabled());
      stream->set_diag_visual_rows(ui_->ab_diag_visual_model);
      stream->set_diag_metrics_text(m->get_ab_diag_metrics_text());
      stream->set_diag_cpu_pct(m->get_ab_diag_cpu_pct());
      stream->set_diag_ram_pct(m->get_ab_diag_ram_pct());
      stream->set_diag_ram_detail(m->get_ab_diag_ram_detail());
      stream->set_diag_disk_pct(m->get_ab_diag_disk_pct());
      stream->set_diag_disk_detail(m->get_ab_diag_disk_detail());
      stream->set_diag_os_name(m->get_ab_diag_os_name());
      stream->set_diag_os_kind(m->get_ab_diag_os_kind());
      stream->set_diag_app_version(m->get_ab_diag_app_version());
      stream->set_diag_hostname(m->get_ab_diag_hostname());
      stream->set_diag_user_ip(m->get_ab_diag_user_ip());
      stream->set_diag_busy(m->get_ab_diag_busy());
      stream->set_diag_output(m->get_ab_diag_output());
      stream->set_diag_exec_title(m->get_ab_diag_exec_title());
      stream->set_diag_exec_status(m->get_ab_diag_exec_status());
      stream->set_diag_exec_progress(m->get_ab_diag_exec_progress());
      stream->set_diag_report_open(m->get_ab_diag_report_open());
      stream->set_diag_report_freed(m->get_ab_diag_report_freed());
      stream->set_diag_report_free_disk(m->get_ab_diag_report_free_disk());
      stream->set_diag_report_tasks(m->get_ab_diag_report_tasks());
      stream->set_diag_report_steps(m->get_ab_diag_report_steps());
      stream->set_diag_report_startup(m->get_ab_diag_report_startup());
      stream->set_diag_scripts(m->get_ab_diag_scripts());
      stream->set_diag_activities(m->get_ab_diag_activities());
    }
  }
  // Logged-in technicians ALWAYS get unlimited remote sessions (even if the remote peer is unlinked).
  // Unauthenticated guests are limited to the server-configured duration (default 60s; 0 = unlimited).
  if (ui_ && ui_->account_session.has_value()) {
    view.authenticated_technician = true;
  }
  const int guest_limit_sec = ui_ ? ui_->guest_session_limit_seconds : 60;
  if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
      ui_ && !view.authenticated_technician && guest_limit_sec > 0) {
    const auto now_tp = std::chrono::steady_clock::now();
    if (view.guest_connected_since == std::chrono::steady_clock::time_point{}) {
      view.guest_connected_since = now_tp;
    }
    const int elapsed = static_cast<int>(
        std::chrono::duration_cast<std::chrono::seconds>(now_tp - view.guest_connected_since).count());
    const int remaining = std::max(0, guest_limit_sec - elapsed);
    stream->set_guest_limit_seconds_left(remaining);
    char gbuf[24]{};
    std::snprintf(gbuf, sizeof(gbuf), "%02d:%02d", remaining / 60, remaining % 60);
    stream->set_guest_limit_time_text(UiText(gbuf));
    if (remaining <= 0 && !view.guest_limit_triggered) {
      view.guest_limit_triggered = true;
      const std::string rid = props->remote_id_;
      const std::string dur_es = (guest_limit_sec % 60 == 0)
          ? (guest_limit_sec == 60 ? "1 minuto" : (std::to_string(guest_limit_sec / 60) + " minutos"))
          : (std::to_string(guest_limit_sec) + " segundos");
      const std::string dur_en = (guest_limit_sec % 60 == 0)
          ? (guest_limit_sec == 60 ? "1 minute" : (std::to_string(guest_limit_sec / 60) + " minutes"))
          : (std::to_string(guest_limit_sec) + " seconds");
      ui_->main->set_guest_limit_notice(UiText(
          localization_language_index_ == 1
              ? ("Sessions without a technician account are limited to " + dur_en +
                 ". Sign in to Devices for unlimited remote sessions.")
              : ("Las sesiones sin cuenta de técnico tienen una duración máxima de " + dur_es +
                 ". Inicia sesión en Equipos para sesiones ilimitadas.")));
      slint::invoke_from_event_loop([this, rid] {
        if (FindRemoteSession(rid)) DisconnectSession(rid);
      });
    }
  } else {
    view.guest_connected_since = {};
    view.guest_limit_triggered = false;
    stream->set_guest_limit_seconds_left(-1);
    stream->set_guest_limit_time_text("");
  }
  SyncDisplayWindows(view);
  SyncStreamDisplayTabs(view, status == MiniRtcConnectionConnected);
  if (view.position_attempts > 0 && NativeWindowReady(stream->window())) {
    if (PositionWindowAtCenter(stream->window(), ui_->main->window(),
            view.normal_size.width, view.normal_size.height))
      --view.position_attempts;
    else
      view.position_attempts = 0;
    if (view.position_attempts == 0) {
      stream->show();
    }
  }
  const bool visible = view.Visible();
  const bool became_visible = visible && !view.was_visible;
  if (became_visible) view.presenter.Invalidate();
  if (attached_now || became_visible) {
    NotifyVideoFrameReady(*props);
  }
  view.was_visible = visible;
  bool remote_update_available = false;
  bool wayland_share_ended = false;
  HostPlatform remote_platform = HostPlatform::Unknown;
  if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    std::lock_guard lock(props->remote_version_mutex_);
    remote_platform = props->remote_platform_;
    wayland_share_ended = props->wayland_share_ended_;
    // Wait for host_info: a version still in transit is not a legacy peer.
    if (props->remote_host_info_received_ && !props->remote_update_dismissed_) {
      remote_update_available = props->remote_app_version_.empty() ||
          (update_checker_->latest() &&
           AvailableAppUpdate(props->remote_app_version_,
                              *update_checker_->latest()).has_value());
    }
  }
  stream->set_remote_update_visible(remote_update_available);
#ifndef __OHOS__
  const bool game_mouse_available = visible && props->relative_mouse_supported_ &&
      props->control_mouse_ && !props->view_only_ &&
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
  stream->set_game_mouse_available(game_mouse_available);
  if (stream->get_game_mode_enabled()) {
    if (game_mouse_available && focus_on_stream_window_ && ui_->input_display < 0 &&
        controlled_remote_id_ == props->remote_id_ && !stream->get_local_input_active())
      FlushGameMouseMotion(view);
    else
      EndGameMouse(view);
  }
  if (view.sensitivity_capture == StreamView::SensitivityCapture::Active) {
    if (visible && focus_on_stream_window_ && ui_->input_display < 0 && controlled_remote_id_ == props->remote_id_ &&
        ui_->gallery_control_id.empty() && props->control_mouse_ && !props->view_only_ &&
        status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !stream->get_local_input_active() && !stream->get_fullscreen_transitioning()) {
      FlushSensitivityCapture(view);
    } else {
      EndSensitivityCapture(view);
    }
  }
#endif
  stream->set_swap_macos_ctrl_cmd_visible(
      MacosModifierSwap::AppliesTo(remote_platform));
  // Do not show the intrusive remote Windows service warning banner on normal connections.
  stream->set_service_warning("");
  const auto codecs = props->net_traffic_stats_.LoadVideoCodecs();
  const bool hevc_timeout = status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
      !codecs.hevc_timeout_stream.empty() &&
      codecs.hevc_timeout_stream == MakeDisplayStreamId(props->selected_display_);
  stream->set_video_warning(UiText(wayland_share_ended
      ? localization::wayland_share_ended[localization_language_index_]
      : hevc_timeout ? localization::remote_hevc_timeout[localization_language_index_]
                     : std::string{}));
  const bool waiting_for_frame =
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
      !hevc_timeout && !wayland_share_ended && !stream->get_has_frame();
  // Once the peer is connected, the frame-waiting hint replaces the
  // connection status. Keeping these states mutually exclusive also avoids a
  // transient overlap when both properties are synchronized in one tick.
  stream->set_status_text(UiText(
          status == MiniRtcConnectionStatus::MiniRtcConnectionConnected
              ? std::string{}
              : ConnectionStatusText(status, localization_language_index_)));
  stream->set_receiving_text(UiText(
          waiting_for_frame
              ? localization::receiving_screen[localization_language_index_]
              : std::string{}));
  stream->set_mouse_control_enabled(props->control_mouse_);
  stream->set_view_only(props->view_only_);
  bool need_auto_privacy_sync = false;
  bool need_auto_privacy_enable = false;
  {
    std::lock_guard lock(props->privacy_status_mutex_);
    const auto& status = props->privacy_status_;
    const uint64_t now = SDL_GetTicks();
    const auto controls = GetPrivacyControlState(
        status, props->privacy_status_received_, props->privacy_command_pending_,
        now - props->privacy_status_tick_, now - props->privacy_command_tick_);
    const bool connected =
        props->connection_status_.load() == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
    if (connected && !props->view_only_ && props->privacy_status_received_ &&
        !props->privacy_auto_synced_) {
      props->privacy_auto_synced_ = true;
      need_auto_privacy_sync = true;
      if (config_center_ && config_center_->IsEnablePrivacyScreen() &&
          status.supported && !controls.active && controls.can_toggle) {
        need_auto_privacy_enable = true;
      }
    }
    stream->set_privacy_unlock_visible(connected && props->privacy_unlock_notice_);
    stream->set_privacy_can_lock(connected && !props->view_only_ && props->privacy_desktop_available_ &&
        props->privacy_status_received_ && status.supported &&
        now - props->privacy_status_tick_ <= 5000 &&
        (!props->privacy_command_pending_ || now - props->privacy_command_tick_ >= 15000));
    stream->set_privacy_active(controls.active);
    stream->set_privacy_off(connected && controls.off);
    stream->set_privacy_unsupported(controls.unsupported);
    stream->set_privacy_visible(props->privacy_desktop_available_);
    stream->set_privacy_can_toggle(
        props->privacy_desktop_available_ && props->control_mouse_ &&
        connected && controls.can_toggle);
    const int language = localization_language_index_;
    std::string text = !connected || !props->privacy_status_received_
        ? localization::privacy_screen[language]
        : controls.unsupported ? localization::privacy_unsupported[language]
        : controls.enabled ? localization::privacy_on[language]
        : controls.off ? localization::privacy_off[language]
        : localization::privacy_screen[language];
    stream->set_privacy_status_text(UiText(text));
    if (config_center_) {
      stream->set_privacy_show_text(config_center_->IsPrivacyShowText());
      stream->set_privacy_show_image(config_center_->IsPrivacyShowImage());
      stream->set_privacy_show_timer(config_center_->IsPrivacyShowTimer());
      stream->set_privacy_show_technician(config_center_->IsPrivacyShowTechnician());
      stream->set_privacy_theme_index(config_center_->GetPrivacyTheme());
      stream->set_privacy_image_opacity(config_center_->GetPrivacyImageOpacity());
      stream->set_privacy_local_unlock(config_center_->IsPrivacyLocalUnlockAllowed());
      stream->set_privacy_black_mode(
          config_center_->GetPrivacyScreenMode() == PrivacyScreenMode::black);
      const std::string pimg = config_center_->GetPrivacyCustomImage();
      stream->set_privacy_custom_image_name(
          pimg.empty() ? slint::SharedString{}
                       : UiText(std::filesystem::path(pimg).filename().string()));
    }
  }
  if (need_auto_privacy_sync && config_center_) {
    const auto pmode = config_center_->GetPrivacyScreenMode();
    std::string tech_name;
    if (ui_ && ui_->account_session) {
      const auto& u = ui_->account_session->user;
      tech_name = u.display_name.empty() ? u.username : u.display_name;
    }
    if (tech_name.empty()) {
      const char* env_u = std::getenv("USER");
      if (!env_u || !*env_u) env_u = std::getenv("USERNAME");
      if (env_u && *env_u) tech_name = env_u;
    }
    SendSessionControlJson(props, {
        {"type", "torobyte_privacy_config"},
        {"show_text", config_center_->IsPrivacyShowText()},
        {"show_image", config_center_->IsPrivacyShowImage()},
        {"show_timer", config_center_->IsPrivacyShowTimer()},
        {"theme", config_center_->GetPrivacyTheme()},
        {"show_technician", config_center_->IsPrivacyShowTechnician()},
        {"technician_name", tech_name},
        {"image_opacity", config_center_->GetPrivacyImageOpacity()},
        {"allow_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
        {"custom_text", config_center_->GetPrivacyCustomText()},
        {"black_screen", pmode == PrivacyScreenMode::black},
        {"display_off", pmode == PrivacyScreenMode::display_off},
    });
    if (need_auto_privacy_enable) {
      stream->invoke_toggle_privacy();
    }
    // Auto-apply server-managed Video Quality & Fluidity Policy to the remote host!
    {
      int svq = 2, svfps = 30, svdeg = 1;
      {
        std::lock_guard lock(host_wallpaper_mutex_);
        svq = server_video_quality_;
        svfps = server_video_fps_;
        svdeg = server_video_degradation_;
      }
      RemoteAction vact{};
      vact.type = ControlType::video_settings;
      vact.vs = {svq, svfps, svdeg};
      if (ValidVideoSettings(vact.vs) &&
          (vact.vs.frame_rate <= 60 || props->high_frame_rate_supported_)) {
        std::lock_guard lock(props->video_settings_mutex_);
        if (props->video_settings_supported_) {
          vact.vs.request_id = props->video_settings_.request_id + 1;
          const auto msg = vact.to_json();
          if (MiniRtcSendReliableDataFrame(props->peer_, msg.data(), msg.size(),
                                           props->control_data_label_.c_str()) == 0) {
            props->video_settings_ = vact.vs;
            props->video_settings_pending_ = true;
            props->video_settings_failed_ = false;
            props->video_settings_request_tick_ = SDL_GetTicks();
          }
        }
      }
    }
    // Auto-apply synced desktop wallpaper mode on connect (0=normal, 1=black, 2=custom support image)
    int wp_mode = config_center_->IsHideWallpaperOnConnect() ? 1 : 0;
    std::string wp_name;
    std::string wp_b64;
    {
      std::lock_guard lock(host_wallpaper_mutex_);
      if (synced_wallpaper_mode_ > 0) wp_mode = synced_wallpaper_mode_;
      wp_name = synced_wallpaper_name_;
      wp_b64 = synced_wallpaper_b64_;
    }
    if (wp_mode == 2 && !wp_b64.empty()) {
      constexpr size_t kChunk = 32768;
      const int total = static_cast<int>((wp_b64.size() + kChunk - 1) / kChunk);
      for (int idx = 0; idx < total; ++idx) {
        const size_t off = static_cast<size_t>(idx) * kChunk;
        const size_t len = std::min(kChunk, wp_b64.size() - off);
        SendSessionControlJson(props, {
            {"type", "torobyte_wallpaper_image_chunk"},
            {"name", wp_name.empty() ? "support_wallpaper.jpg" : wp_name},
            {"idx", idx},
            {"total", total},
            {"data", wp_b64.substr(off, len)},
        });
      }
      SendSessionControlJson(props, {
          {"type", "torobyte_wallpaper"},
          {"hidden", true},
          {"mode", 2},
      });
    } else if (wp_mode == 1) {
      SendSessionControlJson(props, {
          {"type", "torobyte_wallpaper"},
          {"hidden", true},
          {"mode", 1},
      });
    }
  }
  std::optional<VideoPoint> game_cursor;
  if (stream->get_game_mouse_active()) {
    std::lock_guard lock(props->remote_cursor_state_mutex_);
    const bool remote_cursor_active =
        status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && props->control_mouse_ &&
        props->remote_cursor_state_received_;
    if (remote_cursor_active) {
      const auto& cursor = props->remote_cursor_state_;
      if (cursor.position_valid &&
          cursor.display_id == props->selected_display_ && cursor.visible &&
          (cursor.render_mode == CursorRenderMode::separate ||
           cursor.render_mode == CursorRenderMode::legacy) &&
          cursor.shape != RemoteCursorShape::none) {
        game_cursor = VideoPoint{cursor.x + cursor.visual_offset_x, cursor.y + cursor.visual_offset_y};
      }
    }
  }
  float game_cursor_x = -1;
  if (game_cursor) {
    std::lock_guard lock(props->video_frame_mutex_);
    if (props->video_width_ > 0 && props->video_height_ > 0) {
      const float width = stream->get_video_area_width(), height = stream->get_video_area_height();
      const float scale = std::min(width / props->video_width_, height / props->video_height_);
      game_cursor_x = width * 0.5f + (game_cursor->x - 0.5f) * props->video_width_ * scale;
      stream->set_game_cursor_y(height * 0.5f + (game_cursor->y - 0.5f) * props->video_height_ * scale);
    }
  }
  stream->set_game_cursor_x(game_cursor_x);
  stream->set_audio_enabled(props->audio_capture_button_pressed_);
  using MicUi = RemoteSession::MicrophoneUi;
  const auto mic = props->microphone_ui_;
#ifndef __OHOS__
  stream->set_microphone_visible(status == MiniRtcConnectionConnected && props->microphone_supported_);
#endif
  stream->set_microphone_active(mic == MicUi::sending);
  stream->set_microphone_pending(mic == MicUi::waiting);
  stream->set_microphone_error(mic == MicUi::busy || mic == MicUi::remote_error ||
                               mic == MicUi::local_error || mic == MicUi::connection_error);
  const int mic_language = localization_language_index_;
  const bool windows_host = remote_platform == HostPlatform::Windows;
  const auto mic_tooltip = [&] {
    switch (mic) {
      case MicUi::sending: return localization::microphone_disable[mic_language];
      case MicUi::waiting: return localization::microphone_pending[mic_language];
      case MicUi::busy: return localization::microphone_busy[mic_language];
      case MicUi::remote_error:
        if (windows_host) return localization::microphone_windows_remote_error[mic_language];
        return remote_platform == HostPlatform::MacOS
            ? localization::microphone_mac_remote_error[mic_language]
            : localization::microphone_remote_error[mic_language];
      case MicUi::local_error: return localization::microphone_local_error[mic_language];
      case MicUi::connection_error: return localization::microphone_connection_error[mic_language];
      default: return windows_host ? localization::microphone_windows_enable[mic_language]
                                   : localization::microphone_enable[mic_language];
    }
  };
  stream->set_microphone_tooltip(UiText(mic_tooltip()));
  stream->set_microphone_setup_needed(windows_host && mic == MicUi::remote_error &&
                                     stream->get_microphone_visible() && !props->view_only_);
  {
    std::lock_guard lock(props->video_settings_mutex_);
    // Preview subscriptions share the requested settings. Reverting on a
    // delayed reply would send the previous frame rate back to the host.
    const bool waiting_for_reply = props->video_settings_pending_ &&
        SDL_GetTicks() - props->video_settings_request_tick_ > 5000;
    stream->set_video_settings_enabled(status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                                     props->video_settings_supported_);
    stream->set_video_settings_feedback(UiText(
        props->video_settings_failed_
            ? localization::video_settings_failed[localization_language_index_]
            : waiting_for_reply
                ? localization::video_settings_pending[localization_language_index_]
                : ""));
    view.confirmed_frame_rate = props->confirmed_frame_rate_.Get();
    stream->set_video_quality_index(props->video_settings_.quality);
    stream->set_high_frame_rate_supported(props->high_frame_rate_supported_);
    stream->set_frame_rate_index(int(std::find(kVideoFrameRates.begin(), kVideoFrameRates.end(),
        props->video_settings_.frame_rate) - kVideoFrameRates.begin()));
    stream->set_adaptation_policy_index(props->video_settings_.preference);
  }
  view.ObserveWindowState();
  stream->set_stats_visible(props->net_traffic_stats_button_pressed_);

  {
    std::lock_guard lock(props->display_resolution_mutex_);
    auto& state = props->display_resolution_;
    state.Expire(SDL_GetTicks());
    view.resolution_choices = {};
    int selected = -1;
    std::vector<slint::SharedString> resolutions;
    for (const auto& display : state.displays) {
      if (display.display_id != props->selected_display_) continue;
      view.resolution_choices = display;
      for (const auto& mode : display.modes) {
        if (mode == display.current) selected = int(resolutions.size());
        resolutions.emplace_back(UiText(FormatResolution(mode.width, mode.height)));
      }
      break;
    }
    const bool visible = status == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                         !resolutions.empty();
    ui::UpdateModelRows(*view.resolution_model, std::move(resolutions));
    stream->set_remote_resolution_visible(visible);
    stream->set_remote_resolution_enabled(visible && !props->view_only_ && !state.pending);
    stream->set_remote_resolution_index(selected);
    stream->set_remote_resolution_feedback(UiText(
        state.failed ? localization::video_settings_failed[localization_language_index_] : ""));
  }

  SyncStreamCursor(view);

  const auto net = props->net_traffic_stats_.Load();
  stream->set_stats_encoder(UiText(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && !codecs.remote_encoder.empty()
          ? codecs.remote_encoder : "—"));
  stream->set_stats_decoder(UiText(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && !codecs.local_decoder.empty()
          ? codecs.local_decoder : "—"));
  stream->set_stats_encryption_enabled(
      status == MiniRtcConnectionStatus::MiniRtcConnectionConnected && net.srtp_active);
  std::vector<ui::NetworkStatsRow> stats_rows;
  stats_rows.reserve(4);
  const auto append_stats_row = [&](const std::string& label,
                                    const auto& inbound, const auto& outbound) {
    ui::NetworkStatsRow row;
    row.label = UiText(label);
    row.inbound = UiText(FormatBitrate(inbound.bitrate));
    row.outbound = UiText(FormatBitrate(outbound.bitrate));
    row.loss_rate = UiText(FormatLossRate(inbound.loss_rate));
    stats_rows.push_back(std::move(row));
  };
  append_stats_row(localization::video[localization_language_index_],
                   net.video_inbound_stats, net.video_outbound_stats);
  append_stats_row(localization::audio[localization_language_index_],
                   net.audio_inbound_stats, net.audio_outbound_stats);
  append_stats_row(localization::data[localization_language_index_],
                   net.data_inbound_stats, net.data_outbound_stats);
  append_stats_row(localization::total[localization_language_index_],
                   net.total_inbound_stats, net.total_outbound_stats);
  ui::UpdateModelRows(*view.stats_model, std::move(stats_rows));
  {
    std::lock_guard lock(props->video_frame_mutex_);
    stream->set_stats_resolution(UiText(FormatResolution(props->video_width_, props->video_height_)));
  }
  const auto mode = props->traversal_mode_.load();
  const bool direct = mode == MiniRtcTraversalP2P &&
                      status == MiniRtcConnectionConnected;
  auto is_private_lan_ep = [](const std::string& ep) -> bool {
    if (ep.empty()) return false;
    std::string host = ep;
    if (host.front() == '[') {
      const auto rb = host.find(']');
      if (rb != std::string::npos) host = host.substr(1, rb - 1);
    } else if (const auto col = host.rfind(':'); col != std::string::npos && host.find(':') == col) {
      host = host.substr(0, col);
    }
    if (host.rfind("192.168.", 0) == 0 || host.rfind("10.", 0) == 0 ||
        host.rfind("169.254.", 0) == 0 || host.rfind("fe80:", 0) == 0 ||
        host.rfind("fc", 0) == 0 || host.rfind("fd", 0) == 0) {
      return true;
    }
    if (host.rfind("172.", 0) == 0) {
      const auto dot2 = host.find('.', 4);
      if (dot2 != std::string::npos) {
        try {
          const int second = std::stoi(host.substr(4, dot2 - 4));
          if (second >= 16 && second <= 31) return true;
        } catch (...) {}
      }
    }
    return false;
  };
  int route_kind = 0;
  if (props->lan_session_ != nullptr) {
    route_kind = 2;
  } else if (direct) {
    route_kind = is_private_lan_ep(net.remote_endpoint) ? 2 : 1;
  }
  stream->set_connection_route_kind(route_kind);
  stream->set_is_lan_connection(route_kind == 2);
  stream->set_stats_connection_mode(UiText(mode == MiniRtcTraversalP2P
      ? localization::connection_mode_direct[localization_language_index_]
      : mode == MiniRtcTraversalRelay
          ? localization::connection_mode_relay[localization_language_index_] : "—"));
  stream->set_stats_local_endpoint(UiText(direct ? net.local_endpoint : ""));
  std::string remote_endpoint = direct ? net.remote_endpoint : "";
  const auto& session = props->lan_session_;
  if (!remote_endpoint.empty() && session &&
      lan::IsDnsName(session->target.address))
    remote_endpoint =
        lan::FormatEndpoint(session->target.address, session->target.port) +
        " → " + remote_endpoint;
  stream->set_stats_remote_endpoint(UiText(remote_endpoint));

  stream->set_stats_fps(UiText(std::to_string(props->fps_)));
  if (props->net_traffic_stats_button_pressed_) {
    const auto decoded = props->received_video_stats_.Get();
    stream->set_stats_decode_fps(UiText(decoded.fps ? std::to_string(*decoded.fps) : "—"));
    stream->set_stats_target_fps(UiText(view.confirmed_frame_rate ? std::to_string(*view.confirmed_frame_rate) : "—"));
  }
  const auto now = std::chrono::steady_clock::now();
  const bool show_latency = props->net_traffic_stats_button_pressed_ &&
                            status == MiniRtcConnectionConnected;
  const bool refresh_latency = show_latency &&
      (props->last_latency_refresh_ == std::chrono::steady_clock::time_point{} ||
       now - props->last_latency_refresh_ >= 1s);
  if (!show_latency) {
    props->last_latency_refresh_ = {};
    props->video_latency_snapshot_.reset();
  } else if (refresh_latency) {
    props->last_latency_refresh_ = now;
    props->video_latency_snapshot_ = props->video_latency_->Get(now);
  }
  const auto& latency = props->video_latency_snapshot_;
  stream->set_stats_video_latency(UiText(
          latency ? std::to_string(
                        static_cast<int>(std::lround(latency->average_ms))) +
                        " ms"
                  : "—"));
  const auto display_rtt = props->net_traffic_stats_.SmoothedRttMs(now);
  std::string connection_latency = "—";
  if (show_latency && display_rtt) {
    connection_latency =
        *display_rtt < 1
            ? "<1 ms"
            : std::to_string(static_cast<int>(std::lround(*display_rtt))) + " ms";
  }
  stream->set_stats_connection_latency(UiText(connection_latency));
  if (refresh_latency) {
    LOG_DEBUG("Latency stats: remote={} video_ms={} video_samples={} video_endpoint={} "
              "rtt_raw_ms={} rtt_display_ms={}",
              props->remote_id_, latency ? latency->average_ms : -1,
              latency ? latency->samples : 0,
              !latency ? "unavailable" : latency->estimated ? "estimated" : "presented",
              net.rtt_ms,
              display_rtt.value_or(-1));
  }
}

void GuiApplication::SyncSessionVideoStats() {
  const auto now = VideoLatencyFrame::Clock::now();
  const bool log = last_video_frame_gap_log_time_ ==
                       VideoLatencyFrame::Clock::time_point{} ||
      now - last_video_frame_gap_log_time_ >= std::chrono::seconds(5);
  if (log) last_video_frame_gap_log_time_ = now;
  std::shared_lock lock(remote_sessions_mutex_);
  for (const auto& [id, props] : remote_sessions_) {
    if (!props) continue;
    const bool connected = props->connection_status_ == MiniRtcConnectionConnected;
    props->UpdatePresentationFps(connected, now);
    const bool paused = props->preview_subscription_supported_ &&
                        props->preview_requested_.fps == 0;
    const auto* view = FindStreamView(id);
    const bool active = connected && view && view->Visible() && !props->closing_ && !paused;
    LogVideoFrameDiagnostics(id,
        props->video_latency_->SetFrameGapTrackingEnabled(
            active, props->selected_display_, now));
    if (active && log) {
      LogVideoFrameDiagnostics(id, props->video_latency_->TakeDiagnostics(now));
    }
  }
}

void GuiApplication::SyncStreamVideoFrame(
    StreamView& view, std::optional<double> timer_lateness_ms) {
  const auto& props = view.session;
  props->video_latency_->RecordRenderTick(timer_lateness_ms);

  SlintVideoPresenter::Frame frame;
  {
    std::lock_guard lock(props->video_frame_mutex_);
    frame.nv12 = props->front_frame_;
    frame.width = props->video_width_;
    frame.height = props->video_height_;
    frame.sequence = props->video_frame_sequence_;
    frame.timing = props->video_frame_timing_;
  }

  const auto result = view.presenter.Present(frame);
  if (result.width > 0 && result.height > 0) {
    view.window
        ->set_stats_resolution(UiText(FormatResolution(result.width, result.height)));
  }
  props->frame_count_ += result.new_frames;
}

void GuiApplication::PresentPendingVideoFrame(std::optional<double> timer_lateness_ms) {
  for (auto& [_, view] : ui_->streams) {
    if (view.Visible() && (view.session->frame_dirty_.exchange(false) || view.presenter.NeedsRedraw()))
      SyncStreamVideoFrame(view, timer_lateness_ms);
  }
}

void GuiApplication::RequestVideoPresent() {
  if (!video_present_enabled_.load(std::memory_order_relaxed)) return;
  // A decoder thread can produce frames faster than the UI drains wakeups, and
  // the post itself allocates on the event queue. Coalesce to one in-flight
  // task; the newest frame is picked up when it runs because presentation reads
  // the session's latest frame, not a queued copy.
  if (video_present_queued_.exchange(true, std::memory_order_acq_rel)) return;
  const auto queued_at = std::chrono::steady_clock::now();
  // Safe to capture this: the task only runs while the event loop is running,
  // and Cleanup() (which resets ui_) runs after run_event_loop() returns.
  slint::invoke_from_event_loop([this, queued_at] {
    video_present_queued_.store(false, std::memory_order_release);
    if (exit_ || !ui_) return;
    const double queued_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - queued_at).count();
    for (auto& [_, view] : ui_->streams) {
      if (view.Visible() && view.session->frame_dirty_)
        view.session->video_latency_->RecordFrameWake(queued_ms);
    }
    PresentPendingVideoFrame();
  });
}

void GuiApplication::UpdateVideoFrameScheduler() {
#if defined(__APPLE__)
  if (ui_->video_scheduler.IsRunning()) {
    bool visible = false, pending = false;
    for (auto& [_, view] : ui_->streams) {
      if (!view.Visible()) continue;
      visible = true;
      pending |= view.session->frame_dirty_ || view.presenter.NeedsRedraw();
    }
    ui_->video_scheduler.SetEnabled(visible);
    if (pending) ui_->video_scheduler.Request();
    return;
  }
#endif
  const bool visible = std::any_of(ui_->streams.begin(), ui_->streams.end(),
      [](const auto& entry) { return entry.second.Visible(); });
  video_present_enabled_.store(visible, std::memory_order_relaxed);
  if (!visible) {
    if (ui_->video_timer.running()) ui_->video_timer.stop();
    next_video_frame_time_ = {};
  } else if (!ui_->video_timer.running()) {
    ScheduleNextVideoFrame();
  }
}

void GuiApplication::ScheduleNextVideoFrame() {
  // Frame arrival can already wake the UI immediately. This timer picks up
  // pending work between wakeups and is shared by all visible stream windows.
  // Use the fastest confirmed target; legacy peers start at the previous 60 Hz.
  int refresh_rate = 0;
  for (const auto& [_, view] : ui_->streams) {
    if (view.Visible())
      refresh_rate = std::max(refresh_rate, view.confirmed_frame_rate.value_or(60));
  }
  if (refresh_rate == 0) refresh_rate = 60;  // All streams are paused or hidden.
  const auto frame_interval = std::chrono::nanoseconds(1'000'000'000 / refresh_rate);
  const auto now = std::chrono::steady_clock::now();
  if (next_video_frame_time_ == std::chrono::steady_clock::time_point{}) {
    next_video_frame_time_ = now;
  }

  if (now >= next_video_frame_time_) {
    const double lateness_ms = std::chrono::duration<double, std::milli>(
        now - next_video_frame_time_).count();
    for (auto& [_, view] : ui_->streams) {
      if (!view.Visible()) continue;
      view.session->video_latency_->RecordSchedulerTick(
          lateness_ms, (now - next_video_frame_time_) / frame_interval);
    }
    // Measure a long stall before resynchronizing, without replaying missed
    // frames. Otherwise the most important scheduler delays appear as zero.
    if (now - next_video_frame_time_ > 250ms) next_video_frame_time_ = now;
    PresentPendingVideoFrame(lateness_ms);
    do {
      next_video_frame_time_ += frame_interval;
    } while (next_video_frame_time_ <= now);
  }

  const auto after_render = std::chrono::steady_clock::now();
  const auto remaining = std::max(next_video_frame_time_ - after_render,
                                  std::chrono::steady_clock::duration::zero());
  const auto delay_ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count();
  const auto delay_ms = std::max<int64_t>(1, (delay_ns + 999'999) / 1'000'000);
  ui_->video_timer.start(slint::TimerMode::SingleShot,
                         std::chrono::milliseconds(delay_ms),
                         [this] { ScheduleNextVideoFrame(); });
}

void GuiApplication::BindTrustedDeviceCallbacks(bool gallery_window) {
  const auto main = ui_->Window(gallery_window);
  main->on_trust_action([this, main](
      slint::SharedString action, slint::SharedString id, slint::SharedString key) {
    const auto message = [this](const char* text) {
      return UiText(localization::Literal(text, localization_language_index_));
    };
    const bool copying = action == "copy";
    const auto set_error = [&](const char* text) {
      if (copying) main->set_trust_copy_error(message(text));
      else main->set_trusted_devices_error(message(text));
    };
    if (copying || action == "open" || action == "close") {
      main->set_trust_copy_error("");
      main->set_trust_copy_notice("");
    }
    if (!copying) {
      main->set_trusted_devices_error("");
      main->set_trusted_devices_notice("");
    }
    if (action == "open" || action == "close") {
      main->set_trust_pairing_input("");
      SyncTrustedDevices();
      return;
    }
    if (!trusted_devices_) {
      set_error("无法读取设备身份或可信列表，请修复后再启用。");
      return;
    }
    if (action == "edit") return;
    try {
      if (copying) {
        const auto text = trusted_devices_->PairingInfo(client_id_, GetHostName());
        if (SDL_SetClipboardText(text.c_str()))
          main->set_trust_copy_notice(message("配对信息已复制。"));
        else set_error("无法访问剪贴板，请重试。");
      } else if (action == "import") {
        const auto input = std::string(main->get_trust_pairing_input());
        if (input.empty()) return;
        const auto device = TrustedDevices::ParsePairingInfo(input);
        if (!device) {
          set_error("配对信息无效，请从控制端重新复制。");
          return;
        }
        // The Add action approves the current input. Import only updates the
        // list; a live connection must still complete its own authentication.
        const bool existing = trusted_devices_->Contains(device->public_key);
        if (existing ? PublishSharedIdentity() : AddTrustedDevice(*device)) {
          main->set_trusted_devices_notice(message(existing
              ? "已在可信列表中" : "已加入可信设备。"));
          main->set_trust_pairing_input("");
        } else set_error("无法更新可信设备，请检查列表容量和存储权限后重试。");
      } else if ((action == "add" && !TrustController(std::string(id), std::string(key))) ||
                 (action == "remove" && !RemoveTrustedDevice(std::string(key)))) {
        set_error("无法更新可信设备，请检查列表容量和存储权限后重试。");
      }
    } catch (const std::exception&) {
      set_error(copying ? "无法复制配对信息，请重试。"
                        : "无法更新可信设备，请检查列表容量和存储权限后重试。");
    }
    SyncTrustedDevices();
  });
}

void GuiApplication::SyncTrustedDevices() {
  if (!ui_->main->get_trusted_devices_open() && !ui_->wall->get_trusted_devices_open()) return;
  std::vector<ui::TrustedDeviceEntry> saved, candidates;
  if (trusted_devices_) {
    for (const auto& device : trusted_devices_->List()) saved.push_back(TrustRow(device));
    for (const auto& id : ConnectedControllers())
      if (const auto device = VerifiedController(id);
          device && !trusted_devices_->Contains(device->public_key))
        candidates.push_back(TrustRow(*device, id));
  }
  std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
    return std::string(a.remote_id) < std::string(b.remote_id);
  });
  std::string signature = trusted_devices_ ? "ready" : "unavailable";
  for (const auto* rows : {&saved, &candidates}) {
    signature += "|";
    for (const auto& device : *rows)
      signature += std::string(device.remote_id) + '\0' + std::string(device.public_key) + '\0' +
          std::string(device.display_name) + '\0' + std::string(device.device_id) + '\0';
  }
  if (signature != ui_->trusted_device_signature) {
    // Tick runs frequently. Hash keys and update Slint only when the rows change.
    for (auto* rows : {&saved, &candidates})
      for (auto& device : *rows)
        device.fingerprint = TrustFingerprint(TrustedDevices::Fingerprint(std::string(device.public_key)));
    ui_->trusted_device_model->set_vector(std::move(saved));
    ui_->trust_candidate_model->set_vector(std::move(candidates));
    ui_->trusted_device_signature = std::move(signature);
    const auto fingerprint = TrustFingerprint(trusted_devices_ ? trusted_devices_->Fingerprint() : "");
    for (auto& window : {ui_->main, ui_->wall}) {
      window->set_trusted_devices(ui_->trusted_device_model);
      window->set_trust_candidates(ui_->trust_candidate_model);
      window->set_device_fingerprint(fingerprint);
    }
  }
  if (!trusted_devices_) {
    for (auto& window : {ui_->main, ui_->wall})
      window->set_trusted_devices_error(UiText(localization::Literal(
          "无法读取设备身份或可信列表，请修复后再启用。", localization_language_index_)));
  }
}

void GuiApplication::SyncIncomingControllers() {
  if (!incoming_controllers_changed_.exchange(false)) return;
  std::vector<ui::ControllerEntry> controllers;
  {
    std::shared_lock lock(connection_status_mutex_);
    controllers.reserve(connection_status_.size());
    for (const auto& [id, status] : connection_status_) {
      if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnected) continue;
      const auto host = connection_host_names_.find(id);
      const std::string name =
          host != connection_host_names_.end() && !host->second.empty()
              ? host->second : id;
      controllers.push_back({UiText(id), UiText(name)});
    }
  }
  // Stable ordering and model identity preserve radio selection, hover and
  // scrolling while the 16 ms UI timer reconciles asynchronous peer events.
  std::sort(controllers.begin(), controllers.end(), [](const auto& a, const auto& b) {
    return std::string(a.remote_id) < std::string(b.remote_id);
  });
  std::vector<std::string> ids;
  ids.reserve(controllers.size());
  for (const auto& controller : controllers) ids.emplace_back(controller.remote_id);
  if (ids != ui_->controller_ids) ui_->main->set_confirming_disconnect(false);
  if (ids.empty()) ui_->main->set_controller_panel_open(false);
  ui_->controller_ids = std::move(ids);
  ui::UpdateModelRows(*ui_->controller_model, std::move(controllers));
  const int selected = server_window_state::ReconcileSelectedController(
      ui_->controller_ids, &selected_server_remote_id_);
  ui_->main->set_selected_controller(selected);
}

void GuiApplication::CancelFileTransfer(uint32_t file_id) {
  using Status = RemoteSession::FileTransferStatus;
  const auto found = ui_->transfer_notifications.find(file_id);
  if (found == ui_->transfer_notifications.end()) return;
  auto& info = found->second.info;
  if (info.receiving || (info.status != Status::Queued && info.status != Status::Sending))
    return;
  // DeskHub tasks waiting for a concurrency slot have no sender yet.
  for (auto& operation : ui_->batch_operations) {
    if (operation.file_id == file_id &&
        operation.state == SlintUi::BatchOperation::State::Queued) {
      operation.state = SlintUi::BatchOperation::State::Finished;
      info.status = Status::Cancelled;
      info.rate_bps = 0;
      return;
    }
  }
  if (transfers_.CancelSend(file_id)) {
    info.status = Status::Cancelling;
    info.rate_bps = 0;
  }
}

std::string GuiApplication::SessionDisplayName(const std::string& remote) {
  Thumbnail::RecentConnection device{};
  device.remote_id = remote;
  if (const auto props = FindRemoteSession(remote)) {
    device.remote_id = props->DeviceRecordId();
    std::lock_guard lock(props->remote_version_mutex_);
    device.remote_host_name = props->remote_host_name_;
  } else {
    std::shared_lock lock(connection_status_mutex_);
    if (const auto host = connection_host_names_.find(remote);
        host != connection_host_names_.end())
      device.remote_host_name = host->second;
  }
  if (device.remote_host_name.empty() || device.remote_host_name == "unknown") {
    for (const auto& [_, recent] : recent_connections_) {
      if (recent.remote_id == device.remote_id) {
        device.remote_host_name = recent.remote_host_name;
        break;
      }
    }
  }
  const auto name = settings_.RecentConnectionDisplayName(device);
  // Keep transport IDs out of the header while peer information is arriving.
  return name == device.remote_id ? std::string{} : name;
}

void GuiApplication::OpenFileManager(const std::string& remote, bool expand_tasks) {
  if (!transfers_.OpenBrowser(remote)) return;
  if (!transfers_.BrowserSupported(remote)) {
    // Host information from older clients omits the capability. Use their
    // existing file protocol and picker directly, without a directory RPC.
    const auto generation = transfers_.browser().Generation(remote);
    OpenFileDialog(std::string(localization::select_file[localization_language_index_]),
        [this, remote, generation](std::string path) {
          if (path.empty() || !transfers_.BrowserConnected(remote) ||
              transfers_.browser().Generation(remote) != generation) return;
          const auto props = FindRemoteSession(remote);
          transfers_.ProcessSelectedFile(path, props,
              props ? props->file_label_ : file_label_, remote);
        });
    return;
  }
  auto& browser = ui_->file_browsers[remote];
  if (browser && !browser->Tick()) browser.reset();
  if (!browser) {
    const bool controller = static_cast<bool>(FindRemoteSession(remote));
    browser = std::make_unique<FileBrowserWindow>(transfers_, remote, controller,
        localization_language_index_);
  }
  browser->SetPeerName(SessionDisplayName(remote));
  browser->Show(expand_tasks);
  ui_->next_transfer_sync = {};
  SyncFileTransferNotifications();
}

void GuiApplication::SyncClipboardNotification() {
  using Status = file_transfer::ReceiveStatus;
  const auto snapshot = clipboard_.NotificationSnapshot();
  const auto hide = [this] {
    if (ui_->clipboard_notification) (*ui_->clipboard_notification)->hide();
    ui_->clipboard_notification.reset();
    ui_->clipboard_notification_id = 0;
    ui_->clipboard_notification_display = 0;
  };
  if (!snapshot) { hide(); return; }
  const auto& progress = snapshot->transfer;
  const bool active = progress.status == Status::Receiving;
  const bool completed = progress.status == Status::Completed;
  const bool failed = progress.status == Status::Failed;
  using OfferError = Clipboard::FileOfferError;
  const bool unavailable = snapshot->offer_error != OfferError::NoError;
  const auto now = std::chrono::steady_clock::now();
  if (!active && now - snapshot->updated > (failed ? 6s : 3s)) {
    clipboard_.DismissNotification(snapshot->id); hide(); return;
  }
  if (ui_->clipboard_notification_id != snapshot->id) {
    hide();
    // Avoid flashing a progress window for tiny selections; they go straight
    // to the short completion confirmation on the receiving computer.
    if (active && now - snapshot->started < 250ms) return;
    ui_->clipboard_notification.emplace(ui::ClipboardFileNotification::create());
    ui_->clipboard_notification_id = snapshot->id;
    auto& component = *ui_->clipboard_notification;
    RegisterFontAwesome(component->window());
    const auto action = [this, id = snapshot->id] {
      const auto current = clipboard_.NotificationSnapshot();
      if (!current || current->id != id) return;
      if (current->transfer.status == Status::Receiving) clipboard_.CancelFileReceive(id);
      else clipboard_.DismissNotification(id);
    };
    component->on_action_requested(action);
    component->window().on_close_requested([action] {
      action(); return slint::CloseRequestResponse::KeepWindowShown;
    });
    if (CanUseGlobalPointerPosition()) {
      float x = 0, y = 0;
      SDL_GetGlobalMouseState(&x, &y);
      const SDL_Point point{static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))};
      ui_->clipboard_notification_display = SDL_GetDisplayForPoint(&point);
    }
  }
  auto& component = *ui_->clipboard_notification;
  const auto text = [this](const char* key) {
    return UiText(localization::Literal(key, localization_language_index_));
  };
  component->set_unavailable(unavailable || snapshot->text_error.has_value());
  if (const auto& error = snapshot->text_error) {
    component->set_heading(text("剪贴板文本未同步"));
    component->set_detail(text(!error->limit ? "发送失败，请重新复制。"
        : error->remote.empty() ? "文本超过 4 MiB 的同步上限。"
                                : "对端单次最多接收 128 KiB 文本。"));
    auto summary = localization::Literal("{0} 字节", localization_language_index_);
    if (const auto pos = summary.find("{0}"); pos != std::string::npos)
      summary.replace(pos, 3, std::to_string(error->bytes));
    if (!error->remote.empty()) {
      const auto device = SessionDisplayName(error->remote);
      if (!device.empty()) summary += " · " + device;
    }
    component->set_summary(UiText(summary));
  } else {
    component->set_heading(text(unavailable ? "文件粘贴暂不可用"
                                       : active ? "正在接收剪贴板文件" : completed ? "剪贴板文件接收完成"
                                       : failed ? "剪贴板文件接收失败" : "已取消文件接收"));
    component->set_detail(UiText(progress.name));
    auto count = localization::Literal("{0} / {1} 个文件", localization_language_index_);
    for (const auto& [key, value] : {std::pair{"{0}", std::to_string(progress.completed_files)},
                                    std::pair{"{1}", std::to_string(progress.files)}})
      if (const auto pos = count.find(key); pos != std::string::npos) count.replace(pos, 3, value);
    component->set_summary(UiText(count + " · " + FormatFileSize(progress.received) +
                                  " / " + FormatFileSize(progress.total)));
    if (unavailable) {
      const bool fuse_error = snapshot->offer_error == OfferError::UnavailableRuntime ||
                             snapshot->offer_error == OfferError::MountFailed;
      component->set_detail(fuse_error ? text("请检查 FUSE 安装和挂载权限。")
                                      : text("剪贴板文件接收失败"));
      component->set_summary(text("可使用文件传输窗口发送文件。"));
    }
  }
  const float fraction = completed ? 1.0f : progress.total
      ? static_cast<float>(static_cast<double>(progress.received) / progress.total)
      : progress.files ? static_cast<float>(progress.completed_files) / progress.files : 0.0f;
  component->set_progress(std::clamp(fraction, 0.0f, 1.0f));
  component->set_active(active); component->set_completed(completed); component->set_failed(failed);
  component->set_action_label(active ? UiText(localization::cancel[localization_language_index_])
                                     : text("关闭"));
  SDL_Rect bounds{};
  if (!SDL_GetDisplayUsableBounds(ui_->clipboard_notification_display, &bounds)) {
    ui_->clipboard_notification_display = SDL_GetPrimaryDisplay();
    if (!SDL_GetDisplayUsableBounds(ui_->clipboard_notification_display, &bounds)) return;
  }
#if defined(__APPLE__)
  const float scale = 1;
#else
  const float scale = std::max(0.01f, SDL_GetDisplayContentScale(ui_->clipboard_notification_display));
#endif
  auto& window = component->window();
  const float width = std::min(344.0f, std::max(1.0f, bounds.w / scale - 32));
  const float window_scale = std::max(0.01f, window.scale_factor());
  const auto size = window.size();
  if (std::abs(size.width / window_scale - width) > 0.5f ||
      std::abs(size.height / window_scale - 112) > 0.5f)
    window.set_size(slint::LogicalSize({width, 112}));
  if (CanUseGlobalPointerPosition()) {
    const float x = bounds.x / scale + std::max(0.0f, bounds.w / scale - width - 16);
    const float y = bounds.y / scale + std::max(0.0f, bounds.h / scale - 128);
#if defined(__APPLE__)
    const auto position = window.position();
    if (std::abs(position.x / window_scale - x) > 0.5f ||
        std::abs(position.y / window_scale - y) > 0.5f)
      window.set_position(slint::LogicalPosition({x, y}));
#else
    const slint::PhysicalPosition target({static_cast<int32_t>(std::lround(x * scale)),
                                         static_cast<int32_t>(std::lround(y * scale))});
    const auto position = window.position();
    if (position.x != target.x || position.y != target.y) window.set_position(target);
#endif
  }
  if (window.is_visible() || !NativeWindowReady(window)) return;
#if _WIN32
  const auto configure = [&] {
    if (const HWND hwnd = window.win32_hwnd()) {
      SetWindowLongPtr(hwnd, GWL_EXSTYLE,
          (GetWindowLongPtr(hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) & ~WS_EX_APPWINDOW);
      SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
          SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    }
  };
  configure();
#endif
#if defined(__APPLE__)
  ShowFileTransferNotification(window.appkit_view(), [&window] { window.show(); });
#else
  component->show();
#endif
#if _WIN32
  configure();
#endif
}

void GuiApplication::SyncFileTransferNotifications() {
  using Status = RemoteSession::FileTransferStatus;
  using namespace transfer_notification;
  const auto now = std::chrono::steady_clock::now();
  if (now < ui_->next_transfer_sync) return;
  ui_->next_transfer_sync = now + std::chrono::milliseconds(150);
  std::set<uint32_t> live;
  for (auto& info : transfers_.TransferTasks()) {
    if (info.parent_id || !info.notify_locally) continue;
    live.insert(info.file_id);
    ui_->transfer_notifications[info.file_id].info = std::move(info);
  }
  for (const auto& operation : ui_->batch_operations)
    if (operation.file_id && operation.state != SlintUi::BatchOperation::State::Finished)
      live.insert(operation.file_id);

  auto& ids = ui_->visible_transfer_ids;
  ids.clear();
  uint64_t bytes = 0, total = 0, rate = 0;
  size_t active = 0, failed = 0, cancelled = 0, done_files = 0, file_count = 0;
  ui_->transfer_details_peer.clear();
  std::erase_if(ui_->transfer_notifications, [&](const auto& item) {
    const auto& notification = item.second;
    return !live.count(item.first) && (notification.info.batch ||
        notification.presentation.dismissed || notification.presentation.result_seen);
  });
  for (auto& [id, notification] : ui_->transfer_notifications) {
    auto& info = notification.info;
    if (!live.count(id) && info.status != Status::Completed &&
        info.status != Status::Failed && info.status != Status::Cancelled)
      info.status = Status::Failed;
    const auto browser = ui_->file_browsers.find(info.remote_id);
    const bool in_browser = browser != ui_->file_browsers.end() && browser->second->PresentsTransfers();
    const bool presented = in_browser && browser->second->PresentsResult(id, info.status);
    if (!notification.presentation.ShowNotification(in_browser, presented)) continue;
    if (info.status == Status::Completed) {
      if (notification.completed_at == std::chrono::steady_clock::time_point{})
        notification.completed_at = now;
      if (now - notification.completed_at >= std::chrono::seconds(4)) {
        notification.presentation.dismissed = true;
        continue;
      }
    }
    ids.push_back(id);
    failed += info.batch ? std::max(size_t(info.status == Status::Failed), info.batch->failed)
                         : size_t(info.status == Status::Failed);
    cancelled += info.batch ? info.batch->cancelled : size_t(info.status == Status::Cancelled);
    if (info.status != Status::Failed && info.status != Status::Cancelled && info.status != Status::Completed)
      ++active;
    total += info.file_size;
    bytes += info.sent_bytes;
    rate += info.rate_bps;
    done_files += info.batch ? info.batch->completed : size_t(info.status == Status::Completed);
    file_count += info.batch ? info.batch->files : 1;
    if (ui_->transfer_details_peer.empty() && transfers_.BrowserSupported(info.remote_id) &&
        transfers_.BrowserConnected(info.remote_id))
      ui_->transfer_details_peer = info.remote_id;
  }
  if (ids.empty()) {
    if (ui_->transfer_window && (*ui_->transfer_window)->window().is_visible())
      (*ui_->transfer_window)->hide();
    ui_->transfer_display = 0;
    return;
  }
  const auto& first = ui_->transfer_notifications.at(ids.front()).info;
  if (!ui_->transfer_display) {
    const auto* view = FindStreamView(first.remote_id);
    const auto& anchor = view && view->Visible()
        ? view->window->window()
        : ui_->gallery_shown ? ui_->wall->window() : ui_->main->window();
    ui_->transfer_display = DisplayForSlintWindow(anchor);
  }
  SDL_Rect bounds{};
  if (!SDL_GetDisplayUsableBounds(ui_->transfer_display, &bounds)) {
    ui_->transfer_display = SDL_GetPrimaryDisplay();
    if (!SDL_GetDisplayUsableBounds(ui_->transfer_display, &bounds)) return;
  }
#if defined(__APPLE__)
  const float desktop_scale = 1;
#else
  const float desktop_scale = std::max(0.01f, SDL_GetDisplayContentScale(ui_->transfer_display));
#endif
  const float screen_x = bounds.x / desktop_scale;
  const float screen_y = bounds.y / desktop_scale;
  const float screen_width = bounds.w / desktop_scale;
  const bool clipboard_visible = ui_->clipboard_notification &&
      (*ui_->clipboard_notification)->window().is_visible() &&
      ui_->clipboard_notification_display == ui_->transfer_display;
  const float screen_height = bounds.h / desktop_scale - (clipboard_visible ? 122.0f : 0.0f);
  const auto layout = Fit(screen_width, screen_height);
  const bool created = !ui_->transfer_window;
  if (created) {
    ui_->transfer_window.emplace(ui::FileTransferNotification::create());
    auto& window = *ui_->transfer_window;
    RegisterFontAwesome(window->window());
    const auto dismiss = [this] {
      for (const auto id : ui_->visible_transfer_ids)
        ui_->transfer_notifications.at(id).presentation.dismissed = true;
      (*ui_->transfer_window)->hide();
    };
    window->on_dismissed(dismiss);
    window->on_open_requested([this] {
      const auto peer = ui_->transfer_details_peer;
      if (!peer.empty()) OpenFileManager(peer, true);
    });
    window->on_cancel_requested([this] {
      if (ui_->visible_transfer_ids.size() == 1) CancelFileTransfer(ui_->visible_transfer_ids.front());
    });
    window->window().on_close_requested([dismiss] {
      dismiss();
      return slint::CloseRequestResponse::KeepWindowShown;
    });
  }
  auto& component = *ui_->transfer_window;
  const bool completed = !active && !failed && !cancelled;
  ui::FileTransferEntry entry;
  auto count = localization::Literal("{0} / {1} 个文件", localization_language_index_);
  for (const auto& [key, value] : {std::pair{"{0}", done_files}, std::pair{"{1}", file_count}})
    if (const auto pos = count.find(key); pos != std::string::npos) count.replace(pos, 3, std::to_string(value));
  entry.name = UiText(first.file_name + (ids.size() > 1 ? " +" + std::to_string(ids.size() - 1) : ""));
  auto status = ids.size() == 1 && first.status == Status::Queued
      ? std::string(localization::queued[localization_language_index_]) : count;
  if (failed) status += " · " + std::to_string(failed) + " " + localization::failed[localization_language_index_];
  if (cancelled) status += " · " + std::to_string(cancelled) + " " + localization::cancelled[localization_language_index_];
  entry.status = UiText(status);
  entry.progress = completed ? 1.f : total ? std::clamp(float(bytes) / total, 0.f, 1.f) : 0.f;
  entry.speed = UiText(FormatTransferRate(static_cast<uint32_t>(std::min<uint64_t>(rate, UINT32_MAX))));
  entry.size = UiText(FormatFileSize(bytes) + " / " + FormatFileSize(total));
  component->set_entry(entry);
  auto device = ids.size() == 1 ? first.remote_id : ui_->transfer_details_peer;
  if (!device.empty()) {
    const auto name = SessionDisplayName(device);
    if (!name.empty()) device = name;
  }
  component->set_remote_id(UiText(device));
  component->set_heading(UiText(localization::file_transfer_progress[localization_language_index_]));
  component->set_transferring(active > 0);
  component->set_completed(completed);
  component->set_failed(failed > 0);
  component->set_cancelled(cancelled && !active);
  component->set_can_open(!ui_->transfer_details_peer.empty());
  component->set_can_cancel(ids.size() == 1 && !first.batch && !first.receiving &&
      (first.status == Status::Queued || first.status == Status::Sending));
  component->set_cancel_text(UiText(localization::cancel[localization_language_index_]));
  auto& window = component->window();
  const auto size = window.size();
  const float scale = std::max(window.scale_factor(), 0.01f);
  if (created || std::abs(size.width / scale - layout.width) > 0.5f ||
      std::abs(size.height / scale - layout.height) > 0.5f) {
    window.set_size(slint::LogicalSize({layout.width, layout.height}));
  }
  const auto position = Place(layout, screen_x, screen_y, screen_width, screen_height, 0);
  if (CanUseGlobalPointerPosition()) {
    const auto current = window.position();
#if defined(__APPLE__)
    if (created || std::abs(current.x / scale - position.x) > 0.5f ||
        std::abs(current.y / scale - position.y) > 0.5f)
      window.set_position(slint::LogicalPosition({position.x, position.y}));
#else
    const auto x = static_cast<int32_t>(std::lround(position.x * desktop_scale));
    const auto y = static_cast<int32_t>(std::lround(position.y * desktop_scale));
    if (created || current.x != x || current.y != y)
      window.set_position(slint::PhysicalPosition({x, y}));
#endif
  }
  if (!window.is_visible()) {
    // Wait until native placement and focus restoration can be synchronous.
    if (!NativeWindowReady(window)) return;
#if _WIN32
    // Tool windows stay out of Alt-Tab and must not interrupt remote input.
    const auto configure = [&] {
      const HWND hwnd = window.win32_hwnd();
      if (!hwnd) return;
      SetWindowLongPtr(hwnd, GWL_EXSTYLE,
          (GetWindowLongPtr(hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) & ~WS_EX_APPWINDOW);
      SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
          SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
    };
    configure();
#endif
#if defined(__APPLE__)
    ShowFileTransferNotification(window.appkit_view(), [&window] { window.show(); });
#else
    component->show();
#endif
#if _WIN32
    configure();
#endif
  }

}

bool GuiApplication::ValidateSelfHostedSettingsFromUi(bool gallery_window) {
  auto& main = ui_->Window(gallery_window);
  const auto input = std::string(main->get_server_host());
  MiniRtcSignalServerAddress address{};
  if (MiniRtcParseSignalServerAddress(input.data(), input.size(), &address) != 0) {
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_address_invalid[localization_language_index_]));
    return false;
  }
  const auto port = address.port ? std::optional<int>(address.port) : ParsePort(main->get_server_port());
  if (!port) {
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_port_invalid[localization_language_index_]));
    return false;
  }
  main->set_server_host(UiText(std::string(address.host) + address.target));
  main->set_server_port(UiText(std::to_string(*port)));
  main->set_self_host_settings_error("");
  return true;
}

bool GuiApplication::SaveSettingsFromUi(bool gallery_window) {
#if _WIN32
  if (ui_->Window(gallery_window)->get_receive_folder_pending()) return false;
#endif
  const auto previous_route = GetSignalingRoute(*config_center_);
  const bool saved = PersistSettingsFromUi(gallery_window);
  const bool route_changed = previous_route != GetSignalingRoute(*config_center_);
  auto& other = ui_->Window(!gallery_window);
  if (previous_route.second != config_center_->GetSignalingProxy() &&
      std::string(other->get_signaling_proxy()) == previous_route.second)
    other->set_signaling_proxy(UiText(config_center_->GetSignalingProxy()));
  // Individual settings are committed separately. Even if a later setter
  // fails, the saved endpoint and preview preference already apply.
  if (saved || route_changed || ui_->main->get_ip_direct_enabled() != config_center_->IsIpDirectEnabled())
    ApplySettingsFromConfig(route_changed);
  else settings_.ApplyPreviewPreference();
  if (saved) {
    ResetSettingsUi(gallery_window);
    ui_->gallery_synced = {};
    // Sync ALL portable technician settings to the technician's online cloud account
    if (ui_) ui_->local_prefs_saved_at = std::chrono::steady_clock::now();
    if (ui_ && ui_->account_session && config_center_) {
      int wp_mode = 0;
      if (config_center_->IsHideWallpaperOnConnect()) {
        std::lock_guard lk(host_wallpaper_mutex_);
        wp_mode = (synced_wallpaper_mode_ == 2 && !synced_wallpaper_b64_.empty()) ? 2 : 1;
        synced_wallpaper_mode_ = wp_mode;
      } else {
        std::lock_guard lk(host_wallpaper_mutex_);
        synced_wallpaper_mode_ = 0;
      }
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const nlohmann::json full_prefs = {
          {"theme_mode", config_center_->GetThemeMode()},
          {"language", config_center_->GetLanguage() == ConfigCenter::LANGUAGE::ENGLISH ? 1 : 0},
          {"notify_device_status", config_center_->IsNotifyDeviceStatus()},
          {"save_remote_previews", config_center_->IsSaveRemotePreviews()},
          {"show_recent_connections", config_center_->IsShowRecentConnections()},
          {"ip_direct_enabled", config_center_->IsIpDirectEnabled()},
          {"deskhub_enabled", config_center_->IsDeskHubEnabled()},
          {"video_codec", config_center_->GetVideoEncodeFormatIndex()},
          {"desktop_realtime_rate_control", config_center_->IsDesktopRealtimeRateControlEnabled()},
          {"force_relay", config_center_->IsForceRelay()},
          {"clipboard_sync", config_center_->IsClipboardSyncEnabled()},
          {"use_remote_cursor", config_center_->UseRemoteCursor()},
          {"pause_video_when_minimized", config_center_->IsPauseVideoWhenMinimized()},
          {"swap_macos_ctrl_cmd", config_center_->IsSwapMacosCtrlCmd()},
          {"mute_local_audio", config_center_->IsMuteLocalAudio()},
          {"auto_record_sessions", config_center_->IsAutoRecordSessions()},
#ifdef __APPLE__
          {"auto_virtual_display", config_center_->IsAutoVirtualDisplay()},
          {"macos_immersive_fullscreen", config_center_->IsMacosImmersiveFullscreenEnabled()},
#endif
          {"trusted_devices_only", config_center_->IsTrustedDevicesOnly()},
          {"privacy_on_connect", config_center_->IsEnablePrivacyScreen()},
          {"privacy_mode", static_cast<int>(config_center_->GetPrivacyScreenMode())},
          {"privacy_theme", config_center_->GetPrivacyTheme()},
          {"privacy_show_text", config_center_->IsPrivacyShowText()},
          {"privacy_show_image", config_center_->IsPrivacyShowImage()},
          {"privacy_show_timer", config_center_->IsPrivacyShowTimer()},
          {"privacy_show_technician", config_center_->IsPrivacyShowTechnician()},
          {"privacy_image_opacity", config_center_->GetPrivacyImageOpacity()},
          {"privacy_local_unlock", config_center_->IsPrivacyLocalUnlockAllowed()},
          {"lock_on_disconnect", config_center_->IsLockOnDisconnect()},
          {"privacy_custom_text", config_center_->GetPrivacyCustomText()},
          {"call_bg_mode", config_center_->GetCallBgMode()},
          {"wallpaper_mode", wp_mode},
      };
      std::thread([host, port, token, full_prefs] {
        account::SaveUserPreferences(host, port, token, full_prefs);
      }).detach();
    }
  }
  return saved;
}

void GuiApplication::StopIdConnections() {
  // Never close or recreate the LAN manager, its sessions, or the local host
  // IPC proxy. The Windows SYSTEM process closes its own network peer.
  if (!managed_host_frontend_) CloseConnectionPeer();
  else announcements_.Reset();
#ifdef _WIN32
  local_reconnect_deadline_ = 0;
  local_reconnect_on_attach_ = false;
#endif
  pending_reconnects_.clear();
  need_to_rejoin_ = false;
  {
    std::lock_guard lock(pending_presence_probe_mutex_);
    pending_presence_probe_ = pending_presence_result_ready_ = pending_presence_online_ = false;
    pending_presence_remote_id_.clear();
    pending_presence_password_.clear();
    pending_presence_remember_password_ = false;
  }
  {
    std::lock_guard lock(password_change_mutex_);
    // The ID password journal remains on disk for recovery when ID is restored.
    password_change_pending_ = password_change_result_ready_ = false;
    credential_recovery_in_progress_ = credential_recovery_attempt_pending_ = false;
    credential_recovery_action_ = CredentialRecoveryAction::Idle;
    pending_password_change_request_id_.clear();
    pending_local_password_.clear();
  }
  if (connection_dialog_target_.rfind("lan/", 0) != 0) {
    connection_dialog_target_.clear();
    show_connection_status_window_ = false;
  }
  RetryFailedIdPeerCloses();
  // The unattended host owns incoming controllers only.
  if (!ui_) return;
  std::vector<std::string> viewers;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, session] : remote_sessions_)
      if (!session->lan_session_) viewers.push_back(id);
  }
  for (const auto& id : viewers) DisconnectSession(id);
}

bool GuiApplication::CanChangeIpOnlyPolicy() const {
#if defined(__OHOS__)
  return false;
#elif defined(_WIN32)
  if (managed_host_frontend_)
    return local_host_ && local_host_->Connected() && host_ip_policy_.Ready() &&
           local_host_status_.values.contains("ip_direct_enabled");
  // A separate persistent installation cannot be controlled from a portable
  // or alternate frontend. Do not claim that a per-user switch stopped it.
  bool enabled = false;
  return QueryUnattendedEnabled(enabled) && !enabled &&
      !SharedHostIdentity::Configured() && !IsSharedIdentityServiceConfigured();
#elif defined(__linux__)
  return !HeadlessConsole::Instance().active() && !std::getenv("CROSSDESK_HEADLESS_ACTIVE");
#else
  return true;
#endif
}

bool GuiApplication::SaveNetworkAccess(bool enable_ip, bool only) {
  const bool previous_only = config_center_->IsIpDirectOnly();
  if (only == previous_only && enable_ip == config_center_->IsIpDirectEnabled()) return true;
  if (only != previous_only && !CanChangeIpOnlyPolicy()) return false;
#ifdef _WIN32
  if (managed_host_frontend_) {
    if (!CanChangeIpOnlyPolicy() || (enable_ip && !PrepareUnattendedLan())) return false;
    const auto request = host_ip_policy_.Begin(only, enable_ip);
    if (!request) return false;
    if (!SendLocalHostCommand({{"op", "ip_policy"}, {"request", *request},
                               {"only", only}, {"enable_ip", enable_ip}})) {
      host_ip_policy_.Reject(*request);
      return false;
    }
    reconcile_host_lan_policy_ = true;
    host_ip_policy_deadline_ = GetTickCount64() + 15000;
    return true;
  }
#endif
  if (config_center_->SetNetworkAccess(enable_ip, only) != 0) return false;
  if (only && !previous_only) StopIdConnections();
  return true;
}

void GuiApplication::SyncIpOnlyPolicyUi() {
  const bool id_blocked = !IdConnectionsAllowed();
  bool confirmed_only = IdConnectionsStopped();
  bool cleanup_failed = IdPeerCleanupFailed();
  bool host_unconfirmed = false;
#ifdef _WIN32
  if (managed_host_frontend_) {
    const bool attached = local_host_ && local_host_->Connected();
    confirmed_only &= attached && host_ip_policy_.ConfirmedOnly();
    host_unconfirmed = id_blocked && (!attached || !host_ip_policy_.HasReport());
    cleanup_failed |= attached && local_host_status_.values.value("ip_cleanup_failed", false);
  } else if (id_blocked) {
    // The existence of an independently configured host is not evidence it
    // applied this profile's policy (e.g. when launching a portable copy).
    const auto now = GetTickCount64();
    if (now >= next_ip_only_conflict_check_) {
      ip_only_conflict_ = !CanChangeIpOnlyPolicy();
      next_ip_only_conflict_check_ = now + 2000;
    }
    host_unconfirmed = ip_only_conflict_;
    confirmed_only &= !host_unconfirmed;
  }
#endif
  auto& main = ui_->main;
  if (main->get_id_connections_blocked() != id_blocked) {
    main->set_id_connections_blocked(id_blocked);
    main->invoke_set_connection_mode(id_blocked || config_center_->GetConnectionMode() ==
                                                    ConfigCenter::CONNECTION_MODE::DIRECT_IP);
  }
  ui_->wall->set_id_connections_blocked(id_blocked);
  for (const auto& window : {ui_->main, ui_->wall}) {
    const int saved = config_center_->IsIpDirectOnly() ? 1 : config_center_->IsIpDirectEnabled() ? 2 : 0;
    if (saved != window->get_network_mode_saved()) {
      // A reply can arrive after settings were reopened or in the other
      // window. Never turn a stale draft into an implicit restore-ID action.
      window->set_network_mode_saved(saved);
      window->set_network_mode_index(saved);
    }
#ifdef _WIN32
    if (managed_host_frontend_) {
      const bool ready = CanChangeIpOnlyPolicy();
      window->set_can_change_ip_only(ready);
      window->set_network_mode_editable(ready);
    }
#endif
    window->set_ip_only_status(id_blocked && (cleanup_failed || !confirmed_only)
        ? UiText((cleanup_failed ? localization::ip_only_apply_failed : host_unconfirmed
        ? localization::ip_only_host_unconfirmed : localization::ip_only_applying)
            [localization_language_index_]) : slint::SharedString{});
  }
}

bool GuiApplication::PersistSettingsFromUi(bool gallery_window) {
#ifdef _WIN32
  // A later setter can fail after earlier values were persisted. Reconcile
  // with the host on the next status even when no config request was sent.
  if (managed_host_frontend_)
    local_host_status_.config_dirty = local_host_status_.identity_dirty = true;
#endif
  auto& main = ui_->Window(gallery_window);
  main->set_settings_save_error("");
  const bool ip_only = main->get_ip_only_draft();
  const bool saved_ip_only = config_center_->IsIpDirectOnly();
  const bool change_ip_only = ip_only != saved_ip_only;
  if (change_ip_only && !CanChangeIpOnlyPolicy()) {
    main->set_settings_save_error(UiText(localization::ip_only_unavailable[localization_language_index_]));
    return false;
  }
  if (main->get_trusted_devices_only() && !trusted_devices_) {
    main->set_settings_save_error(UiText(localization::Literal(
        "无法读取设备身份或可信列表，请修复后再启用。", localization_language_index_)));
    return false;
  }
  const auto proxy = ConfigCenter::NormalizeSignalingProxy(std::string(main->get_signaling_proxy()));
  if (!proxy) {
    main->set_settings_tab(0);
    main->set_settings_save_error(UiText(localization::signaling_proxy_invalid[localization_language_index_]));
    return false;
  }
  const bool proxy_changed = *proxy != config_center_->GetSignalingProxy();
  if (proxy_changed) {
    std::lock_guard lock(password_change_mutex_);
    if (HasActiveSession() || password_change_pending_ || credential_recovery_in_progress_) {
      main->set_settings_save_error(UiText(localization::console_settings_busy[localization_language_index_]));
      return false;
    }
  }
  const bool has_endpoint = main->get_self_hosted_enabled() ||
      !std::string(main->get_server_host()).empty() ||
      !std::string(main->get_server_port()).empty();
  if (has_endpoint && !ValidateSelfHostedSettingsFromUi(gallery_window)) {
    main->set_settings_tab(0);
    main->set_self_host_settings_open(true);
    return false;
  }
  if (change_ip_only && (proxy_changed || main->get_self_hosted_enabled() != config_center_->IsSelfHosted() ||
      (has_endpoint && (std::string(main->get_server_host()) != config_center_->GetSignalServerHost() ||
                       *ParsePort(main->get_server_port()) != config_center_->GetSignalServerPort())))) {
    main->set_settings_save_error(UiText(localization::ip_only_save_separately[localization_language_index_]));
    return false;
  }
  const auto wall_settings = gallery::StreamSettings::FromIndices(
      main->get_gallery_resolution_draft(), main->get_gallery_frame_rate_draft(),
      main->get_gallery_bandwidth_draft());
  const bool wall_changed = wall_settings &&
      (wall_settings->resolution != ui_->gallery.stream_settings.resolution ||
       wall_settings->frame_rate != ui_->gallery.stream_settings.frame_rate ||
       wall_settings->bandwidth_mbps != ui_->gallery.stream_settings.bandwidth_mbps);
  const auto shared_wall_path = std::filesystem::path(cache_path_) / "deskhub.json";
  gallery::Workspace previous_wall;
  const bool wall_readable = !wall_changed || previous_wall.Load(shared_wall_path);
  auto updated_wall = previous_wall;
  if (wall_settings) updated_wall.stream_settings = *wall_settings;
  // Persist the draft first, but leave live sessions unchanged until the
  // common save succeeds. Restore the previous wall file if it fails.
  if (!wall_settings || (wall_changed && (!wall_readable || !updated_wall.Save(shared_wall_path)))) {
    main->set_gallery_settings_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    main->set_settings_tab(1);
    return false;
  }
  if ((has_endpoint && config_center_->SetServerEndpoint(
          std::string(main->get_server_host()), *ParsePort(main->get_server_port())) != 0) ||
      config_center_->SetSelfHosted(main->get_self_hosted_enabled()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after common save failure");
    main->set_self_host_settings_error(UiText(
        localization::self_hosted_save_failed[localization_language_index_]));
    main->set_settings_tab(0);
    main->set_self_host_settings_open(true);
    return false;
  }
  if (proxy_changed && config_center_->SetSignalingProxy(*proxy) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (config_center_->SetLockOnDisconnect(main->get_lock_on_disconnect_enabled()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after lock preference save failure");
    main->set_settings_save_error(UiText(
        localization::Literal("无法保存断开后锁屏设置，请重试。", localization_language_index_)));
    return false;
  }
#endif
  if (config_center_->SetPrivacyLocalUnlock(main->get_privacy_local_unlock_allowed()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("无法保存隐私屏解锁设置，请重试。", localization_language_index_)));
    return false;
  }
  config_center_->SetPrivacyShowText(main->get_privacy_show_text());
  config_center_->SetPrivacyShowImage(main->get_privacy_show_image());
  config_center_->SetPrivacyShowTimer(main->get_privacy_show_timer());
  config_center_->SetPrivacyCustomText(std::string(main->get_privacy_custom_text()));
  SyncPrivacyScreenSettings();
#ifdef __APPLE__
  if (config_center_->SetAutoVirtualDisplay(main->get_auto_virtual_display()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  const bool immersive = main->get_immersive_fullscreen();
  if (immersive != config_center_->IsMacosImmersiveFullscreenEnabled()) {
    if (config_center_->SetMacosImmersiveFullscreen(immersive) != 0) {
      if (wall_changed) previous_wall.Save(shared_wall_path);
      main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
      return false;
    }
    SetMacStreamImmersiveFullscreen(immersive);
    ui_->Window(!gallery_window)->set_immersive_fullscreen(immersive);
  }
#endif
  if (!SaveClipboardSyncSetting(main->get_clipboard_sync_enabled())) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (main->get_swap_macos_ctrl_cmd_edited() &&
      config_center_->SetSwapMacosCtrlCmd(main->get_swap_macos_ctrl_cmd()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  SyncMacosModifierSwapSetting();
#if defined(_WIN32) || defined(__APPLE__)
  const int mode_index = main->get_privacy_mode_index();
  const auto& modes = kPrivacyScreenModes;
  if (mode_index < 0 || mode_index >= static_cast<int>(std::size(modes)) ||
      config_center_->SetPrivacyScreenMode(modes[mode_index]) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
#endif
  if (config_center_->SetDesktopRealtimeRateControl(main->get_desktop_realtime_rate_control()) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetPauseVideoWhenMinimized(main->get_pause_video_when_minimized()) != 0) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after video pause preference save failure");
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  try {
    const bool listen_all = main->get_lan_listen_all_draft();
    if (LanAvailable() && main->get_ip_direct_enabled_draft()) {
      lan_->SetListenAll(listen_all);
    } else if (lan_) {
      // Persist the preference without rebinding a disabled/stopping listener.
      if (listen_all != lan_->identity().listen_all())
        lan_->identity().SaveListenerMode(listen_all, {});
    } else if (listen_all != main->get_lan_listen_all()) {
      // Do not open/create an inactive identity when this preference is unchanged.
      lan::Identity identity(LanDirectory());
      identity.Load();
      if (listen_all != identity.listen_all())
        identity.SaveListenerMode(listen_all, {});
    }
  } catch (const std::exception& error) {
    if (wall_changed && !previous_wall.Save(shared_wall_path))
      LOG_ERROR("Failed to restore DeskHub settings after listener settings failure");
    main->set_settings_tab(0);
    main->set_settings_save_error(
        main->global<ui::LanStrings>().invoke_error_message(UiText(error.what())));
    return false;
  }
  language_button_value_ = main->get_language_index() == 1
                               ? localization::kEnglishLanguage
                               : localization::kSpanishLanguage;
  video_encode_format_button_value_ = std::clamp(
      main->get_codec_index(), 0, static_cast<int>(ConfigCenter::kVideoEncodeFormats.size()) - 1);
  enable_self_hosted_ = main->get_self_hosted_enabled();
#if !defined(__OHOS__)
  enable_autostart_ = main->get_autostart_enabled();
#endif
  enable_daemon_ = main->get_daemon_enabled();

  localization_language_ =
      static_cast<ConfigCenter::LANGUAGE>(language_button_value_);
  localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
  config_center_->SetLanguage(localization_language_);
  SyncPrivacyScreenSettings();
  if (config_center_->SetVideoEncodeFormat(
          ConfigCenter::kVideoEncodeFormats[video_encode_format_button_value_]) != 0) {
    if (wall_changed) previous_wall.Save(shared_wall_path);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  config_center_->SetForceRelay(main->get_force_relay_enabled());
  main->set_force_relay_enabled(config_center_->IsForceRelay());
  config_center_->SetDeskHubEnabled(main->get_deskhub_enabled_draft());
  config_center_->SetHideWallpaperOnConnect(main->get_hide_wallpaper_on_connect());
  config_center_->SetNotifyDeviceStatus(main->get_notify_device_status_enabled());
  config_center_->SetAutoRecordSessions(main->get_auto_record_sessions());
  config_center_->SetThemeMode(main->get_theme_mode_index());
  if (ui_) {
    auto pick_dev = [](const std::vector<std::string>& vec, int idx) -> std::string {
      return (idx >= 0 && static_cast<size_t>(idx) < vec.size()) ? vec[static_cast<size_t>(idx)] : "";
    };
    const std::string mic_dev = pick_dev(ui_->call_mic_names, main->get_call_mic_index());
    const std::string spk_dev = pick_dev(ui_->call_speaker_names, main->get_call_speaker_index());
    const std::string cam_dev = pick_dev(ui_->call_cam_names, main->get_call_cam_index());
    config_center_->SetCallMicDevice(mic_dev);
    config_center_->SetCallSpeakerDevice(spk_dev);
    config_center_->SetCallCameraDevice(cam_dev);
    host_support_call_.SetPreferredDevices(mic_dev, spk_dev, cam_dev);
    ui_->settings_cam_preview.SetPreferredDevices(mic_dev, spk_dev, cam_dev);
    for (auto& [_, sv] : ui_->streams) {
      if (sv.session) sv.session->support_call_.SetPreferredDevices(mic_dev, spk_dev, cam_dev);
    }
    const int prn_idx = main->get_local_printer_index();
    std::string chosen_printer;
    if (prn_idx == 1) {
      chosen_printer = "__preview__";
    } else if (prn_idx >= 2 &&
               static_cast<size_t>(prn_idx - 2) < ui_->local_printer_names.size()) {
      chosen_printer = ui_->local_printer_names[static_cast<size_t>(prn_idx - 2)];
    }
    config_center_->SetDefaultLocalPrinter(chosen_printer);
  }
  if (ui_) {
    ui_->theme_initialized = false;  // Re-apply theme immediately on next tick.
    ui_->main->set_deskhub_enabled(config_center_->IsDeskHubEnabled());
    if (!config_center_->IsDeskHubEnabled() && ui_->wall->window().is_visible()) {
      CloseGalleryWindow();
    }
  }
  if (config_center_->SetTrustedDevicesOnly(main->get_trusted_devices_only()) != 0) {
    main->set_settings_save_error(UiText(localization::Literal(
        "无法保存可信设备设置，请重试。", localization_language_index_)));
    return false;
  }
  TickControllerTrust();
  if (!SaveNetworkAccess(main->get_ip_direct_enabled_draft(), ip_only)) {
    main->set_settings_save_error(UiText(localization::ip_only_save_failed[localization_language_index_]));
    return false;
  }
#if !defined(__OHOS__)
#ifdef _WIN32
  std::string autostart_error;
  const bool autostart_saved = SetGuiAutostart(enable_autostart_, autostart_error);
#else
  const bool autostart_saved = config_center_->SetAutostart(enable_autostart_) == 0;
#endif
  if (!autostart_saved) {
    enable_autostart_ = config_center_->IsEnableAutostart();
    main->set_autostart_enabled(enable_autostart_);
#ifdef _WIN32
    const auto& translated = localization::Literal(autostart_error, localization_language_index_);
    main->set_settings_save_error(UiText(translated.empty() ? autostart_error : translated));
#else
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
#endif
    return false;
  }
#endif
  if (config_center_->SetDaemon(enable_daemon_) != 0) {
    enable_daemon_ = config_center_->IsEnableDaemon();
    main->set_daemon_enabled(enable_daemon_);
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetSaveRemotePreviews(main->get_save_remote_previews()) != 0) {
    LOG_ERROR("Failed to save remote preview preference");
  }
  config_center_->SetShowRecentConnections(main->get_show_recent_connections());
  ui_->main->set_show_recent_connections(config_center_->IsShowRecentConnections());
  reload_recent_connections_ = true;
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  if (main->get_mute_local_audio_available() &&
      config_center_->SetMuteLocalAudio(main->get_mute_local_audio()) != 0) {
    main->set_settings_save_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetPrivacyScreen(main->get_privacy_on_connect_enabled()) !=
      0) {
    main->set_privacy_on_connect_enabled(
        config_center_->IsEnablePrivacyScreen());
  }
#endif

  const std::string path(main->get_file_save_path());
  std::memset(file_transfer_save_path_buf_, 0,
              sizeof(file_transfer_save_path_buf_));
  std::strncpy(file_transfer_save_path_buf_, path.c_str(),
               sizeof(file_transfer_save_path_buf_) - 1);
  config_center_->SetFileTransferSavePath(path);

  if (wall_changed) {
    ui_->gallery.stream_settings = *wall_settings;
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [_, props] : remote_sessions_)
      if (props && !props->closing_ && props->wall_managed_)
        props->preview_needs_sync_ = true;
    ui_->gallery_synced = {};
  }
  if (!PublishSharedIdentity(true)) {
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  if (config_center_->SetUseRemoteCursor(main->get_use_remote_cursor()) != 0) {
    main->set_settings_save_error(UiText(localization::Literal(
        "保存失败，请重试", localization_language_index_)));
    return false;
  }
  const auto previous_backend = config_center_->GetSlintBackend();
  const auto backend = static_cast<SlintBackendPreference>(main->get_slint_backend_index());
  if (config_center_->SetSlintBackend(backend) != 0) {
    main->set_settings_save_error(UiText(localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  auto& other_window = ui_->Window(!gallery_window);
  if (other_window->get_slint_backend_index() == static_cast<int>(previous_backend))
    other_window->set_slint_backend_index(static_cast<int>(backend));
  return true;
}

void GuiApplication::LoadHistoryWorkspace() {
  ui_->gallery = {};
  ui_->gallery_path = settings_.HistoryDirectory() / "deskhub.json";
  if (!ui_->gallery.Load(ui_->gallery_path))
    LOG_WARN("Could not load DeskHub workspace; original file retained");
  gallery::Workspace shared;
  if (shared.Load(std::filesystem::path(cache_path_) / "deskhub.json"))
    ui_->gallery.stream_settings = shared.stream_settings;
}

void GuiApplication::ApplySettingsFromConfig(bool reconnect) {
  const bool changed_history = settings_.SelectHistoryServer();
  settings_.ApplyPreviewPreference();
  if (changed_history && !HasActiveSession()) {
    if (ui_) ReleaseControl();
    CloseAllRemoteSessions();
    ReloadRecentConnections();
    device_presence_cache_.SetSignalConnected(false);
    gallery_presence_ids_.clear();
    {
      std::lock_guard lock(pending_presence_probe_mutex_);
      pending_presence_probe_ = false;
      pending_presence_result_ready_ = false;
      pending_presence_remote_id_.clear();
      pending_presence_password_.clear();
      pending_presence_remember_password_ = false;
    }
    connection_dialog_target_.clear();
    show_connection_status_window_ = false;
    if (ui_) {
      ui_->recent_group_filter.reset();
      ui_->recent_preview_images.clear();
      ui_->recent_model_signature.clear();
      ui_->recent_model->set_vector({});
      ui_->gallery_previews.clear();
      ui_->gallery_pending_previews.clear();
      ui_->gallery_ids.clear();
      ui_->gallery_focus.clear();
      ui_->gallery_auth_id.clear();
      ui_->gallery_requested_auth.clear();
      ui_->batch_operations.clear();
      ui_->gallery_hidden_active_ids.clear();
      ui_->gallery_recent_model->set_vector({});
      ui_->gallery_network_model->set_vector({});
      ui_->gallery_model->set_vector({});
      ui_->gallery_selected_model->set_vector({});
      ui_->wall->set_gallery_group_index(0);
      ui_->wall->invoke_reset_gallery_transient();
      for (const auto& window : {ui_->main, ui_->wall})
        window->invoke_reset_history_view();
      LoadHistoryWorkspace();
      ui_->gallery_synced = {};
      SyncMainWindow();
    }
  }
  language_button_value_ = static_cast<int>(config_center_->GetLanguage());
  localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
  localization_language_ = config_center_->GetLanguage();
  video_encode_format_button_value_ = config_center_->GetVideoEncodeFormatIndex();
  enable_self_hosted_ = config_center_->IsSelfHosted();
  enable_autostart_ = config_center_->IsEnableAutostart();
  enable_daemon_ = config_center_->IsEnableDaemon();
  SyncPrivacyScreenSettings();
  const auto path = config_center_->GetFileTransferSavePath();
  std::snprintf(file_transfer_save_path_buf_, sizeof(file_transfer_save_path_buf_), "%s", path.c_str());
  const auto host = config_center_->GetSignalServerHost();
  std::snprintf(signal_server_ip_self_, sizeof(signal_server_ip_self_), "%s", host.c_str());
  const int port = config_center_->GetSignalServerPort();
  const auto port_text = port > 0 ? std::to_string(port) : std::string{};
  std::snprintf(signal_server_port_self_, sizeof(signal_server_port_self_), "%s", port_text.c_str());
  language_button_value_last_ = language_button_value_;
  video_encode_format_button_value_last_ = video_encode_format_button_value_;
  enable_self_hosted_last_ = enable_self_hosted_;
  enable_autostart_last_ = enable_autostart_;
  enable_daemon_last_ = enable_daemon_;
  file_transfer_save_path_last_ = path;
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().SetLanguage(localization_language_index_);
#endif
  if (ui_) {
    ui_->localized_language = -1;
    for (const auto& window : {ui_->main, ui_->wall})
      window->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
    if (!ui_->main->get_settings_open()) ResetSettingsUi();
    if (!ui_->wall->get_settings_open()) ResetSettingsUi(true);
  }
  ApplyLanSettings();
  if (changed_history) return;
  if (reconnect && !HasActiveSession()) {
    // Tick recreates the peer after asynchronous cleanup, using the committed
    // configuration. Keep the application and its console running throughout.
    CloseAllRemoteSessions();
  } else if (!HasActiveSession()) {
    MiniRtcConnectionParams params{};
    params.video_codec = config_center_->GetPreferredVideoCodec();
    params.hardware_acceleration = true;
    params.turn_mode = static_cast<MiniRtcTurnMode>(config_center_->GetTurnMode());
    params.desktop_encoding_mode = config_center_->GetDesktopEncodingMode();
    if (params.video_codec != preferred_video_codec_ || params.turn_mode != params_.turn_mode ||
        params.desktop_encoding_mode != params_.desktop_encoding_mode) {
      // Keep the outgoing peer template in sync with the listener.
      if (!peer_ || PeerUpdateConnectionParams(peer_, params) == 0) {
        preferred_video_codec_ = params.video_codec;
        params_.turn_mode = params.turn_mode;
        params_.desktop_encoding_mode = params.desktop_encoding_mode;
      } else {
        LOG_ERROR("Failed to apply connection settings without reconnecting");
      }
    }
  }
}

void GuiApplication::ConnectFromUi(const std::string& input) {
  ui_->gallery_auth_id.clear();
  if (input.rfind("lan-", 0) == 0) {
    if (!LanAvailable()) return;
    if (auto existing = FindRemoteSession(input);
        existing && existing->connection_established_) {
      ShowStreamWindow(existing);
      return;
    }
    for (const auto& [_, recent] : recent_connections_)
      if (recent.remote_id == input && !recent.lan.address.empty()) {
        ui_->main->invoke_request_lan_connection(
            UiText(lan::FormatEndpoint(recent.lan.address, recent.lan.port)), "", false);
        return;
      }
    return;
  }
  if (!IdConnectionsAllowed()) {
    ui_->main->set_connection_input_error(UiText(localization::ip_only_id_disabled[localization_language_index_]));
    return;
  }
  const std::string remote_id = CompactPeerId(input);
  if (!gallery::Workspace::ValidId(remote_id)) {
    ui_->main->set_connection_input_error(
        UiText(localization::Literal("请输入有效的 9 位设备 ID", localization_language_index_)));
    return;
  }
  const std::string my_local_id = StripNineDigits(std::string(client_id_));
  if (!my_local_id.empty() && StripNineDigits(remote_id) == my_local_id) {
    ui_->main->set_connection_input_error(
        UiText("No puedes conectarte por remoto a tu propio equipo."));
    return;
  }
  ui_->main->set_connection_input_error("");
  if (!signal_connected_.load() && peer_) {
    LOG_INFO("ConnectFromUi: signaling offline; triggering immediate reconnect");
    ForceSignalReconnect();
  }
  if (auto existing = FindRemoteSession(remote_id)) {
    const auto st = existing->connection_status_.load();
    if (!existing->closing_ && existing->connection_established_ &&
        st == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      if (!existing->view_only_) existing->control_mouse_ = true;
      ShowStreamWindow(existing);
      return;
    }
    // Clean up any stale/disconnected/stuck session so the user can always reconnect cleanly.
    LOG_INFO("ConnectFromUi: cleaning stale session {} (status={}) before reconnecting",
             remote_id, static_cast<int>(st));
    DisconnectSession(remote_id);
  } else if (ui_ && ui_->auto_reconnects.contains(remote_id)) {
    ui_->auto_reconnects.erase(remote_id);
  }

  const auto password = thumbnail_->LoadConnectionPassword(remote_id, Thumbnail::ConnectionOrigin::Foreground);
  const std::string id9 = StripNineDigits(remote_id);
  if (LanAvailable() && id9.size() == 9 && ui_) {
    auto alive = ui_->account_alive;
    std::thread([this, alive, id9, remote_id, password] {
      const auto discovered = lan::DiscoverLanPeerById(id9, 160);
      slint::invoke_from_event_loop([this, alive, discovered, remote_id, password] {
        if (!alive->load() || !ui_) return;
        const bool cloud_online = signal_connected_.load();
        if (discovered && LanAvailable() &&
            (!cloud_online || (discovered->password_synced && !password.empty()))) {
          if (!password.empty()) {
            LOG_INFO("LAN UDP discovery matched {} at {}:{} (cloud_online={}, synced={})",
                     remote_id, discovered->ip, discovered->port, cloud_online,
                     discovered->password_synced);
            lan_fallback_remote_id_ = cloud_online ? remote_id : std::string{};
            lan_fallback_password_ = cloud_online ? password : std::string{};
            ConnectLan(discovered->ip, discovered->port, password, true, false);
            return;
          }
          // Offline LAN without saved password: open Direct IP auth dialog prefilled.
          auto& lan_dialog = ui_->Window(false);
          lan_expected_key_.clear();
          lan_saved_password_ = false;
          lan_error_.clear();
          lan_dialog->set_lan_remote_address(UiText(discovered->ip));
          lan_dialog->set_lan_remote_port(UiText(std::to_string(discovered->port)));
          lan_dialog->set_lan_access_password("");
          lan_dialog->set_lan_key_change("");
          lan_dialog->set_lan_open(true);
          return;
        }
        ConnectTo(remote_id, password.c_str(), !password.empty());
      });
    }).detach();
    return;
  }
  ConnectTo(remote_id, password.c_str(), !password.empty());
}

std::pair<std::string, int> GuiApplication::ActiveAccountServer() const {
  const bool self_hosted = config_center_ && config_center_->IsSelfHosted();
  std::string host = self_hosted ? config_center_->GetSignalServerHost() : "";
  int port = self_hosted ? config_center_->GetSignalServerPort() : 0;
  if (host.empty()) host = config_center_ ? config_center_->GetDefaultServerHost() : "";
  if (port <= 0 || port > 65535) {
    port = config_center_ ? config_center_->GetDefaultSignalServerPort() : 9099;
  }
  return {host, port};
}

void GuiApplication::SyncAccountMainBadge() {
  if (!ui_) return;
  const bool logged_in = ui_->account_session.has_value();
  ui_->main->set_account_logged_in(logged_in);
  if (logged_in) {
    const auto& u = ui_->account_session->user;
    const std::string label =
        u.display_name.empty() ? u.username : u.display_name;
    ui_->main->set_account_user_label(UiText(label));
    const std::string plan = u.plan_name.empty() ? "Pro" : u.plan_name;
    const bool lifetime = (plan == "De por vida" || plan == "de por vida");
    const std::string role_tag = (u.role == "viewer") ? " · Solo ver"
                               : (u.role == "company_admin") ? " · Admin"
                               : (u.role == "super_admin") ? " · SuperAdmin"
                               : "";
    ui_->main->set_account_plan_label(
        UiText((lifetime ? "★ Plan " : "Plan ") + plan + role_tag));
  } else {
    ui_->main->set_account_user_label("");
    ui_->main->set_account_plan_label("");
  }
}

void GuiApplication::RefreshPublicBranding(bool force) {
  if (!ui_) return;
  auto apply_branding = [this](const account::PublicBranding& b) {
    if (!ui_) return;
    ui_->guest_session_limit_seconds = b.guest_session_limit_seconds;
    auto parse_hex = [](const std::string& hex, uint8_t dr, uint8_t dg, uint8_t db) {
      if (hex.size() == 7 && hex[0] == '#') {
        auto hv = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          return -1;
        };
        int r1 = hv(hex[1]), r2 = hv(hex[2]), g1 = hv(hex[3]), g2 = hv(hex[4]), b1 = hv(hex[5]), b2 = hv(hex[6]);
        if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
          return slint::Color::from_rgb_uint8(
              static_cast<uint8_t>((r1 << 4) | r2),
              static_cast<uint8_t>((g1 << 4) | g2),
              static_cast<uint8_t>((b1 << 4) | b2));
        }
      }
      return slint::Color::from_rgb_uint8(dr, dg, db);
    };
    const auto prim = parse_hex(b.primary_color, 2, 132, 199);
    const auto side = parse_hex(b.accent_color, 11, 34, 75);
    ui_->main->set_brand_primary_color(prim);
    ui_->main->set_brand_sidebar_color(side);
    ui_->main->global<ui::UiSurface>().set_brand_primary(prim);
    ui_->main->global<ui::UiSurface>().set_brand_sidebar(side);
    // Apply server-managed Video Quality & Fluidity Policy locally + to active sessions
    {
      bool policy_changed = false;
      {
        std::lock_guard lock(host_wallpaper_mutex_);
        if (server_video_quality_ != b.video_quality ||
            server_video_fps_ != b.video_fps ||
            server_video_degradation_ != b.video_degradation ||
            server_video_max_bitrate_mbps_ != b.video_max_bitrate_mbps) {
          policy_changed = true;
        }
        server_video_quality_ = std::clamp(b.video_quality, 0, 2);
        server_video_fps_ = b.video_fps >= 50 ? 60 : 30;
        server_video_degradation_ = std::clamp(b.video_degradation, 0, 2);
        server_video_max_bitrate_mbps_ = std::clamp(b.video_max_bitrate_mbps, 0, 30);
      }
      if (config_center_) {
        auto fmt = ConfigCenter::VIDEO_ENCODE_FORMAT::H265;
        if (b.video_codec == "av1") fmt = ConfigCenter::VIDEO_ENCODE_FORMAT::AV1;
        else if (b.video_codec == "h264" || b.video_codec == "h264_only") fmt = ConfigCenter::VIDEO_ENCODE_FORMAT::H264;
        const int direct_bps = std::clamp(b.video_direct_start_mbps, 1, 20) * 1'000'000;
        const int relay_bps = std::clamp(b.video_relay_start_mbps, 1, 15) * 1'000'000;
        config_center_->ApplyServerVideoPolicy(direct_bps, relay_bps, fmt, b.video_encoding_mode != 0);
      }
      if (policy_changed) {
        std::vector<std::shared_ptr<RemoteSession>> active_sessions;
        {
          std::shared_lock lock(remote_sessions_mutex_);
          for (const auto& [_, sess] : remote_sessions_) {
            if (sess && !sess->closing_ && sess->connection_established_) {
              active_sessions.push_back(sess);
            }
          }
        }
        for (const auto& sess : active_sessions) {
          RemoteAction vact{};
          vact.type = ControlType::video_settings;
          vact.vs = {std::clamp(b.video_quality, 0, 2), b.video_fps >= 50 ? 60 : 30,
                     std::clamp(b.video_degradation, 0, 2)};
          if (ValidVideoSettings(vact.vs)) {
            std::lock_guard lock(sess->video_settings_mutex_);
            if (sess->video_settings_supported_) {
              vact.vs.request_id = sess->video_settings_.request_id + 1;
              const auto msg = vact.to_json();
              if (MiniRtcSendReliableDataFrame(sess->peer_, msg.data(), msg.size(),
                                               sess->control_data_label_.c_str()) == 0) {
                sess->video_settings_ = vact.vs;
                sess->video_settings_pending_ = true;
                sess->video_settings_failed_ = false;
                sess->video_settings_request_tick_ = SDL_GetTicks();
              }
            }
          }
        }
      }
    }
    auto load_crisp = [](const std::string& path, uint32_t max_w, uint32_t max_h) -> slint::Image {
      auto img = slint::Image::load_from_path(slint::SharedString(path));
      const auto sz = img.size();
      if (sz.width == 0 || sz.height == 0) return img;
      if (sz.width <= max_w && sz.height <= max_h) return img;
      auto src_opt = img.to_rgba8();
      if (!src_opt.has_value()) return img;
      const auto& src = *src_opt;
      const double scale = std::min(static_cast<double>(max_w) / sz.width,
                                    static_cast<double>(max_h) / sz.height);
      const uint32_t dw = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(sz.width * scale)));
      const uint32_t dh = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(sz.height * scale)));
      slint::SharedPixelBuffer<slint::Rgba8Pixel> dst(dw, dh);
      const auto* sp = src.begin();
      auto* dp = dst.begin();
      for (uint32_t y = 0; y < dh; ++y) {
        const double sy0 = (static_cast<double>(y) * sz.height) / dh;
        const double sy1 = (static_cast<double>(y + 1) * sz.height) / dh;
        const uint32_t iy0 = static_cast<uint32_t>(sy0);
        const uint32_t iy1 = std::min<uint32_t>(sz.height, static_cast<uint32_t>(std::ceil(sy1)));
        for (uint32_t x = 0; x < dw; ++x) {
          const double sx0 = (static_cast<double>(x) * sz.width) / dw;
          const double sx1 = (static_cast<double>(x + 1) * sz.width) / dw;
          const uint32_t ix0 = static_cast<uint32_t>(sx0);
          const uint32_t ix1 = std::min<uint32_t>(sz.width, static_cast<uint32_t>(std::ceil(sx1)));
          double r = 0, g = 0, bl = 0, a = 0, wsum = 0;
          for (uint32_t sy = iy0; sy < iy1; ++sy) {
            const double wy = std::min<double>(sy + 1, sy1) - std::max<double>(sy, sy0);
            for (uint32_t sx = ix0; sx < ix1; ++sx) {
              const double wx = std::min<double>(sx + 1, sx1) - std::max<double>(sx, sx0);
              const double w = wx * wy;
              const auto& px = sp[sy * sz.width + sx];
              const double pa = px.a / 255.0;
              r += px.r * pa * w;
              g += px.g * pa * w;
              bl += px.b * pa * w;
              a += px.a * w;
              wsum += w;
            }
          }
          if (wsum > 0 && a > 0.001) {
            const double avg_a = a / wsum;
            const double inv = 255.0 / a;
            dp[y * dw + x] = slint::Rgba8Pixel{
                static_cast<uint8_t>(std::clamp(std::lround(r * inv), 0L, 255L)),
                static_cast<uint8_t>(std::clamp(std::lround(g * inv), 0L, 255L)),
                static_cast<uint8_t>(std::clamp(std::lround(bl * inv), 0L, 255L)),
                static_cast<uint8_t>(std::clamp(std::lround(avg_a), 0L, 255L))};
          } else {
            dp[y * dw + x] = slint::Rgba8Pixel{0, 0, 0, 0};
          }
        }
      }
      return slint::Image(dst);
    };
    if (!b.local_logo_path.empty()) {
      auto img = load_crisp(b.local_logo_path, 384, 120);
      if (img.size().width > 0 && img.size().height > 0) {
        ui_->main->set_brand_logo_image(img);
        ui_->main->set_brand_has_custom_logo(true);
      }
    } else {
      ui_->main->set_brand_has_custom_logo(false);
    }
    if (!b.local_app_icon_path.empty()) {
#if defined(__APPLE__)
      ApplyMacCustomAppIcon(b.local_app_icon_path);
#elif defined(_WIN32)
      HWND main_hwnd = ui_ ? ui_->main->window().win32_hwnd() : nullptr;
      ApplyWindowsCustomAppIcon(main_hwnd, b.local_app_icon_path);
#endif
    }
    ui_->main->set_brand_show_mascot(b.show_mascot);
    if (b.show_mascot && !b.local_mascot_sprite_path.empty() && b.mascot_sprite_frames > 1) {
      std::error_code ec;
      const auto ftime = std::filesystem::last_write_time(b.local_mascot_sprite_path, ec).time_since_epoch().count();
      if (ui_->mascot_gif_path != b.local_mascot_sprite_path || ui_->mascot_gif_mtime != ftime ||
          ui_->mascot_gif_frames.empty()) {
        int sw = 0, sh = 0, scomp = 0;
        stbi_uc* spix = stbi_load(b.local_mascot_sprite_path.c_str(), &sw, &sh, &scomp, 4);
        ui_->mascot_gif_frames.clear();
        ui_->mascot_gif_delays_ms.clear();
        ui_->mascot_gif_path = b.local_mascot_sprite_path;
        ui_->mascot_gif_mtime = ftime;
        ui_->mascot_gif_idx = 0;
        const int n_frames = b.mascot_sprite_frames;
        const int frame_h = (n_frames > 0) ? (sh / n_frames) : 0;
        if (spix && sw > 0 && frame_h > 0) {
          const int dms = std::clamp(1000 / std::max(1, b.mascot_sprite_fps), 16, 1000);
          const size_t fbytes = static_cast<size_t>(sw) * static_cast<size_t>(frame_h) * 4;
          for (int f = 0; f < n_frames; ++f) {
            slint::SharedPixelBuffer<slint::Rgba8Pixel> buf(
                static_cast<uint32_t>(sw), static_cast<uint32_t>(frame_h));
            std::memcpy(buf.begin(), spix + static_cast<size_t>(f) * fbytes, fbytes);
            ui_->mascot_gif_frames.emplace_back(buf);
            ui_->mascot_gif_delays_ms.push_back(dms);
          }
        }
        if (spix) stbi_image_free(spix);
        if (!ui_->mascot_gif_frames.empty()) {
          ui_->main->set_brand_mascot_image(ui_->mascot_gif_frames[0]);
          ui_->main->set_brand_has_custom_mascot(true);
          ui_->mascot_gif_next_tick =
              std::chrono::steady_clock::now() +
              std::chrono::milliseconds(ui_->mascot_gif_delays_ms[0]);
        } else {
          ui_->main->set_brand_has_custom_mascot(false);
        }
      }
    } else if (b.show_mascot && !b.local_mascot_path.empty()) {
      std::error_code ec;
      const auto ftime = std::filesystem::last_write_time(b.local_mascot_path, ec).time_since_epoch().count();
      bool is_gif = b.local_mascot_path.size() >= 4 &&
                    (b.local_mascot_path.ends_with(".gif") || b.local_mascot_path.ends_with(".GIF"));
      std::string raw_bytes;
      if (!is_gif) {
        std::ifstream hdr(b.local_mascot_path, std::ios::binary);
        char sig[6]{};
        if (hdr.read(sig, 6) && (std::memcmp(sig, "GIF87a", 6) == 0 || std::memcmp(sig, "GIF89a", 6) == 0)) {
          is_gif = true;
        }
      }
      if (is_gif) {
        if (ui_->mascot_gif_path != b.local_mascot_path || ui_->mascot_gif_mtime != ftime ||
            ui_->mascot_gif_frames.empty()) {
          std::ifstream in(b.local_mascot_path, std::ios::binary);
          raw_bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
          int* delays = nullptr;
          int gw = 0, gh = 0, gframes = 0, gcomp = 0;
          stbi_uc* pixels = stbi_load_gif_from_memory(
              reinterpret_cast<const stbi_uc*>(raw_bytes.data()),
              static_cast<int>(raw_bytes.size()), &delays, &gw, &gh, &gframes, &gcomp, 4);
          ui_->mascot_gif_frames.clear();
          ui_->mascot_gif_delays_ms.clear();
          ui_->mascot_gif_path = b.local_mascot_path;
          ui_->mascot_gif_mtime = ftime;
          ui_->mascot_gif_idx = 0;
          if (pixels && gw > 0 && gh > 0 && gframes > 0) {
            const int max_frames = std::min(gframes, 120);
            const size_t stride = static_cast<size_t>(gw) * static_cast<size_t>(gh) * 4;
            for (int f = 0; f < max_frames; ++f) {
              slint::SharedPixelBuffer<slint::Rgba8Pixel> buf(
                  static_cast<uint32_t>(gw), static_cast<uint32_t>(gh));
              std::memcpy(buf.begin(), pixels + static_cast<size_t>(f) * stride, stride);
              ui_->mascot_gif_frames.emplace_back(buf);
              int d = (delays && delays[f] > 0) ? delays[f] : 100;
              ui_->mascot_gif_delays_ms.push_back(std::clamp(d, 20, 2000));
            }
          }
          if (pixels) stbi_image_free(pixels);
          if (delays) stbi_image_free(delays);
          if (!ui_->mascot_gif_frames.empty()) {
            ui_->main->set_brand_mascot_image(ui_->mascot_gif_frames[0]);
            ui_->main->set_brand_has_custom_mascot(true);
            ui_->mascot_gif_next_tick =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(ui_->mascot_gif_delays_ms[0]);
          } else {
            ui_->main->set_brand_has_custom_mascot(false);
          }
        }
      } else {
        ui_->mascot_gif_frames.clear();
        ui_->mascot_gif_delays_ms.clear();
        ui_->mascot_gif_path.clear();
        auto img = load_crisp(b.local_mascot_path, 360, 360);
        if (img.size().width > 0 && img.size().height > 0) {
          ui_->main->set_brand_mascot_image(img);
          ui_->main->set_brand_has_custom_mascot(true);
        }
      }
    } else {
      ui_->mascot_gif_frames.clear();
      ui_->mascot_gif_delays_ms.clear();
      ui_->mascot_gif_path.clear();
      ui_->main->set_brand_has_custom_mascot(false);
    }
  };

  if (force) {
    if (auto cached = account::LoadCachedBranding(cache_path_)) {
      apply_branding(*cached);
    }
  }
  const auto now = std::chrono::steady_clock::now();
  if (!force && ui_->last_branding_poll != std::chrono::steady_clock::time_point{} &&
      now - ui_->last_branding_poll < std::chrono::seconds(30)) {
    return;
  }
  if (ui_->branding_poll_in_flight.exchange(true)) return;
  ui_->last_branding_poll = now;
  const auto [host, port] = ActiveAccountServer();
  const std::string cdir = cache_path_;
  auto alive = ui_->account_alive;
  std::thread([this, alive, host, port, cdir, apply_branding] {
    auto b = account::FetchPublicBranding(host, port);
    if (b.has_value()) {
      account::SaveCachedBranding(cdir, &(*b));
    }
    slint::invoke_from_event_loop([this, alive, b = std::move(b), apply_branding] {
      if (!alive->load() || !ui_) return;
      ui_->branding_poll_in_flight.store(false);
      if (b.has_value()) {
        apply_branding(*b);
      }
    });
  }).detach();
}

void GuiApplication::InitAccountSession() {
  account::PruneAllExpiredChatHistory(cache_path_);
  {
    std::string exe_p;
#if CROSSDESK_HAS_UPDATER
    try { exe_p = updater::ExecutablePath().string(); } catch (...) {}
#endif
    auto sr = account::LoadSoporteRapidoConfig(exe_p);
    account::SoporteRapidoRuntimeConfig saved_sr;
    const bool has_saved_sr = account::LoadSavedSrLink(cache_path_, &saved_sr);
    const bool is_first_run_qs = sr.active && !has_saved_sr;
    // IMPORTANT: Never inherit QuickSupport visual mode in Full installed app!
    // QuickSupport mode only activates when launched from a portable QuickSupport package (sr.active == true).
    if (sr.active) {
      const std::string sr_slug = sr.slug;
      const std::string sr_tok = sr.token;
      {
        std::lock_guard lock(sr_mutex_);
        sr_config_ = std::move(sr);
        sr_status_text_ = is_first_run_qs
                              ? "Primera vez: confirma o ingresa el código de 6 caracteres de tu técnico."
                              : "Conectando al servidor seguro…";
      }
      if (ui_) {
        ui_->main->window().set_size(slint::LogicalSize({390.0f, 580.0f}));
        if (is_first_run_qs) {
          ui_->main->set_sr_link_code_input(UiText(sr_tok.substr(0, 6)));
          ui_->main->set_sr_link_modal_open(true);
        }
      }
      if (!sr_slug.empty() || sr_tok.size() >= 4) {
        const auto [host, port] = ActiveAccountServer();
        const auto logo_dst = std::filesystem::path(cache_path_) / "qs_logo.png";
        auto alive = ui_ ? ui_->account_alive : nullptr;
        std::thread([this, host, port, sr_slug, sr_tok, logo_dst, alive]() {
          account::SoporteRapidoRuntimeConfig live;
          {
            std::lock_guard lock(sr_mutex_);
            live = sr_config_;
          }
          const bool fetched = !sr_slug.empty()
              ? account::FetchSoporteRapidoPublicProfile(host, port, sr_slug, &live)
              : account::FetchSoporteRapidoPublicProfileByCode(host, port, sr_tok, &live);
          if (fetched) {
            std::string saved_logo;
            const std::string& lu = live.logo_url;
            const auto comma = lu.find(";base64,");
            if (lu.rfind("data:image/", 0) == 0 && comma != std::string::npos) {
              const std::string b64 = lu.substr(comma + 8);
              static constexpr char kDec[256] = {
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                  -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                  -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
              std::string bin;
              bin.reserve((b64.size() * 3) / 4);
              int val = 0, valb = -8;
              for (unsigned char c : b64) {
                int d = kDec[c];
                if (d == -1) continue;
                val = (val << 6) + d;
                valb += 6;
                if (valb >= 0) {
                  bin.push_back(static_cast<char>((val >> valb) & 0xFF));
                  valb -= 8;
                }
              }
              if (bin.size() > 32) {
                std::error_code ec;
                std::filesystem::create_directories(logo_dst.parent_path(), ec);
                std::ofstream out(logo_dst, std::ios::binary | std::ios::trunc);
                if (out) {
                  out.write(bin.data(), static_cast<std::streamsize>(bin.size()));
                  out.close();
                  saved_logo = logo_dst.string();
                }
              }
            }
            {
              std::lock_guard lock(sr_mutex_);
              sr_config_ = std::move(live);
              if (!saved_logo.empty()) {
                sr_logo_file_path_ = saved_logo;
                sr_logo_dirty_ = true;
              }
            }
            if (alive) {
              slint::invoke_from_event_loop([this, alive]() {
                if (!alive->load() || !ui_) return;
                SyncMainWindow();
              });
            }
          }
        }).detach();
      }
    }
  }
  // Wake up Slint event loop immediately on incoming access_request / call_invite (critical for macOS App Nap).
  if (ui_) {
    auto alive = ui_->account_alive;
    on_urgent_ui_wakeup_ = [this, alive]() {
      slint::invoke_from_event_loop([this, alive]() {
        if (!alive->load() || !ui_) return;
        SyncMainWindow();
      });
    };
  }
  // Always fetch & cache server branding on launch (Full, Host, and QuickSupport!)
  RefreshPublicBranding(true);
  if (IsHostOnlyRuntime()) return;
  if (!ui_) return;
  ui_->account_session = account::LoadSession(cache_path_);
  SyncAccountMainBadge();
  // Bind models & callbacks directly to ui_->main (integrated inside MainWindow).
  if (!ui_->ab_callbacks_bound) {
    ui_->ab_callbacks_bound = true;
    auto& ab = ui_->main;
    ab->set_ab_owned_folders(ui_->ab_owned_model);
    ab->set_ab_shared_folders(ui_->ab_shared_model);
    ab->set_ab_devices(ui_->ab_devices_model);
    ab->set_ab_share_list(ui_->ab_shares_model);
    ab->set_ab_available_technicians(ui_->ab_techs_model);
    ab->set_ab_editable_folder_names(ui_->ab_edit_folder_names);
    ab->set_ab_editable_folder_ids(ui_->ab_edit_folder_ids);
    ab->set_ab_diag_scripts(ui_->ab_scripts_model);
    ab->set_ab_diag_activities(ui_->ab_diag_activities_model);
    ab->set_ab_files_entries(ui_->ab_files_model);

    auto apply_diag_filter = [this](int cat_idx, const std::string& raw_query) {
      if (!ui_) return;
      static const char* kCats[] = {
          "Mantenimiento", "Sistema", "Red", "Impresión", "Disco", "Seguridad", "Personalizado"};
      std::string q = raw_query;
      std::transform(q.begin(), q.end(), q.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      std::vector<ui::AbScriptRow> filtered;
      for (const auto& r : ui_->ab_all_diag_rows) {
        if (!q.empty()) {
          std::string hay = std::string(r.name) + " " + std::string(r.description) + " " + std::string(r.category);
          std::transform(hay.begin(), hay.end(), hay.begin(),
                         [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
          if (hay.find(q) == std::string::npos) continue;
          filtered.push_back(r);
          continue;
        }
        if (cat_idx == 0) {
          // "Mantenimiento" shows the primary essentials list (matching the executive mockup)
          filtered.push_back(r);
        } else if (cat_idx >= 1 && cat_idx < 7) {
          const std::string want = kCats[cat_idx];
          const std::string rc = std::string(r.category);
          if (rc == want || (cat_idx == 5 && (rc == "Salud" || rc == "Agente"))) {
            filtered.push_back(r);
          }
        }
      }
      ui_->ab_scripts_model->set_vector(filtered);
    };

    ab->on_ab_diag_filter_changed([apply_diag_filter](int cat_idx, slint::SharedString query) {
      apply_diag_filter(cat_idx, std::string(query));
    });

    ab->on_ab_diag_copy_output([this] {
      if (!ui_) return;
      const std::string txt(ui_->main->get_ab_diag_output());
      if (!txt.empty()) SDL_SetClipboardText(txt.c_str());
    });

    ab->on_ab_login_submitted([this](slint::SharedString username,
                                     slint::SharedString password) {
      if (!ui_) return;
      const auto [host, port] = ActiveAccountServer();
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_login_error("");
      const std::string user_str(username);
      const std::string pass_str(password);
      const std::string totp_str(ui_->main->get_ab_login_totp());
      std::thread([this, alive, host, port, user_str, pass_str, totp_str] {
        auto res = account::Login(host, port, user_str, pass_str, totp_str);
        slint::invoke_from_event_loop(
            [this, alive, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                if (res.requires_2fa) {
                  ui_->main->set_ab_login_requires_2fa(true);
                }
                ui_->main->set_ab_login_error(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              ui_->main->set_ab_login_password("");
              ui_->main->set_ab_login_totp("");
              ui_->main->set_ab_login_requires_2fa(false);
              ui_->main->set_ab_login_error("");
              ui_->account_session = res.session;
              account::SaveSession(cache_path_, *ui_->account_session);
              SyncAccountMainBadge();
              RenderAddressBook();
              RefreshAddressBook();
            });
      }).detach();
    });

    ab->on_ab_logout_requested([this] {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      std::thread([host, port, token] {
        account::Logout(host, port, token);
      }).detach();
      account::ClearSession(cache_path_);
      ui_->account_session.reset();
      ui_->account_folders.clear();
      ui_->account_technicians.clear();
      ui_->ab_selected_folder_id = 0;
      ui_->ab_share_folder_id = 0;
      SyncAccountMainBadge();
      ui_->main->set_ab_share_modal_open(false);
      ui_->main->set_ab_device_modal_open(false);
      ui_->main->set_ab_folder_modal_open(false);
      ui_->main->set_ab_error_text("");
    });

    ab->on_ab_refresh_requested([this] { RefreshAddressBook(); });

    ab->on_ab_select_folder([this](int folder_id) {
      if (!ui_) return;
      ui_->ab_selected_folder_id = folder_id;
      RenderAddressBook();
    });
    ab->on_ab_toggle_show_offline([this](bool show) {
      if (!ui_) return;
      ui_->ab_show_offline = show;
      RenderAddressBook();
    });

    ab->on_ab_search_changed([this](slint::SharedString query) {
      if (!ui_) return;
      ui_->ab_search_query = std::string(query);
      RenderAddressBook();
    });

    ab->on_ab_connect_device([this](int device_row_id) {
      ConnectFromAddressBook(device_row_id);
    });

    ab->on_ab_toggle_favorite([this](int device_row_id, bool favorite) {
      if (!ui_) return;
      std::string dev_id_str;
      for (auto& f : ui_->account_folders) {
        for (auto& d : f.devices) {
          if (d.id == device_row_id) {
            d.is_favorite = favorite;
            dev_id_str = d.device_id;
          }
        }
      }
      if (config_center_ && !dev_id_str.empty()) {
        config_center_->SetFavoriteDeviceId(dev_id_str, favorite);
      }
      ui_->recent_model_signature.clear();
      RenderAddressBook();
      if (!ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      std::thread([host, port, token, device_row_id, favorite] {
        account::SetDeviceFavorite(host, port, token, device_row_id, favorite);
      }).detach();
    });

    ab->on_ab_save_folder([this](int folder_id, int parent_id, slint::SharedString name) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string name_str(name);
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_error_text("");
      std::thread([this, alive, host, port, token, folder_id, parent_id, name_str] {
        auto res = folder_id == 0
                       ? account::CreateFolder(host, port, token, name_str, parent_id > 0 ? parent_id : 0)
                       : account::RenameFolder(host, port, token, folder_id,
                                               name_str);
        slint::invoke_from_event_loop(
            [this, alive, folder_id, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                ui_->main->set_ab_error_text(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              ui_->main->set_ab_folder_modal_open(false);
              if (folder_id == 0 && res.created_id > 0) {
                ui_->ab_selected_folder_id = res.created_id;
              }
              RefreshAddressBook();
            });
      }).detach();
    });

    // Helper lambda to run a remote command and poll until completion (up to 35s)
    auto run_remote_cmd_async = [this](const std::string& dev_id,
                                       const std::string& cmd_type,
                                       const std::string& cmd_arg,
                                       std::function<void(bool ok, const std::string& output)> cb) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      auto alive = ui_->account_alive;
      std::thread([alive, host, port, token, dev_id, cmd_type, cmd_arg, cb = std::move(cb)]() mutable {
        auto enq = account::EnqueueRemoteCommand(host, port, token, dev_id, cmd_type, cmd_arg);
        if (!enq.ok || enq.created_id <= 0) {
          slint::invoke_from_event_loop([alive, cb = std::move(cb), err = enq.error.code]() {
            if (!alive->load()) return;
            cb(false, "Error al enviar comando: " + (err.empty() ? "sin respuesta" : err));
          });
          return;
        }
        const int64_t cid = enq.created_id;
        for (int attempt = 0; attempt < 360; ++attempt) {
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
          if (!alive->load()) return;
          auto cmds = account::FetchDeviceCommands(host, port, token, dev_id);
          for (const auto& c : cmds) {
            if (c.id == cid && (c.status == "completed" || c.status == "failed")) {
              const bool ok = (c.status == "completed");
              const std::string out = c.output;
              slint::invoke_from_event_loop([alive, cb = std::move(cb), ok, out]() {
                if (!alive->load()) return;
                cb(ok, out);
              });
              return;
            }
          }
        }
        slint::invoke_from_event_loop([alive, cb = std::move(cb)]() {
          if (!alive->load()) return;
          cb(false, "Tiempo de espera agotado: el equipo remoto no respondió a tiempo.");
        });
      }).detach();
    };

    ab->on_ab_open_diag_device([this, apply_diag_filter](slint::SharedString dev_id, slint::SharedString dev_name) {
      if (!ui_ || !ui_->account_session) return;
      const std::string did(dev_id);
      const std::string dname(dev_name);
      ui_->main->set_ab_diag_device_id(dev_id);
      ui_->main->set_ab_diag_device_name(dev_name);
      ui_->main->set_ab_diag_output(UiText("Listo. Selecciona una acción rápida, un script o escribe un comando."));
      ui_->main->set_ab_diag_busy(false);
      // Populate executive KPI cards from cached telemetry
      std::string metrics;
      int cpu_pct = 0;
      int ram_pct = 0;
      int disk_pct = 0;
      std::string ram_detail = "—";
      std::string disk_detail = "—";
      std::string os_name = "Sin telemetría";
      std::string app_ver;
      std::string hostname = dname;
      std::string user_ip;
      for (const auto& f : ui_->account_folders) {
        for (const auto& d : f.devices) {
          if (d.device_id == did && d.has_telemetry) {
            cpu_pct = static_cast<int>(d.cpu_percent + 0.5);
            ram_pct = d.ram_percent;
            disk_pct = d.disk_percent;
            if (d.ram_total_mb > 0) {
              char buf[64];
              std::snprintf(buf, sizeof(buf), "%.1f / %.1f GB (%d%%)",
                            static_cast<double>(d.ram_used_mb) / 1024.0,
                            static_cast<double>(d.ram_total_mb) / 1024.0,
                            d.ram_percent);
              ram_detail = buf;
            } else {
              ram_detail = std::to_string(d.ram_percent) + "%";
            }
            if (d.disk_total_gb > 0.0) {
              char buf[64];
              std::snprintf(buf, sizeof(buf), "%.0f / %.0f GB (%d%%)",
                            d.disk_used_gb, d.disk_total_gb, d.disk_percent);
              disk_detail = buf;
            } else {
              disk_detail = std::to_string(d.disk_percent) + "%";
            }
            os_name = d.os_name.empty() ? "Desconocido" : d.os_name;
            app_ver = d.app_version;
            if (!d.hostname.empty()) hostname = d.hostname;
            if (!d.logged_user.empty()) user_ip = d.logged_user;
            if (!d.ip_local.empty()) {
              if (!user_ip.empty()) user_ip += " · ";
              user_ip += "IP " + d.ip_local;
            }
            metrics = os_name;
            if (!d.app_version.empty()) metrics += " · v" + d.app_version;
            metrics += " · CPU " + std::to_string(cpu_pct) + "%";
            break;
          }
        }
      }
      ui_->main->set_ab_diag_cpu_pct(cpu_pct);
      ui_->main->set_ab_diag_ram_pct(ram_pct);
      ui_->main->set_ab_diag_ram_detail(UiText(ram_detail));
      ui_->main->set_ab_diag_disk_pct(disk_pct);
      ui_->main->set_ab_diag_disk_detail(UiText(disk_detail));
      int diag_os_kind = 1; // 1=Windows, 2=macOS, 3=Linux
      {
        std::string os_low = os_name;
        std::transform(os_low.begin(), os_low.end(), os_low.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (os_low.find("mac") != std::string::npos || os_low.find("darwin") != std::string::npos ||
            os_low.find("os x") != std::string::npos) {
          diag_os_kind = 2;
        } else if (os_low.find("linux") != std::string::npos ||
                   os_low.find("ubuntu") != std::string::npos ||
                   os_low.find("debian") != std::string::npos) {
          diag_os_kind = 3;
        }
      }
      auto build_native_diag_rows = [](int os_k) {
        std::vector<ui::AbScriptRow> rows;
        auto add = [&](const char* name, const char* desc, const char* cat, const char* engine,
                       const char* cmd_type, const char* cmd_text, uint32_t rgb, int icon_k, bool warn) {
          const slint::Color col = slint::Color::from_rgb_uint8(
              static_cast<uint8_t>((rgb >> 16) & 0xFF),
              static_cast<uint8_t>((rgb >> 8) & 0xFF),
              static_cast<uint8_t>(rgb & 0xFF));
          rows.push_back({UiText(name), UiText(desc), UiText(cat), UiText(engine),
                          UiText(cmd_type), UiText(cmd_text), col, icon_k, warn});
        };
        if (os_k == 2) {
          // Native macOS (Zsh / Bash)
          add("Mantención completa macOS",
              "Limpia cachés de usuario, logs antiguos y vacía caché DNS para liberar espacio.",
              "Mantenimiento", "Zsh / Bash", "maint_full", "", 0x0ea5e9, 0, false);
          add("Analizar carpetas pesadas",
              "Muestra espacio libre en APFS y las carpetas más pesadas dentro del usuario.",
              "Disco", "Zsh / Bash", "bash",
              "echo '=== ESPACIO EN DISCOS ==='; df -h /; echo ''; echo '=== CARPETAS MAS PESADAS ($HOME) ==='; du -sh \"$HOME\"/* 2>/dev/null | sort -hr | head -n 12",
              0xf59e0b, 1, false);
          add("Vaciar caché DNS (macOS)",
              "Refresca la resolución DNS del sistema usando dscacheutil.",
              "Red", "Zsh / Bash", "bash",
              "dscacheutil -flushcache 2>/dev/null; echo '[OK] Caché DNS vaciada en macOS.'",
              0x10b981, 2, false);
          add("Diagnóstico Red / Wi-Fi / IPs",
              "Muestra interfaces activas, direcciones IP locales y configuración de red.",
              "Red", "Zsh / Bash", "diag_net", "", 0x0284c7, 2, false);
          add("Estado de impresoras (CUPS)",
              "Lista impresoras instaladas y trabajos pendientes en cola de impresión.",
              "Impresión", "Zsh / Bash", "bash",
              "echo '=== IMPRESORAS ==='; lpstat -p 2>&1; echo ''; echo '=== COLA ACTIVA ==='; lpstat -o 2>&1 || echo 'Sin trabajos pendientes'",
              0x8b5cf6, 3, false);
          add("Programas en ejecución / congelados",
              "Detecta aplicaciones abiertas y congeladas en macOS (estado T/U o CPU bloqueada) para reiniciarlas.",
              "Sistema", "Zsh / Bash", "bash",
              "echo '=== PROGRAMAS EN EJECUCION (macOS) ==='; ps -axo pid,stat,pcpu,pmem,comm | awk 'NR==1{printf \"%-7s %-9s %-6s %-6s %s\\n\",\"PID\",\"ESTADO\",\"CPU%\",\"RAM%\",\"PROGRAMA\"; next} $5 ~ /\\.app\\/Contents\\/MacOS\\// || $2 ~ /[TUZ]/ || $3+0 >= 25.0 { n=$5; sub(/^.*\\//,\"\",n); st=($2 ~ /[TUZ]/ || $3+0 >= 95.0)?\"CONGELADO\":\"OK\"; printf \"%-7s %-9s %-6s %-6s %s\\n\",$1,st,$3,$4,n }' | head -n 22",
              0xf43f5e, 4, false);
          add("Destrabar programas congelados",
              "Fuerza el cierre y reinicia automáticamente cualquier aplicación congelada en macOS.",
              "Sistema", "Zsh / Bash", "bash",
              "HUNG=$(ps -axo pid,stat,comm | awk '$2 ~ /[TU]/ && $3 ~ /\\.app\\/Contents\\/MacOS\\// {print $1 \"|\" $3}'); if [ -z \"$HUNG\" ]; then echo '[OK] No se detectaron aplicaciones congeladas en macOS.'; else echo \"$HUNG\" | while IFS='|' read -r PID CMD; do NAME=$(basename \"$CMD\"); APP=$(echo \"$CMD\" | sed 's/\\.app\\/.*/.app/'); echo \"[!] Forzando cierre de $NAME (PID $PID)...\"; kill -9 \"$PID\" 2>/dev/null || true; sleep 1; if [ -d \"$APP\" ]; then open \"$APP\" 2>/dev/null && echo \"[OK] $NAME reiniciado correctamente.\"; else echo \"[OK] $NAME cerrado correctamente.\"; fi; done; fi",
              0xef4444, 6, true);
          add("Top procesos (CPU / RAM)",
              "Muestra los 15 procesos con mayor consumo de CPU y memoria en tiempo real.",
              "Sistema", "Zsh / Bash", "diag_processes", "", 0xec4899, 4, false);
          add("Salud de disco (SMART) y batería",
              "Consulta estado SMART del disco y ciclos/condición de la batería (MacBook).",
              "Salud", "Zsh / Bash", "bash",
              "echo '=== SALUD DISCO (SMART) ==='; diskutil info / | grep -E 'Device / Media Name|File System|SMART Status|Disk Size|Container Free Space'; echo ''; echo '=== BATERIA ==='; pmset -g batt 2>/dev/null || true; system_profiler SPPowerDataType 2>/dev/null | grep -E 'Cycle Count|Condition|Maximum Capacity' || true",
              0x22c55e, 1, false);
          add("Reiniciar Finder y Dock",
              "Reinicia Finder y el Dock sin cerrar aplicaciones abiertas ni reiniciar el Mac.",
              "Sistema", "Zsh / Bash", "bash",
              "killall Finder Dock 2>/dev/null; echo '[OK] Finder y Dock reiniciados correctamente.'",
              0x6366f1, 6, true);
          add("Test de conectividad (Ping 8.8.8.8)",
              "Verifica latencia y pérdida de paquetes hacia Internet (4 paquetes).",
              "Red", "Zsh / Bash", "diag_ping", "8.8.8.8", 0x14b8a6, 2, false);
          add("Info de hardware y macOS",
              "Versión exacta de macOS, arquitectura, tiempo encendido y espacio raíz.",
              "Sistema", "Zsh / Bash", "diag_sysinfo", "", 0x3b82f6, 5, false);
          add("Actualizar agente Torobyte",
              "Descarga e instala silenciosamente la última versión disponible en este Mac.",
              "Agente", "Agente", "remote_update", "", 0x0ea5e9, 7, true);
        } else if (os_k == 3) {
          // Native Linux (Bash)
          add("Espacio en discos y memoria",
              "Muestra uso de particiones montadas y memoria RAM/Swap disponible.",
              "Disco", "Bash", "bash", "df -h; echo ''; free -h", 0xf59e0b, 1, false);
          add("Top procesos (CPU / RAM)",
              "Muestra los 15 procesos con mayor consumo en el equipo Linux.",
              "Sistema", "Bash", "diag_processes", "", 0xec4899, 4, false);
          add("Diagnóstico Red / IPs",
              "Lista interfaces de red e IPs activas.",
              "Red", "Bash", "diag_net", "", 0x0284c7, 2, false);
          add("Info del sistema y servicios fallidos",
              "Kernel, uptime y unidades systemd con fallo.",
              "Sistema", "Bash", "bash",
              "uname -a; uptime; systemctl --failed --no-pager 2>/dev/null || true",
              0x3b82f6, 5, false);
        } else {
          // Native Windows (PowerShell / CMD)
          add("Mantención completa Windows",
              "Limpia temporales, Prefetch, Papelera, caché DNS/ARP y verifica Spooler.",
              "Mantenimiento", "PowerShell", "maint_full", "", 0x0ea5e9, 0, false);
          add("Espacio en todos los discos",
              "Lista todas las unidades locales con espacio usado y libre en GB.",
              "Disco", "PowerShell", "powershell",
              "Get-PSDrive -PSProvider FileSystem | Where-Object {$_.Used -ne $null} | Select-Object Name,@{N='Usado_GB';E={[math]::Round($_.Used/1GB,1)}},@{N='Libre_GB';E={[math]::Round($_.Free/1GB,1)}} | Format-Table -AutoSize",
              0xf59e0b, 1, false);
          add("Vaciar caché DNS (Flush DNS)",
              "Limpia la caché de resolución de nombres con ipconfig /flushdns.",
              "Red", "CMD", "shell", "ipconfig /flushdns", 0x10b981, 2, false);
          add("Reiniciar Spooler de impresión",
              "Reinicia la cola de impresión de Windows para destrabar documentos atascados.",
              "Impresión", "PowerShell", "powershell",
              "Restart-Service -Name Spooler -Force; Get-Service Spooler | Format-Table Name,Status,StartType -AutoSize",
              0x8b5cf6, 3, true);
          add("Diagnóstico Red / IPs",
              "Muestra adaptadores de red, IPs, puerta de enlace y servidores DNS.",
              "Red", "CMD", "diag_net", "", 0x0284c7, 2, false);
          add("Programas en ejecución / congelados",
              "Detecta aplicaciones en ejecución y marca cuáles están congeladas (sin responder) con su PID y RAM.",
              "Sistema", "PowerShell", "powershell",
              "$ps=Get-Process | Where-Object {$_.MainWindowHandle -ne 0 -or $_.WS -gt 80MB} | Sort-Object @{E={$_.Responding}},@{E={$_.WS};Descending=$true} | Select-Object -First 20; $f=@($ps | Where-Object {-not $_.Responding}).Count; Write-Output \"=== PROGRAMAS EN EJECUCION ($($ps.Count) listados | $f congelados) ===\"; $ps | Select-Object @{N='PID';E={$_.Id}},@{N='Programa';E={$_.ProcessName}},@{N='Estado';E={if($_.Responding){'OK'}else{'CONGELADO'}}},@{N='RAM_MB';E={[math]::Round($_.WS/1MB,1)}},@{N='Ventana';E={$_.MainWindowTitle}} | Format-Table -AutoSize",
              0xf43f5e, 4, false);
          add("Destrabar programas congelados",
              "Detecta programas sin responder, fuerza su cierre y los vuelve a abrir automáticamente.",
              "Sistema", "PowerShell", "powershell",
              "$hung=@(Get-Process | Where-Object {$_.MainWindowHandle -ne 0 -and -not $_.Responding}); if($hung.Count -eq 0){Write-Output '[OK] No se detectaron programas congelados o sin responder.'}else{foreach($p in $hung){$exe='';try{$exe=$p.Path}catch{}; Write-Output \"[!] Forzando cierre de $($p.ProcessName) (PID $($p.Id))...\"; Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 700; if($exe -and (Test-Path $exe)){Start-Process -FilePath $exe -ErrorAction SilentlyContinue; Write-Output \"[OK] $($p.ProcessName) reiniciado correctamente.\"}else{Write-Output \"[OK] $($p.ProcessName) cerrado correctamente.\"}}}",
              0xef4444, 6, true);
          add("Top procesos (CPU / RAM)",
              "Muestra los 15 procesos con mayor uso de CPU y memoria RAM en tiempo real.",
              "Sistema", "PowerShell", "diag_processes", "", 0xec4899, 4, false);
          add("Servicios automáticos caídos",
              "Detecta servicios configurados en inicio automático que estén detenidos.",
              "Sistema", "PowerShell", "powershell",
              "$s=Get-Service | Where-Object {$_.StartType -eq 'Automatic' -and $_.Status -ne 'Running'} | Select-Object -First 15 Name,DisplayName,Status; if($s){$s | Format-Table -AutoSize}else{Write-Output '[OK] Todos los servicios automáticos están activos.'}",
              0xf97316, 5, false);
          add("Verificar salud de Windows (DISM)",
              "Ejecuta DISM /CheckHealth para detectar archivos de sistema dañados.",
              "Salud", "PowerShell", "powershell",
              "DISM /Online /Cleanup-Image /CheckHealth", 0x22c55e, 5, false);
          add("Reiniciar Explorador de Windows",
              "Reinicia la barra de tareas y escritorio sin cerrar los programas abiertos.",
              "Sistema", "PowerShell", "powershell",
              "Stop-Process -Name explorer -Force; Start-Process explorer; Write-Output '[OK] Explorador de Windows reiniciado.'",
              0x6366f1, 6, true);
          add("Test de conectividad (Ping 8.8.8.8)",
              "Verifica latencia y pérdida de paquetes hacia Internet (4 paquetes).",
              "Red", "CMD", "diag_ping", "8.8.8.8", 0x14b8a6, 2, false);
          add("Info del sistema Windows",
              "Edición, compilación, memoria física y fabricante del equipo.",
              "Sistema", "CMD", "diag_sysinfo", "", 0x3b82f6, 5, false);
          add("Actualizar agente Torobyte",
              "Descarga e instala silenciosamente la última versión disponible en este PC.",
              "Agente", "Agente", "remote_update", "", 0x0ea5e9, 7, true);
        }
        return rows;
      };
      ui_->main->set_ab_diag_os_name(UiText(os_name));
      ui_->main->set_ab_diag_os_kind(diag_os_kind);
      ui_->main->set_ab_diag_shell_mode(diag_os_kind == 1 ? 0 : 2);
      ui_->main->set_ab_diag_cat_index(0);
      ui_->main->set_ab_diag_search_query("");
      ui_->main->set_ab_diag_exec_status(0);
      ui_->main->set_ab_diag_exec_progress(0);
      ui_->main->set_ab_diag_exec_title("");
      ui_->main->set_ab_diag_report_open(false);
      ui_->ab_diag_visual_model->set_vector({});
      ui_->main->set_ab_diag_visual_rows(ui_->ab_diag_visual_model);
      ui_->main->set_ab_diag_app_version(UiText(app_ver));
      ui_->main->set_ab_diag_hostname(UiText(hostname));
      ui_->main->set_ab_diag_user_ip(UiText(user_ip));
      ui_->main->set_ab_diag_metrics_text(UiText(metrics));
      ui_->ab_all_diag_rows = build_native_diag_rows(diag_os_kind);
      ui_->ab_scripts_model->set_vector(ui_->ab_all_diag_rows);
      ui_->main->set_ab_diag_modal_open(true);
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      auto alive = ui_->account_alive;
      std::thread([this, alive, host, port, token, diag_os_kind, build_native_diag_rows, apply_diag_filter] {
        auto scripts = account::FetchSavedScripts(host, port, token);
        slint::invoke_from_event_loop([this, alive, scripts = std::move(scripts), diag_os_kind, build_native_diag_rows, apply_diag_filter] {
          if (!alive->load() || !ui_) return;
          auto parse_hex_color = [](const std::string& hex) -> slint::Color {
            uint32_t rgb = 0x0ea5e9;
            if (hex.size() == 7 && hex[0] == '#') {
              try { rgb = static_cast<uint32_t>(std::stoul(hex.substr(1), nullptr, 16)); } catch (...) {}
            }
            return slint::Color::from_rgb_uint8(
                static_cast<uint8_t>((rgb >> 16) & 0xFF),
                static_cast<uint8_t>((rgb >> 8) & 0xFF),
                static_cast<uint8_t>(rgb & 0xFF));
          };
          auto engine_for = [](const std::string& ct, int os_k) -> std::string {
            if (ct == "powershell") return "PowerShell";
            if (ct == "bash") return os_k == 2 ? "Zsh / Bash" : "Bash";
            if (ct == "shell" || ct == "cmd") return os_k == 1 ? "CMD" : "Shell";
            if (ct == "remote_update") return "Agente";
            return os_k == 2 ? "Zsh / Bash" : (os_k == 3 ? "Bash" : "PowerShell");
          };
          const std::string want_os = (diag_os_kind == 2) ? "macos" : (diag_os_kind == 3 ? "linux" : "windows");
          std::vector<ui::AbScriptRow> rows;
          if (!scripts.empty()) {
            bool eq_en = false, pr_en = false, rd_en = false;
            // Use the technician's cloud-synced Diagnostics Center catalog!
            for (const auto& s : scripts) {
              if (!s.enabled) continue;
              std::string os_t = s.os_target;
              std::transform(os_t.begin(), os_t.end(), os_t.begin(),
                             [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
              if (!os_t.empty() && os_t != "all" && os_t != want_os) continue;
              std::string ct = s.command_type;
              std::transform(ct.begin(), ct.end(), ct.begin(),
                             [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
              if (ct == "diag_sysinfo" || ct == "diag_sys") eq_en = true;
              if (ct == "diag_processes" || ct == "diag_top") pr_en = true;
              if (ct == "diag_net") rd_en = true;
              if (os_t == "all") {
                if (diag_os_kind != 1 && ct == "powershell") continue;
                if (diag_os_kind == 1 && ct == "bash") continue;
              }
              const std::string desc = s.description.empty() ? s.command_text : s.description;
              const std::string cat = s.category.empty() ? "Personalizado" : s.category;
              rows.push_back({UiText(s.name), UiText(desc), UiText(cat),
                              UiText(engine_for(ct, diag_os_kind)),
                              UiText(s.command_type), UiText(s.command_text),
                              parse_hex_color(s.color_hex), s.icon_kind, s.warn_confirm});
            }
            ui_->main->set_ab_diag_tab_equipo_enabled(eq_en);
            ui_->main->set_ab_diag_tab_procesos_enabled(pr_en);
            ui_->main->set_ab_diag_tab_red_enabled(rd_en);
          } else {
            ui_->main->set_ab_diag_tab_equipo_enabled(true);
            ui_->main->set_ab_diag_tab_procesos_enabled(true);
            ui_->main->set_ab_diag_tab_red_enabled(true);
            rows = build_native_diag_rows(diag_os_kind);
          }
          ui_->ab_all_diag_rows = std::move(rows);
          apply_diag_filter(ui_->main->get_ab_diag_cat_index(),
                            std::string(ui_->main->get_ab_diag_search_query()));
        });
      }).detach();
    });

    ab->on_ab_run_diag_command([this, run_remote_cmd_async](slint::SharedString dev_id,
                                                            slint::SharedString cmd_type,
                                                            slint::SharedString cmd_arg) {
      if (!ui_) return;
      ui_->main->set_ab_diag_busy(true);
      ui_->main->set_ab_diag_exec_status(1);
      ui_->main->set_ab_diag_exec_progress(35);
      std::string exec_title(ui_->main->get_ab_diag_exec_title());
      if (exec_title.empty() || exec_title == std::string(cmd_type)) {
        exec_title = FriendlyDiagCommandName(std::string(cmd_type), std::string(cmd_arg));
        ui_->main->set_ab_diag_exec_title(UiText(exec_title));
      }
      // Record live activity entry in "Últimas actividades en el equipo"
      const std::time_t now_t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
      std::tm tmv{};
#ifdef _WIN32
      localtime_s(&tmv, &now_t);
#else
      localtime_r(&now_t, &tmv);
#endif
      char tbuf[32]{};
      std::snprintf(tbuf, sizeof(tbuf), "Hoy, %02d:%02d", tmv.tm_hour, tmv.tm_min);
      ui_->ab_diag_activities.insert(
          ui_->ab_diag_activities.begin(),
          {UiText(exec_title), UiText("En curso…"), UiText(tbuf), 1});
      if (ui_->ab_diag_activities.size() > 3) ui_->ab_diag_activities.resize(3);
      ui_->ab_diag_activities_model->set_vector(ui_->ab_diag_activities);

      ui_->main->set_ab_diag_output(UiText("Ejecutando comando en segundo plano en el equipo remoto…"));
      auto alive = ui_->account_alive;
      std::thread([this, alive] {
        std::this_thread::sleep_for(std::chrono::milliseconds(900));
        slint::invoke_from_event_loop([this, alive] {
          if (alive->load() && ui_ && ui_->main->get_ab_diag_busy() &&
              ui_->main->get_ab_diag_exec_progress() < 75) {
            ui_->main->set_ab_diag_exec_progress(75);
          }
        });
      }).detach();
      run_remote_cmd_async(std::string(dev_id), std::string(cmd_type), std::string(cmd_arg),
                           [this](bool ok, const std::string& output) {
                             if (!ui_) return;
                             ui_->main->set_ab_diag_busy(false);
                             ui_->main->set_ab_diag_exec_status(ok ? 2 : 3);
                             ui_->main->set_ab_diag_exec_progress(100);
                             if (!ui_->ab_diag_activities.empty()) {
                               ui_->ab_diag_activities[0].status_label = UiText(ok ? "Completado" : "Error");
                               ui_->ab_diag_activities[0].status_kind = ok ? 2 : 3;
                               ui_->ab_diag_activities_model->set_vector(ui_->ab_diag_activities);
                             }
                             std::string clean_out = output;
                             const size_t jpos = clean_out.find("TOROBYTE_MAINT_JSON:");
                             if (jpos != std::string::npos) {
                               const size_t jstart = jpos + 20;
                               const size_t jend = clean_out.find('\n', jstart);
                               const std::string jstr = clean_out.substr(
                                   jstart, jend == std::string::npos ? std::string::npos : jend - jstart);
                               clean_out.erase(jpos, jend == std::string::npos ? std::string::npos : (jend - jpos + 1));
                               auto rep = nlohmann::json::parse(jstr, nullptr, false);
                               if (rep.is_object()) {
                                 const double freed_mb = rep.value("freed_mb", 0.0);
                                 char fbuf[64]{};
                                 if (freed_mb >= 1024.0) {
                                   std::snprintf(fbuf, sizeof(fbuf), "+%.2f GB", freed_mb / 1024.0);
                                 } else {
                                   std::snprintf(fbuf, sizeof(fbuf), "+%.1f MB", freed_mb);
                                 }
                                 const double free_gb = rep.value("free_gb", 0.0);
                                 const int disk_pct = rep.value("disk_pct", 0);
                                 char dbuf[64]{};
                                 std::snprintf(dbuf, sizeof(dbuf), "%.1f GB (%d%% usado)", free_gb, disk_pct);
                                 int ok_cnt = 0, tot_cnt = 0;
                                 std::string steps_summary;
                                 if (rep.contains("steps") && rep["steps"].is_array()) {
                                   for (const auto& st : rep["steps"]) {
                                     ++tot_cnt;
                                     const bool sok = st.value("ok", true);
                                     if (sok) ++ok_cnt;
                                     if (!steps_summary.empty()) steps_summary += "   ";
                                     steps_summary += (sok ? "✓ " : "⚠ ") + st.value("name", std::string{}) +
                                                      " (" + st.value("detail", std::string{"OK"}) + ")";
                                   }
                                 }
                                 std::string startup_summary;
                                 if (rep.contains("startup") && rep["startup"].is_array()) {
                                   for (const auto& sitem : rep["startup"]) {
                                     if (!sitem.is_string()) continue;
                                     if (!startup_summary.empty()) startup_summary += " · ";
                                     startup_summary += sitem.get<std::string>();
                                   }
                                 }
                                 ui_->main->set_ab_diag_report_freed(UiText(fbuf));
                                 ui_->main->set_ab_diag_report_free_disk(UiText(dbuf));
                                 ui_->main->set_ab_diag_report_tasks(
                                     UiText(std::to_string(ok_cnt) + " / " + std::to_string(tot_cnt) + " OK"));
                                 ui_->main->set_ab_diag_report_steps(UiText(steps_summary));
                                 ui_->main->set_ab_diag_report_startup(UiText(startup_summary));
                                 ui_->main->set_ab_diag_report_open(true);
                               }
                             }
                              // Parse interactive visual JSON markers (Equipo / Procesos / Red)
                              std::vector<ui::AbDiagVisualRow> vis_rows;
                              auto extract_marker = [&](const char* marker) -> nlohmann::json {
                                const size_t p = clean_out.find(marker);
                                if (p == std::string::npos) return {};
                                const size_t s = p + std::strlen(marker);
                                const size_t e = clean_out.find('\n', s);
                                const std::string jstr = clean_out.substr(s, e == std::string::npos ? std::string::npos : e - s);
                                clean_out.erase(p, e == std::string::npos ? std::string::npos : (e - p + 1));
                                return nlohmann::json::parse(jstr, nullptr, false);
                              };
                              if (auto sj = extract_marker("TOROBYTE_SYS_JSON:"); sj.is_object()) {
                                vis_rows.push_back({UiText("Sistema Operativo"), UiText(sj.value("os", std::string("—"))), UiText("SO"), 1, -1, UiText(""), UiText(""), UiText("")});
                                const std::string model = sj.value("model", std::string(""));
                                const std::string hname = sj.value("hostname", std::string("—"));
                                vis_rows.push_back({UiText("Equipo / Modelo"), UiText(model.empty() ? hname : (hname + " · " + model)), UiText(""), 0, -1, UiText(""), UiText(""), UiText("")});
                                vis_rows.push_back({UiText("Procesador (CPU)"), UiText(sj.value("cpu", std::string("—"))), UiText(""), 0, -1, UiText(""), UiText(""), UiText("")});
                                char rbuf[128]{};
                                const double ru = sj.value("ram_used_gb", 0.0);
                                const double rt = sj.value("ram_total_gb", 0.0);
                                if (ru > 0.0) std::snprintf(rbuf, sizeof(rbuf), "%.1f GB usados de %.1f GB · Encendido: %s", ru, rt, sj.value("uptime", std::string("—")).c_str());
                                else std::snprintf(rbuf, sizeof(rbuf), "%.1f GB totales · Encendido: %s", rt, sj.value("uptime", std::string("—")).c_str());
                                vis_rows.push_back({UiText("Memoria RAM y Actividad"), UiText(rbuf), UiText("OK"), 1, -1, UiText(""), UiText(""), UiText("")});
                                if (sj.contains("disks") && sj["disks"].is_array()) {
                                  for (const auto& dk : sj["disks"]) {
                                    if (!dk.is_object()) continue;
                                    const int pct = dk.value("pct", 0);
                                    char dbuf[128]{};
                                    std::snprintf(dbuf, sizeof(dbuf), "%.1f GB libres de %.1f GB (%d%% usado)",
                                                  dk.value("free_gb", 0.0), dk.value("total_gb", 0.0), pct);
                                    vis_rows.push_back({UiText("Disco " + dk.value("name", std::string(""))), UiText(dbuf),
                                                        UiText(std::to_string(pct) + "%"), pct >= 90 ? 2 : 1, pct,
                                                        UiText(""), UiText(""), UiText("")});
                                  }
                                }
                              } else if (auto pj = extract_marker("TOROBYTE_PROC_JSON:"); pj.is_object() && pj.contains("items") && pj["items"].is_array()) {
                                const bool is_win = pj.value("os", std::string("Windows")).find("Win") != std::string::npos;
                                for (const auto& pr : pj["items"]) {
                                  if (!pr.is_object()) continue;
                                  const int pid = pr.value("pid", 0);
                                  const std::string pname = pr.value("name", std::string("proceso"));
                                  const std::string st = pr.value("status", std::string("OK"));
                                  const bool frozen = (st == "CONGELADO");
                                  char sbuf[128]{};
                                  std::snprintf(sbuf, sizeof(sbuf), "PID %d · RAM %.1f MB · CPU %.1f",
                                                pid, pr.value("ram_mb", 0.0), pr.value("cpu", 0.0));
                                  const std::string kill_type = is_win ? "powershell" : "bash";
                                  const std::string kill_cmd = is_win
                                      ? ("Stop-Process -Id " + std::to_string(pid) + " -Force; Write-Output '[OK] Proceso cerrado (PID " + std::to_string(pid) + ").'")
                                      : ("kill -9 " + std::to_string(pid) + " && echo '[OK] Proceso cerrado (PID " + std::to_string(pid) + ").'");
                                  vis_rows.push_back({UiText(pname), UiText(sbuf), UiText(frozen ? "CONGELADO" : "OK"),
                                                      frozen ? 2 : 1, -1, UiText("✕ Cerrar"),
                                                      UiText(kill_type), UiText(kill_cmd)});
                                }
                              } else if (auto nj = extract_marker("TOROBYTE_NET_JSON:"); nj.is_object() && nj.contains("adapters") && nj["adapters"].is_array()) {
                                for (const auto& ad : nj["adapters"]) {
                                  if (!ad.is_object()) continue;
                                  const std::string title = ad.value("name", std::string("Adaptador")) + " · " + ad.value("ip", std::string("—"));
                                  const std::string sub = "GW: " + ad.value("gw", std::string("—")) +
                                                          " · DNS: " + ad.value("dns", std::string("—")) +
                                                          (ad.value("mac", std::string("")).empty() ? "" : (" · MAC: " + ad.value("mac", std::string(""))));
                                  vis_rows.push_back({UiText(title), UiText(sub), UiText(ad.value("status", std::string("Up"))),
                                                      1, -1, UiText(""), UiText(""), UiText("")});
                                }
                              }
                              ui_->ab_diag_visual_model->set_vector(std::move(vis_rows));
                              ui_->main->set_ab_diag_visual_rows(ui_->ab_diag_visual_model);
                              ui_->main->set_ab_diag_output(
                                  UiText(clean_out.empty()
                                             ? (ok ? "✓ Comando completado sin salida." : "Error al ejecutar comando.")
                                             : clean_out));
                           });
    });

    auto browse_remote_files = [this, run_remote_cmd_async](const std::string& path_str) {
      if (!ui_ || ui_->ab_files_device_id.empty()) return;
      ui_->main->set_ab_files_busy(true);
      ui_->main->set_ab_files_status_text(UiText("Cargando carpeta remota en segundo plano…"));
      run_remote_cmd_async(ui_->ab_files_device_id, "fs_list", path_str,
                           [this](bool ok, const std::string& output) {
                             if (!ui_) return;
                             ui_->main->set_ab_files_busy(false);
                             if (!ok) {
                               ui_->main->set_ab_files_status_text(UiText(output));
                               return;
                             }
                             auto j = nlohmann::json::parse(output, nullptr, false);
                             if (!j.is_object()) {
                               ui_->main->set_ab_files_status_text(UiText("Respuesta inválida del equipo remoto."));
                               return;
                             }
                             ui_->ab_files_current_path = j.value("path", "");
                             ui_->ab_files_parent_path = j.value("parent", "");
                             ui_->main->set_ab_files_current_path(UiText(ui_->ab_files_current_path));
                             if (j.contains("shortcuts") && j["shortcuts"].is_object()) {
                               for (auto& [k, v] : j["shortcuts"].items()) {
                                 if (v.is_string()) ui_->ab_files_shortcuts[k] = v.get<std::string>();
                               }
                             }
                             std::vector<ui::AbRemoteFileRow> rows;
                             if (j.contains("entries") && j["entries"].is_array()) {
                               for (const auto& e : j["entries"]) {
                                 if (!e.is_object()) continue;
                                 ui::AbRemoteFileRow r{};
                                 r.name = UiText(e.value("name", ""));
                                 r.full_path = UiText(e.value("full_path", ""));
                                 r.is_dir = e.value("is_dir", false);
                                 r.size_label = UiText(r.is_dir ? "Carpeta" : FormatShortBytes(e.value("size", int64_t{0})));
                                 r.modified_label = UiText(FormatShortEpoch(e.value("modified", int64_t{0})));
                                 rows.push_back(std::move(r));
                               }
                             }
                             ui_->ab_files_model->set_vector(rows);
                             ui_->main->set_ab_files_status_text(
                                 UiText(std::to_string(rows.size()) + " elementos en " + ui_->ab_files_current_path));
                           });
    };

    ab->on_ab_open_files_device([this, browse_remote_files](slint::SharedString dev_id,
                                                            slint::SharedString dev_name) {
      if (!ui_) return;
      ui_->ab_files_device_id = std::string(dev_id);
      ui_->ab_files_current_path.clear();
      ui_->ab_files_parent_path.clear();
      ui_->ab_files_shortcuts.clear();
      ui_->ab_files_model->set_vector({});
      ui_->main->set_ab_files_device_id(dev_id);
      ui_->main->set_ab_files_device_name(dev_name);
      ui_->main->set_ab_files_current_path("");
      ui_->main->set_ab_files_modal_open(true);
      browse_remote_files("");
    });

    ab->on_ab_files_browse([browse_remote_files](slint::SharedString path) {
      browse_remote_files(std::string(path));
    });

    ab->on_ab_files_shortcut([this, browse_remote_files](slint::SharedString key) {
      if (!ui_) return;
      const std::string k(key);
      if (k == "drives") {
        const bool is_win = ui_->ab_files_current_path.find('\\') != std::string::npos ||
                            (ui_->ab_files_current_path.size() >= 2 && ui_->ab_files_current_path[1] == ':');
        browse_remote_files(is_win ? "__DRIVES__" : "/");
        return;
      }
      auto it = ui_->ab_files_shortcuts.find(k);
      browse_remote_files(it != ui_->ab_files_shortcuts.end() ? it->second : "");
    });

    ab->on_ab_files_up([this, browse_remote_files]() {
      if (!ui_) return;
      browse_remote_files(ui_->ab_files_parent_path);
    });

    ab->on_ab_files_mkdir([this, run_remote_cmd_async, browse_remote_files](slint::SharedString folder_name) {
      if (!ui_ || ui_->ab_files_device_id.empty()) return;
      const std::string name = Trim(std::string(folder_name));
      if (name.empty()) return;
      const std::string sep = (ui_->ab_files_current_path.find('\\') != std::string::npos) ? "\\" : "/";
      std::string base = ui_->ab_files_current_path;
      while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
      const std::string full = base.empty() ? name : (base + sep + name);
      ui_->main->set_ab_files_busy(true);
      run_remote_cmd_async(ui_->ab_files_device_id, "fs_mkdir", full,
                           [this, browse_remote_files](bool ok, const std::string& out) {
                             if (!ui_) return;
                             ui_->main->set_ab_files_busy(false);
                             ui_->main->set_ab_files_mkdir_name("");
                             ui_->main->set_ab_files_status_text(UiText(out));
                             if (ok) browse_remote_files(ui_->ab_files_current_path);
                           });
    });

    ab->on_ab_files_upload([this, browse_remote_files]() {
      if (!ui_ || !ui_->account_session || ui_->ab_files_device_id.empty()) return;
      const char* chosen = tinyfd_openFileDialog("Seleccionar archivo para subir (hasta 2 GB)", "", 0, nullptr, nullptr, 0);
      if (!chosen || !*chosen) return;
      const std::filesystem::path src(chosen);
      std::error_code ec;
      const uint64_t total_sz = std::filesystem::file_size(src, ec);
      constexpr uint64_t kMaxUpload = 2ULL * 1024ULL * 1024ULL * 1024ULL;
      if (ec || total_sz > kMaxUpload) {
        ui_->main->set_ab_files_status_text(UiText("El archivo supera el límite de 2 GB o no se pudo leer."));
        return;
      }
      const std::string sep = (ui_->ab_files_current_path.find('\\') != std::string::npos) ? "\\" : "/";
      std::string base = ui_->ab_files_current_path;
      while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
      const std::string fname = src.filename().string();
      const std::string dest = base.empty() ? fname : (base + sep + fname);
      const std::string dev_id = ui_->ab_files_device_id;
      const std::string cur_dir = ui_->ab_files_current_path;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      auto alive = ui_->account_alive;

      ui_->main->set_ab_files_busy(true);
      ui_->main->set_ab_files_upload_progress(0.0f);
      ui_->main->set_ab_files_upload_label(UiText("Preparando envío de " + fname + "…"));
      ui_->main->set_ab_files_status_text(UiText("Subiendo " + fname + "…"));

      std::thread([this, alive, host, port, token, dev_id, src, dest, fname, total_sz, cur_dir, browse_remote_files]() {
        std::ifstream in(src, std::ios::binary);
        if (!in.is_open()) {
          slint::invoke_from_event_loop([this, alive]() {
            if (!alive->load() || !ui_) return;
            ui_->main->set_ab_files_busy(false);
            ui_->main->set_ab_files_upload_progress(-1.0f);
            ui_->main->set_ab_files_status_text(UiText("No se pudo abrir el archivo local."));
          });
          return;
        }
        constexpr size_t kChunkBytes = 2 * 1024 * 1024;  // 2 MB raw chunks
        std::vector<uint8_t> buf(kChunkBytes);
        uint64_t offset = 0;
        const auto t_start = std::chrono::steady_clock::now();
        bool all_ok = true;
        std::string err_msg;

        do {
          if (!alive->load()) return;
          const size_t want = static_cast<size_t>(std::min<uint64_t>(kChunkBytes, total_sz - offset));
          if (want > 0) {
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
          }
          const size_t got = want > 0 ? static_cast<size_t>(in.gcount()) : 0;
          const uint64_t next_off = offset + got;
          const bool is_final = (next_off >= total_sz);
          const std::string b64 = DesktopBase64Encode(buf.data(), got);
          nlohmann::json payload = {
              {"path", dest},
              {"offset", offset},
              {"total", total_sz},
              {"final", is_final},
              {"data_b64", b64},
          };
          auto enq = account::EnqueueRemoteCommand(host, port, token, dev_id, "fs_upload_chunk", payload.dump());
          if (!enq.ok || enq.created_id <= 0) {
            all_ok = false;
            err_msg = "Error al enviar bloque: " + enq.error.code;
            break;
          }
          bool chunk_done = false;
          for (int attempt = 0; attempt < 90; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            if (!alive->load()) return;
            auto cmds = account::FetchDeviceCommands(host, port, token, dev_id);
            for (const auto& c : cmds) {
              if (c.id == enq.created_id && (c.status == "completed" || c.status == "failed")) {
                if (c.status != "completed") {
                  all_ok = false;
                  err_msg = c.output.empty() ? "Error al escribir bloque en destino" : c.output;
                }
                chunk_done = true;
                break;
              }
            }
            if (chunk_done) break;
          }
          if (!chunk_done) {
            all_ok = false;
            err_msg = "Tiempo agotado esperando respuesta del equipo remoto.";
          }
          if (!all_ok) break;
          offset = next_off;

          const float pct = total_sz > 0 ? static_cast<float>(offset) / static_cast<float>(total_sz) : 1.0f;
          const double sec = std::max(0.2, std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count());
          const double mb_done = static_cast<double>(offset) / (1024.0 * 1024.0);
          const double mb_tot = static_cast<double>(total_sz) / (1024.0 * 1024.0);
          const double mbs = mb_done / sec;
          const int eta = mbs > 0.01 ? static_cast<int>((mb_tot - mb_done) / mbs + 0.5) : 0;
          char lbl[256];
          std::snprintf(lbl, sizeof(lbl), "Subiendo %s · %.0f%% (%.1f / %.1f MB · %.1f MB/s · ~%ds)",
                        fname.c_str(), pct * 100.0f, mb_done, mb_tot, mbs, eta);
          std::string label_str(lbl);
          slint::invoke_from_event_loop([this, alive, pct, label_str]() {
            if (!alive->load() || !ui_) return;
            ui_->main->set_ab_files_upload_progress(pct);
            ui_->main->set_ab_files_upload_label(UiText(label_str));
          });
        } while (offset < total_sz);

        slint::invoke_from_event_loop([this, alive, all_ok, err_msg, fname, cur_dir, browse_remote_files]() {
          if (!alive->load() || !ui_) return;
          ui_->main->set_ab_files_busy(false);
          ui_->main->set_ab_files_upload_progress(-1.0f);
          ui_->main->set_ab_files_upload_label("");
          if (all_ok) {
            ui_->main->set_ab_files_status_text(UiText("✓ Archivo «" + fname + "» subido correctamente."));
            browse_remote_files(cur_dir);
          } else {
            ui_->main->set_ab_files_status_text(UiText(err_msg));
          }
        });
      }).detach();
    });

    ab->on_ab_files_download([this, run_remote_cmd_async](slint::SharedString full_path,
                                                          slint::SharedString file_name) {
      if (!ui_ || ui_->ab_files_device_id.empty()) return;
      const std::string fname(file_name);
      ui_->main->set_ab_files_busy(true);
      ui_->main->set_ab_files_status_text(UiText("Descargando " + fname + "…"));
      run_remote_cmd_async(ui_->ab_files_device_id, "fs_download", std::string(full_path),
                           [this, fname](bool ok, const std::string& out) {
                             if (!ui_) return;
                             ui_->main->set_ab_files_busy(false);
                             if (!ok) {
                               ui_->main->set_ab_files_status_text(UiText(out));
                               return;
                             }
                             auto bytes = DesktopBase64Decode(out);
                             std::filesystem::path dl_dir;
#ifdef _WIN32
                             if (const char* up = std::getenv("USERPROFILE"); up && *up) {
                               dl_dir = std::filesystem::path(up) / "Downloads";
                             }
#else
                             if (const char* home = std::getenv("HOME"); home && *home) {
                               dl_dir = std::filesystem::path(home) / "Downloads";
                             }
#endif
                             std::error_code ec;
                             if (dl_dir.empty() || !std::filesystem::exists(dl_dir, ec)) {
                               dl_dir = std::filesystem::temp_directory_path(ec);
                             }
                             const auto dest = dl_dir / fname;
                             std::ofstream f(dest, std::ios::binary | std::ios::trunc);
                             if (!f.is_open()) {
                               ui_->main->set_ab_files_status_text(UiText("No se pudo guardar en Descargas."));
                               return;
                             }
                             if (!bytes.empty()) {
                               f.write(reinterpret_cast<const char*>(bytes.data()),
                                       static_cast<std::streamsize>(bytes.size()));
                             }
                             ui_->main->set_ab_files_status_text(UiText("✓ Descargado en: " + dest.string()));
                           });
    });

    ab->on_ab_files_delete([this, run_remote_cmd_async, browse_remote_files](slint::SharedString full_path) {
      if (!ui_ || ui_->ab_files_device_id.empty()) return;
      ui_->main->set_ab_files_busy(true);
      run_remote_cmd_async(ui_->ab_files_device_id, "fs_delete", std::string(full_path),
                           [this, browse_remote_files](bool ok, const std::string& out) {
                             if (!ui_) return;
                             ui_->main->set_ab_files_busy(false);
                             ui_->main->set_ab_files_status_text(UiText(out));
                             if (ok) browse_remote_files(ui_->ab_files_current_path);
                           });
    });

    ab->on_ab_wol_device([this](slint::SharedString dev_id, slint::SharedString dev_name) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string did(dev_id);
      const std::string dname(dev_name);
      auto alive = ui_->account_alive;
      ui_->main->set_ab_status_text(UiText("Enviando paquete mágico Wake-on-LAN a " + dname + "…"));
      std::thread([this, alive, host, port, token, did] {
        auto r = account::TriggerWakeOnLan(host, port, token, did);
        slint::invoke_from_event_loop([this, alive, r = std::move(r)] {
          if (!alive->load() || !ui_) return;
          if (r.ok) {
            ui_->main->set_ab_error_text("");
            ui_->main->set_ab_status_text(UiText("✓ " + r.message));
          } else {
            ui_->main->set_ab_error_text(UiText(r.message));
          }
        });
      }).detach();
    });

    ab->on_ab_toggle_folder_collapse([this](int fid) {
      if (!ui_) return;
      if (ui_->ab_collapsed_folders.count(fid)) {
        ui_->ab_collapsed_folders.erase(fid);
      } else {
        ui_->ab_collapsed_folders.insert(fid);
      }
      RenderAddressBook();
    });

    ab->on_ab_set_folder_color([this](int fid, slint::SharedString hex) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string color_str(hex);
      auto alive = ui_->account_alive;
      std::thread([this, alive, host, port, token, fid, color_str] {
        auto res = account::UpdateFolder(host, port, token, fid, "", color_str);
        slint::invoke_from_event_loop([this, alive, res] {
          if (!alive->load() || !ui_) return;
          if (res.ok) RefreshAddressBook();
        });
      }).detach();
    });

    ab->on_ab_move_device_to_folder([this](int dev_row_id, int target_folder_id) {
      if (!ui_ || !ui_->account_session) return;
      const account::DeviceInfo* found = nullptr;
      for (const auto& f : ui_->account_folders) {
        for (const auto& d : f.devices) {
          if (d.id == dev_row_id) { found = &d; break; }
        }
        if (found) break;
      }
      if (!found || found->folder_id == target_folder_id) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string name = found->name;
      const std::string did = found->device_id;
      const std::string pw = found->password;
      const std::string notes = found->notes;
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      std::thread([this, alive, host, port, token, dev_row_id, target_folder_id, name, did, pw, notes] {
        auto res = account::UpdateDevice(host, port, token, dev_row_id, target_folder_id,
                                         name, did, pw, true, notes);
        slint::invoke_from_event_loop([this, alive, res, name] {
          if (!alive->load() || !ui_) return;
          ui_->main->set_ab_busy(false);
          if (res.ok) {
            ui_->main->set_ab_status_text(UiText("✓ Equipo «" + name + "» movido de carpeta."));
            RefreshAddressBook();
          } else {
            ui_->main->set_ab_error_text(UiText(account::TranslateErrorSpanish(res.error)));
          }
        });
      }).detach();
    });

    ab->on_ab_call_device([this](slint::SharedString dev_id, slint::SharedString dev_name) {
      if (!ui_) return;
      const std::string peer = StripNineDigits(std::string(dev_id));
      const std::string dname(dev_name);
      if (peer.size() != 9) return;
      // If a remote session is ALREADY open, use its in-chat call without reconnecting.
      if (auto sess = FindRemoteSession(peer)) {
        if (sess->connection_status_.load() ==
            MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          for (auto& [_, sv] : ui_->streams) {
            if (sv.session == sess) {
              sv.window->set_chat_sidebar_open(true);
              sv.window->show();
              break;
            }
          }
          StartControllerSupportCall(sess, true);
          return;
        }
      }
      // NEVER auto-connect remote desktop and NEVER open an external browser link!
      // Open the native standalone Chat Window and start a native call directly inside it.
      OpenStandaloneChat(peer, dname);
      const std::string my_id = StripNineDigits(std::string(client_id_));
      if (my_id.size() == 9) {
        ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
        const std::string room = "tbc_" + my_id + "_" + peer + "_" + std::to_string(std::time(nullptr));
        ui_->standalone_call_room = room;
        ui_->standalone_call_peer_id = peer;
        ui_->standalone_call_active.store(true);
        const uint64_t gen = ++ui_->standalone_call_gen;
        ApplySavedCallVideoConfig(host_support_call_);
        host_support_call_.StartRtc(true, true);
        {
          std::lock_guard lock(host_call_mutex_);
          host_call_state_ = 2;
          host_call_incoming_video_ = true;
          host_call_peer_id_ = peer;
          host_call_status_text_ = "Llamando por video…";
        }
        const auto [host, port] = ActiveAccountServer();
        const std::string sender_name =
            (ui_->account_session && !ui_->account_session->user.display_name.empty())
                ? ui_->account_session->user.display_name
                : (ui_->account_session ? ui_->account_session->user.username : FormatPeerId(my_id));
        auto alive = ui_->account_alive;
        std::thread([host, port, my_id, peer, sender_name, room] {
          account::SendChatRelay(host, port, my_id, peer, sender_name,
                                 "__TB_CALL__:" + room + ":1");
        }).detach();
        std::thread([this, alive, host, port, room, my_id, gen] {
          int64_t seq = 0;
          while (alive->load() && ui_ && ui_->standalone_call_active.load() &&
                 ui_->standalone_call_gen.load() == gen) {
            auto evs = account::PollCallRoomEvents(host, port, room, my_id, seq, &seq);
            for (const auto& ev : evs) {
              if (ev.from_peer == my_id) continue;
              if (ev.kind == "rtc_ready") {
                const std::string tid = ev.payload.value("tid", std::string{});
                if (!tid.empty()) {
                  slint::invoke_from_event_loop([this, alive, tid, room, my_id, host, port, gen] {
                    if (!alive->load() || !ui_ || !ui_->standalone_call_active.load() ||
                        ui_->standalone_call_gen.load() != gen) return;
                    ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
                    auto ctx = std::make_shared<SlintUi::StandaloneRtcCall>();
                    ctx->is_host = false;
                    ctx->local_user_id = "C-CALL-" + my_id + "-" + std::to_string(std::time(nullptr) % 10000);
                    ctx->join_target = tid;
                    ctx->room = room;
                    ctx->my_id = my_id;
                    ctx->server_host = host;
                    ctx->server_port = port;
                    ctx->call_mgr = &host_support_call_;
                    ctx->on_connected = [this, alive] {
                      if (!alive->load()) return;
                      {
                        std::lock_guard lock(host_call_mutex_);
                        host_call_state_ = 2;
                        host_call_status_text_ = "En llamada (HD)";
                      }
                      if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                    };
                    ctx->on_remote_end = [this, alive] {
                      if (!alive->load() || !ui_) return;
                      ui_->standalone_call_active.store(false);
                      {
                        std::lock_guard lock(host_call_mutex_);
                        host_call_state_ = 0;
                        host_call_status_text_.clear();
                      }
                      host_call_stop_pending_.store(true);
                      if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                    };
                    std::memcpy(&ctx->rtc_params, &params_, sizeof(MiniRtcParams));
                    ctx->rtc_params.user_id = ctx->local_user_id.c_str();
                    ctx->rtc_params.native_video_output = false;
                    ctx->rtc_params.hardware_acceleration = true;
                    ctx->rtc_params.enable_srtp = true;
                    ctx->rtc_params.turn_mode = MiniRtcTurnMode::MiniRtcTurnAutoUdpTcp;
                    ctx->rtc_params.direct_start_bitrate_bps = 2'500'000;
                    ctx->rtc_params.relay_start_bitrate_bps = 1'500'000;
                    ctx->rtc_params.disable_receiver_padding_probing = true;
                    ctx->rtc_params.video_content_type = MiniRtcVideoContentType::RealtimeVideo;
                    ctx->rtc_params.video_quality = MiniRtcVideoQuality::MiniRtcVideoQualityHigh;
                    ctx->rtc_params.video_frame_rate = 24;
                    ctx->rtc_params.video_degradation_preference =
                        MiniRtcVideoDegradationPreference::MaintainFrameRate;
                    ctx->rtc_params.on_signal_status = SlintUi::StandaloneRtcCall::OnSignalStatus;
                    ctx->rtc_params.on_signal_message = nullptr;
                    ctx->rtc_params.on_signal_exchange = nullptr;
                    ctx->rtc_params.on_connection_status = SlintUi::StandaloneRtcCall::OnConnectionStatus;
                    ctx->rtc_params.on_net_status_report = nullptr;
                    ctx->rtc_params.on_receive_audio_buffer = SlintUi::StandaloneRtcCall::OnReceiveAudio;
                    ctx->rtc_params.on_receive_video_frame = SlintUi::StandaloneRtcCall::OnReceiveVideo;
                    ctx->rtc_params.on_receive_video_buffer = nullptr;
                    ctx->rtc_params.on_receive_data_buffer = SlintUi::StandaloneRtcCall::OnReceiveData;
                    ctx->rtc_params.user_data = ctx.get();
                    ctx->peer = MiniRtcCreatePeerWithSignalingProxy(
                        &ctx->rtc_params, dll_log_path_.c_str(), MiniRtcVideoCodec::H264,
                        config_center_->GetSignalingProxy().c_str());
                    if (ctx->peer) {
                      MiniRtcAddVideoStream(ctx->peer, "call_cam");
                      MiniRtcAddAudioStreamWithContentType(ctx->peer, "call_voice",
                                                           MiniRtcAudioContentType::Speech);
                      MiniRtcAddDataStream(ctx->peer, "call_ctrl", true);
                      ui_->standalone_rtc_call = ctx;
                      MiniRtcInit(ctx->peer);
                    }
                  });
                }
              } else if (ev.kind == "accept") {
                {
                  std::lock_guard lock(host_call_mutex_);
                  host_call_state_ = 2;
                  host_call_status_text_ = "Conectando audio y video…";
                }
                if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
              } else if (ev.kind == "end") {
                ui_->standalone_call_active.store(false);
                {
                  std::lock_guard lock(host_call_mutex_);
                  host_call_state_ = 0;
                  host_call_status_text_.clear();
                }
                host_call_stop_pending_.store(true);
                if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                return;
              } else if (ev.kind == "audio") {
                host_support_call_.OnRemoteAudioPacket(ev.payload.value("d", std::string{}));
              } else if (ev.kind == "video") {
                host_support_call_.OnRemoteVideoPacket(
                    ev.payload.value("w", 0), ev.payload.value("h", 0),
                    ev.payload.value("d", std::string{}));
              }
            }
          }
        }).detach();
      }
      ui_->main->set_ab_status_text(UiText("Llamando por video a " + dname + " en ventana de chat (sin control remoto)…"));
    });

    ab->on_ab_confirm_delete([this](slint::SharedString kind, int target_id) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string kind_str(kind);
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_error_text("");
      std::thread([this, alive, host, port, token, kind_str, target_id] {
        auto res = kind_str == "folder"
                       ? account::DeleteFolder(host, port, token, target_id)
                       : account::DeleteDevice(host, port, token, target_id);
        slint::invoke_from_event_loop(
            [this, alive, kind_str, target_id, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                ui_->main->set_ab_error_text(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              if (kind_str == "folder" &&
                  ui_->ab_selected_folder_id == target_id) {
                ui_->ab_selected_folder_id = 0;
              }
              RefreshAddressBook();
            });
      }).detach();
    });

    ab->on_ab_open_add_device([this] {
      if (!ui_) return;
      auto& w = ui_->main;
      int folder_idx = 0;
      const size_t count = ui_->ab_edit_folder_ids->row_count();
      for (size_t i = 0; i < count; ++i) {
        if (auto val = ui_->ab_edit_folder_ids->row_data(i);
            val && *val == ui_->ab_selected_folder_id) {
          folder_idx = static_cast<int>(i);
          break;
        }
      }
      w->set_ab_device_modal_id(0);
      w->set_ab_device_modal_folder_index(folder_idx);
      w->set_ab_device_modal_name("");
      w->set_ab_device_modal_device_id("");
      w->set_ab_device_modal_password("");
      w->set_ab_device_modal_has_existing_password(false);
      w->set_ab_device_modal_notes("");
      w->set_ab_device_modal_win_user("");
      w->set_ab_device_modal_win_pass("");
      w->set_ab_device_modal_has_existing_win_pass(false);
      w->set_ab_device_modal_win_auto(false);
      w->set_ab_device_modal_open(true);
    });

    ab->on_ab_open_edit_device([this](int device_row_id) {
      if (!ui_) return;
      const account::DeviceInfo* found = nullptr;
      for (const auto& f : ui_->account_folders) {
        for (const auto& d : f.devices) {
          if (d.id == device_row_id) {
            found = &d;
            break;
          }
        }
        if (found) break;
      }
      if (!found) return;
      int folder_idx = 0;
      const size_t count = ui_->ab_edit_folder_ids->row_count();
      for (size_t i = 0; i < count; ++i) {
        if (auto val = ui_->ab_edit_folder_ids->row_data(i);
            val && *val == found->folder_id) {
          folder_idx = static_cast<int>(i);
          break;
        }
      }
      auto& w = ui_->main;
      w->set_ab_device_modal_id(static_cast<int>(found->id));
      w->set_ab_device_modal_folder_index(folder_idx);
      w->set_ab_device_modal_name(UiText(found->name));
      w->set_ab_device_modal_device_id(UiText(FormatPeerId(found->device_id.c_str())));
      w->set_ab_device_modal_password("");
      w->set_ab_device_modal_has_existing_password(found->has_password);
      w->set_ab_device_modal_notes(UiText(found->notes));
      w->set_ab_device_modal_win_user(UiText(found->win_username));
      w->set_ab_device_modal_win_pass("");
      w->set_ab_device_modal_has_existing_win_pass(found->has_win_password);
      w->set_ab_device_modal_win_auto(found->win_auto_unlock);
      w->set_ab_device_modal_open(true);
    });

    ab->on_ab_save_device([this](int row_id, int folder_index,
                                 slint::SharedString name,
                                 slint::SharedString device_id,
                                 slint::SharedString password,
                                 slint::SharedString notes) {
      if (!ui_ || !ui_->account_session) return;
      int64_t folder_id = 0;
      if (folder_index >= 0 &&
          static_cast<size_t>(folder_index) <
              ui_->ab_edit_folder_ids->row_count()) {
        if (auto val = ui_->ab_edit_folder_ids->row_data(
                static_cast<size_t>(folder_index))) {
          folder_id = *val;
        }
      }
      if (folder_id <= 0) {
        ui_->main->set_ab_error_text(UiText("Selecciona una empresa válida."));
        return;
      }
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string name_str(name);
      const std::string dev_id_str(device_id);
      const std::string dev_id_digits = StripNineDigits(dev_id_str);
      if (dev_id_digits.size() == 9) {
        for (const auto& f : ui_->account_folders) {
          for (const auto& d : f.devices) {
            if (d.id != row_id && StripNineDigits(d.device_id) == dev_id_digits) {
              ui_->main->set_ab_error_text(UiText(
                  "Ya existe un equipo con el ID " + FormatPeerId(dev_id_digits.c_str()) +
                  " («" + d.name + "» en " + f.name + "). No se permiten equipos duplicados."));
              return;
            }
          }
        }
      }
      const std::string pw_str(password);
      const std::string notes_str(notes);
      const bool keep_pw =
          row_id > 0 && pw_str.empty() &&
          ui_->main->get_ab_device_modal_has_existing_password();
      const std::string win_user_str(ui_->main->get_ab_device_modal_win_user());
      const std::string win_pass_str(ui_->main->get_ab_device_modal_win_pass());
      const bool keep_win_pw =
          row_id > 0 && win_pass_str.empty() &&
          ui_->main->get_ab_device_modal_has_existing_win_pass();
      const bool win_auto_unlock = ui_->main->get_ab_device_modal_win_auto();
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_error_text("");
      std::thread([this, alive, host, port, token, row_id, folder_id, name_str,
                   dev_id_str, pw_str, keep_pw, notes_str, win_user_str,
                   win_pass_str, keep_win_pw, win_auto_unlock] {
        auto res = row_id == 0
                       ? account::CreateDevice(host, port, token, folder_id,
                                               name_str, dev_id_str, pw_str,
                                               notes_str, win_user_str,
                                               win_pass_str, win_auto_unlock)
                       : account::UpdateDevice(host, port, token, row_id,
                                               folder_id, name_str, dev_id_str,
                                               pw_str, keep_pw, notes_str,
                                               win_user_str, win_pass_str,
                                               keep_win_pw, win_auto_unlock,
                                               true);
        slint::invoke_from_event_loop(
            [this, alive, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                ui_->main->set_ab_error_text(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              ui_->main->set_ab_device_modal_open(false);
              RefreshAddressBook();
            });
      }).detach();
    });

    ab->on_ab_open_share_folder([this](int folder_id) {
      if (!ui_) return;
      ui_->ab_share_folder_id = folder_id;
      ui_->main->set_ab_share_target_username("");
      ui_->main->set_ab_share_can_edit(false);
      RenderAddressBook();
      ui_->main->set_ab_share_modal_open(true);
    });

    ab->on_ab_share_folder_submit([this](int folder_id,
                                         slint::SharedString username,
                                         bool can_edit) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      const std::string user_str(username);
      const std::string perm = can_edit ? "edit" : "view";
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_error_text("");
      std::thread([this, alive, host, port, token, folder_id, user_str, perm] {
        auto res =
            account::ShareFolder(host, port, token, folder_id, user_str, perm);
        slint::invoke_from_event_loop(
            [this, alive, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                ui_->main->set_ab_error_text(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              ui_->main->set_ab_share_target_username("");
              RefreshAddressBook();
            });
      }).detach();
    });

    ab->on_ab_unshare_folder_submit([this](int folder_id, int target_user_id) {
      if (!ui_ || !ui_->account_session) return;
      const auto [host, port] = ActiveAccountServer();
      const std::string token = ui_->account_session->token;
      auto alive = ui_->account_alive;
      ui_->main->set_ab_busy(true);
      ui_->main->set_ab_error_text("");
      std::thread([this, alive, host, port, token, folder_id, target_user_id] {
        auto res =
            account::UnshareFolder(host, port, token, folder_id, target_user_id);
        slint::invoke_from_event_loop(
            [this, alive, res = std::move(res)]() mutable {
              if (!alive->load() || !ui_) return;
              ui_->main->set_ab_busy(false);
              if (!res.ok) {
                ui_->main->set_ab_error_text(
                    UiText(account::TranslateErrorSpanish(res.error)));
                return;
              }
              RefreshAddressBook();
            });
      }).detach();
    });
  }
  if (ui_->account_session.has_value()) {
    RenderAddressBook();
    RefreshAddressBook();
  }
}

void GuiApplication::OpenStandaloneChat(const std::string& raw_peer_id,
                                        const std::string& peer_label) {
  if (!ui_) return;
  const std::string peer_id = StripNineDigits(raw_peer_id);
  const std::string my_id = StripNineDigits(std::string(client_id_));
  if (peer_id.size() != 9 || peer_id == my_id) {
    ui_->main->set_connection_input_error(
        UiText(localization_language_index_ == 1
                   ? "Enter a valid 9-digit device ID to chat."
                   : "Ingresa un ID válido de 9 dígitos para iniciar chat."));
    return;
  }
  ui_->main->set_connection_input_error("");

  // If there is already an active StreamWindow for this peer, open its chat sidebar directly!
  if (auto existing = FindRemoteSession(peer_id);
      existing && !existing->closing_ && existing->connection_established_) {
    ShowStreamWindow(existing);
    if (auto it = ui_->streams.find(existing->remote_id_); it != ui_->streams.end()) {
      it->second.window->set_chat_sidebar_open(true);
    }
    return;
  }

  std::string resolved_label = peer_label;
  if (resolved_label.empty()) {
    for (const auto& folder : ui_->account_folders) {
      for (const auto& dev : folder.devices) {
        if (StripNineDigits(dev.device_id) == peer_id && !dev.name.empty()) {
          resolved_label = dev.name;
          break;
        }
      }
      if (!resolved_label.empty()) break;
    }
  }
  if (resolved_label.empty()) resolved_label = FormatPeerId(peer_id);

  const bool english = localization_language_index_ == 1;
  const auto local_hist = account::LoadLocalChatHistory(cache_path_, peer_id);
  {
    std::lock_guard lock(host_chat_mutex_);
    host_chat_peer_id_ = peer_id;
    host_chat_peer_name_ = resolved_label;
    host_chat_messages_.clear();
    for (const auto& m : local_hist) {
      if (m.text.rfind("__TB_CALL__:", 0) == 0 || m.text.rfind("__TB_CALL_END__:", 0) == 0) continue;
      const bool from_local = (!my_id.empty() && m.sender_id == my_id);
      const std::string sender_disp =
          from_local ? (english ? "You" : "Tú")
                     : (m.sender_name.empty() ? resolved_label : m.sender_name);
      host_chat_messages_.push_back(
          {sender_disp, m.text, FormatChatEpoch(m.created_at), from_local, m.id, m.created_at});
    }
    host_chat_open_requested_ = true;
    ++host_chat_revision_;
  }

  // Fetch full 15-day conversation history from server immediately.
  if (my_id.size() == 9) {
    const auto [host, port] = ActiveAccountServer();
    auto alive = ui_->account_alive;
    std::thread([this, alive, host, port, my_id, peer_id, resolved_label, english]() {
      auto resp = account::PollChatRelay(host, port, my_id, peer_id, 0);
      if (!resp.ok || resp.messages.empty()) return;
      for (const auto& m : resp.messages) {
        PersistChatHistoryEntry(peer_id, m.sender_id, m.recipient_id, m.sender_name,
                                m.text, m.created_at, m.id);
      }
      auto merged = account::LoadLocalChatHistory(cache_path_, peer_id);
      slint::invoke_from_event_loop(
          [this, alive, peer_id, my_id, resolved_label, english,
           merged = std::move(merged)]() {
            if (!alive->load() || !ui_) return;
            std::lock_guard lock(host_chat_mutex_);
            if (host_chat_peer_id_ != peer_id) return;
            host_chat_messages_.clear();
            for (const auto& m : merged) {
              if (m.id > chat_relay_last_id_) chat_relay_last_id_ = m.id;
              if (m.text.rfind("__TB_CALL__:", 0) == 0 ||
                  m.text.rfind("__TB_CALL_END__:", 0) == 0) continue;
              const bool from_local = (!my_id.empty() && m.sender_id == my_id);
              const std::string sender_disp =
                  from_local ? (english ? "You" : "Tú")
                             : (m.sender_name.empty() ? resolved_label : m.sender_name);
              host_chat_messages_.push_back(
                  {sender_disp, m.text, FormatChatEpoch(m.created_at), from_local, m.id, m.created_at});
            }
            ++host_chat_revision_;
          });
    }).detach();
  }
}

void GuiApplication::PollChatRelayIfNeeded(bool force) {
  if (!ui_ || exit_) return;
  const std::string my_id = StripNineDigits(std::string(client_id_));
  if (my_id.size() != 9) return;
  const auto now = std::chrono::steady_clock::now();
  bool any_chat_open = ui_->remote_chat_visible || ui_->main->get_host_chat_open();
  if (!any_chat_open) {
    for (const auto& [_, sv] : ui_->streams) {
      if (sv.Visible() && sv.window->get_chat_sidebar_open()) {
        any_chat_open = true;
        break;
      }
    }
  }
  const auto interval = any_chat_open ? std::chrono::milliseconds(1000)
                                      : std::chrono::milliseconds(3500);
  if (!force && last_chat_relay_poll_.time_since_epoch().count() != 0 &&
      now - last_chat_relay_poll_ < interval) {
    return;
  }
  if (chat_relay_polling_.exchange(true)) return;
  last_chat_relay_poll_ = now;

  int64_t since_id = 0;
  bool seeded = false;
  {
    std::lock_guard lock(host_chat_mutex_);
    since_id = chat_relay_last_id_;
    seeded = chat_relay_seeded_;
  }
  const auto [host, port] = ActiveAccountServer();
  auto alive = ui_->account_alive;
  const bool english = localization_language_index_ == 1;
  std::thread([this, alive, host, port, my_id, since_id, seeded, english]() {
    auto resp = account::PollChatRelay(host, port, my_id, "", since_id);
    chat_relay_polling_.store(false);
    if (!resp.ok) return;

    int64_t max_id = since_id;
    for (const auto& m : resp.messages) {
      if (m.id > max_id) max_id = m.id;
      const std::string other = (m.sender_id == my_id) ? m.recipient_id : m.sender_id;
      if (other.size() == 9) {
        PersistChatHistoryEntry(other, m.sender_id, m.recipient_id, m.sender_name,
                                m.text, m.created_at, m.id);
      }
    }

    slint::invoke_from_event_loop(
        [this, alive, my_id, seeded, max_id, english,
         msgs = std::move(resp.messages)]() {
          if (!alive->load() || !ui_) return;
          {
            std::lock_guard lock(host_chat_mutex_);
            if (max_id > chat_relay_last_id_) chat_relay_last_id_ = max_id;
            chat_relay_seeded_ = true;
          }
          // First seed poll syncs 15-day history silently without popping up old messages.
          if (!seeded || msgs.empty()) return;

          for (const auto& m : msgs) {
            if (m.sender_id == my_id) continue;  // Own echo
            const std::string peer = m.sender_id;
            const std::string ts = FormatChatEpoch(m.created_at);
            const std::string sender_disp =
                m.sender_name.empty() ? FormatPeerId(peer) : m.sender_name;

            // Intercept native standalone audio/video call hangup signals (works even while ringing!)
            if (m.text.rfind("__TB_CALL_END__:", 0) == 0) {
              const std::string ended_room = m.text.substr(16);
              if (ui_ && (ended_room.empty() || ui_->standalone_call_room == ended_room ||
                          ui_->standalone_call_peer_id == peer)) {
                ui_->standalone_call_active.store(false);
                ++ui_->standalone_call_gen;
                ui_->standalone_call_room.clear();
                ui_->standalone_call_peer_id.clear();
                ui_->StopStandaloneRtcCallAsync(ui_->standalone_rtc_call, false);
                {
                  std::lock_guard lock(host_call_mutex_);
                  host_call_state_ = 0;
                  host_call_incoming_video_ = false;
                  host_call_status_text_.clear();
                  host_call_peer_id_.clear();
                }
                host_call_stop_pending_.store(true);
                if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
              }
              continue;
            }

            // Intercept native standalone audio/video call invitations (NO browser link, NO remote desktop!)
            if (m.text.rfind("__TB_CALL__:", 0) == 0) {
              const std::string rest = m.text.substr(12);
              const size_t colon = rest.rfind(':');
              if (colon != std::string::npos) {
                const std::string room = rest.substr(0, colon);
                const bool with_video = (rest.substr(colon + 1) == "1");
                if (!room.empty()) {
                  ui_->standalone_call_room = room;
                  ui_->standalone_call_peer_id = peer;
                  {
                    std::lock_guard lock(host_call_mutex_);
                    host_call_state_ = 1;
                    host_call_incoming_video_ = with_video;
                    host_call_peer_id_ = peer;
                    host_call_status_text_ =
                        with_video ? ("Videollamada entrante de " + sender_disp)
                                   : ("Llamada de voz entrante de " + sender_disp);
                  }
                  OpenStandaloneChat(peer, sender_disp);
                  if (on_urgent_ui_wakeup_) on_urgent_ui_wakeup_();
                }
              }
              continue;
            }

            // If an active StreamWindow exists for this peer, deliver there (deduped).
            if (auto props = FindRemoteSession(peer);
                props && !props->closing_ && props->connection_established_) {
              std::lock_guard lock(props->chat_mutex_);
              bool dup = false;
              for (auto it = props->chat_messages_.rbegin();
                   it != props->chat_messages_.rend() &&
                   std::distance(props->chat_messages_.rbegin(), it) < 6;
                   ++it) {
                if (!it->from_local && it->text == m.text) {
                  dup = true;
                  break;
                }
              }
              if (!dup) {
                props->chat_messages_.push_back({sender_disp, m.text, ts, false});
                ++props->chat_unread_count_;
                ++props->chat_revision_;
              }
              continue;
            }

            // Otherwise auto-open / update standalone RemoteSupportChatWindow!
            std::lock_guard lock(host_chat_mutex_);
            if (host_chat_peer_id_ != peer) {
              host_chat_peer_id_ = peer;
              host_chat_peer_name_ = sender_disp;
              host_chat_messages_.clear();
              for (const auto& h : account::LoadLocalChatHistory(cache_path_, peer)) {
                if (h.text.rfind("__TB_CALL__:", 0) == 0 ||
                    h.text.rfind("__TB_CALL_END__:", 0) == 0) continue;
                const bool fl = (h.sender_id == my_id);
                host_chat_messages_.push_back({
                    fl ? (english ? "You" : "Tú")
                       : (h.sender_name.empty() ? FormatPeerId(peer) : h.sender_name),
                    h.text, FormatChatEpoch(h.created_at), fl, h.id, h.created_at});
              }
            } else {
              bool dup = false;
              for (auto it = host_chat_messages_.rbegin();
                   it != host_chat_messages_.rend() &&
                   std::distance(host_chat_messages_.rbegin(), it) < 8;
                   ++it) {
                if ((m.id > 0 && it->server_id == m.id) ||
                    (!it->from_local && it->text == m.text &&
                     std::abs(it->created_at - m.created_at) <= 15)) {
                  dup = true;
                  break;
                }
              }
              if (!dup) {
                host_chat_messages_.push_back(
                    {sender_disp, m.text, ts, false, m.id, m.created_at});
              }
            }
            host_chat_open_requested_ = true;
            ++host_chat_revision_;
          }
        });
  }).detach();
}

void GuiApplication::ConnectFromAddressBook(int64_t device_row_id) {
  if (!ui_) return;
  const account::DeviceInfo* found = nullptr;
  for (const auto& folder : ui_->account_folders) {
    for (const auto& dev : folder.devices) {
      if (dev.id == device_row_id) {
        found = &dev;
        break;
      }
    }
    if (found) break;
  }
  if (!found) return;

  if (!IdConnectionsAllowed()) {
    ui_->main->set_ab_error_text(
        UiText("Las conexiones por ID están deshabilitadas en Ajustes."));
    return;
  }
  const std::string remote_id = CompactPeerId(found->device_id);
  if (!gallery::Workspace::ValidId(remote_id)) {
    ui_->main->set_ab_error_text(
        UiText("El ID guardado no es un ID válido de 9 dígitos."));
    return;
  }
  const std::string my_local_id = StripNineDigits(std::string(client_id_));
  if (!my_local_id.empty() && StripNineDigits(remote_id) == my_local_id) {
    ui_->main->set_ab_error_text(
        UiText("No puedes conectarte por remoto a tu propio equipo."));
    return;
  }
  if (auto existing = FindRemoteSession(remote_id);
      existing && !existing->closing_ && existing->connection_established_) {
    ShowStreamWindow(existing);
    return;
  }
  if (!found->name.empty()) {
    settings_.SetRecentConnectionAlias(remote_id, found->name);
    settings_.SaveRecentConnectionAliases();
  }
  std::string password = found->password;
  if (password.empty() && thumbnail_) {
    password = thumbnail_->LoadConnectionPassword(
        remote_id, Thumbnail::ConnectionOrigin::Foreground);
  }
  // Layer 1 + Layer 2 LAN-First: broadcast UDP WHOIS on the local network (~15-160ms).
  // - If peer replies on LAN and either Internet/cloud is offline OR its LAN password is synced
  //   with the personal password, connect directly via ConnectLan (with silent fallback to Cloud ID).
  // - Otherwise connect via ConnectTo where WebRTC ICE automatically establishes Direct LAN P2P
  //   using the personal password / Allow approval and shows "⚡ LAN Directa" in the topbar.
  const std::string id9 = StripNineDigits(remote_id);
  if (LanAvailable() && id9.size() == 9 && ui_) {
    auto alive = ui_->account_alive;
    std::thread([this, alive, id9, remote_id, password] {
      const auto discovered = lan::DiscoverLanPeerById(id9, 160);
      slint::invoke_from_event_loop([this, alive, discovered, remote_id, password] {
        if (!alive->load() || !ui_) return;
        const bool cloud_online = signal_connected_.load();
        if (discovered && LanAvailable() &&
            (!cloud_online || (discovered->password_synced && !password.empty()))) {
          if (!password.empty()) {
            LOG_INFO("Auto-LAN UDP discovery matched {} at {}:{} (cloud_online={}, synced={})",
                     remote_id, discovered->ip, discovered->port, cloud_online,
                     discovered->password_synced);
            ui_->main->set_ab_status_text(
                UiText("⚡ Red local detectada · Conectando directo por IP " + discovered->ip + "…"));
            lan_fallback_remote_id_ = cloud_online ? remote_id : std::string{};
            lan_fallback_password_ = cloud_online ? password : std::string{};
            ConnectLan(discovered->ip, discovered->port, password, true, false);
            return;
          }
          auto& lan_dialog = ui_->Window(false);
          lan_expected_key_.clear();
          lan_saved_password_ = false;
          lan_error_.clear();
          lan_dialog->set_lan_remote_address(UiText(discovered->ip));
          lan_dialog->set_lan_remote_port(UiText(std::to_string(discovered->port)));
          lan_dialog->set_lan_access_password("");
          lan_dialog->set_lan_key_change("");
          lan_dialog->set_lan_open(true);
          return;
        }
        ConnectTo(remote_id, password.c_str(), !password.empty());
      });
    }).detach();
    return;
  }
  ConnectTo(remote_id, password.c_str(), !password.empty());
}

void GuiApplication::RenderAddressBook() {
  if (!ui_) return;
  auto& ab = ui_->main;

  const bool logged_in = ui_->account_session.has_value();
  if (!logged_in) return;

  const auto& user = ui_->account_session->user;
  ab->set_ab_account_username(UiText(user.username));
  ab->set_ab_account_display_name(
      UiText(user.display_name.empty() ? user.username : user.display_name));

  auto to_lower = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return s;
  };

  std::vector<ui::AddressBookFolder> owned_rows;
  std::vector<ui::AddressBookFolder> shared_rows;
  std::vector<slint::SharedString> edit_names;
  std::vector<int> edit_ids;
  int total_devices = 0;
  int total_online = 0;

  const account::FolderInfo* selected_folder = nullptr;
  std::map<int64_t, const account::FolderInfo*> owned_by_id;
  std::map<int64_t, std::vector<const account::FolderInfo*>> owned_children;
  for (const auto& f : ui_->account_folders) {
    if (f.owned) owned_by_id[f.id] = &f;
  }
  auto parse_folder_color = [](const std::string& hex, int depth) -> slint::Color {
    if (hex.size() == 7 && hex[0] == '#') {
      try {
        uint32_t rgb = static_cast<uint32_t>(std::stoul(hex.substr(1), nullptr, 16));
        return slint::Color::from_rgb_uint8(
            static_cast<uint8_t>((rgb >> 16) & 0xFF),
            static_cast<uint8_t>((rgb >> 8) & 0xFF),
            static_cast<uint8_t>(rgb & 0xFF));
      } catch (...) {}
    }
    return depth > 0 ? slint::Color::from_rgb_uint8(0x38, 0xbd, 0xf8)
                     : slint::Color::from_rgb_uint8(0xf5, 0x9e, 0x0b);
  };
  for (const auto& f : ui_->account_folders) {
    int f_online = 0;
    for (const auto& d : f.devices) {
      if (d.online) ++f_online;
    }
    total_devices += static_cast<int>(f.devices.size());
    total_online += f_online;
    if (f.owned) {
      const int64_t pid = (f.parent_id > 0 && owned_by_id.count(f.parent_id)) ? f.parent_id : 0;
      owned_children[pid].push_back(&f);
    } else {
      ui::AddressBookFolder row{};
      row.id = static_cast<int>(f.id);
      row.parent_id = 0;
      row.depth = 0;
      row.name = UiText(f.name);
      row.owned = false;
      row.permission = UiText(f.permission);
      row.owner_label = UiText("de " + f.owner_username);
      row.device_count = static_cast<int>(f.devices.size());
      row.online_count = f_online;
      row.shared_count = static_cast<int>(f.shares.size());
      row.has_children = false;
      row.collapsed = false;
      row.color_hex = UiText(f.color);
      row.folder_color = parse_folder_color(f.color, 1);
      shared_rows.push_back(std::move(row));
    }
    if (f.id == ui_->ab_selected_folder_id) {
      selected_folder = &f;
    }
  }
  // Build recursive subfolder tree for owned folders (respecting collapsed state)
  std::set<int64_t> visited_folders;
  std::function<void(int64_t, int)> append_owned_tree = [&](int64_t parent_id, int depth) {
    auto it = owned_children.find(parent_id);
    if (it == owned_children.end()) return;
    for (const auto* f : it->second) {
      if (!visited_folders.insert(f->id).second) continue;
      int f_online = 0;
      for (const auto& d : f->devices) if (d.online) ++f_online;
      const bool has_kids = owned_children.count(f->id) && !owned_children[f->id].empty();
      const bool is_collapsed = ui_->ab_collapsed_folders.count(f->id) > 0;
      ui::AddressBookFolder row{};
      row.id = static_cast<int>(f->id);
      row.parent_id = static_cast<int>(f->parent_id);
      row.depth = depth;
      row.name = UiText(f->name);
      row.owned = true;
      row.permission = UiText(f->permission);
      row.owner_label = UiText("Propia");
      row.device_count = static_cast<int>(f->devices.size());
      row.online_count = f_online;
      row.shared_count = static_cast<int>(f->shares.size());
      row.has_children = has_kids;
      row.collapsed = is_collapsed;
      row.color_hex = UiText(f->color);
      row.folder_color = parse_folder_color(f->color, depth);
      owned_rows.push_back(std::move(row));

      std::string prefix;
      for (int i = 0; i < depth; ++i) prefix += "  ";
      edit_names.push_back(UiText(prefix + f->name));
      edit_ids.push_back(static_cast<int>(f->id));

      if (!is_collapsed) {
        append_owned_tree(f->id, depth + 1);
      }
    }
  };
  append_owned_tree(0, 0);
  for (const auto& f : ui_->account_folders) {
    if (!f.owned && f.permission == "edit") {
      edit_names.push_back(UiText(f.name + " (de " + f.owner_username + ")"));
      edit_ids.push_back(static_cast<int>(f.id));
    }
  }

  if (ui_->ab_selected_folder_id > 0 && !selected_folder) {
    ui_->ab_selected_folder_id = 0;
  }

  int total_favorites = 0;
  for (const auto& f : ui_->account_folders) {
    for (const auto& d : f.devices) {
      if (d.is_favorite ||
          (config_center_ && config_center_->IsFavoriteDeviceId(d.device_id))) {
        ++total_favorites;
      }
    }
  }

  // Silent in-place model diffing: avoids visual flicker/scroll resets during background refreshes.
  auto sync_folders_in_place = [](const std::shared_ptr<slint::VectorModel<ui::AddressBookFolder>>& model,
                                  const std::vector<ui::AddressBookFolder>& rows) {
    if (model->row_count() == rows.size()) {
      for (size_t i = 0; i < rows.size(); ++i) {
        auto cur = model->row_data(i);
        if (!cur || cur->id != rows[i].id || cur->name != rows[i].name ||
            cur->device_count != rows[i].device_count ||
            cur->online_count != rows[i].online_count ||
            cur->collapsed != rows[i].collapsed || cur->depth != rows[i].depth ||
            cur->color_hex != rows[i].color_hex) {
          model->set_row_data(i, rows[i]);
        }
      }
    } else {
      model->set_vector(rows);
    }
  };
  sync_folders_in_place(ui_->ab_owned_model, owned_rows);
  sync_folders_in_place(ui_->ab_shared_model, shared_rows);
  if (ui_->ab_edit_folder_names->row_count() != edit_names.size()) {
    ui_->ab_edit_folder_names->set_vector(edit_names);
    ui_->ab_edit_folder_ids->set_vector(edit_ids);
  }

  ab->set_ab_total_device_count(total_devices);
  ab->set_ab_total_online_count(total_online);
  ab->set_ab_total_favorite_count(total_favorites);
  ab->set_ab_has_editable_folders(!edit_ids.empty());
  ab->set_ab_selected_folder_id(static_cast<int>(ui_->ab_selected_folder_id));

  if (ui_->ab_selected_folder_id == -2) {
    const int total_offline = std::max(0, total_devices - total_online);
    ab->set_ab_selected_folder_name(UiText("Desconectados"));
    ab->set_ab_selected_folder_owned(false);
    ab->set_ab_selected_folder_can_edit(false);
    ab->set_ab_selected_folder_subtitle(
        UiText(std::to_string(total_offline) +
               (total_offline == 1 ? " equipo desconectado (carpeta del sistema)"
                                   : " equipos desconectados (carpeta del sistema)")));
  } else if (ui_->ab_selected_folder_id == -1) {
    ab->set_ab_selected_folder_name(UiText("Favoritos"));
    ab->set_ab_selected_folder_owned(false);
    ab->set_ab_selected_folder_can_edit(false);
    ab->set_ab_selected_folder_subtitle(
        UiText(std::to_string(total_favorites) +
               (total_favorites == 1 ? " equipo favorito" : " equipos favoritos")));
  } else if (!selected_folder) {
    ab->set_ab_selected_folder_name(UiText("Todos los equipos"));
    ab->set_ab_selected_folder_owned(false);
    ab->set_ab_selected_folder_can_edit(false);
    ab->set_ab_selected_folder_subtitle(
        UiText(std::to_string(owned_rows.size()) + " propias · " +
               std::to_string(shared_rows.size()) + " compartidas contigo"));
  } else {
    ab->set_ab_selected_folder_name(UiText(selected_folder->name));
    ab->set_ab_selected_folder_owned(selected_folder->owned);
    ab->set_ab_selected_folder_can_edit(selected_folder->owned ||
                                        selected_folder->permission == "edit");
    if (selected_folder->owned) {
      std::string sub = "Empresa propia";
      if (!selected_folder->shares.empty()) {
        sub += " · Compartida con " +
               std::to_string(selected_folder->shares.size()) +
               (selected_folder->shares.size() == 1 ? " técnico" : " técnicos");
      }
      ab->set_ab_selected_folder_subtitle(UiText(sub));
    } else {
      ab->set_ab_selected_folder_subtitle(
          UiText("Compartida por " +
                 (selected_folder->owner_display_name.empty()
                      ? selected_folder->owner_username
                      : selected_folder->owner_display_name) +
                 (selected_folder->permission == "edit"
                      ? " · Permiso: Editar"
                      : " · Permiso: Solo ver y conectar")));
    }
  }

  std::set<int64_t> selected_tree_ids;
  if (ui_->ab_selected_folder_id > 0) {
    std::vector<int64_t> stack = {ui_->ab_selected_folder_id};
    while (!stack.empty()) {
      const int64_t cur = stack.back();
      stack.pop_back();
      if (!selected_tree_ids.insert(cur).second) continue;
      if (auto it = owned_children.find(cur); it != owned_children.end()) {
        for (const auto* ch : it->second) stack.push_back(ch->id);
      }
    }
  }

  const std::string q = to_lower(Trim(ui_->ab_search_query));
  std::vector<ui::AddressBookDevice> dev_rows;
  for (const auto& f : ui_->account_folders) {
    if (ui_->ab_selected_folder_id > 0 && !selected_tree_ids.count(f.id)) {
      continue;
    }
    const bool can_edit = f.owned || f.permission == "edit";
    for (const auto& d : f.devices) {
      const bool is_fav = d.is_favorite ||
          (config_center_ && config_center_->IsFavoriteDeviceId(d.device_id));
      if (ui_->ab_selected_folder_id == -2) {
        if (d.online) continue;
      } else {
        if (ui_->ab_selected_folder_id == -1 && !is_fav) continue;
        if (!ui_->ab_show_offline && !d.online) continue;
      }
      if (!q.empty()) {
        const std::string hay =
            to_lower(d.name + " " + d.device_id + " " + f.name + " " + d.notes);
        if (hay.find(q) == std::string::npos) continue;
      }
      ui::AddressBookDevice dr{};
      dr.id = static_cast<int>(d.id);
      dr.folder_id = static_cast<int>(f.id);
      dr.folder_name = UiText(f.name);
      dr.name = UiText(d.name);
      dr.device_id = UiText(d.device_id);
      dr.formatted_id = UiText(FormatPeerId(d.device_id.c_str()));
      dr.has_password = d.has_password;
      dr.notes = UiText(d.notes);
      dr.is_favorite = is_fav;
      dr.online = d.online;
      dr.can_edit = can_edit;
      dr.has_mac = !d.mac_address.empty();
      const std::string my_id9_chk = StripNineDigits(std::string(client_id_));
      dr.is_self = (!my_id9_chk.empty() && StripNineDigits(d.device_id) == my_id9_chk);
      dr.has_telemetry = d.has_telemetry;
      dr.cpu_pct = static_cast<int>(d.cpu_percent + 0.5);
      dr.ram_pct = d.ram_total_mb > 0 ? d.ram_percent : -1;
      dr.disk_pct = d.disk_total_gb > 0.0 ? d.disk_percent : -1;
      if (d.has_telemetry) {
        const std::string os_low = to_lower(d.os_name);
        if (os_low.find("win") != std::string::npos) dr.os_kind = 1;
        else if (os_low.find("mac") != std::string::npos || os_low.find("darwin") != std::string::npos) dr.os_kind = 2;
        else if (os_low.find("linux") != std::string::npos || os_low.find("ubuntu") != std::string::npos) dr.os_kind = 3;
        else dr.os_kind = 0;
        dr.app_ver = d.app_version.empty() ? slint::SharedString{} : UiText("v" + d.app_version);
        std::string os_ver;
        if (!d.os_name.empty()) os_ver += d.os_name;
        if (!d.app_version.empty()) {
          if (!os_ver.empty()) os_ver += " · ";
          os_ver += "v" + d.app_version;
        }
        dr.os_label = UiText(os_ver);
        dr.resource_summary = UiText(os_ver);
      }
      dev_rows.push_back(std::move(dr));
    }
  }
  std::stable_partition(dev_rows.begin(), dev_rows.end(),
                        [](const ui::AddressBookDevice& d) { return d.is_favorite; });
  if (ui_->ab_devices_model->row_count() == dev_rows.size()) {
    for (size_t i = 0; i < dev_rows.size(); ++i) {
      auto cur = ui_->ab_devices_model->row_data(i);
      if (!cur || cur->id != dev_rows[i].id || cur->online != dev_rows[i].online ||
          cur->name != dev_rows[i].name || cur->is_favorite != dev_rows[i].is_favorite ||
          cur->cpu_pct != dev_rows[i].cpu_pct || cur->ram_pct != dev_rows[i].ram_pct ||
          cur->disk_pct != dev_rows[i].disk_pct || cur->os_kind != dev_rows[i].os_kind ||
          cur->has_telemetry != dev_rows[i].has_telemetry) {
        ui_->ab_devices_model->set_row_data(i, dev_rows[i]);
      }
    }
  } else {
    ui_->ab_devices_model->set_vector(dev_rows);
  }

  if (ui_->ab_share_folder_id > 0) {
    for (const auto& f : ui_->account_folders) {
      if (f.id == ui_->ab_share_folder_id) {
        ab->set_ab_share_folder_id(static_cast<int>(f.id));
        ab->set_ab_share_folder_name(UiText(f.name));
        std::vector<ui::AddressBookShare> sh_rows;
        for (const auto& sh : f.shares) {
          ui::AddressBookShare sr{};
          sr.user_id = static_cast<int>(sh.user_id);
          sr.username = UiText(sh.username);
          sr.display_name =
              UiText(sh.display_name.empty() ? sh.username : sh.display_name);
          sr.permission = UiText(sh.permission);
          sh_rows.push_back(std::move(sr));
        }
        ui_->ab_shares_model->set_vector(sh_rows);
        break;
      }
    }
  }

  std::vector<ui::AddressBookTechnician> tech_rows;
  for (const auto& tech : ui_->account_technicians) {
    ui::AddressBookTechnician tr{};
    tr.id = static_cast<int>(tech.id);
    tr.username = UiText(tech.username);
    tr.display_name =
        UiText(tech.display_name.empty() ? tech.username : tech.display_name);
    tech_rows.push_back(std::move(tr));
  }
  ui_->ab_techs_model->set_vector(tech_rows);

  ab->set_ab_status_text(UiText(
      "Sincronizado · " + std::to_string(total_devices) +
      (total_devices == 1 ? " equipo" : " equipos") + " (" +
      std::to_string(total_online) + " en línea)"));
}

void GuiApplication::RefreshAddressBook() {
  if (!ui_ || !ui_->account_session.has_value()) return;
  const auto [host, port] = ActiveAccountServer();
  const std::string token = ui_->account_session->token;
  auto alive = ui_->account_alive;
  // Silent background refresh: never toggle ab_busy so buttons/UI don't flicker ("Sincronizando...")
  std::thread([this, alive, host, port, token] {
    auto ab_res = account::FetchAddressBook(host, port, token);
    auto tech_res = ab_res.ok ? account::FetchTechnicians(host, port, token)
                              : account::TechniciansResponse{};
    slint::invoke_from_event_loop(
        [this, alive, ab_res = std::move(ab_res),
         tech_res = std::move(tech_res)]() mutable {
          if (!alive->load() || !ui_) return;
          if (!ab_res.ok) {
            const bool explicit_auth_revoked =
                (ab_res.error.http_status == 401 && ab_res.error.code == "unauthorized") ||
                (ab_res.error.http_status == 403 &&
                 (ab_res.error.code == "account_disabled" || ab_res.error.code == "plan_expired"));
            if (explicit_auth_revoked) {
              account::ClearSession(cache_path_);
              ui_->account_session.reset();
              ui_->account_folders.clear();
              SyncAccountMainBadge();
              ui_->main->set_ab_login_error(
                  UiText(account::TranslateErrorSpanish(ab_res.error)));
            } else {
              ui_->main->set_ab_error_text(
                  UiText(account::TranslateErrorSpanish(ab_res.error)));
            }
            return;
          }
          if (ui_->account_session && !ab_res.user.username.empty()) {
            ui_->account_session->user = ab_res.user;
            account::SaveSession(cache_path_, *ui_->account_session);
            SyncAccountMainBadge();
          }
          ui_->main->set_ab_show_wol(ab_res.show_wol);
          // Notify online/offline transitions with native OS notification if enabled.
          if (config_center_ && config_center_->IsNotifyDeviceStatus() &&
              !ui_->ab_prev_online_map.empty()) {
            for (const auto& f : ab_res.folders) {
              for (const auto& d : f.devices) {
                auto prev_it = ui_->ab_prev_online_map.find(d.device_id);
                if (prev_it != ui_->ab_prev_online_map.end() && prev_it->second != d.online) {
                  const std::string dev_name = d.name;
                  const bool is_online = d.online;
                  const std::string msg_txt = is_online
                      ? ("Equipo en línea: " + dev_name)
                      : ("Equipo desconectado: " + dev_name);
                  ui_->main->set_ab_status_text(UiText(
                      is_online ? ("🟢 " + msg_txt) : ("🔴 " + msg_txt)));
#ifdef __APPLE__
                  ShowMacBrandedNotification("Torobyte Remoto", dev_name, is_online);
#elif defined(_WIN32)
                  std::thread([dev_name, is_online] {
                    auto ps_escape = [](const std::string& in) {
                      std::string out;
                      out.reserve(in.size() + 16);
                      for (unsigned char c : in) {
                        if (c == '\'' || c == '"' || c == '`' || c == '$') out.push_back(' ');
                        else if (c >= 32 && c < 127) out.push_back(static_cast<char>(c));
                        else out.push_back(' ');
                      }
                      return out;
                    };
                    const std::string safe = ps_escape(dev_name);
                    // Use explicit PowerShell [char] Unicode escapes so cmd.exe codepage never garbles Spanish accents.
                    const std::string title_expr = is_online
                        ? "'Torobyte Remoto - En l' + [char]0x00ED + 'nea'"
                        : "'Torobyte Remoto - Desconectado'";
                    const std::string body_expr = is_online
                        ? ("'" + safe + " se conect' + [char]0x00F3 + ' al servidor'")
                        : ("'" + safe + " se desconect' + [char]0x00F3");
                    const std::string ps_cmd =
                        "powershell.exe -NoProfile -WindowStyle Hidden -Command \""
                        "Add-Type -AssemblyName System.Windows.Forms; Add-Type -AssemblyName System.Drawing; "
                        "$n = New-Object System.Windows.Forms.NotifyIcon; "
                        "try { $p = (Get-Process -Name 'Torobyte*','crossdesk*' -EA SilentlyContinue | Select-Object -First 1 -ExpandProperty Path); if ($p) { $n.Icon = [System.Drawing.Icon]::ExtractAssociatedIcon($p) } } catch {}; "
                        "if (-not $n.Icon) { $n.Icon = [System.Drawing.SystemIcons]::Application }; "
                        "$n.Visible = $true; "
                        "$t = " + title_expr + "; $b = " + body_expr + "; "
                        "$n.ShowBalloonTip(4500, $t, $b, [System.Windows.Forms.ToolTipIcon]::None); "
                        "Start-Sleep -Seconds 5; $n.Dispose()\"";
                    STARTUPINFOA si{};
                    si.cb = sizeof(si);
                    si.dwFlags = STARTF_USESHOWWINDOW;
                    si.wShowWindow = SW_HIDE;
                    PROCESS_INFORMATION pi{};
                    std::string mutable_cmd = ps_cmd;
                    if (CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                      CloseHandle(pi.hThread);
                      CloseHandle(pi.hProcess);
                    }
                  }).detach();
#endif
                }
              }
            }
          }
          ui_->ab_prev_online_map.clear();
          for (const auto& f : ab_res.folders) {
            for (const auto& d : f.devices) {
              ui_->ab_prev_online_map[d.device_id] = d.online;
            }
          }
          // Sync cloud preferences (privacy bg + call bg images) once per login session.
          if (!ui_->ab_prefs_synced && ui_->account_session) {
            ui_->ab_prefs_synced = true;
            const auto [phost, pport] = ActiveAccountServer();
            const std::string ptok = ui_->account_session->token;
            auto palive = ui_->account_alive;
            std::thread([this, palive, phost, pport, ptok] {
              auto prefs = account::FetchUserPreferences(phost, pport, ptok);
              if (!prefs.ok) return;
              auto decode_b64_to_file = [&](const std::string& b64, const std::string& fname) -> std::string {
                if (b64.empty() || fname.empty()) return "";
                static const int kDec[256] = {
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                    -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                    -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1};
                std::string raw;
                raw.reserve((b64.size() * 3) / 4);
                int val = 0, valb = -8;
                for (unsigned char c : b64) {
                  if (c >= 128 || kDec[c] == -1) continue;
                  val = (val << 6) + kDec[c];
                  valb += 6;
                  if (valb >= 0) {
                    raw.push_back(static_cast<char>((val >> valb) & 0xFF));
                    valb -= 8;
                  }
                }
                if (raw.empty()) return "";
                try {
                  std::filesystem::path dir = std::filesystem::path(cache_path_).parent_path() / "cloud_assets";
                  std::error_code ec;
                  std::filesystem::create_directories(dir, ec);
                  std::filesystem::path dst = dir / fname;
                  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                  out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
                  return dst.string();
                } catch (...) { return ""; }
              };
              const std::string priv_path = decode_b64_to_file(
                  prefs.privacy_custom_image_b64, prefs.privacy_custom_image_name);
              const std::string call_path = decode_b64_to_file(
                  prefs.call_bg_image_b64, prefs.call_bg_image_name);
              slint::invoke_from_event_loop([this, palive, prefs, priv_path, call_path] {
                if (!palive->load() || !ui_ || !config_center_) return;
                ui_->main->set_ab_show_wol(prefs.show_wol);
          if (prefs.has_app_settings) {
            if (config_center_->GetThemeMode() != prefs.theme_mode) {
              config_center_->SetThemeMode(prefs.theme_mode);
              ui_->theme_initialized = false;
            }
            const auto target_lang = (prefs.language == 1)
                ? ConfigCenter::LANGUAGE::ENGLISH
                : ConfigCenter::LANGUAGE::SPANISH;
            if (config_center_->GetLanguage() != target_lang) {
              config_center_->SetLanguage(target_lang);
              language_button_value_ = (prefs.language == 1)
                  ? localization::kEnglishLanguage
                  : localization::kSpanishLanguage;
              localization_language_ = target_lang;
              localization_language_index_ = localization::detail::ClampLanguageIndex(language_button_value_);
            }
            config_center_->SetNotifyDeviceStatus(prefs.notify_device_status);
            config_center_->SetSaveRemotePreviews(prefs.save_remote_previews);
            config_center_->SetShowRecentConnections(prefs.show_recent_connections);
            ui_->main->set_show_recent_connections(prefs.show_recent_connections);
            if (config_center_->IsIpDirectEnabled() != prefs.ip_direct_enabled &&
                !config_center_->IsIpDirectOnly()) {
              SaveNetworkAccess(prefs.ip_direct_enabled, false);
              for (const auto& w : {ui_->main, ui_->wall})
                w->set_ip_direct_enabled(config_center_->IsIpDirectEnabled());
              ApplyLanSettings();
            }
            config_center_->SetDeskHubEnabled(prefs.deskhub_enabled);
            if (prefs.video_codec >= 0 &&
                prefs.video_codec < static_cast<int>(ConfigCenter::kVideoEncodeFormats.size())) {
              config_center_->SetVideoEncodeFormat(ConfigCenter::kVideoEncodeFormats[prefs.video_codec]);
              video_encode_format_button_value_ = prefs.video_codec;
            }
            config_center_->SetDesktopRealtimeRateControl(prefs.desktop_realtime_rate_control);
            config_center_->SetForceRelay(prefs.force_relay);
            config_center_->SetClipboardSyncEnabled(prefs.clipboard_sync);
            config_center_->SetUseRemoteCursor(prefs.use_remote_cursor);
            config_center_->SetPauseVideoWhenMinimized(prefs.pause_video_when_minimized);
            config_center_->SetSwapMacosCtrlCmd(prefs.swap_macos_ctrl_cmd);
            SyncMacosModifierSwapSetting();
            config_center_->SetMuteLocalAudio(prefs.mute_local_audio);
            config_center_->SetAutoRecordSessions(prefs.auto_record_sessions);
            if (trusted_devices_ || !prefs.trusted_devices_only) {
              config_center_->SetTrustedDevicesOnly(prefs.trusted_devices_only);
            }
#ifdef __APPLE__
            config_center_->SetAutoVirtualDisplay(prefs.auto_virtual_display);
            if (config_center_->IsMacosImmersiveFullscreenEnabled() != prefs.macos_immersive_fullscreen) {
              config_center_->SetMacosImmersiveFullscreen(prefs.macos_immersive_fullscreen);
              SetMacStreamImmersiveFullscreen(prefs.macos_immersive_fullscreen);
            }
#endif
            ui_->main->set_deskhub_enabled(prefs.deskhub_enabled);
            ui_->main->set_notify_device_status_enabled(prefs.notify_device_status);
            ui_->main->set_force_relay_enabled(prefs.force_relay);
            settings_.ApplyPreviewPreference();
            if (!ui_->main->get_settings_open()) ResetSettingsUi(false);
            if (!ui_->wall->get_settings_open()) ResetSettingsUi(true);
          }
                if (prefs.has_privacy_flags) {
                  config_center_->SetPrivacyScreen(prefs.privacy_on_connect);
                  config_center_->SetPrivacyShowText(prefs.privacy_show_text);
                  config_center_->SetPrivacyShowImage(prefs.privacy_show_image);
                  config_center_->SetPrivacyShowTimer(prefs.privacy_show_timer);
                  config_center_->SetPrivacyTheme(prefs.privacy_theme);
                  config_center_->SetPrivacyShowTechnician(prefs.privacy_show_technician);
                  config_center_->SetPrivacyImageOpacity(prefs.privacy_image_opacity);
                  config_center_->SetPrivacyLocalUnlock(prefs.privacy_local_unlock);
                  config_center_->SetLockOnDisconnect(prefs.lock_on_disconnect);
                  ui_->main->set_privacy_on_connect_enabled(prefs.privacy_on_connect);
                  ui_->main->set_privacy_show_text(prefs.privacy_show_text);
                  ui_->main->set_privacy_show_image(prefs.privacy_show_image);
                  ui_->main->set_privacy_show_timer(prefs.privacy_show_timer);
                  ui_->main->set_privacy_theme_index(prefs.privacy_theme);
                  ui_->main->set_privacy_show_technician(prefs.privacy_show_technician);
                  ui_->main->set_privacy_image_opacity(prefs.privacy_image_opacity);
                  ui_->main->set_privacy_local_unlock_allowed(prefs.privacy_local_unlock);
                  ui_->main->set_lock_on_disconnect_enabled(prefs.lock_on_disconnect);
#if defined(_WIN32) || defined(__APPLE__)
                  const auto& modes = kPrivacyScreenModes;
                  if (prefs.privacy_mode >= 0 &&
                      prefs.privacy_mode < static_cast<int>(std::size(modes))) {
                    config_center_->SetPrivacyScreenMode(modes[prefs.privacy_mode]);
                    ui_->main->set_privacy_mode_index(prefs.privacy_mode);
                  }
#endif
                }
                if (!prefs.privacy_custom_text.empty()) {
                  config_center_->SetPrivacyCustomText(prefs.privacy_custom_text);
                  ui_->main->set_privacy_custom_text(UiText(prefs.privacy_custom_text));
                }
                if (!priv_path.empty()) {
                  config_center_->SetPrivacyCustomImage(priv_path);
                  ui_->main->set_privacy_custom_image_name(UiText(prefs.privacy_custom_image_name));
                }
                config_center_->SetCallBgMode(prefs.call_bg_mode);
                ui_->main->set_call_bg_mode(prefs.call_bg_mode);
                if (!call_path.empty()) {
                  config_center_->SetCallBgImagePath(call_path);
                  ui_->main->set_call_bg_image_name(UiText(prefs.call_bg_image_name));
                }
                {
                  std::lock_guard lock(host_wallpaper_mutex_);
                  synced_wallpaper_mode_ = std::clamp(prefs.wallpaper_mode, 0, 2);
                  synced_wallpaper_name_ = prefs.wallpaper_custom_image_name;
                  synced_wallpaper_b64_ = prefs.wallpaper_custom_image_b64;
                }
                config_center_->SetHideWallpaperOnConnect(prefs.wallpaper_mode != 0);
                ui_->main->set_hide_wallpaper_on_connect(prefs.wallpaper_mode != 0);
                SyncPrivacyScreenSettings();
              });
            }).detach();
          }
          ui_->account_folders = std::move(ab_res.folders);
          if (tech_res.ok) {
            ui_->account_technicians = std::move(tech_res.users);
          }
          RenderAddressBook();
        });
  }).detach();
}

void GuiApplication::OpenAddressBookWindow() {
  if (IsHostOnlyRuntime()) return;
  if (!ui_) return;
  ui_->main->set_address_book_open(true);
  RenderAddressBook();
  if (ui_->account_session.has_value()) {
    RefreshAddressBook();
  }
}

void GuiApplication::ShowStreamWindow(const std::shared_ptr<RemoteSession>& session) {
  session->stream_window_open_ = true;
  if (auto* view = FindStreamView(session->remote_id_)) {
    // Let the initial presentation install the display tabs and position the window.
    if (view->position_attempts > 0) return;
    auto& window = view->window->window();
    window.set_minimized(false);
    view->window->show();
    if (ui_ && ui_->main->window().is_visible() && !ui_->main->window().is_minimized()) {
      ui_->main->window().set_minimized(true);
    }
#if defined(__APPLE__)
    MacActivateWindow(window.appkit_view());
#elif defined(_WIN32)
    SetForegroundWindow(window.win32_hwnd());
#elif defined(__linux__) && !defined(__OHOS__)
    if (window.wayland_surface()) {
      platform::ActivateWaylandWindow(window.wayland_display(), window.wayland_surface(), {});
    } else {
      if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
      X11ActivateWindow(ui_->x11_focus_display, std::string(view->window->get_session_title()));
    }
#endif
  }
}

#if defined(__APPLE__)
void GuiApplication::ShowWindowForDockReopen() {
  const StreamView* target = nullptr;
  std::uint64_t latest_order = 0;
  for (const auto& [_, view] : ui_->streams) {
    const auto& window = view.window->window();
    if (view.session->closing_ || !view.session->stream_window_open_ ||
        !NativeWindowReady(window) ||
        (!window.is_visible() && !window.is_minimized()))
      continue;

    const auto order = StreamWindowActivationOrder(window.appkit_view());
    if (!target || order > latest_order ||
        (order == latest_order && view.Visible() && !target->Visible())) {
      target = &view;
      latest_order = order;
    }
  }

  if (target) ShowStreamWindow(target->session);
  else ShowMainWindow();
}
#endif

void GuiApplication::CloseDisconnectedSessions() {
  std::vector<std::shared_ptr<RemoteSession>> closed;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, props] : remote_sessions_) {
      if (!props) continue;
      const bool explicit_close = props->remote_close_pending_.exchange(false);
      const auto st = props->connection_status_.load();
      // IMPORTANT: peer_event_handler clears connection_established_ immediately
      // on disconnect/fail/close, BEFORE this UI tick runs! Check was_connected_
      // so established sessions that drop on Windows Server logon handoff or
      // internet hiccups reliably trigger seamless auto-reconnect.
      const bool established_drop =
          props->was_connected_ && !props->closing_ &&
          !props->lan_session_ && !props->wall_managed_ &&
          (st == MiniRtcConnectionStatus::MiniRtcConnectionDisconnected ||
           st == MiniRtcConnectionStatus::MiniRtcConnectionFailed ||
           st == MiniRtcConnectionStatus::MiniRtcConnectionClosed ||
           st == MiniRtcConnectionStatus::MiniRtcConnectionRemoteUnavailable);
      if (explicit_close || established_drop) {
        closed.push_back(props);
      }
    }
  }
  // CloseRemoteSession drains transport callbacks and takes the session map
  // lock. Do this on the UI thread, outside both the callback and map lock.
  for (const auto& props : closed) {
    if (props->remote_trust_rejected_) {
      const auto target = props->lan_session_
          ? lan::FormatEndpoint(props->lan_session_->target.address, props->lan_session_->target.port)
          : FormatPeerId(props->remote_id_.c_str());
      ui_->Window(props->wall_managed_)->set_untrusted_target(UiText(target));
    }
    // Seamless auto-reconnect when a previously connected cloud session drops
    // (Windows Server WTS logon session switch, host restart, or internet blip).
    const std::string rid = props->remote_id_;
    const auto* existing_view = FindStreamView(rid);
    const bool guest_expired = existing_view && existing_view->guest_limit_triggered;
    const bool should_auto_reconnect =
        ui_ && props->was_connected_ && !props->remote_trust_rejected_ &&
        !props->closing_ && !props->lan_session_ && !props->wall_managed_ &&
        !guest_expired && !rid.empty();

    if (should_auto_reconnect) {
      std::string pwd(props->remote_password_);
      if (pwd.empty() && thumbnail_) {
        pwd = thumbnail_->LoadConnectionPassword(rid, Thumbnail::ConnectionOrigin::Foreground);
      }
      if (pwd.empty()) {
        const std::string rid_digits = StripNineDigits(rid);
        for (const auto& folder : ui_->account_folders) {
          for (const auto& dev : folder.devices) {
            if (StripNineDigits(dev.device_id) == rid_digits && !dev.password.empty()) {
              pwd = dev.password;
              break;
            }
          }
          if (!pwd.empty()) break;
        }
      }

      SlintUi::AutoReconnectEntry entry;
      if (auto prev = ui_->auto_reconnects.find(rid); prev != ui_->auto_reconnects.end()) {
        entry = prev->second;
        if (!pwd.empty()) entry.password = std::move(pwd);
      } else {
        entry.password = std::move(pwd);
        entry.remember = props->remember_password_;
        entry.attempts_left = 40;
        entry.attempts_made = 0;
        if (existing_view) {
          entry.original_connected_since = existing_view->session_connected_since;
          entry.saved_authenticated_technician = existing_view->authenticated_technician;
          entry.has_saved_size = true;
          entry.saved_width = existing_view->normal_size.width;
          entry.saved_height = existing_view->normal_size.height;
        }
      }
      entry.next_attempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
      entry.attempt_started_at = {};

      // Tear down ONLY the stale transport peer while keeping the StreamWindow
      // open so the technician stays in the same window with a Reconnecting banner.
      if (controlled_remote_id_ == rid) ReleaseControl();
      keyboard_.ReleaseRemotePressedKeys(rid, "auto_reconnect");
      CloseRemoteSession(props);
      ResetRemoteSessionResources(props);
      {
        std::unique_lock lock(remote_sessions_mutex_);
        auto it = remote_sessions_.find(rid);
        if (it != remote_sessions_.end() && it->second == props) {
          remote_sessions_.erase(it);
        }
      }
      LOG_INFO("Keeping window open and scheduling seamless auto-reconnect for {} (attempts left={})",
               rid, entry.attempts_left);
      ui_->auto_reconnects[rid] = std::move(entry);
    } else {
      DisconnectSession(rid);
    }
  }

  // Drive any pending seamless auto-reconnects (Windows Server logon handoff / network interruption).
  if (ui_ && !ui_->auto_reconnects.empty()) {
    const auto now = std::chrono::steady_clock::now();
    const bool signal_online = IdConnectionsAllowed() && signal_connected_.load();
    std::vector<std::string> done_ids;
    std::vector<std::pair<std::string, SlintUi::AutoReconnectEntry>> to_try;
    for (auto& [rid, entry] : ui_->auto_reconnects) {
      if (auto props = FindRemoteSession(rid)) {
        const auto st = props->connection_status_.load();
        if (st == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          if (!entry.handoff_ready) {
            LOG_INFO("Seamless auto-reconnect succeeded for {}", rid);
            entry.handoff_ready = true;
          }
          continue;
        }
        if (st == MiniRtcConnectionStatus::MiniRtcConnectionIncorrectPassword) {
          LOG_WARN("Auto-reconnect stopped for {}: password changed or rejected", rid);
          done_ids.push_back(rid);
          continue;
        }
        if (st == MiniRtcConnectionStatus::MiniRtcConnectionConnecting ||
            st == MiniRtcConnectionStatus::MiniRtcConnectionGathering) {
          // Give each attempt up to 8s before recycling a stuck ICE/signaling attempt.
          if (entry.attempt_started_at != std::chrono::steady_clock::time_point{} &&
              now < entry.attempt_started_at + std::chrono::seconds(8)) {
            continue;
          }
        }
      }
      // Pause burning attempts while local internet / signaling server is offline;
      // reconnect immediately once signal comes back!
      if (!signal_online) {
        entry.next_attempt = now + std::chrono::milliseconds(500);
        continue;
      }
      if (now < entry.next_attempt) continue;
      if (entry.attempts_left <= 0) {
        LOG_WARN("Auto-reconnect exhausted for {}", rid);
        done_ids.push_back(rid);
        continue;
      }
      --entry.attempts_left;
      ++entry.attempts_made;
      entry.attempt_started_at = now;
      const int delay_ms = entry.attempts_made <= 5 ? 1500 : 2500;
      entry.next_attempt = now + std::chrono::milliseconds(delay_ms);
      to_try.emplace_back(rid, entry);
    }
    for (const auto& rid : done_ids) {
      ui_->auto_reconnects.erase(rid);
    }
    for (const auto& [rid, entry] : to_try) {
      if (auto stale = FindRemoteSession(rid)) {
        CloseRemoteSession(stale);
        ResetRemoteSessionResources(stale);
        std::unique_lock lock(remote_sessions_mutex_);
        remote_sessions_.erase(rid);
      }
      LOG_INFO("Auto-reconnecting session {} (attempt {}, {} remaining)",
               rid, entry.attempts_made, entry.attempts_left);
      ConnectTo(rid, entry.password.c_str(), entry.remember, true, false);
    }
  }
}

void GuiApplication::DisconnectSession(const std::string& id) {
  const auto props = FindRemoteSession(id);
  const std::string remote_id = props ? props->remote_id_ : id;
  if (ui_) {
    ui_->auto_reconnects.erase(id);
    ui_->auto_reconnects.erase(remote_id);
  }
  // A user disconnect also cancels work that could reconnect this device.
  // Mark in place: this can run while SyncGallery is iterating the queue.
  for (auto& operation : ui_->batch_operations) {
    if (operation.id == id || (props && operation.id == props->DeviceRecordId())) {
      operation.state = SlintUi::BatchOperation::State::Finished;
      operation.password.reset();
    }
  }
  CancelPendingConnection(remote_id);
  if (ui_->gallery_requested_auth == remote_id)
    ui_->gallery_requested_auth.clear();
  if (ui_->gallery_auth_id == remote_id) {
    ui_->gallery_auth_id.clear();
    show_connection_status_window_ = false;
  }
  if (!props) {
    return;
  }
  if (controlled_remote_id_ == remote_id)
    ReleaseControl();
  else if (!gallery_group_control_id_.empty())
    ReleasePressedInput();
  keyboard_.ReleaseRemotePressedKeys(remote_id, "stream_window_closed");
  {
    int cst = 0;
    {
      std::lock_guard lock(props->call_ui_mutex_);
      cst = props->call_state_;
    }
    if (cst != 0 || props->support_call_.IsActive()) {
      EndControllerSupportCall(props, true);
    } else {
      props->support_call_.Stop();
    }
  }
  CloseRemoteSession(props);
  ResetRemoteSessionResources(props);
  {
    std::unique_lock lock(remote_sessions_mutex_);
    remote_sessions_.erase(remote_id);
  }
  if (connection_dialog_target_ == remote_id) connection_dialog_target_.clear();
}

void GuiApplication::ResetPointerMotion() {
  ui_->pointer_motion = {};
  ui_->wall->global<ui::RemoteCursor>().invoke_reset();
  if (auto* view = FindStreamView(controlled_remote_id_); view && ui_->gallery_control_id.empty()) {
    EndSensitivityCapture(*view);
    view->sensitivity_capture = StreamView::SensitivityCapture::Ready;
    view->sensitivity_motion = {};
    view->window->global<ui::RemoteCursor>().invoke_reset();
  }
}

bool GuiApplication::PrepareSensitivityCapture(StreamView& view, VideoPoint local, bool pressed) {
#ifndef __OHOS__
  using Capture = StreamView::SensitivityCapture;
  auto& stream = view.window;
  if (config_center_->GetMouseSensitivityPercent() == 100) return true;
  const auto bounds = view.VideoFrame();
  if (!bounds || view.session->view_only_ || stream->get_fullscreen_transitioning()) return false;
  auto& state = view.sensitivity_capture;
  if (view.WaitingForSensitivityReentry()) {
    if (!bounds->Contains(local)) {
      if (state == Capture::WarpedEdge) return false;
      state = Capture::Ready;
      return false;
    }
    if (state == Capture::WarpedEdge) {
      // A queued move can still carry the coordinates from before the warp.
      constexpr float kReentryInset = 2;
      const auto edge = *view.sensitivity_exit_edge;
      if (!bounds->HasReenteredFrom(local, edge, kReentryInset)) return false;
      auto native = StreamPointerPosition(stream->window());
      if (!native) return false;
      native->y -= stream->get_video_area_top();
      if (!bounds->HasReenteredFrom(*native, edge, kReentryInset) ||
          stream->invoke_is_local_control_area(native->x, native->y)) return false;
      local = *native;
    } else if (!pressed) {
      if (state == Capture::Handoff) state = Capture::HandoffInside;
      return false;
    }
    state = Capture::Ready;
  }
  if (state == Capture::Ready && bounds->Contains(local) &&
      !stream->invoke_is_local_control_area(local.x, local.y)) {
    if (!stream->window().set_relative_mouse_capture(true)) {
      state = Capture::Unavailable;
    } else {
      keyboard_.TakeEscapePress();
      state = Capture::Active;
      view.sensitivity_motion.Start(local, *bounds);
      auto& cursor = stream->global<ui::RemoteCursor>();
      cursor.set_adjusted_y(local.y);
      cursor.set_adjusted_x(local.x);
      cursor.set_outside_video(false);
      stream->set_sensitivity_capture_active(true);
    }
  }
#endif
  return true;
}

void GuiApplication::EndSensitivityCapture(StreamView& view, std::optional<VideoPoint> handoff,
                                           std::optional<VideoEdge> edge) {
#ifndef __OHOS__
  using Capture = StreamView::SensitivityCapture;
  if (view.sensitivity_capture != Capture::Active) return;
  view.sensitivity_capture = Capture::Handoff;
  if (ui_->gallery_control_id.empty() && controlled_remote_id_ == view.session->remote_id_)
    ReleasePressedMouseButtons();
  auto& stream = view.window;
  const auto& window = stream->window();
  const auto place_handoff = [&] {
    if (!handoff) return false;
    const auto video_top = stream->get_video_area_top();
    if (edge) {
      if (const auto bounds = view.VideoFrame()) {
        constexpr float kEdgeExitOffset = 4;
        const auto outside = bounds->OffsetFromEdge(view.sensitivity_motion.Position(), *edge,
                                                    kEdgeExitOffset);
        const float pixel = 1 / std::max(1.0f, window.scale_factor());
        const auto inside = bounds->Clamp(bounds->OffsetFromEdge(*handoff, *edge, -pixel));
        // At the outermost display edge, land just inside the frame.
        if (PlaceStreamControlPointer(window, outside.x, video_top + outside.y, true) ||
            PlaceStreamControlPointer(window, inside.x, video_top + inside.y, true)) return true;
      }
    }
    return PlaceStreamControlPointer(window, handoff->x, video_top + handoff->y);
  };
  stream->invoke_reset_pressed_input();
  bool placed = false;
#if defined(__APPLE__)
  // Quartz can place the cursor while it is still disassociated.
  placed = place_handoff();
  window.set_relative_mouse_capture(false);
#else
  // Windows and X11 must remove confinement before moving the hidden cursor.
  window.release_relative_mouse_capture([&] { placed = place_handoff(); });
#endif
  view.sensitivity_exit_edge = placed ? edge : std::nullopt;
  stream->global<ui::RemoteCursor>().invoke_reset();
  stream->set_sensitivity_capture_active(false);
  view.sensitivity_motion = {};
  if (placed) {
    if (edge) {
      view.sensitivity_capture = Capture::WarpedEdge;
    } else if (stream->invoke_is_local_control_area(handoff->x, handoff->y)) {
      view.sensitivity_capture = Capture::Ready;
    }
  }
#endif
}

bool GuiApplication::FlushSensitivityCapture(StreamView& view) {
#ifndef __OHOS__
  auto& stream = view.window;
  const auto bounds = view.VideoFrame();
  const int percent = config_center_->GetMouseSensitivityPercent();
  double dx = 0, dy = 0;
  if (!bounds || percent == 100 || !stream->window().take_relative_mouse_motion(dx, dy)) {
    EndSensitivityCapture(view);
    return false;
  }
  if (keyboard_.TakeEscapePress()) {
    EndSensitivityCapture(view, bounds->Clamp(view.sensitivity_motion.Position()));
    return false;
  }
  const auto previous = view.sensitivity_motion.Position();
  const auto point = view.sensitivity_motion.Move(dx, dy, *bounds, percent);
  // Keep the remote drag captured until its last button-up has been sent.
  const bool can_handoff = ui_->pressed_mouse_buttons.empty();
  // The toolbar can sit over a black bar. Use the attempted motion only for
  // local hit testing, and keep the displayed and forwarded hotspot in-frame.
  const VideoBounds surface{0, 0, stream->get_video_area_width(), stream->get_video_area_height()};
  const auto toolbar_target = surface.Clamp(view.sensitivity_motion.ProjectedPosition());
  if (can_handoff && stream->invoke_is_local_control_area(toolbar_target.x, toolbar_target.y)) {
    EndSensitivityCapture(view, toolbar_target);
    return false;
  }
  if (point.x != previous.x || point.y != previous.y) {
    auto& cursor = stream->global<ui::RemoteCursor>();
    cursor.set_adjusted_y(point.y);
    cursor.set_adjusted_x(point.x);
    SendPointerInput(static_cast<int>(slint::PointerEventButton::Other),
                     static_cast<int>(slint::PointerEventKind::Move), point.x, point.y, false);
  }
  const auto edge = view.sensitivity_motion.ExitEdge();
  if (can_handoff && edge && !stream->get_fullscreen_enabled()) {
    // Native placement can round to a physical pixel. Stay at least one
    // physical pixel inside the exclusive frame edges.
    const float pixel = 1 / std::max(0.01f, stream->window().scale_factor());
    const VideoPoint target{std::min(point.x, std::max(bounds->left, bounds->right - pixel)),
                            std::min(point.y, std::max(bounds->top, bounds->bottom - pixel))};
    EndSensitivityCapture(view, target, edge);
    return false;
  }
#endif
  return true;
}

std::optional<VideoPoint> GuiApplication::MapRemotePointer(
    RemoteSession& session, float x, float y, bool apply_sensitivity) {
  const bool gallery = !ui_->gallery_control_id.empty();
  auto* view = FindStreamView(session.remote_id_);
  if (!gallery && !view) return std::nullopt;
  if (ui_->input_display >= 0) {
    const auto& window = view->display_windows.at(ui_->input_display).window;
    const auto size = window->get_frame().size();
    return MapVideoPoint(x, y, window->get_video_area_width(), window->get_video_area_height(),
                         size.width, size.height);
  }
  const auto width = gallery ? ui_->wall->get_gallery_video_width()
                             : view->window->get_video_area_width();
  const auto height = gallery ? ui_->wall->get_gallery_video_height()
                              : view->window->get_video_area_height();
  std::optional<VideoBounds> bounds;
  if (gallery) {
    std::lock_guard lock(session.video_frame_mutex_);
    bounds = ContainedVideoBounds(width, height, session.video_width_, session.video_height_);
  } else {
    bounds = view->VideoFrame();
  }
  if (!bounds) return std::nullopt;
  if (!apply_sensitivity) return bounds->Normalize({x, y});
  if (!gallery && view->sensitivity_capture == StreamView::SensitivityCapture::Active)
    return bounds->Normalize(view->sensitivity_motion.Position());

  const auto& cursor = gallery ? ui_->wall->global<ui::RemoteCursor>()
                               : view->window->global<ui::RemoteCursor>();
  if (!std::isfinite(width) || !std::isfinite(height) ||
      !(width > 0 && height > 0 && x >= 0 && x < width && y >= 0 && y < height)) {
    cursor.set_adjusted_x(-1);
    cursor.set_outside_video(true);
    return std::nullopt;
  }
  const int percent = config_center_->GetMouseSensitivityPercent();
  if (percent != 100) {
    auto& motion = gallery ? ui_->pointer_motion : view->sensitivity_motion;
    if (!cursor.get_adjusted()) {
      if (!bounds->Contains({x, y})) return std::nullopt;
      motion.Start({x, y}, *bounds);
    }
    const auto adjusted = motion.Update({x, y}, *bounds, percent);
    x = adjusted.x;
    y = adjusted.y;
    cursor.set_adjusted_y(y);
    cursor.set_adjusted_x(x);
  }
  const auto point = bounds->Normalize({x, y});
  cursor.set_outside_video(!point);
  // The stream takes over local hover after this callback. Do not send the
  // covered move, press or scroll to the peer.
  if (percent != 100 && !gallery && ui_->pressed_mouse_buttons.empty() &&
      view->window->invoke_is_local_control_area(x, y)) {
    return std::nullopt;
  }
  return point;
}

void GuiApplication::SyncPointerShift(bool shift) {
  if (ui_->gallery_control_id.empty() && !start_keyboard_capturer_) return;
  if (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_) {
    // A native Shift edge may already be queued for the next UI tick.
    devices_.DrainCapturedKeyboardInput();
  } else {
    keyboard_.SyncPointerShift(shift);
  }
}

void GuiApplication::EndGameMouse(StreamView& view) {
  if (!view.window->get_game_mode_enabled()) return;
  view.window->set_game_mode_enabled(false);
  if (view.window->get_game_mouse_active()) {
    if (controlled_remote_id_ == view.session->remote_id_ && ui_->gallery_control_id.empty())
      ReleasePressedMouseButtons(true);
    view.window->set_game_mouse_active(false);
#ifndef __OHOS__
    view.window->window().set_relative_mouse_capture(false);
#endif
  }
  view.window->invoke_reset_pressed_input();
}

bool GuiApplication::FlushGameMouseMotion(StreamView& view) {
#ifndef __OHOS__
  double dx = 0, dy = 0;
  if (keyboard_.TakeEscapePress()) {
    EndGameMouse(view);
    return false;
  }
  if (!view.window->get_game_mouse_active()) return true;
  if (view.window->window().take_relative_mouse_motion(dx, dy)) {
    if (dx || dy) {
      const float gain = config_center_->GetMouseSensitivityPercent() / 100.0f;
      RemoteAction action{};
      action.type = ControlType::mouse;
      action.m = view.game_motion.Move(dx * gain, dy * gain);
      if (action.m.dx || action.m.dy) SendRemoteInput(action);
    }
    return true;
  }
#endif
  EndGameMouse(view);
  return false;
}

void GuiApplication::SendPointerInput(int button, int kind, float x, float y,
                                      bool shift, bool relative) {
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_) {
    return;
  }
  if (kind == 0) {
    ReleaseControl();
    return;
  }
  if (kind == 2 && !ui_->pressed_mouse_buttons.count(button)) return;
  auto point = relative ? VideoPoint{} : MapRemotePointer(*props, x, y);
  if (!point) {
    if (kind != 2) return;
    point = VideoPoint{ui_->pointer_x, ui_->pointer_y};
  }

  RemoteAction action{};
  action.type = ControlType::mouse;
  action.m.x = point->x;
  action.m.y = point->y;
  action.m.relative = relative;
  action.mouse_display = relative ? -1 : ui_->PointerDisplay(*props);
  // Slint enum order: Cancel=0, Down=1, Up=2, Move=3 and
  // Other=0, Left=1, Right=2, Middle=3.
  if (kind == 3) {
    action.m.flag = MouseFlag::move;
  } else if (kind == 1) {
    if (button == 1)
      action.m.flag = MouseFlag::left_down;
    else if (button == 2)
      action.m.flag = MouseFlag::right_down;
    else if (button == 3)
      action.m.flag = MouseFlag::middle_down;
    else
      return;
  } else if (kind == 2) {
    if (button == 1)
      action.m.flag = MouseFlag::left_up;
    else if (button == 2)
      action.m.flag = MouseFlag::right_up;
    else if (button == 3)
      action.m.flag = MouseFlag::middle_up;
    else
      return;
  } else {
    return;
  }

  if (kind == 1) {
    SyncPointerShift(shift);
    ui_->pressed_mouse_buttons.insert(button);
  }
  if (kind == 2) ui_->pressed_mouse_buttons.erase(button);
  ui_->pointer_display = action.mouse_display;
  ui_->pointer_x = point->x;
  ui_->pointer_y = point->y;
  SendRemoteInput(action);
}

void GuiApplication::SendScrollInput(float delta_x, float delta_y, float x,
                                     float y, bool shift, bool precise, bool relative) {
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_) {
    return;
  }
  const auto point = relative ? VideoPoint{} : MapRemotePointer(*props, x, y);
  if (!point) {
    return;
  }
  RemoteAction action{};
  action.type = ControlType::mouse;
  action.m.x = point->x;
  action.m.y = point->y;
  action.m.relative = relative;
  action.mouse_display = relative ? -1 : ui_->PointerDisplay(*props);
  const bool vertical = std::abs(delta_y) >= std::abs(delta_x);
  const float delta = vertical ? delta_y : delta_x;
  action.m.flag =
      vertical ? MouseFlag::wheel_vertical : MouseFlag::wheel_horizontal;
  ui_->pointer_display = action.mouse_display;
  ui_->pointer_x = point->x;
  ui_->pointer_y = point->y;
  SyncPointerShift(shift);
  SendRemoteInput(action, delta, precise);
}

#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
bool GuiApplication::UseLocalKeyboardLayout() {
  if (controlled_remote_id_.empty()) return false;
  if (auto* view = FindStreamView(controlled_remote_id_);
      ui_->input_display < 0 && ui_->gallery_control_id.empty() && view && view->window->get_game_mode_enabled())
    return false;
  if (gallery_group_control_id_ != controlled_remote_id_) {
    const auto props = FindRemoteSession(controlled_remote_id_);
    return props && props->layout_text_supported_;
  }
  // A group shares one physical key state. Use text only when every
  // recipient can consume the same sequence of commits and shortcuts.
  std::shared_lock lock(remote_sessions_mutex_);
  bool has_recipient = false;
  for (const auto& [id, props] : remote_sessions_) {
    if (!props || !props->peer_ || props->closing_ || props->view_only_ ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) continue;
    if (!props->layout_text_supported_) return false;
    has_recipient = true;
  }
  return has_recipient;
}
#endif

void GuiApplication::SendKeyInput(const std::string& text, bool pressed,
                                  bool control, bool alt, bool shift,
                                  bool meta) {
  (void)control;
  (void)alt;
  (void)meta;
  auto props = FindRemoteSession(controlled_remote_id_);
  if (!props || !props->peer_ || !props->control_mouse_ ||
      props->connection_status_.load() != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
    return;
  }


  // Native capture forwards the event independently. Slint keyboard events
  // are used only by platforms whose native capture backend is unavailable.
  if (keyboard_capturer_is_started_ && !keyboard_capturer_uses_window_events_) {
    return;
  }

  const int virtual_key = SlintKeyToWindowsVk(text);
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  const auto character = DecodeFirstUtf8CodePoint(text);
  if (character > 0x20 && !(character >= 0x7f && character <= 0x9f) &&
      !(character >= 0xF700 && character <= 0xF8FF) &&
      UseLocalKeyboardLayout() && (
#if defined(__linux__) && !defined(__OHOS__)
          keyboard_.UsesWaylandWindow() ||
#endif
          !keyboard_.IsKeyPressed(virtual_key))) {
    // Slint already provides layout-resolved text when the native hook is unavailable.
    bool text_chord = !control && !alt;
#ifdef _WIN32
    if (!text_chord && !meta && character <= 0xffff &&
        keyboard_.IsKeyPressed(VK_RMENU) && !keyboard_.IsKeyPressed(VK_LMENU) &&
        !keyboard_.IsKeyPressed(VK_RCONTROL)) {
      // Right Alt is also an ordinary shortcut modifier on some layouts.
      const SHORT stroke = VkKeyScanExW(static_cast<wchar_t>(character), GetKeyboardLayout(0));
      text_chord = stroke != -1 && (HIBYTE(stroke) & 6) == 6;  // Ctrl + Alt
    }
#elif defined(__APPLE__)
    // Slint maps Command to control and Control to meta. Option selects characters.
    text_chord = !control;
#endif
    if (!meta && text_chord) {
      keyboard_.SyncPointerShift(shift);
      keyboard_.SendWindowKey(virtual_key, pressed, shift, false, text);
      return;
    }
  }
#endif
  keyboard_.SendWindowKey(virtual_key, pressed, shift, text == "\x13");
}

void GuiApplication::OpenFileDialog(const std::string& title,
                                   std::function<void(std::string)> completion) {
  if (!ui_ || exit_) return;
  if (ui_->file_dialog_open) {
    completion({});
    return;
  }
  ui_->file_dialog_open = true;
  std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
  auto finished = [this, lifetime, completion = std::move(completion)](std::string path) {
    // Native callbacks can arrive after cancellation during application exit.
    if (lifetime.expired()) return;
    ui_->file_dialog_open = false;
    if (!exit_) completion(std::move(path));
  };
#if defined(__APPLE__)
  OpenNativeFileDialog(title, std::move(finished));
#else
  const char* path =
      tinyfd_openFileDialog(title.c_str(), "", 0, nullptr, nullptr, 0);
  finished(path ? path : "");
#endif
}

#if _WIN32
void GuiApplication::CancelReceiveFolderDialog() {
  auto& picker = ui_->receive_folder_dialog;
  if (!picker) return;
  picker->stop.request_stop();
  ui_->Window(picker->gallery)->set_receive_folder_pending(false);
  picker.reset();
  ui_->file_dialog_open = false;
}

void GuiApplication::PollReceiveFolderDialog() {
  auto& picker = ui_->receive_folder_dialog;
  if (!picker || picker->result.wait_for(0ms) != std::future_status::ready) return;

  auto& window = ui_->Window(picker->gallery);
  try {
    const auto path = picker->result.get();
    if (window->get_settings_open() && !path.empty()) {
      window->set_file_save_path(UiText(path));
    }
  } catch (const std::exception& error) {
    LOG_WARN("Windows folder selection failed: {}", error.what());
  }
  window->set_receive_folder_pending(false);
  picker.reset();
  ui_->file_dialog_open = false;
}
#endif

void GuiApplication::ExportDiagnosticLogs() {
  if (!ui_ || exit_ || ui_->file_dialog_open || ui_->diagnostic_export.valid()) return;
  ui_->file_dialog_open = true;
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_feedback_exporting(true);
    window->set_feedback_status("");
    window->set_feedback_saved_path("");
    window->set_feedback_succeeded(false);
  }
  const auto filename = feedback::DiagnosticFileName();
  const auto title = localization::Literal("导出诊断日志", localization_language_index_);
  std::weak_ptr<void> lifetime = ui_->file_dialog_lifetime;
  auto finished = [this, lifetime](std::string path) {
    if (lifetime.expired()) return;
    ui_->file_dialog_open = false;
    if (exit_) return;
    if (path.empty()) {
      for (const auto& window : {ui_->main, ui_->wall}) window->set_feedback_exporting(false);
      return;
    }
    try {
      auto destination = PathFromUtf8(path);
      auto extension = destination.extension().string();
      std::transform(extension.begin(), extension.end(), extension.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (extension != ".zip") {
        destination += ".zip";
        path += ".zip";
        // The save dialog only confirms replacement of the original path.
        if (std::filesystem::exists(destination)) throw std::runtime_error("Destination exists");
      }
#ifdef __OHOS__
      // The folder picker cannot confirm replacement of an existing archive.
      if (std::filesystem::exists(destination)) throw std::runtime_error("Destination exists");
#endif
      ui_->diagnostic_saved_path = path;
      get_logger()->flush();
      std::optional<std::filesystem::path> host_logs;
#ifdef _WIN32
      if (managed_host_frontend_) {
        host_logs.emplace();
        if (local_host_ && local_host_->Connected()) {
          const auto directory = local_host_status_.values.value(
              "diagnostic_log_directory", std::string{});
          if (!directory.empty()) host_logs = PathFromUtf8(directory);
        }
      }
#endif
      ui_->diagnostic_export = std::async(std::launch::async,
          [logs = path_manager_->GetLogPath(), destination, host_logs] {
            return feedback::ExportDiagnostics(logs, logs, destination, CROSSDESK_VERSION,
                                               std::time(nullptr), host_logs);
          });
    } catch (...) {
      for (const auto& window : {ui_->main, ui_->wall}) {
        window->set_feedback_exporting(false);
        window->set_feedback_status(UiText(localization::Literal(
            "无法保存诊断包，请选择其他位置重试。", localization_language_index_)));
      }
    }
  };
#if defined(__APPLE__)
  SaveNativeFileDialog(title, filename, std::move(finished));
#elif defined(__OHOS__)
  const char* folder = tinyfd_selectFolderDialog(title.c_str(), "");
  finished(folder ? std::string(folder) + "/" + filename : "");
#else
  const char* filters[] = {"*.zip"};
  const char* path = tinyfd_saveFileDialog(title.c_str(), filename.c_str(), 1,
                                         filters, "ZIP archive");
  finished(path ? path : "");
#endif
}

void GuiApplication::PollDiagnosticExport() {
  if (!ui_->diagnostic_export.valid() ||
      ui_->diagnostic_export.wait_for(0ms) != std::future_status::ready) return;
  feedback::ExportResult result{feedback::ExportError::write_failed};
  try { result = ui_->diagnostic_export.get(); } catch (...) {}
  const char* message = "无法保存诊断包，请选择其他位置重试。";
  switch (result.error) {
    case feedback::ExportError::none:
      message = "诊断日志已导出，请将 ZIP 附到 GitHub Issue。"; break;
    case feedback::ExportError::no_logs:
      message = "没有找到可导出的日志。"; break;
    case feedback::ExportError::read_failed:
      message = "无法读取日志，请稍后重试。"; break;
    case feedback::ExportError::too_large:
      message = "日志文件过大，无法导出。"; break;
    case feedback::ExportError::write_failed: break;
  }
  const bool succeeded = result.error == feedback::ExportError::none;
  for (const auto& window : {ui_->main, ui_->wall}) {
    window->set_feedback_exporting(false);
    window->set_feedback_succeeded(succeeded);
    window->set_feedback_status(UiText(localization::Literal(message, localization_language_index_)));
    window->set_feedback_saved_path(UiText(succeeded ? ui_->diagnostic_saved_path : ""));
  }
}

bool GuiApplication::OpenUrl(const std::string& url) {
  return SDL_OpenURL(url.c_str());
}

void GuiApplication::SyncAudioPlayback() {
  const bool wall_open = ui_ && ui_->wall->window().is_visible();

  std::lock_guard delivery_lock(audio_delivery_mutex_);
  std::shared_lock lock(remote_sessions_mutex_);
  for (const auto& [id, props] : remote_sessions_) {
    const bool allowed = !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        props->audio_capture_button_pressed_ &&
        (props->stream_window_open_ || (wall_open && props->wall_managed_));
    if (props->audio_allowed_.exchange(allowed) != allowed)
      props->preview_needs_sync_ = true;
    if (!allowed) devices_.ClearAudio(id);
  }
}

void GuiApplication::ReleasePressedInput(bool preserve_local_ui) {
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [_, session] : remote_sessions_) session->scroll_ = {};
  }
  ResetPointerMotion();
  keyboard_.ForceReleasePressedKeys();
  auto* view = FindStreamView(controlled_remote_id_);
  if (view && ui_->gallery_control_id.empty()) EndGameMouse(*view);
  ReleasePressedMouseButtons();
  if (view && ui_->gallery_control_id.empty()) {
    if (preserve_local_ui) view->window->invoke_reset_pressed_input();
    else view->window->invoke_reset_input_state();
  }
}

void GuiApplication::ReleasePressedMouseButtons(bool relative) {
  for (int button : ui_->pressed_mouse_buttons) {
    RemoteAction action{};
    action.type = ControlType::mouse;
    action.m.relative = relative;
    action.mouse_display = ui_->pointer_display;
    action.m.x = ui_->pointer_x;
    action.m.y = ui_->pointer_y;
    action.m.flag = button == 1   ? MouseFlag::left_up
                    : button == 2 ? MouseFlag::right_up
                                  : MouseFlag::middle_up;
    SendRemoteInput(action);
  }
  ui_->pressed_mouse_buttons.clear();
}

void GuiApplication::ReleaseControl(bool preserve_local_ui) {
  if (ui_->releasing_input) return;
  ui_->releasing_input = true;
  focus_on_stream_window_ = false;
  const auto gallery_target = ui_->gallery_control_id;
  devices_.StopKeyboardCapturer();
#if defined(__linux__) && !defined(__OHOS__)
  keyboard_.SetWaylandSurface(nullptr);
  devices_.SetXWaylandKeyboardWindow(0);
#endif
  ReleasePressedInput(preserve_local_ui);
  gallery_group_control_id_.clear();
  ui_->wall->set_gallery_group_controlling(false);
  ui_->wall->set_gallery_remote_cursor_shape(
      static_cast<int>(RemoteCursorShape::default_cursor));
  if (!ui_->gallery_control_id.empty()) {
    ui_->gallery_control_id.clear();
    ui_->wall->set_gallery_controlling(false);
  }
  if (auto props = FindRemoteSession(controlled_remote_id_)) {
    ++props->input_generation_;
    props->legacy_display_input_.DiscardPending();
    props->clipboard_focused_ = false;
    if (props->remote_id_ == gallery_target) {
      props->control_mouse_ = ui_->gallery_previous_mouse_control;
      props->enable_mouse_control_ = props->control_mouse_;
    }
  }
  controlled_remote_id_.clear();
  ui_->input_display = -1;
  start_keyboard_capturer_ = false;
  ui_->releasing_input = false;
}

void GuiApplication::ShowGalleryWindow() {
  if (!ui_) return;
  auto& window = ui_->wall->window();
  if (!window.is_visible()) {
    ReleaseControl();
    std::vector<std::shared_ptr<RemoteSession>> sessions;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [_, props] : remote_sessions_)
        if (props && !props->closing_) sessions.push_back(props);
    }
    for (const auto& props : sessions) MuteRemoteAudio(props);
    if (!ui_->gallery_shown) {
      ui_->gallery_window.BeginRestore();
      RestoreWindowGeometry(true, true);
      ui_->gallery_shown = true;
    }
    need_to_send_recent_connections_ = true;
    ui_->wall->show();
  }
  window.set_minimized(false);
#if defined(__APPLE__)
  ConfigureMainWindowChrome(window.appkit_view(), true);
  MacActivateWindow(window.appkit_view());
  ui_->gallery_native_titlebar_attempts = 30;
#elif defined(_WIN32)
  ConfigureWindowsWindowIcons(window.win32_hwnd());
  SetForegroundWindow(window.win32_hwnd());
#elif defined(__linux__) && !defined(__OHOS__)
  if (!ui_->x11_focus_display) ui_->x11_focus_display = XOpenDisplay(nullptr);
  X11ActivateWindow(ui_->x11_focus_display, std::string(ui_->wall->get_window_title()));
#endif
  ui_->gallery_synced = {};
  SyncGallery();
}

void GuiApplication::CloseGalleryWindow() {
  if (!ui_) return;
  if (ui_->wall->get_lan_open()) {
    ui_->wall->invoke_lan_cancel_connect();
    ui_->wall->set_lan_open(false);
  }
  ReleaseControl();
  // Snapshot all receivers, not just the current wall page/group. Include
  // requests without a live session so no queued work can reconnect on close.
  std::set<std::string> disconnect_ids;
  {
    std::shared_lock lock(remote_sessions_mutex_);
    for (const auto& [id, _] : remote_sessions_) disconnect_ids.insert(id);
  }
  for (const auto& [id, _] : pending_reconnects_) disconnect_ids.insert(id);
  for (const auto& operation : ui_->batch_operations)
    disconnect_ids.insert(operation.id);
  {
    std::lock_guard lock(pending_presence_probe_mutex_);
    if (!pending_presence_remote_id_.empty())
      disconnect_ids.insert(pending_presence_remote_id_);
  }
  // Reuse explicit disconnect: cancel retries, release input/media resources,
  // and queue peer teardown without waiting for the transport on the UI thread.
  for (const auto& id : disconnect_ids) DisconnectSession(id);
  need_to_rejoin_ = false;
  ui_->wall->invoke_reset_gallery_transient();
  ui_->wall->set_alias_open(false);
  ui_->wall->set_rename_group_open(false);
  ui_->wall->set_delete_open(false);
  ui_->wall->set_device_group_open(false);
  ui_->wall->set_self_host_settings_open(false);
  ui_->wall->set_settings_open(false);
  ui_->wall->set_about_open(false);
  ui_->wall->set_messages_open(false);
  ResetSettingsUi(true);
  ui_->gallery_requested_auth.clear();
  ui_->gallery_auth_id.clear();
  show_connection_status_window_ = false;
  SyncConnectionDialog();
  SyncWindowGeometry(true);
  ui_->gallery_transition.Cancel();
  ui_->wall->set_gallery_transitioning(false);
  ui_->window_saved = {};
  SaveGalleryWindowState();
#if defined(__APPLE__)
  // Restore application presentation options while the wall is hidden. Its
  // remembered fullscreen preference is applied again on the next open.
  if (IsGalleryWindowFullscreen()) {
    SetGalleryWindowFullscreen(false);
    ui_->gallery_window.BeginRestore();
  }
#endif
  ui_->wall->hide();
  ui_->gallery_synced = {};
  SyncGallery();
  SyncStreamWindows();
}

void GuiApplication::ToggleGalleryFullscreen() {
  if (!ui_ || !ui_->wall->window().is_visible() ||
      ui_->gallery_transition.Active()) return;
#if defined(__APPLE__)
  const bool fullscreen = IsGalleryWindowFullscreen();
#else
  const bool fullscreen = ui_->wall->window().is_fullscreen();
#endif
  const bool target = !(ui_->gallery_window.Restoring()
                            ? ui_->gallery_window.wall_fullscreen : fullscreen);
  ui_->gallery_transition.Begin(target, std::chrono::steady_clock::now());
  // Fullscreen only changes presentation. End held gestures before blocking
  // input, but retain the controlled session and its keyboard focus.
  if (!ui_->gallery_control_id.empty()) ReleasePressedInput();
  ui_->wall->set_gallery_transitioning(true);
  ui_->gallery_synced = {};
}

void GuiApplication::SaveGalleryWindowState() {
  if (ui_->wall->get_gallery_resizing() || ui_->connection_window.Restoring() ||
      (ui_->wall->window().is_visible() && ui_->gallery_window.Restoring()) ||
      ui_->gallery_transition.Active()) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - ui_->window_saved > 1s || exit_) {
    const float scale = ui_->loaded_window_scale[1] > 0
        ? ui_->loaded_window_scale[1]
        : std::max(ui_->wall->window().scale_factor(), 1.0f);
    const float connection_scale = std::max(ui_->main->window().scale_factor(), 1.0f);
    nlohmann::json state{{"version", 2},
                         {"tile_width", ui_->wall->get_gallery_tile_width()},
                         {"focus_rail_height", ui_->wall->get_gallery_focus_rail_height()},
                         {"fullscreen", ui_->gallery_window.wall_fullscreen},
                         {"maximized", ui_->gallery_window.wall_maximized}};
    if (ui_->gallery_window.wall_size) {
      state["width"] = int(std::lround(ui_->gallery_window.wall_size->width));
      state["height"] = int(std::lround(ui_->gallery_window.wall_size->height));
    }
    if (ui_->gallery_window.wall_position) {
      state["wall_x"] = ui_->gallery_window.wall_position->x / scale;
      state["wall_y"] = ui_->gallery_window.wall_position->y / scale;
    }
    if (ui_->connection_window.connection_position) {
      state["connection_x"] =
          ui_->connection_window.connection_position->x / connection_scale;
      state["connection_y"] =
          ui_->connection_window.connection_position->y / connection_scale;
    }
    const auto text = state.dump();
    if (text != ui_->saved_window_signature &&
        gallery::WriteAtomically(std::filesystem::path(cache_path_) / "deskhub.json.window", text))
      ui_->saved_window_signature = text;
    ui_->window_saved = now;
  }
}

bool GuiApplication::AddGalleryDevice(const std::string& input,
                                      const std::string& password,
                                      const std::string& group,
                                      bool remember_password, bool direct) {
  const auto error = [this](const char* zh) {
    ui_->wall->set_gallery_notice(UiText(
        localization::Literal(zh, localization_language_index_).c_str()));
    return false;
  };
  auto updated = ui_->gallery;
  std::string id;
  if (direct) {
    if (!LanAvailable()) return error("IP 连接未就绪");
    try {
      id = updated.RegisterLanEndpoint(Trim(input));
    } catch (const std::exception& e) {
      ui_->wall->set_gallery_notice(
          ui_->wall->global<ui::LanStrings>().invoke_error_message(UiText(e.what())));
      return false;
    }
    if (!lan::ValidPassword(password))
      return error("访问密码必须为 6 位英文字母或数字，区分大小写。");
  } else {
    id = gallery::Workspace::NormalizeId(input);
    if (!gallery::Workspace::ValidId(id))
      return error("请输入有效的 9 位设备 ID");
    if (password.empty() || password.size() > 32 ||
        password.find_first_not_of(
            "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") !=
            std::string::npos)
      return error("请输入 1–6 位英文字母或数字密码");
    if (!signal_connected_ && !DetachedHostFrontend())
      return error("尚未连接服务器，请稍后重试");
  }
  using State = SlintUi::BatchOperation::State;
  for (const auto& operation : ui_->batch_operations)
    if (operation.id == id && operation.action == "connect" &&
        (operation.state == State::Queued || operation.state == State::Running))
      return error("该设备正在连接，请稍候");

  auto target_group = group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      target_group, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) return error(message);
  updated.Add(id, target_group);
  if (!updated.Save(ui_->gallery_path))
    return error("保存失败，请重试");
  ui_->gallery = std::move(updated);
  ui_->gallery_hidden_active_ids.erase(id);
  if (auto props = FindRemoteSession(id)) {
    props->wall_managed_ = true;
    MuteRemoteAudio(props);
  }
  for (auto& operation : ui_->batch_operations)
    if (operation.id == id && operation.action == "connect" &&
        operation.state == State::AwaitingPassword)
      operation.state = State::Finished;
  SlintUi::BatchOperation operation;
  operation.id = id;
  operation.action = "connect";
  operation.password = password;
  operation.remember_password = remember_password;
  ui_->batch_operations.push_back(std::move(operation));
  if (!direct) ui_->gallery_requested_auth = id;
  ui_->gallery_focus.clear();
  ui_->wall->set_gallery_group_index(0);
  const auto ids = ui_->gallery.Ids();
  ui_->gallery.page = (std::find(ids.begin(), ids.end(), id) - ids.begin()) /
                      ui_->gallery.capacity;
  ui_->gallery_synced = {};
  ui_->wall->set_gallery_notice("");
  return true;
}

bool GuiApplication::ImportGalleryRecent(const std::string& input_group) {
  auto updated = ui_->gallery;
  std::vector<std::string> ids;
  for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
    const auto device = ui_->gallery_recent_model->row_data(i);
    if (device && device->selected && !device->added &&
        !ui_->gallery.Contains(std::string(device->id))) {
      if (device->endpoint.empty()) {
        ids.emplace_back(device->id);
      } else {
        try {
          ids.push_back(updated.RegisterLanEndpoint(std::string(device->endpoint)));
        } catch (const std::exception& e) {
          ui_->wall->set_gallery_notice(
              ui_->wall->global<ui::LanStrings>().invoke_error_message(UiText(e.what())));
          return false;
        }
      }
    }
  }
  if (ids.empty()) return false;
  auto group = input_group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      group, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) {
    ui_->wall->set_gallery_notice(
        UiText(localization::Literal(message, localization_language_index_)));
    return false;
  }
  updated.AddMany(ids, group);
  if (!updated.Save(ui_->gallery_path)) {
    ui_->wall->set_gallery_notice(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  ui_->gallery = std::move(updated);
  // Import only membership. Existing recent credentials remain in their own
  // store and are looked up by the normal connect action when requested.
  for (const auto& id : ids) {
    ui_->gallery_hidden_active_ids.erase(id);
    if (auto props = FindRemoteSession(id)) {
      props->wall_managed_ = true;
      MuteRemoteAudio(props);
    }
  }
  ui_->gallery_focus.clear();
  ui_->gallery.selected.clear();
  ui_->wall->set_gallery_batch(false);
  const int group_index = group.empty() ? 0 :
      int(std::find(ui_->gallery.groups.begin(), ui_->gallery.groups.end(), group) -
          ui_->gallery.groups.begin()) + 1;
  ui_->wall->set_gallery_group_index(group_index);
  const auto visible = ui_->gallery.Ids(group);
  ui_->gallery.page = (std::find(visible.begin(), visible.end(), ids.front()) -
                      visible.begin()) / ui_->gallery.capacity;
  ui_->gallery_synced = {};
  ui_->wall->set_gallery_notice("");
  return true;
}

void GuiApplication::DeviceGroupAction(const std::string& action,
                                      const std::string& value,
                                      bool gallery_window) {
  auto& editor = ui_->group_editors[gallery_window];
  auto& main = ui_->Window(gallery_window);
  main->set_device_group_error("");
  if (action == "close") {
    editor.id.clear();
    editor.options->set_vector({});
  } else if (action == "open") {
    editor.id = value;
    std::vector<ui::DeviceGroupOption> options;
    options.push_back({"", true});
    for (const auto& name : ui_->gallery.groups) {
      const bool selected = std::any_of(
          ui_->gallery.members.begin(), ui_->gallery.members.end(),
          [&](const auto& m) { return m.id == value && m.group == name; });
      options.push_back({UiText(name), selected});
      if (selected) options.front().selected = false;
    }
    editor.options->set_vector(options);
    main->set_device_group_options(editor.options);
  } else if (action == "toggle" && !editor.id.empty()) {
    bool grouped = false;
    for (size_t i = 1; i < editor.options->row_count(); ++i) {
      auto option = *editor.options->row_data(i);
      if (value.empty()) option.selected = false;
      else if (std::string(option.name) == value) option.selected = !option.selected;
      grouped |= option.selected;
      editor.options->set_row_data(i, option);
    }
    editor.options->set_row_data(0, {"", !grouped});
    if (value.empty()) main->set_device_group_new_name("");
  }
}

bool GuiApplication::SaveDeviceGroups(const std::string& new_group,
                                      bool gallery_window) {
  auto& editor = ui_->group_editors[gallery_window];
  auto& main = ui_->Window(gallery_window);
  const auto& id = editor.id;
  if (!gallery::Workspace::ValidMemberId(id)) return false;
  std::vector<std::string> names;
  for (size_t i = 0; i < editor.options->row_count(); ++i) {
    const auto option = *editor.options->row_data(i);
    if (option.selected && !option.name.empty()) names.emplace_back(option.name);
  }
  auto name = new_group;
  const auto validation = ui_->gallery.ResolveAssignmentGroup(
      name, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) {
    main->set_device_group_error(
        UiText(localization::Literal(message, localization_language_index_)));
    return false;
  }
  if (!name.empty()) names.push_back(name);

  auto updated = ui_->gallery;
  if (!updated.SetGroups(id, names) || !updated.Save(ui_->gallery_path)) {
    main->set_device_group_error(UiText(
        localization::Literal("保存失败，请重试", localization_language_index_)));
    return false;
  }
  // Removing an empty group shifts indices. Retain the filter by name instead
  // of accidentally switching to a different group at the old index.
  const int index = ui_->wall->get_gallery_group_index();
  const auto current = index > 0 && index <= int(ui_->gallery.groups.size())
                           ? ui_->gallery.groups[index - 1] : std::string{};
  ui_->gallery = std::move(updated);
  const auto found = std::find(ui_->gallery.groups.begin(),
                               ui_->gallery.groups.end(), current);
  ui_->wall->set_gallery_group_index(
      found == ui_->gallery.groups.end() ? 0
      : int(found - ui_->gallery.groups.begin()) + 1);
  // Group edits never enroll or unhide a device, or take ownership of an
  // existing session. Only the explicit wall-add actions do that.
  ui_->gallery_synced = {};
  main->set_device_group_error("");
  SyncMainWindow();
  SyncGallery();
  return true;
}

bool GuiApplication::RenameGroup(const std::string& old_name,
                                 const std::string& new_name,
                                 bool gallery_window) {
  auto& window = ui_->Window(gallery_window);
  const auto fail = [&](const char* key) {
    window->set_rename_group_error(
        UiText(localization::Literal(key, localization_language_index_)));
    return false;
  };
  const auto trimmed = gallery::Workspace::TrimGroupName(new_name);
  if ((new_name == old_name || trimmed == old_name) && ui_->gallery.HasGroup(old_name)) {
    window->set_rename_group_error("");
    return true;
  }
  const auto validation = ui_->gallery.ValidateRenameGroup(
      old_name, new_name, ReservedGroupNames(localization_language_index_));
  if (const auto* message = GroupNameErrorMessage(validation)) return fail(message);

  auto updated = ui_->gallery;
  if (!updated.RenameGroup(old_name, trimmed) ||
      !updated.Save(ui_->gallery_path)) {
    return fail("保存失败，请重试");
  }

  const int wall_index = ui_->wall->get_gallery_group_index();
  std::string wall_group =
      wall_index > 0 && wall_index <= int(ui_->gallery.groups.size())
          ? ui_->gallery.groups[wall_index - 1]
          : std::string{};
  if (wall_group == old_name) wall_group = trimmed;

  ui_->gallery = std::move(updated);
  if (wall_group.empty()) {
    ui_->wall->set_gallery_group_index(0);
  } else {
    const auto found = std::find(ui_->gallery.groups.begin(),
                                 ui_->gallery.groups.end(), wall_group);
    ui_->wall->set_gallery_group_index(
        found == ui_->gallery.groups.end()
            ? 0
            : int(found - ui_->gallery.groups.begin()) + 1);
  }
  if (ui_->recent_group_filter == old_name)
    ui_->recent_group_filter = trimmed;
  if (std::string(ui_->wall->get_gallery_import_group()) == old_name)
    ui_->wall->set_gallery_import_group(UiText(trimmed));

  // Keep any open device group dialogs in both windows synchronized in place.
  for (auto& editor : ui_->group_editors) {
    for (size_t row = 1; row < editor.options->row_count(); ++row) {
      auto option = *editor.options->row_data(row);
      if (std::string(option.name) == old_name) {
        option.name = UiText(trimmed);
        editor.options->set_row_data(row, option);
      }
    }
  }
  window->set_rename_group_error("");
  ui_->gallery_synced = {};
  SyncMainWindow();
  SyncGallery();
  return true;
}

bool GuiApplication::DeleteGroup(const std::string& name) {
  auto updated = ui_->gallery;
  if (!updated.DeleteGroup(name)) return true;
  if (!updated.Save(ui_->gallery_path)) return false;

  const auto removed = std::find(ui_->gallery.groups.begin(), ui_->gallery.groups.end(), name);
  const int removed_index = int(removed - ui_->gallery.groups.begin()) + 1;
  const int selected = ui_->wall->get_gallery_group_index();
  ui_->gallery = std::move(updated);
  if (selected == removed_index) ui_->wall->set_gallery_group_index(0);
  else if (selected > removed_index) ui_->wall->set_gallery_group_index(selected - 1);
  if (ui_->recent_group_filter == name) ui_->recent_group_filter.reset();

  // A device editor can still be open in the other window.
  for (auto& editor : ui_->group_editors) {
    if (editor.options->row_count() == 0) continue;
    std::vector<ui::DeviceGroupOption> options;
    for (size_t row = 0; row < editor.options->row_count(); ++row) {
      auto option = *editor.options->row_data(row);
      if (std::string(option.name) != name) options.push_back(option);
    }
    options.front().selected = std::none_of(options.begin() + 1, options.end(),
        [](const auto& option) { return option.selected; });
    editor.options->set_vector(options);
  }
  ui_->gallery_synced = {};
  SyncMainWindow();
  SyncGallery();
  return true;
}

void GuiApplication::GalleryAction(const std::string& action,
                                   const std::string& value,
                                   bool gallery_window) {
  using OperationState = SlintUi::BatchOperation::State;
  auto& wall = ui_->gallery;
  ui_->gallery_synced = {};
  if (action == "settings-open") {
    ReleaseControl();
    ResetSettingsUi(gallery_window);
    return;
  }
  if (action == "network-open") {
    ReleaseControl();
    ui_->gallery_network_synced = {};
    return;
  }
  const auto tr = [this](const char* zh) {
    return UiText(localization::Literal(zh, localization_language_index_).c_str());
  };
  if (action == "recent-open") {
    ReleaseControl();
    need_to_send_recent_connections_ = true;
    ui_->wall->set_gallery_notice("");
    const int group_index = ui_->wall->get_gallery_group_index();
    ui_->wall->set_gallery_import_group(UiText(
        group_index > 0 && group_index <= int(wall.groups.size())
            ? wall.groups[group_index - 1] : ""));
    std::vector<ui::GalleryRecentDevice> devices;
    std::set<std::string> seen;
    int available = 0;
    for (const auto& [_, recent] : recent_connections_) {
      if (!recent.controller_id.empty()) continue;
      const bool direct = !recent.lan.address.empty();
      const auto id = direct ? Thumbnail::LanRecordId(recent.lan.address, recent.lan.port)
                             : recent.remote_id;
      if (!gallery::Workspace::ValidMemberId(id) || !seen.insert(id).second) continue;
      ui::GalleryRecentDevice device{};
      device.id = UiText(id);
      if (direct) device.endpoint = UiText(lan::FormatEndpoint(recent.lan.address, recent.lan.port));
      device.name = UiText(settings_.RecentConnectionDisplayName(recent));
      device.online = !direct && device_presence_cache_.IsOnline(id);
      device.added = wall.Contains(id);
      device.selected = device.added;
      if (!device.added) ++available;
      devices.push_back(std::move(device));
    }
    ui_->gallery_recent_model->set_vector(std::move(devices));
    ui_->wall->set_gallery_recent_devices(ui_->gallery_recent_model);
    ui_->wall->set_gallery_recent_selected(0);
    ui_->wall->set_gallery_recent_available(available);
    return;
  }
  if (action == "recent-close") {
    ui_->gallery_recent_model->set_vector({});
    ui_->wall->set_gallery_recent_selected(0);
    ui_->wall->set_gallery_recent_available(0);
    ui_->wall->set_gallery_notice("");
    return;
  }
  if (action == "recent-select" || action == "recent-all") {
    const bool select_all = ui_->wall->get_gallery_recent_selected() <
                           ui_->wall->get_gallery_recent_available();
    int count = 0;
    for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
      auto device = *ui_->gallery_recent_model->row_data(i);
      if (device.added) continue;
      if (action == "recent-all" || std::string(device.id) == value) {
        device.selected = action == "recent-all" ? select_all : !device.selected;
        ui_->gallery_recent_model->set_row_data(i, device);
      }
      if (device.selected) ++count;
    }
    ui_->wall->set_gallery_recent_selected(count);
    return;
  }
  if (action == "add-open") {
    ui_->wall->set_gallery_notice("");
    return;
  } else if (action == "group") {
    ReleaseControl();
    wall.page = 0;
    wall.selected.clear();
    ui_->gallery_focus.clear();
  } else if (action == "selection" || action == "view-mode") {
    ReleaseControl();
    wall.selected.clear();
    ui_->gallery_focus.clear();
  } else if (action == "select") {
    if (!wall.selected.erase(value)) wall.selected.insert(value);
  } else if (action == "all-select") {
    wall.ToggleSelectAll(ui_->gallery_ids);
  } else if (action == "page") {
    ReleaseControl();
    wall.page += value == "next" ? 1 : -1;
    ui_->gallery_focus.clear();
  } else if (action == "focus") {
    ReleaseControl();
    ui_->gallery_focus = value;
  } else if (action == "group-release") {
    // Flush releases to the old group before returning to single-device input.
    ReleasePressedInput();
    gallery_group_control_id_.clear();
    ui_->wall->set_gallery_group_controlling(false);
  } else if (action == "control" || action == "group-control") {
    ReleaseControl();
    auto props = FindRemoteSession(value);
    if (value != ui_->gallery_focus || !props || props->view_only_ || !props->peer_ ||
        props->closing_ ||
        props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
      return;
    {
      std::lock_guard lock(props->gallery_frame_mutex_);
      if (!props->gallery_rgba_ ||
          std::chrono::steady_clock::now() - props->gallery_frame_at_ > 5s)
        return;
    }
    ui_->gallery_previous_mouse_control = props->control_mouse_;
    ui_->gallery_control_id = props->remote_id_;
    controlled_remote_id_ = props->remote_id_;
    if (action == "group-control") gallery_group_control_id_ = props->remote_id_;
    ui_->wall->set_gallery_group_controlling(!gallery_group_control_id_.empty());
    props->control_mouse_ = true;
    props->enable_mouse_control_ = true;
    props->clipboard_focused_ = true;
    // The gallery window FocusScope owns keyboard input. Native capture stays
    // off so local toolbar/menu events never leak into this remote session.
    start_keyboard_capturer_ = false;
#if defined(__linux__) && !defined(__OHOS__)
    keyboard_.SetWaylandSurface(ui_->wall->window().wayland_surface());
#endif
    ui_->wall->set_gallery_controlling(true);
  } else if (action == "remove") {
    ReleaseControl();
    auto updated = wall;
    const int group_index = ui_->wall->get_gallery_group_index();
    const std::string group =
        group_index > 0 && group_index <= int(wall.groups.size())
            ? wall.groups[group_index - 1]
            : "";
    updated.Remove(value, group);
    if (updated.Save(ui_->gallery_path)) {
      wall = std::move(updated);
      const auto retained =
          std::find(wall.groups.begin(), wall.groups.end(), group);
      ui_->wall->set_gallery_group_index(
          retained == wall.groups.end() ? 0
          : int(retained - wall.groups.begin()) + 1);
      // Only removing from All devices hides an active session. Removing a
      // group assignment still leaves the device enrolled in the wall.
      if (group.empty())
        ui_->gallery_hidden_active_ids.insert(value);
      ui_->gallery_focus.clear();
    }
  } else if (action == "release") {
    ReleaseControl();
  } else if (action == "connect" || action == "disconnect" || action == "mute" ||
             action == "unmute" || action == "file") {
    std::vector<std::string> ids;
    if (!value.empty())
      ids.push_back(value);
    else
      for (const auto& id : ui_->gallery_ids)
        if (wall.selected.count(id)) ids.push_back(id);
    if (ids.empty()) return;
    if (action == "mute" || action == "unmute") {
      for (const auto& id : ids) {
        if (auto props = FindRemoteSession(id);
            props && !props->closing_ &&
            props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
          if (action == "mute") {
            MuteRemoteAudio(props);
          } else {
            UnmuteRemoteAudio(props);
          }
        }
      }
      SyncGallery();
      return;
    }
    if (action == "connect" && gallery::Workspace::ValidId(value))
      ui_->gallery_requested_auth = value;
    ReleaseControl();
    if (action == "disconnect") {
      // Disconnect must not wait for long-running file transfers to finish.
      for (const auto& id : ids) DisconnectSession(id);
      SyncGallery();
      return;
    }
    // Capture the selection before the asynchronous file picker opens.
    const auto enqueue = [this, ids, action, value](const std::string& file) {
      RemoteSession::FileTransferInfo queued_file;
      if (action == "file") {
        queued_file.file_path = PathFromUtf8(file);
        const auto name = queued_file.file_path.filename().u8string();
        queued_file.file_name.assign(name.begin(), name.end());
        std::error_code ec;
        if (std::filesystem::is_regular_file(queued_file.file_path, ec)) {
          const auto size = std::filesystem::file_size(queued_file.file_path, ec);
          if (!ec) queued_file.file_size = size;
        } else {
          queued_file.status = RemoteSession::FileTransferStatus::Failed;
        }
        if (ec) queued_file.status = RemoteSession::FileTransferStatus::Failed;
      }
      for (const auto& id : ids) {
        if (action == "connect" && !value.empty()) {
          if (auto props = FindRemoteSession(id);
              props && props->connection_auth_.Get().password_required) {
            ui_->gallery_auth_id = id;
            show_connection_status_window_ = true;
          }
        }
        const bool pending =
            std::any_of(ui_->batch_operations.begin(),
                        ui_->batch_operations.end(), [&](const auto& t) {
                          return t.id == id && t.action == action &&
                                 (t.state == OperationState::Queued ||
                                  t.state == OperationState::Running ||
                                  t.state == OperationState::AwaitingPassword);
                        });
        // Repeated file selections are distinct transfers, even to a busy peer.
        if (pending && action != "file") continue;
        SlintUi::BatchOperation operation;
        operation.id = id;
        operation.action = action;
        operation.file = file;
        if (action == "file") {
          operation.file_id = file_transfer::Session::NextFileId();
          auto& notification = ui_->transfer_notifications[operation.file_id];
          notification.info = queued_file;
          notification.info.file_id = operation.file_id;
          notification.info.remote_id = id;
          if (queued_file.status == RemoteSession::FileTransferStatus::Failed)
            operation.state = OperationState::Finished;
        }
        ui_->batch_operations.push_back(std::move(operation));
      }
      SyncGallery();
    };
    if (action == "file") {
      OpenFileDialog(std::string(tr("选择分发文件")),
          [enqueue](std::string file) {
            if (!file.empty()) enqueue(file);
          });
    } else {
      enqueue({});
    }
    return;
  }
  SyncGallery();
}

void GuiApplication::RestoreWindowGeometry(bool before_show,
                                           bool gallery_window) {
  if (!ui_) return;
  auto& placement = gallery_window ? ui_->gallery_window : ui_->connection_window;
  if (!placement.RestoringNormal()) return;
  auto& component = ui_->Window(gallery_window);
  auto& window = component->window();
  const auto current_size = window.size();
  const bool wall_mode = gallery_window;
  const float compact_width = component->get_minimum_window_width();
  const float compact_height = component->get_minimum_window_height();
  if (!before_show && ui_->loaded_window_scale[gallery_window] > 0) {
    const float ratio = window.scale_factor() / ui_->loaded_window_scale[gallery_window];
    if (placement.wall_position) {
      placement.wall_position->x *= ratio;
      placement.wall_position->y *= ratio;
    }
    if (placement.connection_position) {
      placement.connection_position->x *= ratio;
      placement.connection_position->y *= ratio;
    }
    ui_->loaded_window_scale[gallery_window] = 0;
  }
  auto target_size = placement.RestoreSize(wall_mode, window.scale_factor(),
                                         compact_height, compact_width);
  const auto& position = gallery_window
                             ? placement.wall_position
                             : placement.connection_position;
  auto restore_position = position;
  if (position) {
    auto safe_position = *position;
    // Clamp the requested geometry, never a stale size read immediately
    // after set_size while the compositor is still applying constraints.
    auto safe_size = target_size;
    SDL_Rect available{};
    int display_count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&display_count);
    bool found = false;
    for (int i = 0; displays && i < display_count; ++i) {
      SDL_Rect bounds{};
      if (!SDL_GetDisplayUsableBounds(displays[i], &bounds)) continue;
#if defined(__APPLE__)
      const float scale = window.scale_factor();
      bounds.x *= scale;
      bounds.y *= scale;
      bounds.w *= scale;
      bounds.h *= scale;
#endif
      if (i == 0) available = bounds;
      if (position->x < bounds.x + bounds.w - 60 &&
          position->x + int(safe_size.width) > bounds.x + 60 &&
          position->y >= bounds.y && position->y < bounds.y + bounds.h - 60) {
        available = bounds;
        found = true;
        break;
      }
    }
    SDL_free(displays);
    // Preserve a reachable window's anchor, including intentional edge
    // placement. Only recover coordinates when its display is unavailable.
    if (!found && available.w > 0 && available.h > 0) {
      const auto margin = uint32_t(32 * window.scale_factor());
      const auto minimum = placement.RestoreSize(false, window.scale_factor(),
                                               compact_height, compact_width);
      safe_size.width = std::max(minimum.width,
          std::min(safe_size.width, uint32_t(available.w)));
      safe_size.height = std::max(minimum.height, std::min(
          safe_size.height, uint32_t(std::max(1, available.h - int(margin)))));
      safe_position.x = std::clamp(
          safe_position.x, available.x,
          available.x + std::max(0, available.w - int(safe_size.width)));
      safe_position.y = std::clamp(
          safe_position.y, available.y,
          available.y +
              std::max(0, available.h - int(safe_size.height) - int(margin)));
      if (wall_mode) target_size = safe_size;
    }
    restore_position = safe_position;
  }
  if (before_show) {
    float initial_y_offset = 0;
#if defined(__APPLE__)
    initial_y_offset = MainWindowInitialPositionYOffset();
#endif
    placement.PrepareForShow(window, wall_mode, target_size, restore_position,
                            initial_y_offset);
    return;
  }
  const bool normal_restored = placement.NormalSizeRestored(current_size, target_size);
  if (!normal_restored) window.set_size(target_size);
  if (restore_position) window.set_position(*restore_position);
  if (normal_restored && wall_mode) {
    if (placement.wall_maximized &&
        !placement.wall_fullscreen) {
#if defined(__APPLE__)
      MaximizeGalleryWindowWithoutAnimation();
#else
      window.set_maximized(true);
#endif
    }
    if (placement.wall_fullscreen) {
#if defined(__APPLE__)
      ConfigureMainWindowChrome(window.appkit_view(), true);
      SetGalleryWindowFullscreen(true);
#else
      window.set_fullscreen(true);
#endif
    }
  }
}

void GuiApplication::SyncWindowGeometry(bool gallery_window) {
  auto& component = ui_->Window(gallery_window);
  auto& window = component->window();
  if (!window.is_visible() || window.is_minimized()) return;
  const auto current_size = window.size();
  auto& placement = gallery_window ? ui_->gallery_window : ui_->connection_window;
  const bool wall_mode = gallery_window;
  const bool transitioning = gallery_window && ui_->gallery_transition.Active();
  const float compact_width = component->get_minimum_window_width();
  const float compact_height = component->get_minimum_window_height();
#if defined(__APPLE__)
  const bool fullscreen = gallery_window && IsGalleryWindowFullscreen();
  const bool maximized = gallery_window && IsGalleryWindowMaximized();
#else
  const bool fullscreen = window.is_fullscreen();
  const bool maximized = window.is_maximized();
#endif
  if (wall_mode && !transitioning && placement.RecoverSizeMismatch(wall_mode, window.position(), current_size,
                                 window.scale_factor(), window.is_visible(),
                                 window.is_minimized(), fullscreen, maximized,
                                 compact_height, compact_width)) {
    ui_->restore_ticks[gallery_window] = 0;
    const auto target = placement.RestoreSize(wall_mode, window.scale_factor(),
                                               compact_height, compact_width);
    LOG_WARN("DeskHub window size mismatch: wall={} client={}x{} scale={}; restoring={}x{}",
             wall_mode, current_size.width, current_size.height,
             window.scale_factor(), target.width, target.height);
  }
  if (placement.Restoring() && ++ui_->restore_ticks[gallery_window] == 120) {
    const auto target = placement.RestoreSize(wall_mode, window.scale_factor(),
                                            compact_height, compact_width);
    LOG_WARN("DeskHub window restore delayed: wall={} client={}x{} target={}x{} scale={} fullscreen={} maximized={}",
             wall_mode, current_size.width, current_size.height, target.width,
             target.height, window.scale_factor(), fullscreen, maximized);
  }
  if (placement.RestoringNormal()) {
    RestoreWindowGeometry(false, gallery_window);
  } else if (placement.Restoring()) {
    if (placement.FinishRestore(wall_mode, current_size, fullscreen, maximized))
      LOG_INFO("DeskHub window restored: {}; client={}x{} scale={} fullscreen={} maximized={}",
               wall_mode ? "wall" : "connection", current_size.width,
               current_size.height, window.scale_factor(), fullscreen, maximized);
  } else if (window.is_visible() && !window.is_minimized() && !transitioning) {
    placement.Observe(wall_mode, window.position(), current_size, window.scale_factor(),
                      fullscreen, maximized, compact_height, compact_width);
  }
}

void GuiApplication::SyncGallery() {
  using OperationState = SlintUi::BatchOperation::State;
  if (!ui_) return;
  SyncAudioPlayback();
  SyncWindowGeometry(false);
  SyncWindowGeometry(true);
  auto& window = ui_->wall->window();
  const auto current_size = window.size();
  if (ui_->observed_gallery_size &&
      (current_size.width != ui_->observed_gallery_size->width ||
       current_size.height != ui_->observed_gallery_size->height)) {
    if (!ui_->gallery_control_id.empty() && !ui_->gallery_transition.Active())
      ReleaseControl();
    // Native resize can redraw before the usual 200ms preview refresh.
    ui_->gallery_synced = {};
  }
  ui_->observed_gallery_size = current_size;
  const bool wall_mode = window.is_visible();
  const bool visible = wall_mode && !window.is_minimized();
  auto& placement = ui_->gallery_window;
  auto& transition = ui_->gallery_transition;
  if (!visible) transition.Cancel();
#if defined(__APPLE__)
  const bool fullscreen = IsGalleryWindowFullscreen();
#else
  const bool fullscreen = window.is_fullscreen();
#endif
  // Apply publishes the requested layout once. A resize notification can
  // still describe the old native state while the fullscreen switch is pending.
  if (wall_mode && !placement.Restoring() && !transition.Active() &&
      fullscreen != ui_->wall->get_gallery_fullscreen()) {
    ReleaseControl();
    ui_->wall->set_gallery_fullscreen(fullscreen);
  }
  const bool use_remote_cursor = config_center_->UseRemoteCursor();
  auto cursor_shape = RemoteCursorShape::default_cursor;
  bool cursor_suppressed = false;
  if (!ui_->gallery_control_id.empty()) {
    // Only the selected control source owns the wall cursor, including group
    // control. Followers can report different shapes without replacing it.
    auto controlled = FindRemoteSession(ui_->gallery_control_id);
    if (!visible || !controlled || controlled->closing_ ||
        controlled->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      ReleaseControl();
    } else {
      HostPlatform platform;
      {
        std::lock_guard lock(controlled->remote_version_mutex_);
        platform = controlled->remote_platform_;
      }
      std::lock_guard lock(controlled->remote_cursor_state_mutex_);
      if (controlled->remote_cursor_state_received_) {
        cursor_suppressed =
            controlled->remote_cursor_state_.render_mode == CursorRenderMode::embedded;
        if (use_remote_cursor && !cursor_suppressed)
          cursor_shape = controlled->cursor_presentation_.Resolve(SDL_GetTicks(), platform);
      }
    }
  }
  ui_->wall->set_gallery_use_remote_cursor(use_remote_cursor);
  ui_->wall->set_gallery_remote_cursor_suppressed(cursor_suppressed);
  ui_->wall->set_gallery_remote_cursor_shape(static_cast<int>(cursor_shape));
  const auto now = std::chrono::steady_clock::now();
  const float scale = window.scale_factor();
  // A native fullscreen exit can briefly report an icon-sized client. Keep
  // normal geometry recovery out of the transition until that size settles.
  const bool undersized_normal =
      transition.Active() && !fullscreen && !window.is_maximized() &&
      gallery::WindowState::IsUndersized(current_size, scale,
          ui_->wall->get_minimum_window_height(), ui_->wall->get_minimum_window_width());
  const bool size_valid = current_size.width && current_size.height && !undersized_normal;
  const auto action = transition.Advance(now, current_size.width, current_size.height,
                                         scale, fullscreen, placement.Restoring(), size_valid);
  if (action == gallery::FullscreenTransition::Action::Apply) {
    // Keep previews visible while native resizing and the gallery model catch
    // up. Only input and geometry persistence wait for the window to settle.
    ui_->wall->set_gallery_fullscreen(transition.Target());
#if defined(__APPLE__)
    if (!SetGalleryWindowFullscreen(transition.Target())) {
      ui_->wall->set_gallery_fullscreen(fullscreen);
      transition.Cancel();
    } else
#else
    window.set_fullscreen(transition.Target());
#endif
    {
      placement.wall_fullscreen = transition.Target();
    }
    ui_->gallery_synced = {};
  } else if (action == gallery::FullscreenTransition::Action::TimedOut) {
    LOG_WARN("DeskHub fullscreen transition timed out: target={} fullscreen={} client={}x{} scale={}",
             transition.Target(), fullscreen, current_size.width, current_size.height, scale);
    if (!transition.Target() && undersized_normal && !placement.Restoring()) {
      // Recover with the last valid normal position as well as its size.
      placement.wall_fullscreen = false;
      placement.wall_maximized = false;
      placement.BeginRestore();
      ui_->restore_ticks[true] = 0;
    }
  }
  ui_->wall->set_gallery_transitioning(transition.Active());
  if (!transition.Active() && now - ui_->gallery_synced <
      (visible ? 16ms : 200ms))
    return;
  ui_->gallery_synced = now;
  // Track every group, including devices that have never connected, without
  // replacing the recent-device subscription or starting an interactive probe.
  auto presence_ids = ui_->gallery.Ids();
  std::erase_if(presence_ids, [](const auto& id) { return !gallery::Workspace::ValidId(id); });
  if (gallery_presence_ids_ != presence_ids) {
    gallery_presence_ids_ = presence_ids;
    need_to_send_recent_connections_ = true;
  }
  if (ui_->wall->get_gallery_importing()) {
    // Keep the picker selection and ordering stable when presence changes.
    int available = 0, selected = 0;
    for (size_t i = 0; i < ui_->gallery_recent_model->row_count(); ++i) {
      auto device = *ui_->gallery_recent_model->row_data(i);
      const auto props = device.endpoint.empty() ? nullptr : FindRemoteSession(std::string(device.id));
      const bool online = device.endpoint.empty()
          ? device_presence_cache_.IsOnline(std::string(device.id))
          : props && props->connection_status_ == MiniRtcConnectionConnected && !props->closing_;
      const bool added = ui_->gallery.Contains(std::string(device.id));
      if (device.online != online || device.added != added) {
        device.online = online;
        if (device.added != added) device.selected = added;
        device.added = added;
        ui_->gallery_recent_model->set_row_data(i, device);
      }
      if (!device.added) {
        ++available;
        if (device.selected) ++selected;
      }
    }
    ui_->wall->set_gallery_recent_available(available);
    ui_->wall->set_gallery_recent_selected(selected);
  }
  const auto tr = [this](const char* zh) -> std::string {
    return localization::Literal(zh, localization_language_index_).c_str();
  };
  const auto endpoint = [this](const std::string& id, const std::shared_ptr<RemoteSession>& props) {
    const auto found = ui_->gallery.lan_endpoints.find(id);
    if (found != ui_->gallery.lan_endpoints.end()) return found->second;
    if (props && props->lan_session_) {
      const auto& target = props->lan_session_->target;
      return lan::FormatEndpoint(target.address, target.port);
    }
    return std::string{};
  };
  const auto name = [this, &endpoint](const std::string& id) {
    for (const auto& [_, recent] : recent_connections_)
      if (recent.remote_id == id)
        return settings_.RecentConnectionDisplayName(recent);
    Thumbnail::RecentConnection device{};
    device.remote_id = id;
    const auto props = FindRemoteSession(id);
    if (props) {
      std::lock_guard lock(props->remote_version_mutex_);
      device.remote_host_name = props->remote_host_name_;
    }
    const auto label = settings_.RecentConnectionDisplayName(device);
    return label == id && Thumbnail::IsLanRecordId(id) ? endpoint(id, props) : label;
  };
  if (visible && ui_->wall->get_gallery_network_open() &&
      now - ui_->gallery_network_synced >= 1s) {
    ui_->gallery_network_synced = now;
    // This list follows live connections, independently of the wall's current
    // group and page. Never show saved, queued or still-connecting devices.
    std::vector<std::string> connected_ids;
    {
      std::shared_lock lock(remote_sessions_mutex_);
      for (const auto& [id, props] : remote_sessions_)
        if (props && !props->closing_ &&
            props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          connected_ids.push_back(id);
    }
    std::sort(connected_ids.begin(), connected_ids.end());
    std::vector<ui::GalleryNetworkDevice> devices;
    for (const auto& id : connected_ids) {
      const auto props = FindRemoteSession(id);
      if (!props || props->closing_ ||
          props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
        continue;
      ui::GalleryNetworkDevice device{};
      device.name = UiText(name(props->DeviceRecordId()));
      device.id = UiText(props->lan_session_ ? endpoint(props->DeviceRecordId(), props)
                                             : FormatPeerId(id.c_str()));
      const auto mode = props->lan_session_ ? MiniRtcTraversalP2P : props->traversal_mode_.load();
      device.mode = UiText(mode == MiniRtcTraversalMode::MiniRtcTraversalP2P
          ? tr("直连")
          : mode == MiniRtcTraversalMode::MiniRtcTraversalUnknown
              ? tr("等待统计")
              : tr("中继"));
      device.inbound = device.outbound = device.loss = "—";
      device.video_latency = "—";
      // Prefer the wall's own frame path. An independently displayed stream
      // may still supply a measurement for a device outside the current page.
      auto video_latency = props->gallery_video_latency_->Get(now);
      if (!video_latency) video_latency = props->video_latency_->Get(now);
      if (video_latency) {
        const auto ms = video_latency->average_ms;
        device.video_latency = UiText(ms < 1 ? "<1 ms"
            : std::to_string(static_cast<int>(std::lround(ms))) + " ms");
      }
      const auto video = props->received_video_stats_.Get(now);
      device.resolution = video.width > 0 && video.height > 0
          ? UiText(FormatResolution(video.width, video.height))
          : UiText("—");
      device.fps = video.fps ? UiText(std::to_string(*video.fps) + " FPS") : UiText("—");
      const auto codecs = props->net_traffic_stats_.LoadVideoCodecs();
      device.encoder = UiText(codecs.remote_encoder.empty() ? "—" : codecs.remote_encoder);
      device.decoder = UiText(codecs.local_decoder.empty() ? "—" : codecs.local_decoder);
      const bool has_report = props->net_traffic_stats_.HasRecentReport(now);
      const auto stats = props->net_traffic_stats_.Load();
      if (mode == MiniRtcTraversalP2P && has_report) {
        device.local_endpoint = UiText(stats.local_endpoint);
        device.remote_endpoint = UiText(stats.remote_endpoint);
      }
      // Use negotiated transport state, never the local encryption preference.
      // Missing/stale reports cannot confirm either encrypted or plaintext.
      device.encryption_known = has_report;
      device.encryption_enabled = has_report && stats.srtp_active;
      if (mode != MiniRtcTraversalMode::MiniRtcTraversalUnknown && has_report) {
        device.inbound = UiText(FormatBitrate(stats.total_inbound_stats.bitrate));
        device.outbound = UiText(FormatBitrate(stats.total_outbound_stats.bitrate));
        // MiniRTC's total loss is a sum of media fractions, not an aggregate.
        // Report video loss explicitly, and only after receiving video packets.
        if (stats.video_inbound_stats.rtp_packet_count > 0 &&
            std::isfinite(stats.video_inbound_stats.loss_rate)) {
          char loss[24];
          std::snprintf(loss, sizeof(loss), "%.1f%%",
              std::clamp(stats.video_inbound_stats.loss_rate, 0.0f, 1.0f) * 100.0f);
          device.loss = UiText(loss);
        }
      }
      devices.push_back(std::move(device));
    }
    if (ui_->gallery_network_model->row_count() != devices.size())
      ui_->gallery_network_model->set_vector(std::move(devices));
    else
      for (size_t i = 0; i < devices.size(); ++i)
        ui_->gallery_network_model->set_row_data(i, devices[i]);
  }
  // Limit simultaneous operations without keeping a user-facing operation list
  // or operation history. Targets stay fixed when the selection changes.
  int running = std::count_if(
      ui_->batch_operations.begin(), ui_->batch_operations.end(),
      [](const auto& t) { return t.state == OperationState::Running; });
  std::string next_lan_endpoint, next_lan_password;
  bool remember_lan_password = false;
  for (auto& operation : ui_->batch_operations) {
    if (!IdConnectionsAllowed() && operation.action == "connect" &&
        !Thumbnail::IsLanRecordId(operation.id) && operation.state != OperationState::Finished) {
      if (config_center_->IsIpDirectOnly()) {
        operation.state = OperationState::Finished;
        operation.password.reset();
        ui_->wall->set_gallery_notice(UiText(localization::ip_only_id_disabled[localization_language_index_]));
        continue;
      }
      // Keep queued requests intact until the host accepts or rejects the change.
      if (operation.state == OperationState::Queued) continue;
    }
    if (operation.state == OperationState::Queued && running < 4) {
      if (operation.action == "connect" && Thumbnail::IsLanRecordId(operation.id)) {
        if (const auto active = FindRemoteSession(operation.id)) {
          active->wall_managed_ = true;
          MuteRemoteAudio(active);
        } else {
          if (!next_lan_endpoint.empty() || lan_connecting_ || ui_->main->get_lan_open() ||
              ui_->wall->get_lan_open() || ui_->wall->get_connection_pending() ||
              ui_->wall->get_connection_dialog_open())
            continue;
          if (LanAvailable()) {
            if (const auto found = ui_->gallery.lan_endpoints.find(operation.id);
                found != ui_->gallery.lan_endpoints.end()) {
              next_lan_endpoint = found->second;
              if (operation.password) next_lan_password = std::move(*operation.password);
              remember_lan_password = operation.remember_password;
            }
          } else {
            ui_->wall->set_offline_warning(UiText(tr("IP 连接未就绪")));
          }
        }
        operation.state = OperationState::Finished;
        continue;
      }
      if (operation.action == "connect" &&
          session_cleanup_tasks_.count(operation.id))
        continue;
      operation.started = now;
      operation.state = OperationState::Running;
      ++running;
      auto props = FindRemoteSession(operation.id);
      if (operation.action == "connect") {
        if (props && !props->closing_) {
          // A wall connect can reuse an already connected/connecting peer.
          props->wall_managed_ = true;
          MuteRemoteAudio(props);
        }
        const auto status = props ? props->connection_status_.load()
                                  : MiniRtcConnectionStatus::MiniRtcConnectionClosed;
        const bool usable = props && props->peer_ && !props->closing_;
        const bool connecting = usable &&
            (status == MiniRtcConnectionStatus::MiniRtcConnectionConnecting ||
             status == MiniRtcConnectionStatus::MiniRtcConnectionGathering);
        if (!signal_connected_ && !DetachedHostFrontend())
          operation.state = OperationState::Finished;
        else if (!(usable && status == MiniRtcConnectionStatus::MiniRtcConnectionConnected) &&
                 (!connecting || operation.password)) {
          std::string password = operation.password.value_or("");
          bool remember = operation.remember_password;
          if (!operation.password) {
            password = thumbnail_->LoadConnectionPassword(operation.id, Thumbnail::ConnectionOrigin::Background);
            remember = !password.empty();
          }
          // Join itself determines availability. Background probes must never
          // overwrite the interactive page's single pending presence probe.
          ConnectTo(operation.id, password.c_str(), remember, true, true);
          props = FindRemoteSession(operation.id);
          if (props && props->closing_) {
            // ConnectTo retained these credentials in pending_reconnects_.
            operation.password.reset();
            operation.state = OperationState::Queued;
            --running;
            continue;
          }
          operation.password.reset();
        }
      } else if (!props || !props->peer_ ||
                 props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        operation.state = OperationState::Finished;
      } else if (operation.action == "file") {
        if (!transfers_.ProcessSelectedFile(operation.file, props,
                                            props->file_label_, {}, operation.file_id))
          operation.state = OperationState::Finished;
      }
      operation.session = props;
    }
    auto props = operation.session.lock();
    if (props && ui_->gallery_requested_auth == operation.id &&
        props->connection_auth_.Get().password_required) {
      ui_->gallery_auth_id = operation.id;
      ui_->gallery_requested_auth.clear();
      show_connection_status_window_ = true;
    }
    if (operation.state == OperationState::Running ||
        operation.state == OperationState::AwaitingPassword) {
      if (!props || props->closing_)
        operation.state = OperationState::Finished;
      else if (operation.action == "connect") {
        const auto status = props->connection_status_.load();
        const auto auth = props->connection_auth_.Get();
        if (status == MiniRtcConnectionStatus::MiniRtcConnectionConnected)
          operation.state = OperationState::Finished;
        else if (auth.password_required && !auth.validating)
          operation.state = OperationState::AwaitingPassword;
        else if (status != MiniRtcConnectionStatus::MiniRtcConnectionConnecting &&
                 status != MiniRtcConnectionStatus::MiniRtcConnectionGathering && !auth.validating)
          operation.state = OperationState::Finished;
        else if (operation.state == OperationState::AwaitingPassword) {
          operation.state = OperationState::Running;
          operation.started = now;
        } else if (now - operation.started > 30s) {
          operation.state = OperationState::Finished;
          DisconnectSession(operation.id);
        }
      } else if (props->connection_status_ != MiniRtcConnectionStatus::MiniRtcConnectionConnected)
        operation.state = OperationState::Finished;
      else if (operation.action == "file") {
        std::lock_guard lock(props->file_transfer_.file_transfer_list_mutex_);
        const auto& files = props->file_transfer_.file_transfer_list_;
        const auto file = std::find_if(files.begin(), files.end(), [&](const auto& info) {
          return info.file_id == operation.file_id;
        });
        if (file == files.end() ||
            file->status == RemoteSession::FileTransferStatus::Completed ||
            file->status == RemoteSession::FileTransferStatus::Failed ||
            file->status == RemoteSession::FileTransferStatus::Cancelled)
          operation.state = OperationState::Finished;
      }
    }
  }
  std::erase_if(ui_->batch_operations, [](const auto& operation) {
    return operation.state == OperationState::Finished;
  });
  // Opening the shared password dialog can re-enter the UI. Dispatch after
  // removing the queued request, outside iteration over batch_operations.
  if (!next_lan_endpoint.empty())
    ui_->wall->invoke_request_lan_connection(UiText(next_lan_endpoint), UiText(next_lan_password),
                                             remember_lan_password);
  SaveGalleryWindowState();

  auto& wall = ui_->gallery;
  std::unordered_map<std::string, std::string> group_labels;
  for (const auto& member : wall.members) {
    if (member.group.empty()) continue;
    auto& label = group_labels[member.id];
    if (!label.empty()) label += " · ";
    label += member.group;
  }
  std::vector<slint::SharedString> groups{
      UiText(tr("全部设备"))};
  for (const auto& group : wall.groups) groups.push_back(UiText(group));
  const auto old_groups = ui_->wall->get_gallery_groups();
  bool changed_groups = !old_groups || old_groups->row_count() != groups.size();
  if (!changed_groups)
    for (size_t i = 0; i < groups.size(); ++i)
      changed_groups |= old_groups->row_data(i) != groups[i];
  if (changed_groups)
    ui_->wall->set_gallery_groups(
        std::make_shared<slint::VectorModel<slint::SharedString>>(groups));
  const int group_index = std::clamp(ui_->wall->get_gallery_group_index(), 0,
                                     int(wall.groups.size()));
  auto ids = wall.Ids(group_index == 0 ? "" : wall.groups[group_index - 1]);
  if (group_index == 0) {
    std::shared_lock lock(remote_sessions_mutex_);
    std::vector<std::string> active;
    std::set<std::string> seen(ids.begin(), ids.end());
    for (const auto& [_, props] : remote_sessions_) {
      if (!props || props->closing_) continue;
      const auto& id = props->DeviceRecordId();
      if (!ui_->gallery_hidden_active_ids.count(id) && seen.insert(id).second)
        active.push_back(id);
    }
    std::sort(active.begin(), active.end());
    ids.insert(ids.end(), active.begin(), active.end());
  }
  ids = wall.OrderIds(ids);
  ui_->gallery_ids = ids;
  std::erase_if(wall.selected, [&](const auto& id) {
    return std::find(ids.begin(), ids.end(), id) == ids.end();
  });
  const int columns = std::max(1, ui_->wall->get_gallery_columns());
  const int rows = std::max(1, ui_->wall->get_gallery_rows());
  wall.ResizePage(columns * rows, ids.size());
  // Resizing/fullscreen changes page capacity. Keep the focused device in
  // the page model so the rail shows the other devices on the same page.
  if (!ui_->gallery_focus.empty()) {
    const auto focused = std::find(ids.begin(), ids.end(), ui_->gallery_focus);
    if (focused != ids.end())
      wall.page = std::distance(ids.begin(), focused) / wall.capacity;
    else {
      ReleaseControl();
      ui_->gallery_focus.clear();
    }
  }
  ui_->wall->set_gallery_page(wall.page);
  ui_->wall->set_gallery_pages(
      std::max(1, (int(ids.size()) + wall.capacity - 1) / wall.capacity));
  ui_->wall->set_gallery_count(ids.size());
  int connected = 0, selected_on_page = 0;
  const auto gallery_viewport = visible && !ui_->gallery_focus.empty()
      ? gallery::PreviewResolution::Viewport(
            ui_->wall->get_gallery_video_width(),
            ui_->wall->get_gallery_video_height(), window.scale_factor())
      : gallery::PreviewResolution{};
  const auto gallery_preview_viewport = visible
      ? gallery::PreviewResolution::Viewport(
            ui_->wall->get_gallery_preview_width(),
            ui_->wall->get_gallery_preview_height(), window.scale_factor())
      : gallery::PreviewResolution{};
  std::set<std::string> preview_ids;
  std::vector<ui::GalleryTile> tiles;
  std::vector<VideoLatencyFrame> submitted_previews;
  const auto make_tile = [&](const std::string& id, bool preview) {
    ui::GalleryTile tile{};
    tile.id = UiText(id);
    tile.name = UiText(name(id));
    tile.group_names = UiText(group_labels[id]);
    tile.selected = wall.selected.count(id);
    auto props = FindRemoteSession(id);
    tile.endpoint = UiText(endpoint(id, props));
    for (const auto& [_, recent] : recent_connections_) {
      if (recent.remote_id != id) continue;
      tile.host_name = UiText(recent.remote_host_name);
      break;
    }
    if (props && tile.host_name.empty()) {
      std::lock_guard lock(props->remote_version_mutex_);
      tile.host_name = UiText(props->remote_host_name_);
    }
    tile.connected = props &&
                     props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
                     !props->closing_;
    const auto online = device_presence_cache_.GetOnline(id);
    tile.online = tile.connected || online.value_or(false);
    tile.presence_known = tile.connected || online.has_value();
    tile.status = UiText(
        tile.connected ? tr("等待画面")
                       : tr("未连接"));
    const bool queued = !tile.connected && std::any_of(
        ui_->batch_operations.begin(), ui_->batch_operations.end(),
        [&](const auto& operation) {
          return operation.id == id && operation.action == "connect" &&
                 operation.state == OperationState::Queued;
        });
    // A queued retry takes precedence over errors from the previous session.
    if (queued)
      tile.status = UiText(tr("队列中"));
    else if (props && props->connection_auth_.Get().password_required)
      tile.status = UiText(tr("需要密码"));
    else if (props && !tile.connected)
      tile.status = UiText(ConnectionStatusText(
          props->connection_status_.load(), localization_language_index_));
    if (preview && visible && tile.connected) {
      preview_ids.insert(id);
      const auto viewport = ui_->gallery_focus == id
          ? gallery_viewport : gallery_preview_viewport;
      props->gallery_preview_width_ =
          std::max({320, viewport.width, viewport.height});
      std::lock_guard lock(props->gallery_frame_mutex_);
      if (props->gallery_rgba_) {
        auto& cached = ui_->gallery_previews[id];
        if (cached.sequence != props->gallery_sequence_ ||
            cached.session.lock() != props) {
          slint::SharedPixelBuffer<slint::Rgba8Pixel> pixels(
              props->gallery_width_, props->gallery_height_);
          std::memcpy(pixels.begin(), props->gallery_rgba_->data(),
                      props->gallery_rgba_->size());
          cached.image = slint::Image(std::move(pixels));
          cached.sequence = props->gallery_sequence_;
          cached.session = props;
          submitted_previews.push_back(props->gallery_frame_timing_);
        }
        tile.frame = cached.image;
        tile.has_frame = true;
        tile.stale = now - props->gallery_frame_at_ > 5s;
        tile.status =
            UiText(tile.stale ? tr("画面已停留")
                              : tr("只读预览"));
      }
    }
    return tile;
  };
  for (size_t i = 0; i < ids.size(); ++i) {
    const auto props = FindRemoteSession(ids[i]);
    if (props && props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected &&
        !props->closing_) {
      ++connected;
    }
    if (i >= size_t(wall.page * wall.capacity) &&
        i < size_t((wall.page + 1) * wall.capacity)) {
      if (wall.selected.count(ids[i])) ++selected_on_page;
      tiles.push_back(make_tile(ids[i], true));
    }
  }
  if (ui_->gallery_model->row_count() != tiles.size())
    ui_->gallery_model->set_vector(std::move(tiles));
  else
    for (size_t i = 0; i < tiles.size(); ++i)
      ui_->gallery_model->set_row_data(i, tiles[i]);
  ui_->wall->set_gallery_focused(ui_->gallery_focus.empty()
                                     ? ui::GalleryTile{}
                                     : make_tile(ui_->gallery_focus, true));
  // Count each newly submitted image once, including conversion and UI queue
  // time. Slint image submission does not confirm physical screen presentation.
  for (const auto& timing : submitted_previews) timing.MarkSubmitted();
  ui_->wall->set_gallery_connected(connected);
  if (!ui_->wall->get_gallery_adding() && !ui_->wall->get_gallery_importing())
    ui_->wall->set_gallery_notice("");
  ui_->wall->set_gallery_selected(wall.selected.size());
  ui_->wall->set_gallery_hidden_selected(wall.selected.size() -
                                         selected_on_page);
  std::vector<ui::GalleryActionDevice> selected_devices;
  bool selected_audio_available = false, selected_audio_muted = true;
  for (const auto& id : ids)
    if (wall.selected.count(id)) {
      ui::GalleryActionDevice device{};
      device.id = UiText(id);
      device.name = UiText(name(id));
      const auto props = FindRemoteSession(id);
      device.endpoint = UiText(endpoint(id, props));
      device.connected = props && !props->closing_ &&
                         props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected;
      if (device.connected) {
        selected_audio_available = true;
        selected_audio_muted &= !props->audio_capture_button_pressed_;
      }
      selected_devices.push_back(std::move(device));
    }
  ui_->wall->set_gallery_selected_audio_available(selected_audio_available);
  ui_->wall->set_gallery_selected_audio_muted(selected_audio_available &&
                                             selected_audio_muted);
  if (ui_->gallery_selected_model->row_count() != selected_devices.size())
    ui_->gallery_selected_model->set_vector(std::move(selected_devices));
  else
    for (size_t i = 0; i < selected_devices.size(); ++i) {
      const auto old = *ui_->gallery_selected_model->row_data(i);
      const auto& device = selected_devices[i];
      if (old.id != device.id || old.name != device.name ||
          old.connected != device.connected)
        ui_->gallery_selected_model->set_row_data(i, device);
    }
  auto& pending_previews = ui_->gallery_pending_previews;
  auto& bandwidth_demands = ui_->gallery_bandwidth_demands;
  pending_previews.clear();
  bandwidth_demands.clear();
  {
    std::shared_lock lock(remote_sessions_mutex_);
    pending_previews.reserve(remote_sessions_.size());
    bandwidth_demands.reserve(remote_sessions_.size());
    for (const auto& [id, props] : remote_sessions_) {
      if (!props || props->closing_) continue;
      const auto& gallery_id = props->DeviceRecordId();
      if (!preview_ids.count(gallery_id)) {
        props->gallery_preview_width_ = 0;
        std::unique_lock conversion_lock(props->gallery_conversion_mutex_,
                                         std::try_to_lock);
        if (conversion_lock.owns_lock()) {
          std::vector<unsigned char>().swap(props->gallery_nv12_);
          std::vector<unsigned char>().swap(props->gallery_scaled_);
          std::vector<unsigned char>().swap(props->gallery_scratch_);
        }
        std::lock_guard frame_lock(props->gallery_frame_mutex_);
        props->gallery_rgba_.reset();
      }
      if (props->preview_subscription_supported_ &&
          props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
        if (wall_mode && !ui_->gallery_hidden_active_ids.count(gallery_id))
          props->wall_managed_ = true;
        // Keep session quality and audio; wall bandwidth, resolution and
        // cadence requests never overwrite session preferences.
        PreviewSubscription demand;
        {
          std::lock_guard settings_lock(props->video_settings_mutex_);
          demand = PreviewSubscription::Interactive(
              props->video_settings_.quality, props->video_settings_.frame_rate,
              props->video_settings_.preference, props->audio_allowed_.load());
        }
        if (props->wall_managed_)
          wall.stream_settings.ApplyFrameRate(demand, props->preview_fps15_supported_);
        if (!props->high_frame_rate_supported_) demand.frame_rate = std::min(demand.frame_rate, 60);
        const bool needs_sync = props->preview_needs_sync_.exchange(false);
        const auto* view = FindStreamView(id);
        const bool stream_visible = view && view->Visible() && props->stream_window_open_;
        const bool stream_needs_video = view && props->stream_window_open_ &&
            (stream_visible || !view->subscribed_displays.empty() || !config_center_->IsPauseVideoWhenMinimized());
        if (props->preview_resolution_supported_) {
          const auto wall_viewport = !preview_ids.count(gallery_id)
              ? gallery::PreviewResolution{}
              : ui_->gallery_focus == gallery_id ? gallery_viewport
                                        : gallery_preview_viewport;
          const auto resolution = props->preview_resolution_.Update(
              wall.stream_settings.Resolution(
                  props->wall_managed_, wall_viewport,
                  stream_visible ? gallery::PreviewResolution::Viewport(
                      view->window->get_video_area_width(), view->window->get_video_area_height(),
                      view->window->window().scale_factor()) : gallery::PreviewResolution{}),
              now, needs_sync);
          demand.version = 2;
          demand.width = resolution.width;
          demand.height = resolution.height;
        }
        if (!preview_ids.count(gallery_id) && !stream_needs_video)
          demand.fps = 0;
        gallery::PreviewBandwidthDemand bandwidth;
        if (props->preview_bandwidth_supported_) {
          demand.max_bitrate_bps = 0;
          if (props->wall_managed_ && demand.fps > 0) {
            bandwidth = {
                gallery::PreviewBandwidthDemand::Estimate(
                    demand.width, demand.height,
                    demand.fps == 60 ? demand.frame_rate : demand.fps),
                stream_visible || (visible && ui_->gallery_focus == gallery_id)};
          }
        }
        bandwidth_demands.push_back(bandwidth);
        pending_previews.push_back({props, demand, needs_sync});
      }
    }
  }
  const auto& allocations = ui_->gallery_bandwidth_allocator.Allocate(
      bandwidth_demands, wall.stream_settings.bandwidth_mbps * 1'000'000);
  for (size_t i = 0; i < pending_previews.size(); ++i) {
    if (bandwidth_demands[i].desired_bps == 0) continue;
    auto& demand = pending_previews[i].demand;
    // Quantize down to avoid resending subscriptions for sub-kbit rounding.
    const int bitrate = allocations[i] / 1000 * 1000;
    demand.max_bitrate_bps = bitrate;
    if (!bitrate) demand.fps = 0;
  }
  for (auto& pending : pending_previews) {
    auto& props = pending.props;
    auto& demand = pending.demand;
    std::lock_guard lock(props->video_settings_mutex_);
    const bool acknowledged = props->confirmed_frame_rate_.PreviewAcknowledged(props->preview_request_);
    if (pending.needs_sync || !demand.SameSettings(props->preview_requested_) ||
        (!acknowledged && now - props->preview_request_at_ > 5s)) {
      demand.request_id = ++props->preview_request_;
      if (!demand.request_id) demand.request_id = ++props->preview_request_;
      const auto message = demand.ToJson().dump();
      if (MiniRtcSendReliableDataFrame(props->peer_, message.data(), message.size(),
                                props->control_data_label_.c_str()) == 0) {
        props->preview_requested_ = demand;
        props->confirmed_frame_rate_.PreviewSent(demand);
      }
      props->preview_request_at_ = now;
    }
  }
  // Reuse capacity without retaining disconnected sessions between refreshes.
  pending_previews.clear();
  std::erase_if(ui_->gallery_previews, [&](const auto& item) {
    return !preview_ids.count(item.first);
  });
}

void GuiApplication::Cleanup() {
  // Deactivate queued presentation work before sessions/renderers are released.
  // This covers every platform: the wakeup may be invoked from a decoder thread
  // that outlives the window.
  video_present_enabled_.store(false, std::memory_order_relaxed);
  std::atomic_store_explicit(&video_frame_wakeup_,
      std::shared_ptr<const std::function<void()>>{}, std::memory_order_release);
#if defined(__APPLE__)
  if (ui_) ui_->video_scheduler.Stop();
#endif
  BeginShutdown();
  while (!ShutdownDrained())
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  virtual_microphone_.Close();
  remote_input_.Stop();
#if _WIN32
  windows_rdp_handoff_allowed_->store(false, std::memory_order_relaxed);
  windows_rdp_handoff_connected_->store(false, std::memory_order_relaxed);
  if (windows_service_worker_) windows_service_worker_->Reset();
#endif
#if defined(__linux__) && !defined(__OHOS__)
  HeadlessConsole::Instance().BindSettings(nullptr, {}, {});
#endif
  if (!ui_) {
    SDL_Quit();
    return;
  }
  ui_->file_dialog_lifetime.reset();
#if _WIN32
  CancelReceiveFolderDialog();
#endif
#if defined(__APPLE__)
  CancelNativeFileDialog();
#endif
  SaveGalleryWindowState();
#if defined(__APPLE__)
  SetGalleryWindowFullscreen(false);
#endif
  ui_->wall->hide();
  if (ui_->transfer_window) (*ui_->transfer_window)->hide();
  ui_->transfer_window.reset();
  ui_->transfer_notifications.clear();
  if (ui_->clipboard_notification) (*ui_->clipboard_notification)->hide();
  ui_->clipboard_notification.reset();
  ui_->timer.stop();
  ui_->video_timer.stop();
#if _WIN32 && CROSSDESK_PORTABLE
  JoinPortableWindowsServiceInstallThread();
#endif
  privacy_.Disable();
  clipboard_.Shutdown();
  ReleaseControl();
  keyboard_.ReleaseAllRemotePressedKeys("application_exit");
  devices_.DestroyDevices();
  privacy_.Shutdown();
  HandleScreenLock();
  devices_.DestroyFactories();
  CloseAllRemoteSessions();
  WaitForSessionCleanup();
  devices_.DestroyAudioOutput();
  for (auto& [_, view] : ui_->streams) view.SaveSize(*config_center_);
  ui_->streams.clear();
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  if (ui_->tray) {
    ui_->tray->RemoveTrayIcon();
    ui_->tray.reset();
  }
#endif
  if (ui_ && ui_->account_alive) {
    ui_->account_alive->store(false);
  }
  ui_.reset();
  if (update_checker_) {
    update_checker_->Stop();
  }
#if CROSSDESK_HAS_UPDATER
  updater_.reset();
#endif
  SDL_Quit();
}

int RunMaintenanceProgressPopup(const std::string& state_json_path) {
  auto mp = ui::MaintenanceProgressWindow::create();
  RegisterFontAwesome(mp->window());
  auto latest_gen = std::make_shared<std::atomic<uint64_t>>(0);
  auto local_decided = std::make_shared<std::atomic<bool>>(false);
  auto write_choice = [state_json_path, latest_gen](const std::string& choice) {
    try {
      const auto dir = std::filesystem::path(state_json_path).parent_path();
      std::ofstream out(dir / "maint_choice.json", std::ios::binary | std::ios::trunc);
      if (out) {
        out << nlohmann::json{{"gen", latest_gen->load()}, {"choice", choice}}.dump();
      }
    } catch (...) {}
  };
  mp->on_prompt_close_browsers([mp, write_choice, local_decided] {
    local_decided->store(true);
    write_choice("close_browsers");
    mp->set_prompt_mode(false);
  });
  mp->on_prompt_keep_open([mp, write_choice, local_decided] {
    local_decided->store(true);
    write_choice("keep_open");
    mp->set_prompt_mode(false);
  });
  mp->on_minimize_requested([] { slint::quit_event_loop(); });
  auto center_window = [mp]() {
#ifdef _WIN32
    RECT wa{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
      wa.left = 0; wa.top = 0;
      wa.right = GetSystemMetrics(SM_CXSCREEN);
      wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const float sf = std::max(1.0f, mp->window().scale_factor());
    int ww = static_cast<int>(520.0f * sf);
    int wh = static_cast<int>(418.0f * sf);
    if (HWND h = mp->window().win32_hwnd()) {
      RECT rc{};
      if (GetWindowRect(h, &rc) && (rc.right - rc.left) > 100 && (rc.bottom - rc.top) > 100) {
        ww = rc.right - rc.left;
        wh = rc.bottom - rc.top;
      }
      const int x = wa.left + std::max(0, (static_cast<int>(wa.right - wa.left) - ww) / 2);
      const int y = wa.top + std::max(0, (static_cast<int>(wa.bottom - wa.top) - wh) / 2);
      mp->window().set_position(slint::PhysicalPosition(slint::Point<int32_t>{x, y}));
      SetWindowPos(h, HWND_TOPMOST, x, y, 0, 0,
                   SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
      ShowWindow(h, SW_SHOWNOACTIVATE);
      return;
    }
    const int x = wa.left + std::max(0, (static_cast<int>(wa.right - wa.left) - ww) / 2);
    const int y = wa.top + std::max(0, (static_cast<int>(wa.bottom - wa.top) - wh) / 2);
    mp->window().set_position(slint::PhysicalPosition(slint::Point<int32_t>{x, y}));
#else
    SDL_Rect wa{};
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &wa)) {
      const float x = static_cast<float>(wa.x) + std::max(0.0f, (static_cast<float>(wa.w) - 520.0f) * 0.5f);
      const float y = static_cast<float>(wa.y) + std::max(0.0f, (static_cast<float>(wa.h) - 418.0f) * 0.5f);
      mp->window().set_position(slint::LogicalPosition(slint::Point<float>{x, y}));
    }
#endif
  };
  mp->show();
  center_window();
  auto started_at = std::chrono::steady_clock::now();
  std::chrono::steady_clock::time_point completed_at{};
  int center_ticks = 0;
  slint::Timer poll_timer;
  poll_timer.start(
      slint::TimerMode::Repeated, std::chrono::milliseconds(150),
      [mp, state_json_path, started_at, completed_at, center_window, center_ticks, latest_gen, local_decided]() mutable {
        if (center_ticks < 4) {
          center_window();
          ++center_ticks;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - started_at > std::chrono::minutes(4)) {
          slint::quit_event_loop();
          return;
        }
        try {
          std::ifstream in(state_json_path, std::ios::binary);
          if (!in) return;
          auto j = nlohmann::json::parse(in, nullptr, false);
          if (!j.is_object()) return;
          const uint64_t next_gen = j.value("gen", uint64_t{0});
          if (next_gen != 0 && next_gen != latest_gen->load()) {
            local_decided->store(false);
          }
          latest_gen->store(next_gen);
          mp->set_prompt_mode(!local_decided->load() && j.value("prompt", false));
          mp->set_prompt_countdown(j.value("countdown", 15));
          mp->set_brand_name(UiText("Torobyte Remoto"));
          mp->set_heading_text(UiText(j.value("heading", std::string("Mantenimiento en curso"))));
          mp->set_subtitle_text(UiText(j.value("subtitle", std::string("Estamos optimizando tu equipo de forma remota."))));
          mp->set_step1_label(UiText(j.value("s1", std::string("Verificando el sistema"))));
          mp->set_step2_label(UiText(j.value("s2", std::string("Limpiando archivos temporales"))));
          mp->set_step3_label(UiText(j.value("s3", std::string("Optimizando el sistema"))));
          mp->set_step4_label(UiText(j.value("s4", std::string("Verificación final"))));
          mp->set_current_task_text(UiText(j.value("task", std::string("Ejecutando…"))));
          mp->set_tasks_counter_text(UiText(j.value("counter", std::string("1 de 4 tareas"))));
          mp->set_active_step(j.value("step", 0));
          mp->set_progress_percent(j.value("pct", 18));
          if (j.value("completed", false) || !j.value("active", true)) {
            if (completed_at == std::chrono::steady_clock::time_point{}) {
              completed_at = now;
            } else if (now - completed_at >= std::chrono::milliseconds(2200)) {
              slint::quit_event_loop();
            }
          }
        } catch (...) {}
      });
  mp->run();
  return 0;
}

}  // namespace crossdesk
