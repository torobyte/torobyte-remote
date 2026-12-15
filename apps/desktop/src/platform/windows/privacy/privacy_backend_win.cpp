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
              << tech << "\n";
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

        HBRUSH bg_brush = CreateSolidBrush(RGB(7, 13, 26));
        FillRect(target_dc, &rc, bg_brush ? bg_brush : static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        if (bg_brush) DeleteObject(bg_brush);

        if (!self->fallback_text_.black_screen) {
          if (self->fallback_text_.show_image && !self->fallback_text_.custom_image_path.empty()) {
            HBITMAP wp_bmp = self->EnsureFallbackWallpaperBitmap(
                screen_dc, self->fallback_text_.custom_image_path, w, h);
            if (wp_bmp) {
              HDC wp_dc = CreateCompatibleDC(screen_dc);
              if (wp_dc) {
                HGDIOBJ old_wp = SelectObject(wp_dc, wp_bmp);
                BitBlt(target_dc, 0, 0, w, h, wp_dc, 0, 0, SRCCOPY);
                SelectObject(wp_dc, old_wp);
                DeleteDC(wp_dc);
              }
            }
          }
          SetBkMode(target_dc, TRANSPARENT);
          if (self->fallback_text_.show_text) {
            SetTextColor(target_dc, RGB(255, 255, 255));
            HFONT font = CreateFontW(-34, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HGDIOBJ old_f = font ? SelectObject(target_dc, font) : nullptr;
            const std::wstring headline = Utf8ToWidePriv(
                self->fallback_text_.custom_text.empty()
                    ? "Soporte técnico en curso — Torobyte"
                    : self->fallback_text_.custom_text);
            RECT tr = rc;
            tr.top = h / 2 - 44;
            DrawTextW(target_dc, headline.c_str(), -1, &tr, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
            if (old_f) SelectObject(target_dc, old_f);
            if (font) DeleteObject(font);
          }
          if (self->fallback_text_.show_timer) {
            const uint64_t elapsed_sec =
                (GetTickCount64() >= self->fallback_started_tick_)
                    ? (GetTickCount64() - self->fallback_started_tick_) / 1000ULL
                    : 0ULL;
            const unsigned hrs = static_cast<unsigned>(elapsed_sec / 3600ULL);
            const unsigned mins = static_cast<unsigned>((elapsed_sec % 3600ULL) / 60ULL);
            const unsigned secs = static_cast<unsigned>(elapsed_sec % 60ULL);
            wchar_t timer_buf[64]{};
            swprintf_s(timer_buf, L"Tiempo conectado: %02u:%02u:%02u", hrs, mins, secs);
            HFONT tfont = CreateFontW(-20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HGDIOBJ old_tf = tfont ? SelectObject(target_dc, tfont) : nullptr;
            HBRUSH pill_br = CreateSolidBrush(RGB(15, 23, 42));
            HPEN pill_pen = CreatePen(PS_SOLID, 1, RGB(56, 189, 248));
            HGDIOBJ old_br = pill_br ? SelectObject(target_dc, pill_br) : nullptr;
            HGDIOBJ old_pen = pill_pen ? SelectObject(target_dc, pill_pen) : nullptr;
            RECT pill_rc{rc.right - 340, rc.top + 24, rc.right - 28, rc.top + 68};
            RoundRect(target_dc, pill_rc.left, pill_rc.top, pill_rc.right, pill_rc.bottom, 12, 12);
            if (old_br) SelectObject(target_dc, old_br);
            if (old_pen) SelectObject(target_dc, old_pen);
            if (pill_br) DeleteObject(pill_br);
            if (pill_pen) DeleteObject(pill_pen);
            SetTextColor(target_dc, RGB(224, 242, 254));
            DrawTextW(target_dc, timer_buf, -1, &pill_rc,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (old_tf) SelectObject(target_dc, old_tf);
            if (tfont) DeleteObject(tfont);
          }
          if (self->allow_local_unlock_) {
            HFONT hfont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HGDIOBJ old_hf = hfont ? SelectObject(target_dc, hfont) : nullptr;
            SetTextColor(target_dc, RGB(180, 190, 205));
            RECT hint_rc{rc.left, rc.bottom - 72, rc.right, rc.bottom - 24};
            DrawTextW(target_dc, L"Presiona Ctrl + Alt + Shift + F12 para desbloquear la pantalla",
                      -1, &hint_rc, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (old_hf) SelectObject(target_dc, old_hf);
            if (hfont) DeleteObject(hfont);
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
