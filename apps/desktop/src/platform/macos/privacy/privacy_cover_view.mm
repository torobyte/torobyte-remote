/* Copyright (c) 2026 by DI JUNKUN, All Rights Reserved. */

#include "privacy_cover_view.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {
NSImage* LoadPrivacyLogo() {
  for (NSString* name in @[@"torobyte", @"Torobyte", @"AppIcon", @"crossdesk", @"crossedesk"]) {
    NSString* path = [NSBundle.mainBundle pathForResource:name ofType:@"icns"];
    if (path) {
      NSImage* image = [[NSImage alloc] initWithContentsOfFile:path];
      if (image.valid) return image;
    }
  }
  if (NSApp && NSApp.applicationIconImage && NSApp.applicationIconImage.valid) {
    return NSApp.applicationIconImage;
  }
  NSString* resource = @"apps/desktop/resources/macos/crossdesk.icns";
  NSString* directory = NSBundle.mainBundle.executablePath.stringByDeletingLastPathComponent;
  NSMutableArray<NSString*>* paths = [NSMutableArray arrayWithObject:
      [NSFileManager.defaultManager.currentDirectoryPath stringByAppendingPathComponent:resource]];
  for (int depth = 0; directory.length && depth <= 4; ++depth) {
    [paths addObject:[directory stringByAppendingPathComponent:resource]];
    directory = directory.stringByDeletingLastPathComponent;
  }
  for (NSString* path in paths) {
    NSImage* image = [[NSImage alloc] initWithContentsOfFile:path.stringByStandardizingPath];
    if (image.valid) return image;
  }
  return nil;
}

NSAttributedString* Text(NSString* value, CGFloat size, NSFontWeight weight, NSColor* color,
                         NSTextAlignment alignment = NSTextAlignmentLeft) {
  NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
  paragraph.lineBreakMode = NSLineBreakByWordWrapping;
  paragraph.alignment = alignment;
  return [[NSAttributedString alloc] initWithString:value attributes:@{
      NSFontAttributeName: [NSFont systemFontOfSize:size weight:weight],
      NSForegroundColorAttributeName: color,
      NSParagraphStyleAttributeName: paragraph}];
}
constexpr NSStringDrawingOptions kTextOptions =
    NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingUsesFontLeading;

CGFloat TextHeight(NSAttributedString* text, CGFloat width) {
  return std::ceil([text boundingRectWithSize:NSMakeSize(width, CGFLOAT_MAX)
                                    options:kTextOptions].size.height);
}

void DrawUnlockInstructions(NSString* value, NSSize size, CGFloat scale,
                            CGFloat brand_top) {
  NSColor* foreground = [NSColor colorWithSRGBRed:229.0 / 255 green:233.0 / 255
                                           blue:240.0 / 255 alpha:1];
  NSColor* muted = [NSColor colorWithSRGBRed:166.0 / 255 green:174.0 / 255
                                      blue:186.0 / 255 alpha:1];
  NSAttributedString* hint = Text(value, 17 * scale, NSFontWeightRegular, muted,
                                   NSTextAlignmentCenter);
  NSAttributedString* plus = Text(@"+", 16 * scale, NSFontWeightRegular, muted);
  const CGFloat text_width = 420 * scale;
  const CGFloat hint_height = TextHeight(hint, text_width);
  const CGFloat key_height = 44 * scale, key_gap = 28 * scale;
  const CGFloat line_gap = 16 * scale;
  NSArray<NSString*>* keys = @[@"Control", @"Option", @"Shift", @"Esc"];
  NSMutableArray<NSAttributedString*>* labels = [NSMutableArray array];
  std::array<CGFloat, 4> widths{};
  CGFloat row_width = key_gap * (keys.count - 1);
  for (NSUInteger i = 0; i < keys.count; ++i) {
    NSAttributedString* label = Text(keys[i], 16 * scale, NSFontWeightSemibold, foreground);
    [labels addObject:label];
    widths[i] = std::max(48 * scale, std::ceil(label.size.width) + 28 * scale);
    row_width += widths[i];
  }
  const CGFloat content_height = hint_height + line_gap + key_height;
  // Center the instructions independently of the footer, leaving room on short displays.
  const CGFloat top = std::max(32 * scale, std::min((size.height - content_height) / 2,
      brand_top - 32 * scale - content_height));
  [hint drawWithRect:NSMakeRect((size.width - text_width) / 2, top, text_width, hint_height)
             options:kTextOptions];
  const CGFloat key_top = top + hint_height + line_gap;
  CGFloat left = (size.width - row_width) / 2;
  for (NSUInteger i = 0; i < keys.count; ++i) {
    NSRect bounds = NSMakeRect(left, key_top, widths[i], key_height);
    NSBezierPath* key = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, scale / 2, scale / 2)
                                                     xRadius:8 * scale yRadius:8 * scale];
    [[NSColor colorWithSRGBRed:16.0 / 255 green:19.0 / 255 blue:24.0 / 255 alpha:1] setFill];
    [key fill];
    [[NSColor colorWithSRGBRed:52.0 / 255 green:58.0 / 255 blue:68.0 / 255 alpha:1] setStroke];
    key.lineWidth = scale;
    [key stroke];
    NSAttributedString* label = labels[i];
    [label drawAtPoint:NSMakePoint(left + (widths[i] - label.size.width) / 2,
                                  key_top + (key_height - label.size.height) / 2)];
    left += widths[i];
    if (i + 1 < keys.count) {
      [plus drawAtPoint:NSMakePoint(left + (key_gap - plus.size.width) / 2,
                                   key_top + (key_height - plus.size.height) / 2)];
      left += key_gap;
    }
  }
}

}

@interface CrossDeskPrivacyCoverView : NSView
@property(nonatomic, strong) NSImage* logo;
@property(nonatomic, strong) NSImage* customBackground;
@property(nonatomic, copy) NSString* customBackgroundPath;
@property(nonatomic, strong) NSDate* customBackgroundMtime;
@property(nonatomic, copy) NSString* customText;
@property(nonatomic, copy) NSString* unlockHint;
@property(nonatomic) BOOL allowLocalUnlock;
@property(nonatomic) BOOL blackScreen;
@property(nonatomic) BOOL showText;
@property(nonatomic) BOOL showImage;
@property(nonatomic) BOOL showTimer;
@property(nonatomic, strong) NSDate* connectedSince;
@property(nonatomic, strong) NSTimer* clockTimer;
@end

@implementation CrossDeskPrivacyCoverView
- (instancetype)initWithFrame:(NSRect)frameRect {
  self = [super initWithFrame:frameRect];
  if (self) {
    _showText = YES;
    _showImage = YES;
    _showTimer = YES;
    _connectedSince = [NSDate date];
    __weak CrossDeskPrivacyCoverView* weakSelf = self;
    _clockTimer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                  repeats:YES
                                                    block:^(NSTimer* _Nonnull timer) {
      CrossDeskPrivacyCoverView* strongSelf = weakSelf;
      if (!strongSelf) {
        [timer invalidate];
        return;
      }
      if (strongSelf.showTimer && !strongSelf.blackScreen) {
        const CGFloat w = NSWidth(strongSelf.bounds);
        NSRect timerRect = NSMakeRect(std::max<CGFloat>(0, w - 420), 0, 420, 110);
        [strongSelf setNeedsDisplayInRect:timerRect];
      }
    }];
  }
  return self;
}
- (void)dealloc {
  [_clockTimer invalidate];
  _clockTimer = nil;
}
- (BOOL)isOpaque { return YES; }
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirtyRect {
  [NSColor.blackColor setFill];
  NSRectFill(self.bounds);
  if (self.blackScreen) return;
  const CGFloat width = NSWidth(self.bounds), height = NSHeight(self.bounds);
  if (width <= 0 || height <= 0) return;
  // Draw custom background image (aspect-fill) if enabled and configured.
  if (self.showImage && self.customBackground && self.customBackground.valid &&
      self.customBackground.size.width > 0 && self.customBackground.size.height > 0) {
    const CGFloat iw = self.customBackground.size.width;
    const CGFloat ih = self.customBackground.size.height;
    const CGFloat scale_bg = std::max(width / iw, height / ih);
    const CGFloat dw = iw * scale_bg;
    const CGFloat dh = ih * scale_bg;
    NSRect dst = NSMakeRect((width - dw) / 2.0, (height - dh) / 2.0, dw, dh);
    [self.customBackground drawInRect:dst fromRect:NSZeroRect
                            operation:NSCompositingOperationSourceOver
                             fraction:1.0 respectFlipped:YES
                                hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
    if (self.showText || self.showTimer || self.allowLocalUnlock) {
      [[NSColor colorWithSRGBRed:0 green:0 blue:0 alpha:0.38] setFill];
      NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
    }
  }
  const CGFloat scale = std::min({CGFloat(1), width / 960, height / 280});
  const CGFloat margin = 32 * scale, brand_gap = 12 * scale;
  const CGFloat brand_bottom = height - margin;
  CGFloat footer_height = 0;

  if (self.showText) {
    NSString* headline = (self.customText.length > 0)
                             ? self.customText
                             : @"Soporte técnico en curso — Torobyte";
    NSAttributedString* brand = Text(headline, 28 * scale,
                                     NSFontWeightSemibold, NSColor.whiteColor);
    NSAttributedString* subtitle = Text(@"Sesión remota protegida · Pantalla oculta por privacidad",
                                        15 * scale, NSFontWeightRegular,
                                        [NSColor colorWithSRGBRed:148.0 / 255 green:163.0 / 255
                                                             blue:184.0 / 255 alpha:1]);
    const CGFloat logo_size = self.logo ? (64 * scale) : 0;
    const CGFloat brand_text_width = std::ceil(std::max(brand.size.width, subtitle.size.width));
    const CGFloat brand_text_height = std::ceil(brand.size.height);
    const CGFloat sub_height = std::ceil(subtitle.size.height);
    const CGFloat logo_top = brand_bottom - std::max(logo_size, brand_text_height + sub_height + 12 * scale);
    if (self.logo) {
      [self.logo drawInRect:NSMakeRect(margin, logo_top, logo_size, logo_size)
                  fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                  fraction:1 respectFlipped:YES hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
    }
    const CGFloat text_left = margin + (self.logo ? (logo_size + brand_gap) : 0);
    [brand drawWithRect:NSMakeRect(text_left, logo_top + 4 * scale,
                                  brand_text_width, brand_text_height)
               options:kTextOptions];
    [subtitle drawWithRect:NSMakeRect(text_left, logo_top + brand_text_height + 8 * scale,
                                      brand_text_width, sub_height)
                   options:kTextOptions];
    footer_height = std::max(logo_size, brand_text_height + sub_height + 12 * scale);
  }

  // Optional live elapsed session timer (top-right pill).
  if (self.showTimer && self.connectedSince) {
    const NSTimeInterval elapsed = std::max(0.0, [[NSDate date] timeIntervalSinceDate:self.connectedSince]);
    const int total_sec = static_cast<int>(elapsed);
    const int hrs = total_sec / 3600;
    const int mins = (total_sec % 3600) / 60;
    const int secs = total_sec % 60;
    NSString* timerStr = [NSString stringWithFormat:@"Tiempo conectado: %02d:%02d:%02d", hrs, mins, secs];
    NSAttributedString* timerAttr = Text(timerStr, 18 * scale, NSFontWeightSemibold, NSColor.whiteColor);
    const CGFloat pad_x = 18 * scale, pad_y = 10 * scale;
    const CGFloat tw = std::ceil(timerAttr.size.width) + pad_x * 2;
    const CGFloat th = std::ceil(timerAttr.size.height) + pad_y * 2;
    NSRect pill = NSMakeRect(width - margin - tw, margin, tw, th);
    NSBezierPath* pillPath = [NSBezierPath bezierPathWithRoundedRect:pill xRadius:10 * scale yRadius:10 * scale];
    [[NSColor colorWithSRGBRed:15.0 / 255 green:23.0 / 255 blue:42.0 / 255 alpha:0.82] setFill];
    [pillPath fill];
    [[NSColor colorWithSRGBRed:56.0 / 255 green:189.0 / 255 blue:248.0 / 255 alpha:0.65] setStroke];
    pillPath.lineWidth = 1.5 * scale;
    [pillPath stroke];
    [timerAttr drawAtPoint:NSMakePoint(pill.origin.x + pad_x, pill.origin.y + pad_y)];
  }

  if (!self.allowLocalUnlock) return;
  DrawUnlockInstructions(self.unlockHint, self.bounds.size, scale,
                         brand_bottom - footer_height);
}
@end

namespace crossdesk {
bool UpdateMacPrivacyCoverView(NSView* view, NSString* hint, bool allow_local_unlock,
                               bool black_screen, NSString* custom_text,
                               NSString* custom_image_path,
                               bool show_text, bool show_image, bool show_timer) {
  auto* cover = static_cast<CrossDeskPrivacyCoverView*>(view);
  if (!black_screen && !cover.logo) {
    cover.logo = LoadPrivacyLogo();
  }
  cover.unlockHint = hint ?: @"To turn off the privacy screen, press";
  cover.allowLocalUnlock = allow_local_unlock;
  cover.blackScreen = black_screen;
  cover.showText = show_text;
  cover.showImage = show_image;
  cover.showTimer = show_timer;
  cover.customText = custom_text ?: @"";
  NSString* img_path = custom_image_path ?: @"";
  NSDate* file_mtime = nil;
  if (img_path.length > 0) {
    NSDictionary* attrs = [NSFileManager.defaultManager attributesOfItemAtPath:img_path error:nil];
    file_mtime = attrs[NSFileModificationDate];
  }
  const BOOL path_changed = ![img_path isEqualToString:(cover.customBackgroundPath ?: @"")];
  const BOOL mtime_changed = (file_mtime && (!cover.customBackgroundMtime || ![file_mtime isEqualToDate:cover.customBackgroundMtime]));
  if (path_changed || mtime_changed) {
    cover.customBackgroundPath = img_path;
    cover.customBackgroundMtime = file_mtime;
    if (img_path.length > 0 && [NSFileManager.defaultManager fileExistsAtPath:img_path]) {
      NSImage* img = [[NSImage alloc] initWithContentsOfFile:img_path];
      cover.customBackground = (img && img.valid) ? img : nil;
    } else {
      cover.customBackground = nil;
    }
  }
  cover.needsDisplay = YES;
  [cover displayIfNeeded];
  return true;
}
NSView* CreateMacPrivacyCoverView(NSRect frame, NSString* unlock_hint, bool allow_local_unlock,
                                  bool black_screen, NSString* custom_text,
                                  NSString* custom_image_path,
                                  bool show_text, bool show_image, bool show_timer) {
  auto* view = [[CrossDeskPrivacyCoverView alloc] initWithFrame:frame];
  UpdateMacPrivacyCoverView(view, unlock_hint, allow_local_unlock, black_screen,
                            custom_text, custom_image_path,
                            show_text, show_image, show_timer);
  view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  return view;
}
}
