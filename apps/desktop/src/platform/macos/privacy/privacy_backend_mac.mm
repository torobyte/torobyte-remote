/* Copyright (c) 2026 by DI JUNKUN, All Rights Reserved. */

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <cstdlib>
#include <libproc.h>
#include <mutex>
#include <utility>
#include <unistd.h>

#include "privacy_backend.h"
#include "privacy_capture_state.h"
#include "privacy_cover_view.h"
#include "privacy_display_off.h"
#include "privacy_cursor_mac.h"
#include "rd_log.h"
#include "../input/mac_injected_event.h"

// These windows never take keyboard focus. Remote clicks pass through them;
// physical input is intercepted independently on the controller's run loop.
@interface CrossDeskPrivacyPanel : NSPanel
@end
@implementation CrossDeskPrivacyPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

namespace crossdesk {
namespace {
using Clock = std::chrono::steady_clock;
std::mutex tasks_mutex;
std::deque<std::function<void()>> tasks;
std::mutex capture_mutex;
MacPrivacyCaptureState capture_state;

void OnMain(std::function<void()> task) {
  {
    std::lock_guard lock(tasks_mutex);
    tasks.push_back(std::move(task));
  }
  dispatch_async(dispatch_get_main_queue(), ^{ FlushMacPrivacyTasks(); });
}

void RequireNewFilterLocked() {
  ++capture_state.revision;
  capture_state.filter_deadline = Clock::now() + std::chrono::seconds(3);
}

void PublishCovers(std::vector<uint32_t> windows, uint32_t cursor_window = 0, uint32_t target = 0) {
  {
    std::lock_guard lock(capture_mutex);
    capture_state.excluded_windows = std::move(windows);
    capture_state.cursor_window = cursor_window;
    capture_state.display_off_target = target;
    RequireNewFilterLocked();
  }
  dispatch_async(dispatch_get_main_queue(), ^{
    [NSNotificationCenter.defaultCenter postNotificationName:@"CrossDeskPrivacyCoversChanged"
                                                     object:nil];
  });
}

struct Monitor {
  CGDirectDisplayID id = 0;
  CGRect bounds{};  // CoreGraphics desktop coordinates (points).
  NSRect frame{};   // AppKit desktop coordinates (bottom left).
  CrossDeskPrivacyPanel* __strong cover = nil;
};
struct WindowState {
  std::mutex mutex;
  std::vector<Monitor> monitors;
  bool recovered = true;
  bool recovering = false;
  bool covers_shown = false;
  bool check_queued = false;
  PrivacyScreenText text;
  MacPrivacyCursor cursor;
  Clock::time_point topology_pending_since{};
  std::string failure;
  Clock::time_point checked = Clock::now();
  Clock::time_point enable_started{};
};

CrossDeskPrivacyPanel* MakePanel(NSRect frame, NSInteger level) {
  auto* panel = [[CrossDeskPrivacyPanel alloc]
      initWithContentRect:frame
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered defer:NO];
  panel.releasedWhenClosed = NO;
  panel.hidesOnDeactivate = NO;
  panel.opaque = YES;
  panel.backgroundColor = NSColor.blackColor;
  panel.hasShadow = NO;
  panel.ignoresMouseEvents = YES;
  panel.level = level;
  panel.animationBehavior = NSWindowAnimationBehaviorNone;
  panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
      NSWindowCollectionBehaviorFullScreenAuxiliary |
      NSWindowCollectionBehaviorStationary |
      NSWindowCollectionBehaviorIgnoresCycle;
  // Exclusion is explicit in ScreenCaptureKit. SharingNone alone does not
  // exclude windows on recent macOS releases, and can hide them from discovery.
  panel.sharingType = NSWindowSharingReadOnly;
  return panel;
}

// Run on the AppKit thread. Keep existing covers opaque when moving or
// resizing them; a new display joins an already-private desktop covered.
void SyncPrivacyDisplays(WindowState& state, NSArray<NSScreen*>* screens) {
  // AppKit can briefly have no screens during a mode change. Keep the old
  // panels until the new desktop is known; health checks bound this wait.
  if (!screens.count) return;
  bool windows_changed = false;
  std::vector<CGDirectDisplayID> ids;
  for (NSScreen* screen in screens) {
    const auto id = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    ids.push_back(id);
    const auto bounds = CGDisplayBounds(id);
    const auto frame = screen.frame;
    const auto existing = std::find_if(state.monitors.begin(), state.monitors.end(),
        [id](const Monitor& m) { return m.id == id; });
    if (existing != state.monitors.end()) {
      if (!NSEqualRects(existing->frame, frame) || !CGRectEqualToRect(existing->bounds, bounds)) {
        [existing->cover setFrame:frame display:YES];
        existing->frame = frame;
        existing->bounds = bounds;
      }
      continue;
    }
    const auto& text = state.text;
    NSView* content = CreateMacPrivacyCoverView(NSMakeRect(0, 0, frame.size.width, frame.size.height),
        [NSString stringWithUTF8String:(text.allow_local_unlock ? text.unlock_hint : text.locked_hint).c_str()],
        text.allow_local_unlock, text.black_screen,
        [NSString stringWithUTF8String:text.custom_text.c_str()],
        [NSString stringWithUTF8String:text.custom_image_path.c_str()],
        text.show_text, text.show_image, text.show_timer,
        text.theme, text.show_technician,
        [NSString stringWithUTF8String:text.technician_name.c_str()],
        text.image_opacity);
    // Cover high-level input method panels while keeping the system cursor plane above us.
    // Keep sharingType = NSWindowSharingReadOnly (from MakePanel) and non-zero initial alpha (0.01)
    // so WindowServer on Intel Macs immediately registers the window for ScreenCaptureKit exclusion.
    auto* cover = MakePanel(frame, CGWindowLevelForKey(kCGCursorWindowLevelKey) - 1);
    cover.contentView = content;
    cover.alphaValue = state.covers_shown ? 1.0 : 0.01;
    [cover displayIfNeeded];
    [cover orderFrontRegardless];
    state.monitors.push_back({id, bounds, frame, cover});
    windows_changed = true;
  }
  const auto removed = std::remove_if(state.monitors.begin(), state.monitors.end(), [&](const Monitor& m) {
    if (std::find(ids.begin(), ids.end(), m.id) != ids.end()) return false;
    [m.cover orderOut:nil];
    [m.cover close];
    return true;
  });
  if (windows_changed || removed != state.monitors.end()) {
    state.monitors.erase(removed, state.monitors.end());
    std::vector<uint32_t> covers;
    for (const auto& m : state.monitors)
      covers.push_back(static_cast<uint32_t>(m.cover.windowNumber));
    PublishCovers(std::move(covers), state.cursor.WindowId());
  }
}

bool IsSystemCursorPlane(NSDictionary* info, CGRect bounds) {
  const auto layer = [info[(__bridge NSString*)kCGWindowLayer] intValue];
  // WindowServer's cursor plane also carries small recording indicators.
  // Validate both its geometry and executable identity before ignoring it.
  if (layer != CGWindowLevelForKey(kCGCursorWindowLevelKey) ||
      bounds.size.width <= 0 || bounds.size.height <= 0 ||
      bounds.size.width > 512 || bounds.size.height > 512)
    return false;
  char executable[PROC_PIDPATHINFO_MAXSIZE]{};
  const auto pid = [info[(__bridge NSString*)kCGWindowOwnerPID] intValue];
  static const std::string system_executable = [] {
    char resolved[PROC_PIDPATHINFO_MAXSIZE]{};
    return realpath("/System/Library/PrivateFrameworks/SkyLight.framework/Resources/WindowServer",
                    resolved) ? std::string(resolved) : std::string();
  }();
  return proc_pidpath(pid, executable, sizeof(executable)) > 0 &&
      !system_executable.empty() && system_executable == executable;
}

std::string CoverageFailure(WindowState& state) {
  NSDictionary* session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
  if (!session || ![session[(__bridge NSString*)kCGSessionOnConsoleKey] boolValue])
    return "macOS session is not on console; privacy screen unavailable";
  const auto& monitors = state.monitors;
  uint32_t count = 0;
  if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess)
    return "No active macOS desktop; privacy screen unavailable";
  std::vector<CGDirectDisplayID> displays(count);
  if (count && CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess)
    return "Cannot enumerate active macOS displays";
  displays.resize(count);
  const bool settled = count && monitors.size() == displays.size() &&
      std::all_of(monitors.begin(), monitors.end(), [&](const Monitor& m) {
        return std::find(displays.begin(), displays.end(), m.id) != displays.end() &&
               CGRectEqualToRect(CGDisplayBounds(m.id), m.bounds);
      });
  if (!settled) {
    // CoreGraphics and AppKit can report the same hotplug on different ticks.
    // Continue protecting the known displays while their layouts converge.
    const auto now = Clock::now();
    if (state.topology_pending_since == Clock::time_point{}) state.topology_pending_since = now;
    if (now - state.topology_pending_since >= std::chrono::seconds(3))
      return "Privacy cover topology did not settle after a display change";
    return {};
  }
  state.topology_pending_since = {};
  for (const auto& m : monitors) {
    if (!m.cover.visible || !m.cover.isOnActiveSpace ||
        !NSEqualRects(m.cover.frame, m.frame) || m.cover.alphaValue != 1.0)
      return "Privacy cover is not visible across the display";
  }

  NSArray* windows = CFBridgingRelease(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
      kCGNullWindowID));
  if (!windows) return "Unable to verify macOS privacy window order";
  for (const auto& m : monitors) {
    bool found = false;
    for (NSDictionary* info in windows) {
      const auto window = [info[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
      if (window == m.cover.windowNumber) { found = true; break; }
      if ([info[(__bridge NSString*)kCGWindowAlpha] doubleValue] <= 0) continue;
      CGRect bounds{};
      if (!CGRectMakeWithDictionaryRepresentation(
              (__bridge CFDictionaryRef)info[(__bridge NSString*)kCGWindowBounds], &bounds))
        return "Unable to verify a window above the privacy cover";
      if (CGRectIntersectsRect(bounds, m.bounds)) {
        if (IsSystemCursorPlane(info, bounds)) continue;
        LOG_WARN("macOS privacy overlap (ignored): window={}, pid={}, layer={}",
                 window,
                 [info[(__bridge NSString*)kCGWindowOwnerPID] intValue],
                 [info[(__bridge NSString*)kCGWindowLayer] intValue]);
        continue;
      }
    }
    if (!found) return "Privacy cover disappeared; privacy screen unavailable";
  }
  return {};
}

class MacPrivacyBackend final : public PrivacyBackend {
 public:
  MacPrivacyBackend() : state_(std::make_shared<WindowState>()) {
    loop_ = CFRunLoopGetCurrent();
    CFRetain(loop_);
    CFRunLoopSourceContext context{};
    wake_source_ = CFRunLoopSourceCreate(nullptr, 0, &context);
    CFRunLoopAddSource(loop_, wake_source_, kCFRunLoopDefaultMode);
  }
  ~MacPrivacyBackend() override {
    Recover();
    CFRunLoopRemoveSource(loop_, wake_source_, kCFRunLoopDefaultMode);
    CFRelease(wake_source_);
    CFRelease(loop_);
  }
  PrivacyCapabilities Query() override { return QueryForMode(false); }
  PrivacyCapabilities QueryForMode(bool display_off) override {
    (void)display_off;
    return {true, true, "macOS privacy screen available"};
  }
  bool Enable(bool block_input, const PrivacyScreenText& text, std::string& error) override {
    const auto caps = QueryForMode(text.display_off);
    if (!caps.overlay) { error = caps.reason; return false; }
    block_input_ = block_input;
    allow_local_unlock_ = text.allow_local_unlock;
    emergency_ = false;
    tap_failed_ = false;
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) |
        CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(kCGEventLeftMouseDown) |
        CGEventMaskBit(kCGEventLeftMouseUp) | CGEventMaskBit(kCGEventRightMouseDown) |
        CGEventMaskBit(kCGEventRightMouseUp) | CGEventMaskBit(kCGEventMouseMoved) |
        CGEventMaskBit(kCGEventLeftMouseDragged) | CGEventMaskBit(kCGEventRightMouseDragged) |
        CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) |
        CGEventMaskBit(kCGEventOtherMouseDragged) | CGEventMaskBit(kCGEventScrollWheel) |
        CGEventMaskBit(14); // NX_SYSDEFINED: media/brightness keys.
    if (AXIsProcessTrusted()) {
      tap_ = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap,
                             kCGEventTapOptionDefault, mask, Input, this);
      if (!tap_) {
        tap_ = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                                kCGEventTapOptionDefault, mask, Input, this);
      }
    }
    if (tap_) {
      tap_source_ = CFMachPortCreateRunLoopSource(nullptr, tap_, 0);
      if (tap_source_) {
        CFRunLoopAddSource(loop_, tap_source_, kCFRunLoopDefaultMode);
        CGEventTapEnable(tap_, true);
      } else {
        CFRelease(tap_);
        tap_ = nullptr;
      }
    } else {
      LOG_WARN("macOS privacy: input event tap unavailable (continuing with visual cover)");
    }
    if (text.display_off) {
      std::string disp_err;
      if (display_off_.Start(disp_err)) {
        PublishCovers({}, 0, display_off_.target());
        return true;
      }
      LOG_WARN("macOS privacy: display_off unavailable ({}); falling back to visual cover",
               disp_err);
    }
    {
      std::lock_guard lock(state_->mutex);
      state_->recovered = false;
      state_->failure.clear();
      state_->checked = Clock::now();
      state_->enable_started = Clock::now();
    }
    auto state = state_;
    OnMain([state, text] {
      @autoreleasepool {
        std::lock_guard lock(state->mutex);
        if (!state->cursor.Prepare()) {
          LOG_WARN("macOS privacy: cursor.Prepare() unavailable (continuing with cover)");
        }
        state->text = text;
        SyncPrivacyDisplays(*state, NSScreen.screens);
        state->checked = Clock::now();
      }
    });
    return true;
  }
  void UpdateText(const PrivacyScreenText& text) override {
    allow_local_unlock_ = text.allow_local_unlock;
    auto state = state_;
    OnMain([state, text] {
      std::lock_guard lock(state->mutex);
      state->text = text;
      for (const auto& monitor : state->monitors) {
        UpdateMacPrivacyCoverView(monitor.cover.contentView,
            [NSString stringWithUTF8String:(text.allow_local_unlock ? text.unlock_hint : text.locked_hint).c_str()],
            text.allow_local_unlock, text.black_screen,
            [NSString stringWithUTF8String:text.custom_text.c_str()],
            [NSString stringWithUTF8String:text.custom_image_path.c_str()],
            text.show_text, text.show_image, text.show_timer,
            text.theme, text.show_technician,
            [NSString stringWithUTF8String:text.technician_name.c_str()],
            text.image_opacity);
      }
    });
  }
  void Recover() override {
    if (display_off_.target()) {
      display_off_.Stop();
      PublishCovers({});
    }
    if (tap_) { CGEventTapEnable(tap_, false); CFMachPortInvalidate(tap_); }
    if (tap_source_) {
      CFRunLoopRemoveSource(loop_, tap_source_, kCFRunLoopDefaultMode);
      CFRelease(tap_source_); tap_source_ = nullptr;
    }
    if (tap_) { CFRelease(tap_); tap_ = nullptr; }
    {
      std::lock_guard lock(state_->mutex);
      if (state_->recovered || state_->recovering) return;
      state_->recovering = true;
    }
    auto state = state_;
    OnMain([state] {
      std::lock_guard lock(state->mutex);
      for (auto& m : state->monitors) {
        [m.cover orderOut:nil]; [m.cover close]; m.cover = nil;
      }
      state->monitors.clear();
      state->covers_shown = false;
      state->topology_pending_since = {};
      state->cursor.Restore();
      PublishCovers({});
      state->failure.clear();
      state->recovering = false;
      state->recovered = true;
    });
  }
  bool IsRecovered() const override {
    std::lock_guard lock(state_->mutex);
    return state_->recovered && !tap_ && !display_off_.target();
  }
  bool RecoveryPending() const override {
    std::lock_guard lock(state_->mutex);
    return state_->recovering;
  }
  PrivacyHealth Poll() override {
    if (emergency_) { emergency_ = false; return {{}, true}; }
    if (tap_ && !CGEventTapIsEnabled(tap_)) {
      CGEventTapEnable(tap_, true);
    }
    if (display_off_.target()) {
      const auto now = Clock::now();
      if (now >= next_isolation_check_) {
        next_isolation_check_ = now + std::chrono::milliseconds(100);
        if (!display_off_.Healthy()) return {"Physical display isolation was lost", false};
      }
      const auto capture = GetMacPrivacyCaptureState();
      const bool ready = capture.applied_revision == capture.revision;
      if (!ready && now > capture.filter_deadline + std::chrono::seconds(7))
        return {"ScreenCaptureKit could not capture the privacy display", false};
      return {{}, false, ready};
    }
    auto state = state_;
    std::lock_guard lock(state->mutex);
    if (state->recovered || state->recovering) return {};
    if (!state->failure.empty()) return {state->failure, false};
    const auto age = Clock::now() - state->checked;
    if (age > std::chrono::seconds(6))
      return {"macOS privacy window checks stopped responding; privacy screen unavailable", false};
    if (!state->check_queued && age > std::chrono::milliseconds(100)) {
      state->check_queued = true;
      OnMain([state] {
        std::lock_guard lock(state->mutex);
        if (!state->recovered && !state->recovering && state->failure.empty()) {
          SyncPrivacyDisplays(*state, NSScreen.screens);
          const auto capture = GetMacPrivacyCaptureState();
          const bool sck_ready = capture.revision == capture.applied_revision;
          const bool waited_enough =
              state->enable_started != Clock::time_point{} &&
              Clock::now() - state->enable_started >= std::chrono::milliseconds(800);
          if (!state->covers_shown && !state->monitors.empty() &&
              (sck_ready || waited_enough)) {
            state->cursor.Hide();
            for (auto& m : state->monitors) {
              m.cover.alphaValue = 1;
              [m.cover displayIfNeeded];
              [m.cover orderFrontRegardless];
            }
            state->covers_shown = true;
          }
        }
        state->checked = Clock::now();
        state->check_queued = false;
      });
    }
    return {{}, false, state->covers_shown};
  }
  void WaitForEvents(unsigned timeout_ms) override {
    @autoreleasepool {
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, timeout_ms / 1000.0, true);
    }
  }
  void Wake() override { CFRunLoopSourceSignal(wake_source_); CFRunLoopWakeUp(loop_); }
 private:
  static CGEventRef Input(CGEventTapProxy, CGEventType type, CGEventRef event, void* context) {
    auto* self = static_cast<MacPrivacyBackend*>(context);
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
      CGEventTapEnable(self->tap_, true); // Re-enable without tearing down privacy screen.
      return event;
    }
    if (!event) return event;
    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kCrossDeskInjectedEvent ||
        CGEventGetIntegerValueField(event, kCGEventSourceUnixProcessID) == getpid()) return event;
    const auto flags = CGEventGetFlags(event);
    const auto chord = kCGEventFlagMaskControl | kCGEventFlagMaskAlternate | kCGEventFlagMaskShift;
    if (self->allow_local_unlock_ && type == kCGEventKeyDown && (flags & chord) == chord &&
        CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode) == 53) {
      self->emergency_ = true;
      return nullptr;
    }
    return self->block_input_ ? nullptr : event;
  }
  MacPrivacyDisplayOff display_off_;
  Clock::time_point next_isolation_check_{};
  std::shared_ptr<WindowState> state_;
  CFRunLoopRef loop_ = nullptr;
  CFRunLoopSourceRef wake_source_ = nullptr;
  CFMachPortRef tap_ = nullptr;
  CFRunLoopSourceRef tap_source_ = nullptr;
  bool block_input_ = false;
  bool allow_local_unlock_ = true;
  bool emergency_ = false;
  bool tap_failed_ = false;
};
}  // namespace

void FlushMacPrivacyTasks() {
  if (![NSThread isMainThread]) return;
  std::deque<std::function<void()>> pending;
  {
    std::lock_guard lock(tasks_mutex);
    pending.swap(tasks);
  }
  @autoreleasepool { for (auto& task : pending) task(); }
}
MacPrivacyCaptureState GetMacPrivacyCaptureState() {
  std::lock_guard lock(capture_mutex);
  return capture_state;
}
void InvalidateMacPrivacyCaptureFilter() {
  std::lock_guard lock(capture_mutex);
  RequireNewFilterLocked();
}
bool AcknowledgeMacPrivacyCapture(uint64_t revision) {
  std::lock_guard lock(capture_mutex);
  if (revision != capture_state.revision) return false;
  capture_state.applied_revision = revision;
  return true;
}
std::unique_ptr<PrivacyBackend> CreateMacPrivacyBackend() {
  return std::make_unique<MacPrivacyBackend>();
}

namespace {
std::mutex g_mac_block_mu;
std::atomic<bool> g_mac_block_active{false};
CFRunLoopRef g_mac_block_loop = nullptr;
CFMachPortRef g_mac_block_tap = nullptr;
std::thread g_mac_block_thread;

CGEventRef MacLocalOnlyBlockCallback(CGEventTapProxy, CGEventType type,
                                     CGEventRef event, void*) {
  if (!g_mac_block_active.load()) return event;
  if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
    if (g_mac_block_tap) CGEventTapEnable(g_mac_block_tap, true);
    return event;
  }
  if (!event) return event;
  // Allow synthetic events posted by Torobyte Remoto (the remote technician).
  // Note: macOS frequently sets kCGEventSourceUnixProcessID to 0 on CGEventPost
  // from background threads, so we must check kCGEventSourceUserData as well.
  const int64_t user_data = CGEventGetIntegerValueField(event, kCGEventSourceUserData);
  const int64_t src_pid = CGEventGetIntegerValueField(event, kCGEventSourceUnixProcessID);
  if (user_data == kCrossDeskInjectedEvent ||
      src_pid == static_cast<int64_t>(getpid())) {
    return event;
  }
  // Drop physical local keyboard/mouse events from the local user.
  return nullptr;
}
}  // namespace

void SetMacLocalOnlyInputBlock(bool enable) {
  std::lock_guard<std::mutex> lk(g_mac_block_mu);
  if (enable) {
    if (g_mac_block_active.exchange(true)) return;
    if (g_mac_block_thread.joinable()) g_mac_block_thread.join();
    g_mac_block_thread = std::thread([] {
      const CGEventMask mask =
          CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) |
          CGEventMaskBit(kCGEventFlagsChanged) |
          CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventLeftMouseUp) |
          CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventRightMouseUp) |
          CGEventMaskBit(kCGEventMouseMoved) |
          CGEventMaskBit(kCGEventLeftMouseDragged) | CGEventMaskBit(kCGEventRightMouseDragged) |
          CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) |
          CGEventMaskBit(kCGEventOtherMouseDragged) | CGEventMaskBit(kCGEventScrollWheel);
      CFMachPortRef tap = CGEventTapCreate(
          kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
          mask, MacLocalOnlyBlockCallback, nullptr);
      if (!tap) {
        tap = CGEventTapCreate(
            kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
            mask, MacLocalOnlyBlockCallback, nullptr);
      }
      if (!tap) {
        LOG_WARN("macOS Bloquear PC: CGEventTapCreate failed (check Accessibility permission)");
        g_mac_block_active.store(false);
        return;
      }
      CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
      CFRunLoopRef loop = CFRunLoopGetCurrent();
      {
        std::lock_guard<std::mutex> inner_lk(g_mac_block_mu);
        g_mac_block_loop = loop;
        g_mac_block_tap = tap;
      }
      CFRunLoopAddSource(loop, src, kCFRunLoopCommonModes);
      CGEventTapEnable(tap, true);
      CFRunLoopRun();
      CGEventTapEnable(tap, false);
      CFRunLoopRemoveSource(loop, src, kCFRunLoopCommonModes);
      {
        std::lock_guard<std::mutex> inner_lk(g_mac_block_mu);
        if (g_mac_block_tap == tap) g_mac_block_tap = nullptr;
        if (g_mac_block_loop == loop) g_mac_block_loop = nullptr;
      }
      CFRelease(src);
      CFRelease(tap);
    });
  } else {
    g_mac_block_active.store(false);
    if (g_mac_block_loop) {
      CFRunLoopStop(g_mac_block_loop);
    }
    if (g_mac_block_thread.joinable()) {
      g_mac_block_thread.join();
    }
  }
}
}  // namespace crossdesk
