/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-13
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "privacy_cover_view.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr NSStringDrawingOptions kTextOptions =
    NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingUsesFontLeading;

NSAttributedString* MakeAttrText(NSString* text, CGFloat size, NSFontWeight weight,
                                 NSColor* color, NSTextAlignment align = NSTextAlignmentCenter,
                                 bool monospaced_digits = false) {
  auto* style = [[NSMutableParagraphStyle alloc] init];
  style.alignment = align;
  style.lineBreakMode = NSLineBreakByWordWrapping;
  NSFont* font = monospaced_digits
      ? [NSFont monospacedDigitSystemFontOfSize:size weight:weight]
      : [NSFont systemFontOfSize:size weight:weight];
  return [[NSAttributedString alloc] initWithString:(text ?: @"") attributes:@{
    NSFontAttributeName: font,
    NSForegroundColorAttributeName: color,
    NSParagraphStyleAttributeName: style,
  }];
}

void DrawShieldLockBadge(NSPoint center, CGFloat s, NSColor* fillTop, NSColor* fillBottom,
                         NSColor* glowColor, NSColor* strokeColor) {
  const CGFloat w = 68 * s;
  const CGFloat h = 78 * s;
  const CGFloat cx = center.x;
  const CGFloat top = center.y - h * 0.5;

  NSBezierPath* shield = [NSBezierPath bezierPath];
  [shield moveToPoint:NSMakePoint(cx, top)];
  [shield lineToPoint:NSMakePoint(cx + w * 0.46, top + h * 0.16)];
  [shield curveToPoint:NSMakePoint(cx + w * 0.48, top + h * 0.56)
         controlPoint1:NSMakePoint(cx + w * 0.50, top + h * 0.30)
         controlPoint2:NSMakePoint(cx + w * 0.50, top + h * 0.45)];
  [shield curveToPoint:NSMakePoint(cx, top + h)
         controlPoint1:NSMakePoint(cx + w * 0.42, top + h * 0.78)
         controlPoint2:NSMakePoint(cx + w * 0.18, top + h * 0.92)];
  [shield curveToPoint:NSMakePoint(cx - w * 0.48, top + h * 0.56)
         controlPoint1:NSMakePoint(cx - w * 0.18, top + h * 0.92)
         controlPoint2:NSMakePoint(cx - w * 0.42, top + h * 0.78)];
  [shield curveToPoint:NSMakePoint(cx - w * 0.46, top + h * 0.16)
         controlPoint1:NSMakePoint(cx - w * 0.50, top + h * 0.45)
         controlPoint2:NSMakePoint(cx - w * 0.50, top + h * 0.30)];
  [shield closePath];

  [NSGraphicsContext saveGraphicsState];
  NSShadow* glow = [[NSShadow alloc] init];
  glow.shadowColor = glowColor;
  glow.shadowBlurRadius = 22 * s;
  glow.shadowOffset = NSZeroSize;
  [glow set];
  [fillTop setFill];
  [shield fill];
  [NSGraphicsContext restoreGraphicsState];

  [NSGraphicsContext saveGraphicsState];
  [shield addClip];
  NSGradient* grad = [[NSGradient alloc] initWithStartingColor:fillTop endingColor:fillBottom];
  [grad drawInRect:NSMakeRect(cx - w * 0.55, top, w * 1.1, h) angle:90.0];
  [NSGraphicsContext restoreGraphicsState];

  [strokeColor setStroke];
  shield.lineWidth = 2.0 * s;
  [shield stroke];

  // Crisp white padlock inside shield
  const CGFloat bw = 24 * s, bh = 18 * s;
  const CGFloat bx = cx - bw * 0.5;
  const CGFloat by = top + h * 0.44;
  NSBezierPath* shackle = [NSBezierPath bezierPath];
  [shackle appendBezierPathWithArcWithCenter:NSMakePoint(cx, by + 1 * s)
                                      radius:7.5 * s
                                  startAngle:180 endAngle:360 clockwise:NO];
  shackle.lineWidth = 3.2 * s;
  [NSColor.whiteColor setStroke];
  [shackle stroke];

  NSBezierPath* body = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(bx, by, bw, bh)
                                                       xRadius:4.0 * s yRadius:4.0 * s];
  [NSColor.whiteColor setFill];
  [body fill];

  // Keyhole cutout
  [fillBottom setFill];
  NSBezierPath* hole = [NSBezierPath bezierPathWithOvalInRect:
      NSMakeRect(cx - 2.6 * s, by + 4.5 * s, 5.2 * s, 5.2 * s)];
  [hole fill];
  NSBezierPath* slot = [NSBezierPath bezierPathWithRoundedRect:
      NSMakeRect(cx - 1.4 * s, by + 8.5 * s, 2.8 * s, 5.5 * s) xRadius:1.0 * s yRadius:1.0 * s];
  [slot fill];
}

void DrawClockIcon(NSPoint center, CGFloat r, NSColor* color, CGFloat lineW) {
  NSBezierPath* circle = [NSBezierPath bezierPathWithOvalInRect:
      NSMakeRect(center.x - r, center.y - r, r * 2, r * 2)];
  circle.lineWidth = lineW;
  [color setStroke];
  [circle stroke];
  NSBezierPath* hands = [NSBezierPath bezierPath];
  [hands moveToPoint:NSMakePoint(center.x, center.y - r * 0.52)];
  [hands lineToPoint:center];
  [hands lineToPoint:NSMakePoint(center.x + r * 0.38, center.y + r * 0.22)];
  hands.lineWidth = lineW;
  hands.lineCapStyle = NSLineCapStyleRound;
  [hands stroke];
}

void DrawSmallPadlock(NSPoint center, CGFloat s, NSColor* color) {
  const CGFloat bw = 13 * s, bh = 10 * s;
  const CGFloat bx = center.x - bw * 0.5;
  const CGFloat by = center.y - bh * 0.25;
  NSBezierPath* shackle = [NSBezierPath bezierPath];
  [shackle appendBezierPathWithArcWithCenter:NSMakePoint(center.x, by)
                                      radius:4.0 * s startAngle:180 endAngle:360 clockwise:NO];
  shackle.lineWidth = 1.9 * s;
  [color setStroke];
  [shackle stroke];
  NSBezierPath* body = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(bx, by, bw, bh)
                                                       xRadius:2.2 * s yRadius:2.2 * s];
  [color setFill];
  [body fill];
}

void DrawShortcutCard(NSRect cardRect, CGFloat s, NSString* hint,
                      NSColor* bgColor, NSColor* borderColor, NSColor* keyBg, NSColor* keyBorder) {
  NSBezierPath* card = [NSBezierPath bezierPathWithRoundedRect:cardRect
                                                       xRadius:14 * s yRadius:14 * s];
  [bgColor setFill];
  [card fill];
  [borderColor setStroke];
  card.lineWidth = 1.3 * s;
  [card stroke];

  NSString* caption = (hint.length > 0) ? hint : @"Para desactivar la pantalla de privacidad, presione";
  NSAttributedString* hintAttr = MakeAttrText(
      caption, 14 * s, NSFontWeightMedium,
      [NSColor colorWithSRGBRed:226.0/255 green:232.0/255 blue:240.0/255 alpha:0.95]);
  const CGFloat hintH = std::ceil(hintAttr.size.height);
  [hintAttr drawWithRect:NSMakeRect(cardRect.origin.x + 14 * s, cardRect.origin.y + 14 * s,
                                    cardRect.size.width - 28 * s, hintH + 4 * s)
                 options:kTextOptions];

  NSArray<NSString*>* keys = @[@"Control", @"Option", @"Shift", @"Esc"];
  NSAttributedString* plusAttr = MakeAttrText(
      @"+", 15 * s, NSFontWeightSemibold,
      [NSColor colorWithSRGBRed:186.0/255 green:230.0/255 blue:253.0/255 alpha:0.9]);
  const CGFloat keyH = 38 * s;
  const CGFloat gap = 24 * s;
  NSMutableArray<NSAttributedString*>* labels = [NSMutableArray array];
  std::array<CGFloat, 4> widths{};
  CGFloat totalW = gap * 3;
  for (NSUInteger i = 0; i < keys.count; ++i) {
    NSAttributedString* lbl = MakeAttrText(keys[i], 14 * s, NSFontWeightBold, NSColor.whiteColor);
    [labels addObject:lbl];
    widths[i] = std::max(58 * s, std::ceil(lbl.size.width) + 28 * s);
    totalW += widths[i];
  }
  CGFloat left = cardRect.origin.x + (cardRect.size.width - totalW) * 0.5;
  const CGFloat keyY = cardRect.origin.y + 14 * s + hintH + 14 * s;
  for (NSUInteger i = 0; i < keys.count; ++i) {
    NSRect kb = NSMakeRect(left, keyY, widths[i], keyH);
    NSBezierPath* kp = [NSBezierPath bezierPathWithRoundedRect:kb xRadius:8 * s yRadius:8 * s];
    [keyBg setFill];
    [kp fill];
    [keyBorder setStroke];
    kp.lineWidth = 1.4 * s;
    [kp stroke];
    NSAttributedString* lbl = labels[i];
    [lbl drawAtPoint:NSMakePoint(left + (widths[i] - lbl.size.width) * 0.5,
                                 keyY + (keyH - lbl.size.height) * 0.5)];
    left += widths[i];
    if (i + 1 < keys.count) {
      [plusAttr drawAtPoint:NSMakePoint(left + (gap - plusAttr.size.width) * 0.5,
                                        keyY + (keyH - plusAttr.size.height) * 0.5)];
      left += gap;
    }
  }
}

void DrawBottomSecurePill(NSRect pillRect, CGFloat s, NSString* label,
                          NSColor* bgColor, NSColor* borderColor, NSColor* iconColor) {
  NSBezierPath* pill = [NSBezierPath bezierPathWithRoundedRect:pillRect
                                                       xRadius:pillRect.size.height * 0.5
                                                       yRadius:pillRect.size.height * 0.5];
  [bgColor setFill];
  [pill fill];
  [borderColor setStroke];
  pill.lineWidth = 1.6 * s;
  [pill stroke];

  const CGFloat cy = pillRect.origin.y + pillRect.size.height * 0.5;
  DrawSmallPadlock(NSMakePoint(pillRect.origin.x + 26 * s, cy), s, iconColor);

  // Subtle vertical separator
  [[NSColor colorWithSRGBRed:1 green:1 blue:1 alpha:0.22] setFill];
  NSRectFillUsingOperation(
      NSMakeRect(pillRect.origin.x + 44 * s, pillRect.origin.y + 10 * s, 1 * s, pillRect.size.height - 20 * s),
      NSCompositingOperationSourceOver);

  NSAttributedString* txt = MakeAttrText(label, 14 * s, NSFontWeightSemibold,
                                         NSColor.whiteColor, NSTextAlignmentLeft);
  [txt drawAtPoint:NSMakePoint(pillRect.origin.x + 56 * s, cy - txt.size.height * 0.5)];
}
}  // namespace

@interface CrossDeskPrivacyCoverView : NSView
@property(nonatomic, strong) NSImage* customBackground;
@property(nonatomic, copy) NSString* customBackgroundPath;
@property(nonatomic, strong) NSDate* customBackgroundMtime;
@property(nonatomic, copy) NSString* customText;
@property(nonatomic, copy) NSString* unlockHint;
@property(nonatomic, copy) NSString* technicianName;
@property(nonatomic) BOOL allowLocalUnlock;
@property(nonatomic) BOOL blackScreen;
@property(nonatomic) BOOL showText;
@property(nonatomic) BOOL showImage;
@property(nonatomic) BOOL showTimer;
@property(nonatomic) BOOL showTechnician;
@property(nonatomic) NSInteger themeIndex;
@property(nonatomic) NSInteger imageOpacity;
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
    _showTechnician = YES;
    _themeIndex = 0;
    _imageOpacity = 100;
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
        if (strongSelf.themeIndex == 1) {
          // Corporate Glass has timer inside the centered card
          [strongSelf setNeedsDisplay:YES];
        } else {
          const CGFloat w = NSWidth(strongSelf.bounds);
          NSRect timerRect = NSMakeRect(std::max<CGFloat>(0, w - 360), 0, 360, 120);
          [strongSelf setNeedsDisplayInRect:timerRect];
        }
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

- (NSString*)formattedElapsed {
  if (!self.connectedSince) return @"00:00:00";
  const NSTimeInterval elapsed = std::max(0.0, [[NSDate date] timeIntervalSinceDate:self.connectedSince]);
  const int total_sec = static_cast<int>(elapsed);
  return [NSString stringWithFormat:@"%02d:%02d:%02d",
          total_sec / 3600, (total_sec % 3600) / 60, total_sec % 60];
}

- (NSString*)resolvedSubtitle {
  if (self.showTechnician && self.technicianName.length > 0) {
    return [NSString stringWithFormat:@"El equipo está siendo atendido por %@ (técnico autorizado).",
            self.technicianName];
  }
  return @"El equipo está siendo atendido por un técnico autorizado.";
}

- (void)drawRect:(NSRect)dirtyRect {
  const CGFloat width = NSWidth(self.bounds), height = NSHeight(self.bounds);
  if (width <= 0 || height <= 0) return;

  if (self.blackScreen) {
    [NSColor.blackColor setFill];
    NSRectFill(self.bounds);
    return;
  }

  // 1. Background gradient (theme-matched)
  NSColor* bgTop = (self.themeIndex == 1)
      ? [NSColor colorWithSRGBRed:15.0/255 green:23.0/255 blue:42.0/255 alpha:1]
      : (self.themeIndex == 2)
          ? [NSColor colorWithSRGBRed:20.0/255 green:16.0/255 blue:12.0/255 alpha:1]
          : [NSColor colorWithSRGBRed:5.0/255 green:13.0/255 blue:32.0/255 alpha:1];
  NSColor* bgBot = (self.themeIndex == 1)
      ? [NSColor colorWithSRGBRed:11.0/255 green:17.0/255 blue:32.0/255 alpha:1]
      : (self.themeIndex == 2)
          ? [NSColor colorWithSRGBRed:12.0/255 green:10.0/255 blue:8.0/255 alpha:1]
          : [NSColor colorWithSRGBRed:10.0/255 green:28.0/255 blue:62.0/255 alpha:1];
  NSGradient* bgGrad = [[NSGradient alloc] initWithStartingColor:bgTop endingColor:bgBot];
  [bgGrad drawInRect:self.bounds angle:90.0];

  // 2. Custom background image (aspect-fill) + dark scrim
  if (self.showImage && self.customBackground && self.customBackground.valid &&
      self.customBackground.size.width > 0 && self.customBackground.size.height > 0) {
    const CGFloat iw = self.customBackground.size.width;
    const CGFloat ih = self.customBackground.size.height;
    const CGFloat scale_bg = std::max(width / iw, height / ih);
    const CGFloat dw = iw * scale_bg;
    const CGFloat dh = ih * scale_bg;
    NSRect dst = NSMakeRect((width - dw) / 2.0, (height - dh) / 2.0, dw, dh);
    const CGFloat imgFraction = std::clamp<CGFloat>(self.imageOpacity / 100.0, 0.1, 1.0);
    [self.customBackground drawInRect:dst fromRect:NSZeroRect
                            operation:NSCompositingOperationSourceOver
                             fraction:imgFraction respectFlipped:YES
                                hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
    if (self.showText || self.showTimer || self.allowLocalUnlock) {
      const CGFloat scrimAlpha = (self.themeIndex == 1) ? 0.56 : (self.themeIndex == 2 ? 0.62 : 0.44);
      [[NSColor colorWithSRGBRed:4.0/255 green:10.0/255 blue:24.0/255 alpha:scrimAlpha] setFill];
      NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
    }
  }

  const CGFloat s = std::min({CGFloat(1.15), width / 1280.0, height / 720.0});
  const CGFloat margin = 28 * s;
  NSString* headline = (self.customText.length > 0) ? self.customText : @"Modo de privacidad activo";
  NSString* subtitle = [self resolvedSubtitle];
  NSString* elapsedStr = [self formattedElapsed];

  // =========================================================================
  // THEME 1: Corporativo Minimalista (Centered Frosted Glass Card)
  // =========================================================================
  if (self.themeIndex == 1) {
    const CGFloat cardW = std::min(width - margin * 2, 620 * s);
    const CGFloat cardH = self.allowLocalUnlock ? 370 * s : 265 * s;
    NSRect card = NSMakeRect((width - cardW) * 0.5, (height - cardH) * 0.5, cardW, cardH);

    NSBezierPath* cardPath = [NSBezierPath bezierPathWithRoundedRect:card xRadius:18 * s yRadius:18 * s];
    [[NSColor colorWithSRGBRed:15.0/255 green:23.0/255 blue:42.0/255 alpha:0.88] setFill];
    [cardPath fill];
    [[NSColor colorWithSRGBRed:148.0/255 green:163.0/255 blue:184.0/255 alpha:0.35] setStroke];
    cardPath.lineWidth = 1.4 * s;
    [cardPath stroke];

    // Blue top accent bar inside card
    [NSGraphicsContext saveGraphicsState];
    [cardPath addClip];
    [[NSColor colorWithSRGBRed:59.0/255 green:130.0/255 blue:246.0/255 alpha:1] setFill];
    NSRectFill(NSMakeRect(card.origin.x, card.origin.y, card.size.width, 4 * s));
    [NSGraphicsContext restoreGraphicsState];

    CGFloat cy = card.origin.y + 44 * s;
    DrawShieldLockBadge(NSMakePoint(width * 0.5, cy), s * 0.78,
                        [NSColor colorWithSRGBRed:59.0/255 green:130.0/255 blue:246.0/255 alpha:1],
                        [NSColor colorWithSRGBRed:29.0/255 green:78.0/255 blue:216.0/255 alpha:1],
                        [NSColor colorWithSRGBRed:59.0/255 green:130.0/255 blue:246.0/255 alpha:0.45],
                        [NSColor colorWithSRGBRed:147.0/255 green:197.0/255 blue:253.0/255 alpha:0.9]);
    cy += 44 * s;

    if (self.showText) {
      NSAttributedString* titleAttr = MakeAttrText(headline, 26 * s, NSFontWeightBold, NSColor.whiteColor);
      [titleAttr drawWithRect:NSMakeRect(card.origin.x + 28 * s, cy, card.size.width - 56 * s, 38 * s)
                      options:kTextOptions];
      cy += 38 * s;
    }
    if (self.showText || (self.showTechnician && self.technicianName.length > 0)) {
      NSAttributedString* subAttr = MakeAttrText(
          subtitle, 14 * s, NSFontWeightRegular,
          [NSColor colorWithSRGBRed:203.0/255 green:213.0/255 blue:225.0/255 alpha:0.95]);
      [subAttr drawWithRect:NSMakeRect(card.origin.x + 28 * s, cy, card.size.width - 56 * s, 40 * s)
                    options:kTextOptions];
      cy += 34 * s;
    }

    if (self.showTimer) {
      NSString* chipTxt = [NSString stringWithFormat:@"Tiempo conectado  %@", elapsedStr];
      NSAttributedString* chipAttr = MakeAttrText(
          chipTxt, 14 * s, NSFontWeightSemibold,
          [NSColor colorWithSRGBRed:147.0/255 green:197.0/255 blue:253.0/255 alpha:1],
          NSTextAlignmentCenter, true);
      const CGFloat cw = std::ceil(chipAttr.size.width) + 34 * s;
      const CGFloat ch = 32 * s;
      NSRect chipR = NSMakeRect((width - cw) * 0.5, cy, cw, ch);
      NSBezierPath* chipP = [NSBezierPath bezierPathWithRoundedRect:chipR xRadius:16 * s yRadius:16 * s];
      [[NSColor colorWithSRGBRed:30.0/255 green:41.0/255 blue:59.0/255 alpha:0.95] setFill];
      [chipP fill];
      [[NSColor colorWithSRGBRed:59.0/255 green:130.0/255 blue:246.0/255 alpha:0.5] setStroke];
      chipP.lineWidth = 1.2 * s;
      [chipP stroke];
      [chipAttr drawAtPoint:NSMakePoint(chipR.origin.x + (cw - chipAttr.size.width) * 0.5,
                                        chipR.origin.y + (ch - chipAttr.size.height) * 0.5)];
      cy += 44 * s;
    }

    if (self.allowLocalUnlock) {
      const CGFloat scW = card.size.width - 48 * s;
      DrawShortcutCard(NSMakeRect(card.origin.x + 24 * s, cy, scW, 96 * s), s * 0.92,
                       self.unlockHint,
                       [NSColor colorWithSRGBRed:30.0/255 green:41.0/255 blue:59.0/255 alpha:0.75],
                       [NSColor colorWithSRGBRed:100.0/255 green:116.0/255 blue:139.0/255 alpha:0.45],
                       [NSColor colorWithSRGBRed:15.0/255 green:23.0/255 blue:42.0/255 alpha:0.95],
                       [NSColor colorWithSRGBRed:148.0/255 green:163.0/255 blue:184.0/255 alpha:0.55]);
    }

    DrawBottomSecurePill(
        NSMakeRect(margin, height - margin - 42 * s, 210 * s, 42 * s), s,
        @"Sesión cifrada E2E",
        [NSColor colorWithSRGBRed:15.0/255 green:23.0/255 blue:42.0/255 alpha:0.86],
        [NSColor colorWithSRGBRed:59.0/255 green:130.0/255 blue:246.0/255 alpha:0.75],
        [NSColor colorWithSRGBRed:96.0/255 green:165.0/255 blue:250.0/255 alpha:1]);
    return;
  }

  // =========================================================================
  // THEME 2: Alerta Ejecutiva (Escudo Ámbar + Barra Superior)
  // =========================================================================
  if (self.themeIndex == 2) {
    const CGFloat barH = 54 * s;
    [[NSColor colorWithSRGBRed:28.0/255 green:22.0/255 blue:14.0/255 alpha:0.92] setFill];
    NSRectFillUsingOperation(NSMakeRect(0, 0, width, barH), NSCompositingOperationSourceOver);
    [[NSColor colorWithSRGBRed:245.0/255 green:158.0/255 blue:11.0/255 alpha:0.9] setFill];
    NSRectFill(NSMakeRect(0, barH - 2 * s, width, 2 * s));

    NSAttributedString* ribbonTitle = MakeAttrText(
        @"SOPORTE TÉCNICO EN PROGRESO  ·  TOROBYTE REMOTO",
        13 * s, NSFontWeightBold,
        [NSColor colorWithSRGBRed:251.0/255 green:191.0/255 blue:36.0/255 alpha:1],
        NSTextAlignmentLeft);
    [ribbonTitle drawAtPoint:NSMakePoint(margin, (barH - ribbonTitle.size.height) * 0.5)];

    if (self.showTimer) {
      NSAttributedString* rt = MakeAttrText(
          [NSString stringWithFormat:@"Tiempo conectado  %@", elapsedStr],
          15 * s, NSFontWeightBold, NSColor.whiteColor, NSTextAlignmentRight, true);
      [rt drawAtPoint:NSMakePoint(width - margin - rt.size.width, (barH - rt.size.height) * 0.5)];
    }

    const CGFloat centerY = height * 0.45;
    DrawShieldLockBadge(NSMakePoint(width * 0.5, centerY - 76 * s), s,
                        [NSColor colorWithSRGBRed:245.0/255 green:158.0/255 blue:11.0/255 alpha:1],
                        [NSColor colorWithSRGBRed:180.0/255 green:83.0/255 blue:9.0/255 alpha:1],
                        [NSColor colorWithSRGBRed:245.0/255 green:158.0/255 blue:11.0/255 alpha:0.75],
                        [NSColor colorWithSRGBRed:253.0/255 green:230.0/255 blue:138.0/255 alpha:0.95]);

    if (self.showText) {
      NSAttributedString* titleAttr = MakeAttrText(headline, 34 * s, NSFontWeightBold, NSColor.whiteColor);
      [titleAttr drawWithRect:NSMakeRect(margin, centerY - 22 * s, width - margin * 2, 46 * s)
                      options:kTextOptions];
    }
    if (self.showText || (self.showTechnician && self.technicianName.length > 0)) {
      NSAttributedString* subAttr = MakeAttrText(
          subtitle, 16 * s, NSFontWeightMedium,
          [NSColor colorWithSRGBRed:254.0/255 green:243.0/255 blue:199.0/255 alpha:0.92]);
      [subAttr drawWithRect:NSMakeRect(margin, centerY + 26 * s, width - margin * 2, 36 * s)
                    options:kTextOptions];
    }

    if (self.allowLocalUnlock) {
      const CGFloat scW = std::min(width - margin * 2, 490 * s);
      DrawShortcutCard(NSMakeRect((width - scW) * 0.5, centerY + 78 * s, scW, 102 * s), s,
                       self.unlockHint,
                       [NSColor colorWithSRGBRed:28.0/255 green:22.0/255 blue:14.0/255 alpha:0.78],
                       [NSColor colorWithSRGBRed:245.0/255 green:158.0/255 blue:11.0/255 alpha:0.7],
                       [NSColor colorWithSRGBRed:18.0/255 green:14.0/255 blue:10.0/255 alpha:0.88],
                       [NSColor colorWithSRGBRed:251.0/255 green:191.0/255 blue:36.0/255 alpha:0.75]);
    }

    DrawBottomSecurePill(
        NSMakeRect(margin, height - margin - 44 * s, 210 * s, 44 * s), s,
        @"Sesión protegida",
        [NSColor colorWithSRGBRed:28.0/255 green:22.0/255 blue:14.0/255 alpha:0.86],
        [NSColor colorWithSRGBRed:245.0/255 green:158.0/255 blue:11.0/255 alpha:0.85],
        [NSColor colorWithSRGBRed:251.0/255 green:191.0/255 blue:36.0/255 alpha:1]);
    return;
  }

  // =========================================================================
  // THEME 0 (Default): Cyber Neón Torobyte (Faithful to User Mockup)
  // =========================================================================
  // Top-right HUD capsule: [ (clock)  Tiempo conectado / 00:04:35 ]
  if (self.showTimer) {
    const CGFloat pillW = 228 * s;
    const CGFloat pillH = 68 * s;
    NSRect pill = NSMakeRect(width - margin - pillW, margin, pillW, pillH);
    NSBezierPath* pillPath = [NSBezierPath bezierPathWithRoundedRect:pill xRadius:16 * s yRadius:16 * s];

    [NSGraphicsContext saveGraphicsState];
    NSShadow* glow = [[NSShadow alloc] init];
    glow.shadowColor = [NSColor colorWithSRGBRed:56.0/255 green:189.0/255 blue:248.0/255 alpha:0.55];
    glow.shadowBlurRadius = 14 * s;
    glow.shadowOffset = NSZeroSize;
    [glow set];
    [[NSColor colorWithSRGBRed:7.0/255 green:19.0/255 blue:44.0/255 alpha:0.80] setFill];
    [pillPath fill];
    [NSGraphicsContext restoreGraphicsState];

    [[NSColor colorWithSRGBRed:56.0/255 green:189.0/255 blue:248.0/255 alpha:0.9] setStroke];
    pillPath.lineWidth = 1.6 * s;
    [pillPath stroke];

    DrawClockIcon(NSMakePoint(pill.origin.x + 34 * s, pill.origin.y + pillH * 0.5),
                  14 * s,
                  [NSColor colorWithSRGBRed:125.0/255 green:211.0/255 blue:252.0/255 alpha:1],
                  2.0 * s);

    NSAttributedString* lbl = MakeAttrText(
        @"Tiempo conectado", 11.5 * s, NSFontWeightMedium,
        [NSColor colorWithSRGBRed:186.0/255 green:230.0/255 blue:253.0/255 alpha:0.92],
        NSTextAlignmentLeft);
    [lbl drawAtPoint:NSMakePoint(pill.origin.x + 62 * s, pill.origin.y + 11 * s)];

    NSAttributedString* clk = MakeAttrText(
        elapsedStr, 24 * s, NSFontWeightBold, NSColor.whiteColor, NSTextAlignmentLeft, true);
    [clk drawAtPoint:NSMakePoint(pill.origin.x + 62 * s, pill.origin.y + 28 * s)];
  }

  // Center glowing cyan shield + padlock
  const CGFloat centerY = height * 0.45;
  DrawShieldLockBadge(NSMakePoint(width * 0.5, centerY - 78 * s), s,
                      [NSColor colorWithSRGBRed:14.0/255 green:165.0/255 blue:233.0/255 alpha:1],
                      [NSColor colorWithSRGBRed:2.0/255 green:132.0/255 blue:199.0/255 alpha:1],
                      [NSColor colorWithSRGBRed:56.0/255 green:189.0/255 blue:248.0/255 alpha:0.85],
                      [NSColor colorWithSRGBRed:186.0/255 green:230.0/255 blue:253.0/255 alpha:0.95]);

  // Center headline & subtitle
  if (self.showText || (self.showTechnician && self.technicianName.length > 0)) {
    [NSGraphicsContext saveGraphicsState];
    NSShadow* ts = [[NSShadow alloc] init];
    ts.shadowColor = [NSColor colorWithSRGBRed:0 green:0 blue:0 alpha:0.75];
    ts.shadowBlurRadius = 10 * s;
    ts.shadowOffset = NSMakeSize(0, -2 * s);
    [ts set];
    if (self.showText) {
      NSAttributedString* titleAttr = MakeAttrText(headline, 36 * s, NSFontWeightBold, NSColor.whiteColor);
      [titleAttr drawWithRect:NSMakeRect(margin, centerY - 22 * s, width - margin * 2, 48 * s)
                      options:kTextOptions];
    }
    NSAttributedString* subAttr = MakeAttrText(
        subtitle, 16 * s, NSFontWeightMedium,
        [NSColor colorWithSRGBRed:226.0/255 green:232.0/255 blue:240.0/255 alpha:0.95]);
    [subAttr drawWithRect:NSMakeRect(margin, centerY + 28 * s, width - margin * 2, 40 * s)
                  options:kTextOptions];
    [NSGraphicsContext restoreGraphicsState];
  }

  // Center glassmorphic shortcut card
  if (self.allowLocalUnlock) {
    const CGFloat scW = std::min(width - margin * 2, 500 * s);
    DrawShortcutCard(NSMakeRect((width - scW) * 0.5, centerY + 80 * s, scW, 102 * s), s,
                     self.unlockHint,
                     [NSColor colorWithSRGBRed:7.0/255 green:23.0/255 blue:52.0/255 alpha:0.74],
                     [NSColor colorWithSRGBRed:56.0/255 green:189.0/255 blue:248.0/255 alpha:0.72],
                     [NSColor colorWithSRGBRed:10.0/255 green:28.0/255 blue:62.0/255 alpha:0.86],
                     [NSColor colorWithSRGBRed:125.0/255 green:211.0/255 blue:252.0/255 alpha:0.85]);
  }

  // Bottom-left emerald "Sesión segura" pill
  DrawBottomSecurePill(
      NSMakeRect(margin, height - margin - 46 * s, 198 * s, 46 * s), s,
      @"Sesión segura",
      [NSColor colorWithSRGBRed:6.0/255 green:28.0/255 blue:36.0/255 alpha:0.84],
      [NSColor colorWithSRGBRed:16.0/255 green:185.0/255 blue:129.0/255 alpha:0.95],
      [NSColor colorWithSRGBRed:52.0/255 green:211.0/255 blue:153.0/255 alpha:1]);
}
@end

namespace crossdesk {
bool UpdateMacPrivacyCoverView(NSView* view, NSString* hint, bool allow_local_unlock,
                               bool black_screen, NSString* custom_text,
                               NSString* custom_image_path,
                               bool show_text, bool show_image, bool show_timer,
                               int theme, bool show_technician, NSString* technician_name,
                               int image_opacity) {
  auto* cover = static_cast<CrossDeskPrivacyCoverView*>(view);
  cover.unlockHint = hint ?: @"Para desactivar la pantalla de privacidad, presione";
  cover.allowLocalUnlock = allow_local_unlock;
  cover.blackScreen = black_screen;
  cover.showText = show_text;
  cover.showImage = show_image;
  cover.showTimer = show_timer;
  cover.themeIndex = (theme >= 0 && theme <= 2) ? theme : 0;
  cover.showTechnician = show_technician;
  cover.technicianName = technician_name ?: @"";
  cover.imageOpacity = std::clamp(image_opacity, 10, 100);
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
                                  bool show_text, bool show_image, bool show_timer,
                                  int theme, bool show_technician, NSString* technician_name,
                                  int image_opacity) {
  auto* view = [[CrossDeskPrivacyCoverView alloc] initWithFrame:frame];
  UpdateMacPrivacyCoverView(view, unlock_hint, allow_local_unlock, black_screen,
                            custom_text, custom_image_path,
                            show_text, show_image, show_timer,
                            theme, show_technician, technician_name,
                            image_opacity);
  view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  return view;
}
}  // namespace crossdesk
