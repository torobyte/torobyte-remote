/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-11
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include <ShlObj.h>
#include <Windows.h>
#include <dwmapi.h>
#include <winternl.h>
#include <wtsapi32.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

#include "../windows_thread_dpi.h"
#include "privacy_backend.h"
#include "privacy_band_guard.h"
#include "privacy_capture_exclusion.h"
#include "privacy_cursor_guard.h"
#include "privacy_display_off.h"
#include "privacy_input_guard.h"
#include "privacy_previous_overlap.h"
#include "privacy_topology.h"
#include "privacy_window_visibility.h"
#include "rd_log.h"

namespace crossdesk {
namespace {

constexpr wchar_t kClassName[] = L"CrossDesk.PrivacyWindow";
constexpr UINT kEmergency = WM_APP + 71;
constexpr int kHotkeyId = 0x4353;
constexpr char kOverlapError[] = "A visible window may overlap privacy coverage";

std::string Error(const char* operation, DWORD code = GetLastError()) {
  const std::string result = std::string(operation) +
                             " failed (Windows error " + std::to_string(code) +
                             ")";
  LOG_ERROR("Privacy: {}", result);
  return result;
}

bool DesktopName(HDESK desktop, wchar_t (&name)[256]) {
  DWORD needed = 0;
  return desktop && GetUserObjectInformationW(desktop, UOI_NAME, name,
                                              sizeof(name), &needed);
}

struct MonitorEnumeration {
  std::vector<RECT> rects;
  bool ok = true;
};

BOOL CALLBACK EnumMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
  auto& result = *reinterpret_cast<MonitorEnumeration*>(data);
  MONITORINFO info{sizeof(info)};
  if (!GetMonitorInfoW(monitor, &info)) {
    Error("GetMonitorInfoW");
    result.ok = false;
    return FALSE;
  }
  result.rects.push_back(info.rcMonitor);
  return TRUE;
}

class WindowsPrivacyBackend final : public PrivacyBackend {
 public:
  WindowsPrivacyBackend() {
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_event_) wake_error_ = Error("CreateEventW privacy commands");
  }

  ~WindowsPrivacyBackend() override {
    Recover();
    if (sink_) DestroyWindow(sink_);
    if (registered_) UnregisterClassW(kClassName, GetModuleHandleW(nullptr));
    if (wake_event_) CloseHandle(wake_event_);
  }

  PrivacyCapabilities Query() override { return QueryForMode(false); }
  PrivacyCapabilities QueryForMode(bool display_off) override {
    if (!wake_event_) return {false, false, wake_error_};
    if (display_off) return {true, true, "Virtual display privacy available"};
    return {true, true, "Windows privacy screen available"};
  }

  bool Enable(bool block_input, const PrivacyScreenText& text,
              std::string& error) override {
    const auto caps = QueryForMode(text.display_off);
    if (!caps.overlay) {
      error = caps.reason;
      return false;
    }
    if (!Initialize(error)) return false;
    if (previous_overlap_.BlocksRetry(text.display_off)) {
      error = kOverlapError;
      LOG_INFO("Privacy: retry blocked before showing the cover");
      return false;
    }
    previous_overlap_ = {};
    emergency_ = false;
    allow_local_unlock_ = text.allow_local_unlock;
    health_error_.clear();
    if (RegisterHotKey(sink_, kHotkeyId,
                       MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT,
                       VK_F12)) {
      hotkey_ = true;
    } else {
      LOG_WARN("Privacy: RegisterHotKey failed (non-fatal on VPS/RDP)");
    }
    if (!text.display_off) {
      std::string cursor_err;
      if (!cursor_guard_.Start(cursor_err)) {
        LOG_WARN("Privacy: cursor_guard unavailable (continuing): {}", cursor_err);
      }
    }
    block_input_ = block_input;
    if (block_input) {
      std::string input_err;
      if (!input_guard_.Start(sink_, kEmergency, input_err)) {
        LOG_WARN("Privacy: input_guard unavailable (continuing): {}", input_err);
        block_input_ = false;
      }
    }
    if (text.display_off) return display_off_.Start(error);
    WritePrivacyCoverFile(text);
    fallback_cover_active_ = false;
    if (!band_guard_.Start(text, error)) {
      // Universal fallback for Windows Server VPS / virtual displays / unsigned builds:
      // topmost fullscreen cover window excluded from screen capture via WDA_EXCLUDEFROMCAPTURE.
      error.clear();
      if (!StartFallbackCover(text, error)) return false;
      fallback_cover_active_ = true;
      return true;
    }
    if (!ReconcileMonitors(error)) return false;
    layout_changed_ = false;
    event_owner_ = this;
    for (DWORD event : {EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER,
                        EVENT_OBJECT_LOCATIONCHANGE}) {
      auto hook = SetWinEventHook(event, event, nullptr, WindowEvent, 0, 0,
                                  WINEVENT_OUTOFCONTEXT);
      if (!hook) {
        error = Error("Watch privacy window coverage changes");
        return false;
      }
      window_events_.push_back(hook);
    }
    return true;
  }

  void WritePrivacyCoverFile(const PrivacyScreenText& text) {
    try {
      std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      std::string txt = text.custom_text;
      for (char& c : txt) { if (c == '\r' || c == '\n') c = ' '; }
      std::string img = text.custom_image_path;
      for (char& c : img) { if (c == '\r' || c == '\n') c = ' '; }
      std::string tech = text.technician_name;
      for (char& c : tech) { if (c == '\r' || c == '\n') c = ' '; }
      const auto tmp = dir / "privacy_cover.tmp";
      const auto dst = dir / "privacy_cover.txt";
      {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (out) {
          out << txt << "\n"
              << img << "\n"
              << (text.show_text ? "1" : "0") << "\n"
              << (text.show_image ? "1" : "0") << "\n"
              << (text.show_timer ? "1" : "0") << "\n"
              << text.theme << "\n"
              << (text.show_technician ? "1" : "0") << "\n"
              << tech << "\n"
              << std::clamp(text.image_opacity, 10, 100) << "\n";
          out.flush();
        }
      }
      MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } catch (...) {}
  }

  void UpdateText(const PrivacyScreenText& text) override {
    allow_local_unlock_ = text.allow_local_unlock;
    WritePrivacyCoverFile(text);
    if (fallback_cover_active_) {
      if (fallback_text_.custom_image_path != text.custom_image_path) {
        fallback_bg_path_.clear();
      }
      fallback_text_ = text;
      if (fallback_hwnd_) {
        InvalidateRect(fallback_hwnd_, nullptr, FALSE);
        UpdateWindow(fallback_hwnd_);
      }
      return;
    }
    band_guard_.UpdateCoverStyle(text);
  }
  void Recover() override {
    StopFallbackCover();
    display_off_.Stop();
    for (auto& hook : window_events_) {
      if (UnhookWinEvent(hook))
        hook = nullptr;
      else
        Error("Unhook privacy window events");
    }
    window_events_.erase(
        std::remove(window_events_.begin(), window_events_.end(), nullptr),
        window_events_.end());
    if (window_events_.empty()) event_owner_ = nullptr;
    std::string band_error;
    band_guard_.Stop(band_error);
    if (band_guard_.stopped()) windows_.clear();
    input_guard_.Stop();
    block_input_ = false;
    if (hotkey_) {
      if (UnregisterHotKey(sink_, kHotkeyId) ||
          GetLastError() == ERROR_HOTKEY_NOT_REGISTERED)
        hotkey_ = false;
      else
        Error("UnregisterHotKey");
    }
    // The sink lives across sessions. Do not let an already-posted emergency
    // command from a closed session cancel a subsequent connection.
    if (sink_) {
      MSG discarded{};
      while (PeekMessageW(&discarded, sink_, WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
      }
      while (
          PeekMessageW(&discarded, sink_, kEmergency, kEmergency, PM_REMOVE)) {
      }
    }
    last_check_ = 0;
    last_health_ = {};
    last_obstruction_ = nullptr;
    last_obstruction_log_ = 0;
    layout_changed_ = false;
    topology_pending_ = false;
    topology_pending_since_ = 0;
    coverage_dirty_ = false;
    emergency_ = false;
    health_error_.clear();
    std::string cursor_error;
    cursor_guard_.Stop(cursor_error);
  }

  bool RecoveryPending() const override { return display_off_.active(); }

  bool IsRecovered() const override {
    return !fallback_cover_active_ && !fallback_hwnd_ &&
           !display_off_.active() && band_guard_.stopped() && windows_.empty() &&
           window_events_.empty() && input_guard_.stopped() && !hotkey_ &&
           cursor_guard_.stopped();
  }

  void Wake() override {
    if (wake_event_) SetEvent(wake_event_);
  }

  void WaitForEvents(unsigned timeout_ms) override {
    const DWORD result = MsgWaitForMultipleObjectsEx(
        wake_event_ ? 1 : 0, wake_event_ ? &wake_event_ : nullptr, timeout_ms,
        QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (result == WAIT_FAILED)
      health_error_ = Error("MsgWaitForMultipleObjectsEx privacy thread");
  }

  PrivacyHealth Poll() override {
    MSG message{};
    // Keep cleanup and health checks moving even when window events keep arriving.
    for (int i = 0; i < 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
      if (message.message == WM_QUIT)
        health_error_ =
            "Privacy message thread is exiting";
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    if (emergency_) {
      emergency_ = false;
      return {{}, true};
    }
    if (block_input_) {
      std::string error;
      if (!input_guard_.Healthy(error)) return {error, false};
    }
    if (display_off_.active()) {
      if (!health_error_.empty()) return {health_error_, false};
      const auto now = GetTickCount64();
      if (!last_check_ || now - last_check_ >= 100) {
        last_check_ = now;
        if (!IsWindowsPrivacyDesktopAvailable())
          return {"The local Windows desktop is no longer available", false};
      }
      return display_off_.Poll();
    }
    if (fallback_cover_active_) {
      if (!fallback_hwnd_ || !IsWindow(fallback_hwnd_)) {
        fallback_cover_active_ = false;
        return {"Fallback privacy cover closed", false};
      }
      SetWindowPos(fallback_hwnd_, HWND_TOPMOST,
                   GetSystemMetrics(SM_XVIRTUALSCREEN),
                   GetSystemMetrics(SM_YVIRTUALSCREEN),
                   GetSystemMetrics(SM_CXVIRTUALSCREEN),
                   GetSystemMetrics(SM_CYVIRTUALSCREEN),
                   SWP_NOACTIVATE | SWP_SHOWWINDOW);
      return {{}, false, true};
    }
    if (band_guard_.stopped()) return {health_error_, false};
    // Input messages wake the thread immediately; expensive health queries
    // must retain their own cadence instead of running once per input event.
    // Window events only dirty the coverage check, which is cheap enough to
    // run between the throttled full health passes.
    if (!layout_changed_ && GetTickCount64() - last_check_ < 100) {
      if (coverage_dirty_ && last_health_.failure.empty() &&
          !topology_pending_) {
        coverage_dirty_ = false;
        last_health_ = CheckCoverage();
      }
      return last_health_;
    }
    coverage_dirty_ = false;
    last_check_ = GetTickCount64();
    last_health_ = CheckHealth();
    return last_health_;
  }

 private:
  // The broker reconciles hotplug asynchronously; while it does, coverage
  // cannot be verified. Preserve intent for a bounded time only: a broker that
  // never settles must not keep privacy "on" without any verification.
  static constexpr uint64_t kTopologyPendingLimitMs = 3000;

  PrivacyHealth TopologyPending() {
    const uint64_t now = GetTickCount64();
    if (topology_pending_since_ == 0) topology_pending_since_ = now;
    if (now - topology_pending_since_ >= kTopologyPendingLimitMs) {
      return {"Privacy cover topology did not settle after a display change",
              false};
    }
    return {{}, false, false};
  }

  PrivacyHealth CheckHealth() {
    if (!health_error_.empty()) return {health_error_, false};
    if (!band_guard_.Healthy(health_error_)) return {health_error_, false};
    if (!IsWindowsPrivacyDesktopAvailable()) {
      std::string cursor_error;
      cursor_guard_.Stop(cursor_error);
      return {
          "Secure desktop, lock screen or unavailable input desktop; "
          "privacy screen will turn off",
          false};
    }
    std::string cursor_error;
    if (!cursor_guard_.Healthy(cursor_error)) return {cursor_error, false};
    QUERY_USER_NOTIFICATION_STATE shell_state{};
    if (FAILED(SHQueryUserNotificationState(&shell_state)) ||
        shell_state == QUNS_RUNNING_D3D_FULL_SCREEN) {
      return {
          "Exclusive fullscreen or unknown display presentation",
          false};
    }
    if (!ReconcileMonitors(health_error_)) return {health_error_, false};
    if (topology_pending_) return TopologyPending();
    BOOL composed = FALSE;
    if (FAILED(DwmIsCompositionEnabled(&composed)) || !composed) {
      return {
          "Desktop composition stopped; privacy coverage cannot be guaranteed",
          false};
    }
    auto coverage = CheckCoverage();
    if (!coverage.failure.empty()) {
      // The broker may replace an HWND after the snapshot above. Refresh once
      // before treating a stale geometry/handle as loss of privacy coverage.
      if (!ReconcileMonitors(health_error_)) return {health_error_, false};
      if (topology_pending_) return TopologyPending();
      coverage = CheckCoverage();
    }
    return coverage;
  }

  PrivacyHealth CheckCoverage() {
    previous_overlap_ = {};
    const auto get_band = reinterpret_cast<GetPrivacyWindowBand>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"));
    if (!get_band) return {"High-band window API became unavailable", false};
    for (const auto& w : windows_) {
      DWORD band = 0;
      DWORD affinity = 0;
      BYTE alpha = 0;
      DWORD layered_flags = 0;
      RECT rect{};
      DWORD cloaked = 0;
      if (!get_band(w.cover, &band) || band != kPrivacyWindowBand ||
          !IsWindowVisible(w.cover) || !GetWindowRect(w.cover, &rect) ||
          !SameRect(rect, w.rect) ||
          !(GetWindowLongPtrW(w.cover, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
          !GetLayeredWindowAttributes(w.cover, nullptr, &alpha,
                                      &layered_flags) ||
          alpha != 255 || layered_flags != LWA_ALPHA ||
          !GetWindowDisplayAffinity(w.cover, &affinity) ||
          affinity != kPrivacyWindowDisplayAffinity ||
          FAILED(DwmGetWindowAttribute(w.cover, DWMWA_CLOAKED, &cloaked,
                                       sizeof(cloaked))) ||
          cloaked) {
        return {
            "Privacy window visibility, geometry or capture affinity was lost",
            false};
      }
    }
    for (const auto& w : windows_) {
      // Detect windows in special bands above the cover. A high-band window
      // still cannot cover another desktop or guarantee exclusive fullscreen.
      for (HWND above = GetWindow(w.cover, GW_HWNDPREV); above;
           above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above)) continue;
        DWORD above_band = 0;
        if (!get_band(above, &above_band))
          return {"Could not inspect a window above the high-band cover",
                  false};
        // HWND list order alone does not express compositor band order.
        // Only skip the two known ordinary desktop bands, never unknown bands.
        if (above_band == 0 || above_band == 1) continue;
        if (std::any_of(windows_.begin(), windows_.end(),
                        [above](const auto& own) {
                          return above == own.cover;
                        }))
          continue;
        RECT bounds{}, intersection{};
        DWORD hidden = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &hidden,
                                            sizeof(hidden))) &&
            hidden)
          continue;
        if (GetWindowRect(above, &bounds) &&
            IntersectRect(&intersection, &bounds, &w.rect)) {
          if (IsNonObstructingPrivacyWindow(above, bounds)) continue;
          char window_class[128]{};
          DWORD process_id = 0;
          GetClassNameA(above, window_class, sizeof(window_class));
          const auto thread_id = GetWindowThreadProcessId(above, &process_id);
          previous_overlap_ = {above, thread_id, process_id, above_band, bounds, w.rect};
          const auto now = GetTickCount64();
          if (above != last_obstruction_ ||
              now - last_obstruction_log_ >= 1000) {
            LOG_WARN(
                "Potential privacy cover overlap: class={}, process={}, "
                "band={}, bounds=({}, {})-({}, {}), exstyle=0x{:x}",
                window_class, process_id, above_band, bounds.left, bounds.top,
                bounds.right, bounds.bottom,
                GetWindowLongPtrW(above, GWL_EXSTYLE));
            last_obstruction_ = above;
            last_obstruction_log_ = now;
          }
          // HWND order cannot prove compositor order, but this window may
          // display content. Report failure so optional privacy is released.
          return {kOverlapError, false};
        }
      }
    }
    return {health_error_, false};
  }

  struct Window {
    RECT rect{};
    HWND cover = nullptr;
  };

  bool Initialize(std::string& error) {
    if (sink_) return true;
    // This dedicated thread owns no existing application windows. Never alter
    // process-wide or Slint/SDL DPI awareness.
    if (!dpi_scope_ || !dpi_scope_->active()) {
      dpi_scope_.reset();
      dpi_scope_ = std::make_unique<ScopedWindowsPhysicalCoordinates>();
    }
    if (!dpi_scope_->active()) {
      error = Error("SetThreadDpiAwarenessContext");
      return false;
    }
    WNDCLASSEXW cls{sizeof(cls)};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = kClassName;
    cls.hCursor = nullptr;
    cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!registered_ && !RegisterClassExW(&cls)) {
      error = Error("RegisterClassExW");
      return false;
    }
    registered_ = true;
    sink_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClassName,
                            L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            cls.hInstance, this);
    if (!sink_) {
      error = Error("CreateWindowExW message sink");
      return false;
    }
    return true;
  }

  bool ReconcileMonitors(std::string& error) {
    const auto wait_for_broker = [&] {
      topology_pending_ = true;
      // Preserve intent while a healthy broker reconciles hotplug. Broker
      // failure/heartbeat checks still detect real faults independently.
      error.clear();
      return true;
    };
    MonitorEnumeration monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, EnumMonitor,
                             reinterpret_cast<LPARAM>(&monitors)) || !monitors.ok) {
      error = Error("EnumDisplayMonitors");
      return false;
    }
    std::vector<PrivacyBandWindow> covers;
    if (!band_guard_.Windows(covers, error)) {
      if (GetLastError() == ERROR_RETRY) return wait_for_broker();
      return false;
    }
    if (!MatchPrivacyTopology(monitors.rects, covers)) return wait_for_broker();

    std::vector<Window> updated;
    for (const auto& cover : covers) {
      HWND hwnd = reinterpret_cast<HWND>(cover.hwnd);
      if (std::none_of(windows_.begin(), windows_.end(), [&](const auto& old) {
            return old.cover == hwnd && SameRect(old.rect, cover.rect);
          })) {
        LOG_INFO("Privacy: reconciled local cover without changing session state: "
                 "bounds=({}, {})-({}, {}), affinity=0x11",
                 cover.rect.left, cover.rect.top, cover.rect.right, cover.rect.bottom);
      }
      updated.push_back({cover.rect, hwnd});
    }
    windows_ = std::move(updated);
    layout_changed_ = false;
    topology_pending_ = false;
    topology_pending_since_ = 0;
    return true;
  }

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp,
                                     LPARAM lp) {
    if (msg == WM_NCCREATE) {
      const auto create = reinterpret_cast<CREATESTRUCTW*>(lp);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto self = reinterpret_cast<WindowsPrivacyBackend*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_HOTKEY || msg == kEmergency) {
      if (self && hwnd == self->sink_ && self->allow_local_unlock_)
        self->emergency_ = true;
      return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_SETCURSOR) {
      SetCursor(nullptr);
      return TRUE;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_CLOSE) return 0;
    if ((msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED) && self) {
      self->layout_changed_ = true;
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static void CALLBACK WindowEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object,
                                   LONG child, DWORD, DWORD) {
    auto self = event_owner_;
    if (!self || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF ||
        hwnd == self->sink_ || GetAncestor(hwnd, GA_ROOT) != hwnd)
      return;
    for (const auto& w : self->windows_)
      if (hwnd == w.cover) return;
    // OUTOFCONTEXT delivers on this window thread. Only mark work here;
    // monitor/session queries and Z-order changes remain in the control loop.
    const auto get_band = reinterpret_cast<GetPrivacyWindowBand>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"));
    DWORD band = 0;
    if (get_band && get_band(hwnd, &band) && (band == 0 || band == 1)) return;
    self->coverage_dirty_ = true;
  }

  inline static thread_local WindowsPrivacyBackend* event_owner_ = nullptr;
  std::vector<HWINEVENTHOOK> window_events_;
  std::vector<Window> windows_;
  HWND sink_ = nullptr;
  HANDLE wake_event_ = nullptr;
  std::string wake_error_;
  PrivacyInputGuard input_guard_;
  bool block_input_ = false;
  WindowsPrivacyDisplayOff display_off_;
  PrivacyCursorGuard cursor_guard_;
  PrivacyBandGuard band_guard_;
  std::unique_ptr<ScopedWindowsPhysicalCoordinates> dpi_scope_;
  bool registered_ = false;
  bool hotkey_ = false;
  bool allow_local_unlock_ = true;
  bool emergency_ = false;
  bool layout_changed_ = false;
  bool topology_pending_ = false;
  uint64_t topology_pending_since_ = 0;
  bool coverage_dirty_ = false;
  uint64_t last_check_ = 0;
  PrivacyHealth last_health_;
  // Keep the last overlap across cleanup to avoid flashing on retries.
  PreviousPrivacyOverlap previous_overlap_;
  HWND last_obstruction_ = nullptr;
  uint64_t last_obstruction_log_ = 0;
  static std::wstring Utf8ToWidePriv(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
  }

  HBITMAP EnsureFallbackWallpaperBitmap(HDC ref_dc, const std::string& path, int w, int h) {
    if (path.empty() || w <= 0 || h <= 0) {
      if (fallback_bg_bmp_) {
        DeleteObject(fallback_bg_bmp_);
        fallback_bg_bmp_ = nullptr;
      }
      fallback_bg_path_.clear();
      fallback_bg_w_ = fallback_bg_h_ = 0;
      return nullptr;
    }
    if (fallback_bg_bmp_ && fallback_bg_path_ == path &&
        fallback_bg_w_ == w && fallback_bg_h_ == h) {
      return fallback_bg_bmp_;
    }
    if (fallback_bg_bmp_) {
      DeleteObject(fallback_bg_bmp_);
      fallback_bg_bmp_ = nullptr;
    }
    fallback_bg_path_ = path;
    fallback_bg_w_ = w;
    fallback_bg_h_ = h;

    HMODULE gdiplus = LoadLibraryW(L"gdiplus.dll");
    if (!gdiplus) return nullptr;
    struct GdiplusStartupInput { UINT32 v; void* cb; BOOL no_bg; BOOL no_ext; };
    using StartupFn = int(__stdcall*)(ULONG_PTR*, const GdiplusStartupInput*, void*);
    using ShutdownFn = void(__stdcall*)(ULONG_PTR);
    using CreateFn = int(__stdcall*)(HDC, void**);
    using DelFn = int(__stdcall*)(void*);
    using LoadFn = int(__stdcall*)(const wchar_t*, void**);
    using DispFn = int(__stdcall*)(void*);
    using GetWFn = int(__stdcall*)(void*, UINT*);
    using GetHFn = int(__stdcall*)(void*, UINT*);
    using SetInterpFn = int(__stdcall*)(void*, int);
    using DrawFn = int(__stdcall*)(void*, void*, int, int, int, int);
    auto startup = reinterpret_cast<StartupFn>(GetProcAddress(gdiplus, "GdiplusStartup"));
    auto shutdown = reinterpret_cast<ShutdownFn>(GetProcAddress(gdiplus, "GdiplusShutdown"));
    auto create_g = reinterpret_cast<CreateFn>(GetProcAddress(gdiplus, "GdipCreateFromHDC"));
    auto del_g = reinterpret_cast<DelFn>(GetProcAddress(gdiplus, "GdipDeleteGraphics"));
    auto load_i = reinterpret_cast<LoadFn>(GetProcAddress(gdiplus, "GdipLoadImageFromFile"));
    auto disp_i = reinterpret_cast<DispFn>(GetProcAddress(gdiplus, "GdipDisposeImage"));
    auto get_w = reinterpret_cast<GetWFn>(GetProcAddress(gdiplus, "GdipGetImageWidth"));
    auto get_h = reinterpret_cast<GetHFn>(GetProcAddress(gdiplus, "GdipGetImageHeight"));
    auto set_interp = reinterpret_cast<SetInterpFn>(GetProcAddress(gdiplus, "GdipSetInterpolationMode"));
    auto draw_i = reinterpret_cast<DrawFn>(GetProcAddress(gdiplus, "GdipDrawImageRectI"));

    if (startup && shutdown && create_g && del_g && load_i && disp_i && draw_i) {
      ULONG_PTR tok = 0;
      GdiplusStartupInput in{1, nullptr, FALSE, FALSE};
      if (startup(&tok, &in, nullptr) == 0) {
        void* img = nullptr;
        const std::wstring img_w = Utf8ToWidePriv(path);
        if (load_i(img_w.c_str(), &img) == 0 && img) {
          UINT iw = 0, ih = 0;
          if (get_w) get_w(img, &iw);
          if (get_h) get_h(img, &ih);
          HDC mem_dc = CreateCompatibleDC(ref_dc);
          HBITMAP bmp = CreateCompatibleBitmap(ref_dc, w, h);
          if (mem_dc && bmp) {
            HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);
            RECT full{0, 0, w, h};
            FillRect(mem_dc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            void* gfx = nullptr;
            if (create_g(mem_dc, &gfx) == 0 && gfx) {
              if (set_interp) set_interp(gfx, 7 /* InterpolationModeHighQualityBicubic */);
              int dx = 0, dy = 0, dw = w, dh = h;
              if (iw > 0 && ih > 0) {
                // Aspect-fill (cover) so the wallpaper never stretches/distorts.
                const double scale = (std::max)(static_cast<double>(w) / iw, static_cast<double>(h) / ih);
                dw = static_cast<int>(iw * scale + 0.5);
                dh = static_cast<int>(ih * scale + 0.5);
                dx = (w - dw) / 2;
                dy = (h - dh) / 2;
              }
              draw_i(gfx, img, dx, dy, dw, dh);
              del_g(gfx);
            }
            SelectObject(mem_dc, old_bmp);
            fallback_bg_bmp_ = bmp;
          } else if (bmp) {
            DeleteObject(bmp);
          }
          if (mem_dc) DeleteDC(mem_dc);
          disp_i(img);
        }
        shutdown(tok);
      }
    }
    FreeLibrary(gdiplus);
    return fallback_bg_bmp_;
  }

  static LRESULT CALLBACK FallbackCoverWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WindowsPrivacyBackend*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_TIMER && wp == 1 && self) {
      if (self->allow_local_unlock_) {
        const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool f12 = (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
        if (ctrl && alt && shift && f12) {
          self->emergency_ = true;
          if (self->wake_event_) SetEvent(self->wake_event_);
          return 0;
        }
      }
      if (self->fallback_text_.show_timer && !self->fallback_text_.black_screen) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        RECT timer_rc{rc.right - 460, rc.top, rc.right, rc.top + 100};
        InvalidateRect(hwnd, &timer_rc, FALSE);
      }
      return 0;
    }
    if (msg == WM_PAINT && self) {
      PAINTSTRUCT ps{};
      HDC screen_dc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      const int w = rc.right - rc.left;
      const int h = rc.bottom - rc.top;
      if (w > 0 && h > 0) {
        HDC dc = CreateCompatibleDC(screen_dc);
        HBITMAP back_bmp = CreateCompatibleBitmap(screen_dc, w, h);
        HGDIOBJ old_back = (dc && back_bmp) ? SelectObject(dc, back_bmp) : nullptr;
        HDC target_dc = (dc && back_bmp) ? dc : screen_dc;

        auto fill_solid = [](HDC hdc, const RECT& r, COLORREF c) {
          HBRUSH b = CreateSolidBrush(c);
          if (b) { FillRect(hdc, &r, b); DeleteObject(b); }
        };
        auto draw_rounded = [](HDC hdc, const RECT& r, int rad, COLORREF fill, COLORREF bd, int bw) {
          HBRUSH b = CreateSolidBrush(fill);
          HPEN p = CreatePen(PS_SOLID, (std::max)(1, bw), bd);
          HGDIOBJ ob = SelectObject(hdc, b);
          HGDIOBJ op = SelectObject(hdc, p);
          RoundRect(hdc, r.left, r.top, r.right, r.bottom, rad, rad);
          if (ob) SelectObject(hdc, ob);
          if (op) SelectObject(hdc, op);
          if (b) DeleteObject(b);
          if (p) DeleteObject(p);
        };
        auto draw_txt = [](HDC hdc, const std::wstring& t, const RECT& r, int sz, int wt, COLORREF c, UINT fl) {
          HFONT f = CreateFontW(-sz, 0, 0, 0, wt, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
          if (!f) return;
          HGDIOBJ of = SelectObject(hdc, f);
          SetTextColor(hdc, c);
          RECT rr = r;
          DrawTextW(hdc, t.c_str(), -1, &rr, fl | DT_NOPREFIX);
          if (of) SelectObject(hdc, of);
          DeleteObject(f);
        };
        auto draw_shield = [&](HDC hdc, int scx, int scy, int sw, COLORREF fill, COLORREF bd) {
          const int hw = sw / 2;
          const int hh = static_cast<int>(sw * 0.57);
          POINT pts[6] = {
              {scx, scy - hh},
              {scx + hw, scy - hh + static_cast<int>(hh * 0.34)},
              {scx + hw, scy + static_cast<int>(hh * 0.14)},
              {scx, scy + hh},
              {scx - hw, scy + static_cast<int>(hh * 0.14)},
              {scx - hw, scy - hh + static_cast<int>(hh * 0.34)},
          };
          HBRUSH b = CreateSolidBrush(fill);
          HPEN p = CreatePen(PS_SOLID, (std::max)(2, sw / 26), bd);
          HGDIOBJ ob = SelectObject(hdc, b);
          HGDIOBJ op = SelectObject(hdc, p);
          Polygon(hdc, pts, 6);
          if (ob) SelectObject(hdc, ob);
          if (op) SelectObject(hdc, op);
          DeleteObject(b);
          DeleteObject(p);
          const int bw = static_cast<int>(sw * 0.38);
          const int bh = static_cast<int>(sw * 0.28);
          const int bx = scx - bw / 2;
          const int by = scy - bh / 4;
          HPEN sp = CreatePen(PS_SOLID, (std::max)(2, sw / 18), RGB(255, 255, 255));
          HGDIOBJ osp = SelectObject(hdc, sp);
          HGDIOBJ onb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
          const int sr = bw / 3;
          Arc(hdc, scx - sr, by - sr, scx + sr, by + sr, scx + sr, by, scx - sr, by);
          if (osp) SelectObject(hdc, osp);
          if (onb) SelectObject(hdc, onb);
          DeleteObject(sp);
          draw_rounded(hdc, {bx, by, bx + bw, by + bh}, (std::max)(4, sw / 10), RGB(255, 255, 255), RGB(255, 255, 255), 1);
          fill_solid(hdc, {scx - (std::max)(2, bw / 9), by + bh / 3, scx + (std::max)(2, bw / 9), by + bh / 3 + (std::max)(4, bh / 3)}, fill);
        };

        const int theme = self->fallback_text_.theme;
        if (self->fallback_text_.black_screen) {
          fill_solid(target_dc, rc, RGB(0, 0, 0));
        } else {
          const COLORREF bg_col = (theme == 1) ? RGB(15, 23, 42)
                                : (theme == 2) ? RGB(18, 14, 10)
                                               : RGB(6, 15, 36);
          fill_solid(target_dc, rc, bg_col);
          if (self->fallback_text_.show_image && !self->fallback_text_.custom_image_path.empty()) {
            HBITMAP wp_bmp = self->EnsureFallbackWallpaperBitmap(
                screen_dc, self->fallback_text_.custom_image_path, w, h);
            if (wp_bmp) {
              HDC wp_dc = CreateCompatibleDC(screen_dc);
              if (wp_dc) {
                HGDIOBJ old_wp = SelectObject(wp_dc, wp_bmp);
                const int op = std::clamp(self->fallback_text_.image_opacity, 10, 100);
                bool blended = false;
                if (op < 100) {
                  using AlphaBlendFn = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION);
                  static HMODULE s_msimg = LoadLibraryW(L"msimg32.dll");
                  static auto s_alpha = s_msimg ? reinterpret_cast<AlphaBlendFn>(GetProcAddress(s_msimg, "AlphaBlend")) : nullptr;
                  if (s_alpha) {
                    BLENDFUNCTION bf{AC_SRC_OVER, 0, static_cast<BYTE>((op * 255) / 100), 0};
                    blended = s_alpha(target_dc, 0, 0, w, h, wp_dc, 0, 0, w, h, bf) != FALSE;
                  }
                }
                if (!blended) {
                  BitBlt(target_dc, 0, 0, w, h, wp_dc, 0, 0, SRCCOPY);
                }
                SelectObject(wp_dc, old_wp);
                DeleteDC(wp_dc);
              }
            }
          }
          SetBkMode(target_dc, TRANSPARENT);
          const double scale = (std::min)({1.15, w / 1280.0, h / 720.0});
          const auto px = [scale](int v) { return (std::max)(1, static_cast<int>(v * scale + 0.5)); };
          const int margin = px(28);
          const int cx = rc.left + w / 2;

          const uint64_t elapsed_sec =
              (GetTickCount64() >= self->fallback_started_tick_)
                  ? (GetTickCount64() - self->fallback_started_tick_) / 1000ULL
                  : 0ULL;
          wchar_t clock_buf[32]{};
          swprintf_s(clock_buf, L"%02u:%02u:%02u",
                     static_cast<unsigned>(elapsed_sec / 3600ULL),
                     static_cast<unsigned>((elapsed_sec % 3600ULL) / 60ULL),
                     static_cast<unsigned>(elapsed_sec % 60ULL));
          const std::wstring clock_w(clock_buf);

          const std::wstring headline = Utf8ToWidePriv(
              self->fallback_text_.custom_text.empty()
                  ? "Modo de privacidad activo"
                  : self->fallback_text_.custom_text);
          const std::wstring tech_w = Utf8ToWidePriv(self->fallback_text_.technician_name);
          const bool has_tech = self->fallback_text_.show_technician && !tech_w.empty();
          const std::wstring subtitle = has_tech
              ? (L"El equipo está siendo atendido por " + tech_w + L" (técnico autorizado).")
              : L"El equipo está siendo atendido por un técnico autorizado.";
          const std::wstring hint_w = L"Para desactivar la pantalla de privacidad, presione";

          auto draw_shortcut = [&](int top_y, int box_w, COLORREF bbg, COLORREF bbd, COLORREF kbg, COLORREF kbd) {
            const int box_h = px(106);
            RECT br{cx - box_w / 2, top_y, cx + box_w / 2, top_y + box_h};
            draw_rounded(target_dc, br, px(18), bbg, bbd, px(2));
            draw_txt(target_dc, hint_w, {br.left + px(14), br.top + px(12), br.right - px(14), br.top + px(38)},
                     px(15), FW_MEDIUM, RGB(226, 232, 240), DT_CENTER | DT_SINGLELINE);
            const wchar_t* keys[4] = {L"Ctrl", L"Alt", L"Shift", L"F12"};
            const int kh = px(40), kw = px(74), gap = px(24);
            int kx = cx - (kw * 4 + gap * 3) / 2;
            const int ky = br.top + px(48);
            for (int i = 0; i < 4; ++i) {
              RECT kr{kx, ky, kx + kw, ky + kh};
              draw_rounded(target_dc, kr, px(12), kbg, kbd, px(2));
              draw_txt(target_dc, keys[i], kr, px(15), FW_BOLD, RGB(255, 255, 255),
                       DT_CENTER | DT_VCENTER | DT_SINGLELINE);
              kx += kw;
              if (i < 3) {
                draw_txt(target_dc, L"+", {kx, ky, kx + gap, ky + kh}, px(16), FW_SEMIBOLD,
                         RGB(186, 230, 253), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                kx += gap;
              }
            }
          };
          auto draw_pill = [&](const std::wstring& lbl, COLORREF bg, COLORREF bd, COLORREF ic) {
            const int pw = px(208), ph = px(46);
            RECT pr{rc.left + margin, rc.bottom - margin - ph, rc.left + margin + pw, rc.bottom - margin};
            draw_rounded(target_dc, pr, ph, bg, bd, px(2));
            draw_rounded(target_dc, {pr.left + px(18), pr.top + px(15), pr.left + px(32), pr.bottom - px(13)}, px(4), ic, ic, 1);
            fill_solid(target_dc, {pr.left + px(44), pr.top + px(11), pr.left + px(45), pr.bottom - px(11)}, RGB(90, 120, 130));
            draw_txt(target_dc, lbl, {pr.left + px(56), pr.top, pr.right - px(14), pr.bottom},
                     px(15), FW_SEMIBOLD, RGB(255, 255, 255), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
          };

          if (theme == 1) {
            const int cw = (std::min)(w - margin * 2, px(640));
            const int ch = self->allow_local_unlock_ ? px(385) : px(275);
            RECT card{cx - cw / 2, rc.top + (h - ch) / 2, cx + cw / 2, rc.top + (h + ch) / 2};
            draw_rounded(target_dc, card, px(22), RGB(15, 23, 42), RGB(71, 85, 105), px(2));
            fill_solid(target_dc, {card.left + px(16), card.top + px(2), card.right - px(16), card.top + px(6)}, RGB(59, 130, 246));
            int cy = card.top + px(52);
            draw_shield(target_dc, cx, cy, px(58), RGB(37, 99, 235), RGB(147, 197, 253));
            cy += px(46);
            if (self->fallback_text_.show_text) {
              draw_txt(target_dc, headline, {card.left + px(24), cy, card.right - px(24), cy + px(40)},
                       px(28), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
              cy += px(38);
            }
            if (self->fallback_text_.show_text || has_tech) {
              draw_txt(target_dc, subtitle, {card.left + px(24), cy, card.right - px(24), cy + px(42)},
                       px(15), FW_NORMAL, RGB(203, 213, 225), DT_CENTER | DT_WORDBREAK);
              cy += px(36);
            }
            if (self->fallback_text_.show_timer) {
              const int tw = px(250);
              RECT chip{cx - tw / 2, cy, cx + tw / 2, cy + px(34)};
              draw_rounded(target_dc, chip, px(34), RGB(30, 41, 59), RGB(59, 130, 246), px(1));
              draw_txt(target_dc, L"Tiempo conectado  " + clock_w, chip, px(15), FW_SEMIBOLD,
                       RGB(147, 197, 253), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
              cy += px(46);
            }
            if (self->allow_local_unlock_) {
              draw_shortcut(cy, cw - px(48), RGB(30, 41, 59), RGB(100, 116, 139), RGB(15, 23, 42), RGB(148, 163, 184));
            }
            draw_pill(L"Sesión cifrada E2E", RGB(15, 23, 42), RGB(59, 130, 246), RGB(96, 165, 250));
          } else if (theme == 2) {
            const int bar_h = px(54);
            fill_solid(target_dc, {rc.left, rc.top, rc.right, rc.top + bar_h}, RGB(28, 22, 14));
            fill_solid(target_dc, {rc.left, rc.top + bar_h - px(2), rc.right, rc.top + bar_h}, RGB(245, 158, 11));
            RECT lr{rc.left + margin, rc.top, rc.right - margin, rc.top + bar_h};
            draw_txt(target_dc, L"SOPORTE TÉCNICO EN PROGRESO  ·  TOROBYTE REMOTO", lr,
                     px(14), FW_BOLD, RGB(251, 191, 36), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (self->fallback_text_.show_timer) {
              draw_txt(target_dc, L"Tiempo conectado  " + clock_w, lr,
                       px(16), FW_BOLD, RGB(255, 255, 255), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
            const int mid_y = rc.top + static_cast<int>(h * 0.45);
            draw_shield(target_dc, cx, mid_y - px(74), px(72), RGB(217, 119, 6), RGB(253, 230, 138));
            if (self->fallback_text_.show_text) {
              draw_txt(target_dc, headline, {rc.left + margin, mid_y - px(20), rc.right - margin, mid_y + px(28)},
                       px(36), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
            }
            if (self->fallback_text_.show_text || has_tech) {
              draw_txt(target_dc, subtitle, {rc.left + margin, mid_y + px(30), rc.right - margin, mid_y + px(70)},
                       px(17), FW_MEDIUM, RGB(254, 243, 199), DT_CENTER | DT_WORDBREAK);
            }
            if (self->allow_local_unlock_) {
              draw_shortcut(mid_y + px(82), (std::min)(w - margin * 2, px(510)),
                            RGB(28, 22, 14), RGB(245, 158, 11), RGB(18, 14, 10), RGB(251, 191, 36));
            }
            draw_pill(L"Sesión protegida", RGB(28, 22, 14), RGB(245, 158, 11), RGB(251, 191, 36));
          } else {
            if (self->fallback_text_.show_timer) {
              const int pw = px(236), ph = px(70);
              RECT pill{rc.right - margin - pw, rc.top + margin, rc.right - margin, rc.top + margin + ph};
              draw_rounded(target_dc, pill, px(20), RGB(8, 20, 44), RGB(56, 189, 248), px(2));
              HPEN cp = CreatePen(PS_SOLID, px(2), RGB(125, 211, 252));
              HGDIOBJ op = SelectObject(target_dc, cp);
              HGDIOBJ ob = SelectObject(target_dc, GetStockObject(NULL_BRUSH));
              const int icx = pill.left + px(32), icy = pill.top + ph / 2, ir = px(13);
              Ellipse(target_dc, icx - ir, icy - ir, icx + ir, icy + ir);
              MoveToEx(target_dc, icx, icy - px(7), nullptr);
              LineTo(target_dc, icx, icy);
              LineTo(target_dc, icx + px(5), icy + px(3));
              if (op) SelectObject(target_dc, op);
              if (ob) SelectObject(target_dc, ob);
              DeleteObject(cp);
              draw_txt(target_dc, L"Tiempo conectado", {pill.left + px(58), pill.top + px(11), pill.right - px(14), pill.top + px(29)},
                       px(12), FW_MEDIUM, RGB(186, 230, 253), DT_LEFT | DT_SINGLELINE);
              draw_txt(target_dc, clock_w, {pill.left + px(58), pill.top + px(28), pill.right - px(14), pill.bottom - px(8)},
                       px(25), FW_BOLD, RGB(255, 255, 255), DT_LEFT | DT_SINGLELINE);
            }
            const int mid_y = rc.top + static_cast<int>(h * 0.45);
            draw_shield(target_dc, cx, mid_y - px(76), px(74), RGB(14, 165, 233), RGB(186, 230, 253));
            if (self->fallback_text_.show_text) {
              draw_txt(target_dc, headline, {rc.left + margin, mid_y - px(20), rc.right - margin, mid_y + px(30)},
                       px(38), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
            }
            if (self->fallback_text_.show_text || has_tech) {
              draw_txt(target_dc, subtitle, {rc.left + margin, mid_y + px(32), rc.right - margin, mid_y + px(72)},
                       px(17), FW_MEDIUM, RGB(226, 232, 240), DT_CENTER | DT_WORDBREAK);
            }
            if (self->allow_local_unlock_) {
              draw_shortcut(mid_y + px(84), (std::min)(w - margin * 2, px(510)),
                            RGB(7, 23, 52), RGB(56, 189, 248), RGB(10, 28, 62), RGB(125, 211, 252));
            }
            draw_pill(L"Sesión segura", RGB(6, 28, 36), RGB(16, 185, 129), RGB(52, 211, 153));
          }
        }
        if (target_dc != screen_dc) {
          BitBlt(screen_dc, 0, 0, w, h, target_dc, 0, 0, SRCCOPY);
          SelectObject(dc, old_back);
          DeleteObject(back_bmp);
          DeleteDC(dc);
        }
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  bool StartFallbackCover(const PrivacyScreenText& text, std::string& error) {
    StopFallbackCover();
    fallback_text_ = text;
    fallback_started_tick_ = GetTickCount64();
    static const wchar_t* kClass = L"TorobytePrivacyFallbackCover";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = FallbackCoverWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = (std::max)(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
    const int vh = (std::max)(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
    fallback_hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kClass, L"", WS_POPUP, vx, vy, vw, vh, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!fallback_hwnd_) {
      error = Error("CreateWindowExW fallback privacy cover");
      return false;
    }
    SetWindowLongPtrW(fallback_hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // Exclude this cover from screen capture so the remote technician sees the real desktop.
    SetWindowDisplayAffinity(fallback_hwnd_, 0x00000011 /* WDA_EXCLUDEFROMCAPTURE */);
    SetTimer(fallback_hwnd_, 1, 1000, nullptr);
    ShowWindow(fallback_hwnd_, SW_SHOWNOACTIVATE);
    UpdateWindow(fallback_hwnd_);
    return true;
  }

  void StopFallbackCover() {
    fallback_cover_active_ = false;
    if (fallback_hwnd_) {
      KillTimer(fallback_hwnd_, 1);
      DestroyWindow(fallback_hwnd_);
      fallback_hwnd_ = nullptr;
    }
    if (fallback_bg_bmp_) {
      DeleteObject(fallback_bg_bmp_);
      fallback_bg_bmp_ = nullptr;
    }
    fallback_bg_path_.clear();
    fallback_bg_w_ = fallback_bg_h_ = 0;
  }

  bool fallback_cover_active_ = false;
  HWND fallback_hwnd_ = nullptr;
  HBITMAP fallback_bg_bmp_ = nullptr;
  std::string fallback_bg_path_;
  int fallback_bg_w_ = 0;
  int fallback_bg_h_ = 0;
  uint64_t fallback_started_tick_ = 0;
  PrivacyScreenText fallback_text_;
  std::string health_error_;
};

}  // namespace

bool IsWindowsPrivacyDesktopAvailable() {
  // LockApp can display the lock screen while OpenInputDesktop still reports
  // Default. Desktop-name checks alone are NOT a session-unlocked check.
  DWORD session = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
      session != WTSGetActiveConsoleSessionId())
    return false;
  LPWSTR buffer = nullptr;
  DWORD bytes = 0;
  if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session,
                                   WTSSessionInfoEx, &buffer, &bytes))
    return false;
  const auto info = reinterpret_cast<WTSINFOEXW*>(buffer);
  const bool unlocked =
      bytes >= sizeof(WTSINFOEXW) && info->Level == 1 &&
      info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_UNLOCK;
  WTSFreeMemory(buffer);
  if (!unlocked) return false;
  HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!input) return false;
  wchar_t input_name[256]{}, thread_name[256]{};
  const bool ok =
      DesktopName(input, input_name) &&
      DesktopName(GetThreadDesktop(GetCurrentThreadId()), thread_name) &&
      _wcsicmp(input_name, L"Default") == 0 &&
      _wcsicmp(input_name, thread_name) == 0;
  CloseDesktop(input);
  return ok;
}

std::unique_ptr<PrivacyBackend> CreateWindowsPrivacyBackend() {
  return std::make_unique<WindowsPrivacyBackend>();
}

}  // namespace crossdesk
