#include "mac_tray.h"

#if defined(__APPLE__)

#include <SDL3/SDL.h>

#import <Cocoa/Cocoa.h>
#import <CoreServices/CoreServices.h>

#include "localization.h"

#include <utility>

@interface CrossDeskMacTrayTarget : NSObject
- (instancetype)initWithOwner:(crossdesk::MacTrayImpl *)owner;
- (void)statusItemClicked:(id)sender;
- (void)showMainWindow:(id)sender;
- (void)openSettings:(id)sender;
- (void)exitApplication:(id)sender;
- (void)reopenApplication:(NSAppleEventDescriptor *)event
               withReply:(NSAppleEventDescriptor *)reply;
@end

namespace crossdesk {

namespace {
constexpr unsigned char kDockIcon[] = {
#include "crossdesk.icns.h"
};

constexpr unsigned char kStatusItemSvg[] = {
#include "status_item.svg.h"
};
}  // namespace

struct MacTrayImpl {
  explicit MacTrayImpl(::SDL_Window *window, std::string tray_tooltip,
                       int language_index_value)
      : app_window(window),
        tooltip(std::move(tray_tooltip)),
        language_index(language_index_value),
        target([[CrossDeskMacTrayTarget alloc] initWithOwner:this]) {
    EnsureStatusItem();
    InstallReopenHandler();
  }

  explicit MacTrayImpl(std::function<void()> show_window_callback,
                       std::function<void()> hide_window_callback,
                       std::function<void()> open_settings_callback,
                       std::function<void()> exit_callback,
                       std::string tray_tooltip, int language_index_value)
      : show_window(std::move(show_window_callback)),
        hide_window(std::move(hide_window_callback)),
        open_settings(std::move(open_settings_callback)),
        exit_app(std::move(exit_callback)),
        tooltip(std::move(tray_tooltip)),
        language_index(language_index_value),
        target([[CrossDeskMacTrayTarget alloc] initWithOwner:this]) {
    EnsureStatusItem();
    InstallReopenHandler();
  }

  ~MacTrayImpl() {
    [[NSAppleEventManager sharedAppleEventManager]
        removeEventHandlerForEventClass:kCoreEventClass
                            andEventID:kAEReopenApplication];
    RemoveTrayIcon();
    target = nil;
  }

  bool MinimizeToTray() {
    EnsureStatusItem();
    if (![status_item button]) return false;
    if (hide_window) {
      hide_window();
    } else if (app_window) {
      SDL_HideWindow(app_window);
    }
    SyncDockVisibility();
    return true;
  }

  void SyncDockVisibility() {
    // Cmd-H hides the application as a whole. Keep its Dock entry available
    // so it can be unhidden; only closing individual windows enters tray mode.
    if ([NSApp isHidden]) return;

    bool has_window = false;
    for (NSWindow *window in [NSApp windows]) {
      // A miniaturized NSWindow may no longer be eligible to become main,
      // but it still needs a Dock entry from which the user can restore it.
      if ([window isMiniaturized] ||
          ([window canBecomeMainWindow] && [window isVisible])) {
        has_window = true;
        break;
      }
    }
    const NSApplicationActivationPolicy policy = has_window
        ? NSApplicationActivationPolicyRegular
        : NSApplicationActivationPolicyAccessory;
    if ([NSApp activationPolicy] != policy) {
      [NSApp setActivationPolicy:policy];
    }
    if (has_window && !had_dock_window) {
      NSDockTile *tile = [NSApp dockTile];
      [tile display];
      // The Dock can replace the first drawing with the executable's file icon
      // while registering the tile. Redraw once after that transition.
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                     dispatch_get_main_queue(), ^{
        if ([NSApp activationPolicy] == NSApplicationActivationPolicyRegular) {
          [tile display];
        }
      });
    }
    had_dock_window = has_window;
  }

  void RemoveTrayIcon() {
    if (!status_item) {
      return;
    }

    [[NSStatusBar systemStatusBar] removeStatusItem:status_item];
    status_item = nil;
  }

  void ShowWindow() {
    // Restore normal application behavior before showing or focusing a window.
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (show_window) {
      show_window();
    } else if (app_window) {
      SDL_ShowWindow(app_window);
      SDL_RaiseWindow(app_window);
    }
    [NSApp activateIgnoringOtherApps:YES];
  }

  void ShowMenu() {
    EnsureStatusItem();
    if (!status_item) {
      return;
    }

    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"CrossDesk"];
    [menu setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameAqua]];

    NSString *show_main_window_title =
        NSStringFromUtf8(localization::show_main_window
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *show_main_window_item =
        [[NSMenuItem alloc] initWithTitle:show_main_window_title
                                  action:@selector(showMainWindow:)
                           keyEquivalent:@""];
    [show_main_window_item setTarget:target];
    [menu addItem:show_main_window_item];

    NSString *settings_title =
        NSStringFromUtf8(localization::settings
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *settings_item =
        [[NSMenuItem alloc] initWithTitle:settings_title
                                  action:@selector(openSettings:)
                           keyEquivalent:@""];
    [settings_item setTarget:target];
    [menu addItem:settings_item];
    [menu addItem:[NSMenuItem separatorItem]];

    NSString *exit_title =
        NSStringFromUtf8(localization::exit_program
                             [localization::detail::ClampLanguageIndex(
                                 language_index)]);
    NSMenuItem *exit_item = [[NSMenuItem alloc] initWithTitle:exit_title
                                                       action:@selector(exitApplication:)
                                                keyEquivalent:@""];
    [exit_item setTarget:target];
    [menu addItem:exit_item];

    NSStatusBarButton *button = [status_item button];
    if (!button) {
      return;
    }

    const NSRect bounds = [button bounds];
    [menu popUpMenuPositioningItem:nil
                        atLocation:NSMakePoint(NSMinX(bounds), NSMinY(bounds))
                            inView:button];
  }

  void RequestExit() {
    if (exit_app) {
      exit_app();
      return;
    }
    SDL_Event event;
    event.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&event);
  }

  void OpenSettings() {
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (open_settings) {
      open_settings();
    } else {
      ShowWindow();
      return;
    }
    [NSApp activateIgnoringOtherApps:YES];
  }

  void RequestReopen(NSAppleEventDescriptor *event) {
    if (reopen_request == MacTray::ReopenRequest::MainWindow) return;
    // Dock and Launch Services both send kAEReopenApplication. Only an icon
    // click from the Dock should switch to a remote session.
    const pid_t pid = [event attributeDescriptorForKeyword:keySenderPIDAttr].int32Value;
    NSRunningApplication *sender = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    reopen_request = [sender.bundleIdentifier isEqualToString:@"com.apple.dock"]
        ? MacTray::ReopenRequest::Dock : MacTray::ReopenRequest::MainWindow;
  }

  void InstallAppSettingsMenuItem() {
    NSMenu *main_menu = [NSApp mainMenu];
    if (!main_menu || [main_menu numberOfItems] == 0) return;
    NSMenu *app_menu = [[main_menu itemAtIndex:0] submenu];
    if (!app_menu) return;
    for (NSMenuItem *item in [app_menu itemArray]) {
      if (item.tag == 91024) return;
    }
    NSString *title = (language_index == 1) ? @"Settings…" : @"Configuración…";
    NSMenuItem *settings_item =
        [[NSMenuItem alloc] initWithTitle:title
                                   action:@selector(openSettings:)
                            keyEquivalent:@","];
    [settings_item setKeyEquivalentModifierMask:NSEventModifierFlagCommand];
    [settings_item setTarget:target];
    [settings_item setTag:91024];
    NSInteger insert_idx = [app_menu numberOfItems] > 1 ? 1 : [app_menu numberOfItems];
    [app_menu insertItem:[NSMenuItem separatorItem] atIndex:insert_idx];
    [app_menu insertItem:settings_item atIndex:insert_idx + 1];
  }

  MacTray::ReopenRequest TakeReopenRequest() {
    if (!reopen_handler_ready) {
      // AppKit may replace handlers even after its did-finish-launching
      // notification. The first GUI tick runs after finishLaunching returns.
      InstallReopenHandler();
      InstallAppSettingsMenuItem();
      reopen_handler_ready = true;
    }
    return std::exchange(reopen_request, MacTray::ReopenRequest::None);
  }

 private:
  void InstallReopenHandler() {
    // Finder/Dock normally sends a reopen Apple event instead of launching a
    // second process. Queue it for the UI tick, just like the IPC notification.
    [[NSAppleEventManager sharedAppleEventManager]
        setEventHandler:target
            andSelector:@selector(reopenApplication:withReply:)
          forEventClass:kCoreEventClass
             andEventID:kAEReopenApplication];
  }

  void EnsureStatusItem() {
    if (status_item) {
      return;
    }

    // Standalone builds need their own icon regardless of the launch directory.
    NSData *dock_data = [NSData dataWithBytes:kDockIcon length:sizeof(kDockIcon)];
    NSImage *dock_icon = [[NSImage alloc] initWithData:dock_data];
    if (dock_icon) {
      [NSApp setApplicationIconImage:dock_icon];
    }

    status_item = [[NSStatusBar systemStatusBar]
        statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton *button = [status_item button];
    if (!button) {
      return;
    }

    [button setToolTip:NSStringFromUtf8(tooltip)];

    NSImage *status_icon = dock_icon ? [dock_icon copy] : nil;
    if (!status_icon) {
      NSData *image_data = [NSData dataWithBytes:kStatusItemSvg
                                          length:sizeof(kStatusItemSvg)];
      status_icon = [[NSImage alloc] initWithData:image_data];
    }
    if (status_icon) {
      [status_icon setSize:NSMakeSize(18, 18)];
      [status_icon setTemplate:NO];
      [button setImageScaling:NSImageScaleProportionallyDown];
      [button setImage:status_icon];
      [button setImagePosition:NSImageOnly];
    } else {
      [button setTitle:@"TB"];
    }

    [button setTarget:target];
    [button setAction:@selector(statusItemClicked:)];
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
  }

  NSString *NSStringFromUtf8(const std::string &text) {
    return [NSString stringWithUTF8String:text.c_str()];
  }

  ::SDL_Window *app_window = nullptr;
  std::function<void()> show_window;
  std::function<void()> hide_window;
  std::function<void()> open_settings;
  std::function<void()> exit_app;
  std::string tooltip;
  int language_index = localization::kSpanishLanguage;
  NSStatusItem *status_item = nil;
  CrossDeskMacTrayTarget *target = nil;
  bool had_dock_window = false;
  MacTray::ReopenRequest reopen_request = MacTray::ReopenRequest::None;
  bool reopen_handler_ready = false;
};

MacTray::MacTray(::SDL_Window *app_window, const std::string &tooltip,
                 int language_index)
    : impl_(
          std::make_unique<MacTrayImpl>(app_window, tooltip, language_index)) {}

MacTray::MacTray(std::function<void()> show_window,
                 std::function<void()> hide_window,
                 std::function<void()> open_settings,
                 std::function<void()> exit_app, const std::string &tooltip,
                 int language_index)
    : impl_(std::make_unique<MacTrayImpl>(
          std::move(show_window), std::move(hide_window),
          std::move(open_settings), std::move(exit_app), tooltip,
          language_index)) {}

MacTray::~MacTray() = default;

void MacActivateWindow(void *appkit_view) {
  // IPC/Finder/AccessRequest activation bypasses the tray's ShowWindow(),
  // including when MinimizeToTray() previously removed the app from the Dock.
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  __weak NSView *weak_view = (__bridge NSView *)appkit_view;
  auto activate = ^{
    NSView *view = weak_view;
    NSWindow *window = view ? [view window] : nil;
    if (!window) {
      for (NSWindow *w in [NSApp windows]) {
        if ([w canBecomeMainWindow]) {
          window = w;
          break;
        }
      }
    }
    if (!window) return;
    [window setIgnoresMouseEvents:NO];
    [window setCollectionBehavior:
        ([window collectionBehavior] | NSWindowCollectionBehaviorMoveToActiveSpace)];
    if ([window isMiniaturized]) [window deminiaturize:nil];
    [NSApp unhide:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
    if ([window contentView]) {
      [window makeFirstResponder:[window contentView]];
    }
  };
  activate();
  // Re-activate once after NSApplicationActivationPolicyRegular settles so
  // WindowServer always hands key/mouse focus back to the restored window.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(80 * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), activate);
}

void ApplyMacCustomAppIcon(const std::string& png_path) {
  if (png_path.empty()) return;
  std::string path_copy = png_path;
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      NSString* nsPath = [NSString stringWithUTF8String:path_copy.c_str()];
      if (!nsPath) return;
      NSImage* img = [[NSImage alloc] initWithContentsOfFile:nsPath];
      if (!img || !img.isValid) return;
      [NSApp setApplicationIconImage:img];
      NSString* bundlePath = [[NSBundle mainBundle] bundlePath];
      if (bundlePath && [bundlePath hasSuffix:@".app"]) {
        [[NSWorkspace sharedWorkspace] setIcon:img forFile:bundlePath options:0];
      }
    }
  });
}

bool MacTray::MinimizeToTray() { return impl_->MinimizeToTray(); }

void MacTray::SyncDockVisibility() { impl_->SyncDockVisibility(); }

void MacTray::RemoveTrayIcon() { impl_->RemoveTrayIcon(); }

MacTray::ReopenRequest MacTray::TakeReopenRequest() { return impl_->TakeReopenRequest(); }

}  // namespace crossdesk

@implementation CrossDeskMacTrayTarget {
  crossdesk::MacTrayImpl *owner_;
}

- (instancetype)initWithOwner:(crossdesk::MacTrayImpl *)owner {
  self = [super init];
  if (self) {
    owner_ = owner;
  }
  return self;
}

- (void)statusItemClicked:(id)sender {
  (void)sender;
  if (!owner_) {
    return;
  }
  owner_->ShowMenu();
}

- (void)reopenApplication:(NSAppleEventDescriptor *)event
               withReply:(NSAppleEventDescriptor *)reply {
  (void)reply;
  if (owner_) owner_->RequestReopen(event);
}

- (void)exitApplication:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->RequestExit();
  }
}

- (void)showMainWindow:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->ShowWindow();
  }
}

- (void)openSettings:(id)sender {
  (void)sender;
  if (owner_) {
    owner_->OpenSettings();
  }
}

@end

@interface TorobyteToastPanel : NSPanel
@end
@implementation TorobyteToastPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
- (void)mouseDown:(NSEvent *)event {
  (void)event;
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
    ctx.duration = 0.18;
    self.animator.alphaValue = 0.0;
  } completionHandler:^{
    [self orderOut:nil];
    [self close];
  }];
}
@end

namespace crossdesk {
void ShowMacBrandedNotification(const std::string &title,
                                const std::string &device_name,
                                bool is_online) {
  NSString *nsTitle = [NSString stringWithUTF8String:title.c_str()] ?: @"Torobyte Remoto";
  NSString *nsDev = [NSString stringWithUTF8String:device_name.c_str()] ?: @"Equipo";
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      NSScreen *screen = [NSScreen mainScreen] ?: [[NSScreen screens] firstObject];
      if (!screen) return;
      const NSRect vf = screen.visibleFrame;
      const CGFloat w = 340.0;
      const CGFloat h = 76.0;
      const CGFloat margin = 16.0;
      static int toastSlot = 0;
      const int slot = toastSlot++ % 4;
      const CGFloat x = NSMaxX(vf) - w - margin;
      const CGFloat y = NSMaxY(vf) - h - margin - slot * (h + 10.0);

      TorobyteToastPanel *panel = [[TorobyteToastPanel alloc]
          initWithContentRect:NSMakeRect(x, y, w, h)
                    styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                      backing:NSBackingStoreBuffered
                        defer:NO];
      panel.releasedWhenClosed = NO;
      panel.opaque = NO;
      panel.backgroundColor = [NSColor clearColor];
      panel.hasShadow = YES;
      panel.level = NSFloatingWindowLevel;
      panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                 NSWindowCollectionBehaviorFullScreenAuxiliary |
                                 NSWindowCollectionBehaviorTransient;

      NSVisualEffectView *bg = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
      bg.material = NSVisualEffectMaterialHUDWindow;
      bg.blendingMode = NSVisualEffectBlendingModeBehindWindow;
      bg.state = NSVisualEffectStateActive;
      bg.wantsLayer = YES;
      bg.layer.cornerRadius = 14.0;
      bg.layer.masksToBounds = YES;
      NSColor *accent = is_online
          ? [NSColor colorWithSRGBRed:0.063 green:0.725 blue:0.506 alpha:1.0]
          : [NSColor colorWithSRGBRed:0.937 green:0.267 blue:0.267 alpha:1.0];
      bg.layer.borderWidth = 1.0;
      bg.layer.borderColor = [accent colorWithAlphaComponent:0.55].CGColor;

      // Left colored accent stripe
      NSView *stripe = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 5, h)];
      stripe.wantsLayer = YES;
      stripe.layer.backgroundColor = accent.CGColor;
      [bg addSubview:stripe];

      // Branded Torobyte Remoto App Icon
      NSImage *appIcon = [NSApp applicationIconImage];
      NSImageView *iconView = [[NSImageView alloc] initWithFrame:NSMakeRect(15, (h - 42) / 2.0, 42, 42)];
      iconView.imageScaling = NSImageScaleProportionallyUpOrDown;
      if (appIcon) iconView.image = appIcon;
      iconView.wantsLayer = YES;
      iconView.layer.cornerRadius = 9.0;
      iconView.layer.masksToBounds = YES;
      [bg addSubview:iconView];

      // Status dot on icon corner
      NSView *dot = [[NSView alloc] initWithFrame:NSMakeRect(47, (h - 42) / 2.0, 12, 12)];
      dot.wantsLayer = YES;
      dot.layer.cornerRadius = 6.0;
      dot.layer.backgroundColor = accent.CGColor;
      dot.layer.borderWidth = 2.0;
      dot.layer.borderColor = [NSColor colorWithWhite:0.1 alpha:0.9].CGColor;
      [bg addSubview:dot];

      // Header row: App Title + Status Pill
      NSTextField *titleLbl = [NSTextField labelWithString:nsTitle];
      titleLbl.frame = NSMakeRect(68, h - 29, 155, 18);
      titleLbl.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightBold];
      titleLbl.textColor = [NSColor whiteColor];
      [bg addSubview:titleLbl];

      NSString *pillStr = is_online ? @"EN LÍNEA" : @"DESCONECTADO";
      NSTextField *pillLbl = [NSTextField labelWithString:pillStr];
      pillLbl.alignment = NSTextAlignmentCenter;
      pillLbl.frame = NSMakeRect(w - 108, h - 28, 96, 17);
      pillLbl.font = [NSFont systemFontOfSize:9.5 weight:NSFontWeightHeavy];
      pillLbl.textColor = accent;
      pillLbl.wantsLayer = YES;
      pillLbl.layer.cornerRadius = 8.5;
      pillLbl.layer.backgroundColor = [accent colorWithAlphaComponent:0.18].CGColor;
      [bg addSubview:pillLbl];

      // Device name line
      NSString *subText = is_online
          ? [NSString stringWithFormat:@"%@ se conectó al servidor", nsDev]
          : [NSString stringWithFormat:@"%@ se desconectó", nsDev];
      NSTextField *subLbl = [NSTextField labelWithString:subText];
      subLbl.frame = NSMakeRect(68, 16, w - 82, 22);
      subLbl.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
      subLbl.textColor = [NSColor colorWithWhite:0.92 alpha:0.92];
      subLbl.lineBreakMode = NSLineBreakByTruncatingTail;
      [bg addSubview:subLbl];

      panel.contentView = bg;
      panel.alphaValue = 0.0;
      [panel orderFrontRegardless];

      NSSound *snd = [NSSound soundNamed:(is_online ? @"Glass" : @"Pop")];
      [snd play];

      [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.22;
        panel.animator.alphaValue = 1.0;
      } completionHandler:nil];

      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(4.5 * NSEC_PER_SEC)),
                     dispatch_get_main_queue(), ^{
        if (!panel.isVisible) return;
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
          ctx.duration = 0.30;
          panel.animator.alphaValue = 0.0;
        } completionHandler:^{
          [panel orderOut:nil];
          [panel close];
        }];
      });
    }
  });
}
}  // namespace crossdesk

#endif  // __APPLE__
