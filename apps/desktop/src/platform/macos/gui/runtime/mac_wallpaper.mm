#import <AppKit/AppKit.h>

#include <string>

namespace crossdesk {

std::string MacGetDesktopWallpaperPath() {
  __block std::string result;
  void (^work)(void) = ^{
    NSScreen* screen = [NSScreen mainScreen];
    if (!screen && [NSScreen screens].count > 0) {
      screen = [NSScreen screens].firstObject;
    }
    if (!screen) return;
    NSURL* url = [[NSWorkspace sharedWorkspace] desktopImageURLForScreen:screen];
    if (url && url.isFileURL && url.path) {
      result = std::string(url.path.UTF8String);
    }
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_sync(dispatch_get_main_queue(), work);
  }
  return result;
}

bool MacSetDesktopWallpaperPath(const std::string& file_path) {
  if (file_path.empty()) return false;
  __block bool ok = false;
  NSString* nsPath = [NSString stringWithUTF8String:file_path.c_str()];
  NSURL* url = [NSURL fileURLWithPath:nsPath];
  if (!url) return false;
  void (^work)(void) = ^{
    NSWorkspace* ws = [NSWorkspace sharedWorkspace];
    NSDictionary* opts = @{
      NSWorkspaceDesktopImageScalingKey : @(NSImageScaleProportionallyUpOrDown),
      NSWorkspaceDesktopImageAllowClippingKey : @(YES),
    };
    for (NSScreen* screen in [NSScreen screens]) {
      NSError* err = nil;
      if ([ws setDesktopImageURL:url forScreen:screen options:opts error:&err]) {
        ok = true;
      }
    }
  };
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_sync(dispatch_get_main_queue(), work);
  }
  return ok;
}

}  // namespace crossdesk
