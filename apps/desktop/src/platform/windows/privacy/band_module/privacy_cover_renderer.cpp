/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-11
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "privacy_cover_renderer.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <string>

namespace crossdesk {
namespace {

std::wstring Utf8ToWideLocal(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

void LoadCustomPrivacyCover(std::wstring& out_text, std::wstring& out_image,
                            bool& show_text, bool& show_image, bool& show_timer) {
  out_text = L"Soporte técnico en curso — Torobyte";
  out_image.clear();
  show_text = true;
  show_image = true;
  show_timer = true;
  std::ifstream in("C:\\ProgramData\\TorobyteRemote\\privacy_cover.txt", std::ios::binary);
  if (!in) return;
  auto clean = [](std::string& s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
  };
  std::string line1, line2, line3, line4, line5;
  if (std::getline(in, line1)) {
    clean(line1);
    if (!line1.empty()) out_text = Utf8ToWideLocal(line1);
  }
  if (std::getline(in, line2)) {
    clean(line2);
    if (!line2.empty()) out_image = Utf8ToWideLocal(line2);
  }
  if (std::getline(in, line3)) { clean(line3); show_text = (line3 != "0"); }
  if (std::getline(in, line4)) { clean(line4); show_image = (line4 != "0"); }
  if (std::getline(in, line5)) { clean(line5); show_timer = (line5 != "0"); }
}

void DrawBackgroundImageDynamic(HDC dc, const RECT& rect, const std::wstring& image_path) {
  if (image_path.empty()) return;
  const int w = rect.right - rect.left;
  const int h = rect.bottom - rect.top;
  if (w <= 0 || h <= 0) return;

  // Cache the decoded + aspect-fill scaled wallpaper in an HBITMAP so 1s timer repaints
  // NEVER reload from disk or flicker, while file overwrites refresh immediately.
  static std::wstring s_cached_path;
  static int s_cached_w = 0;
  static int s_cached_h = 0;
  static ULONGLONG s_cached_mtime = 0;
  static HBITMAP s_cached_bmp = nullptr;

  ULONGLONG cur_mtime = 0;
  WIN32_FILE_ATTRIBUTE_DATA fad{};
  if (GetFileAttributesExW(image_path.c_str(), GetFileExInfoStandard, &fad)) {
    cur_mtime = (static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                fad.ftLastWriteTime.dwLowDateTime;
  }

  if (!s_cached_bmp || s_cached_path != image_path || s_cached_w != w || s_cached_h != h ||
      s_cached_mtime != cur_mtime) {
    if (s_cached_bmp) {
      DeleteObject(s_cached_bmp);
      s_cached_bmp = nullptr;
    }
    s_cached_path = image_path;
    s_cached_w = w;
    s_cached_h = h;
    s_cached_mtime = cur_mtime;

    HMODULE gdiplus = LoadLibraryW(L"gdiplus.dll");
    if (gdiplus) {
      struct GdiplusStartupInput {
        UINT32 GdiplusVersion;
        void* DebugEventCallback;
        BOOL SuppressBackgroundThread;
        BOOL SuppressExternalCodecs;
      };
      using StartupFn = int(__stdcall*)(ULONG_PTR*, const GdiplusStartupInput*, void*);
      using ShutdownFn = void(__stdcall*)(ULONG_PTR);
      using CreateFromHdcFn = int(__stdcall*)(HDC, void**);
      using DeleteGraphicsFn = int(__stdcall*)(void*);
      using LoadImageFn = int(__stdcall*)(const wchar_t*, void**);
      using DisposeImageFn = int(__stdcall*)(void*);
      using GetWFn = int(__stdcall*)(void*, UINT*);
      using GetHFn = int(__stdcall*)(void*, UINT*);
      using SetInterpFn = int(__stdcall*)(void*, int);
      using DrawImageRectIFn = int(__stdcall*)(void*, void*, int, int, int, int);

      auto startup = reinterpret_cast<StartupFn>(GetProcAddress(gdiplus, "GdiplusStartup"));
      auto shutdown = reinterpret_cast<ShutdownFn>(GetProcAddress(gdiplus, "GdiplusShutdown"));
      auto create_gfx = reinterpret_cast<CreateFromHdcFn>(GetProcAddress(gdiplus, "GdipCreateFromHDC"));
      auto delete_gfx = reinterpret_cast<DeleteGraphicsFn>(GetProcAddress(gdiplus, "GdipDeleteGraphics"));
      auto load_img = reinterpret_cast<LoadImageFn>(GetProcAddress(gdiplus, "GdipLoadImageFromFile"));
      auto dispose_img = reinterpret_cast<DisposeImageFn>(GetProcAddress(gdiplus, "GdipDisposeImage"));
      auto get_w = reinterpret_cast<GetWFn>(GetProcAddress(gdiplus, "GdipGetImageWidth"));
      auto get_h = reinterpret_cast<GetHFn>(GetProcAddress(gdiplus, "GdipGetImageHeight"));
      auto set_interp = reinterpret_cast<SetInterpFn>(GetProcAddress(gdiplus, "GdipSetInterpolationMode"));
      auto draw_img = reinterpret_cast<DrawImageRectIFn>(GetProcAddress(gdiplus, "GdipDrawImageRectI"));

      if (startup && shutdown && create_gfx && delete_gfx && load_img && dispose_img && draw_img) {
        ULONG_PTR token = 0;
        GdiplusStartupInput input{1, nullptr, FALSE, FALSE};
        if (startup(&token, &input, nullptr) == 0) {
          void* img = nullptr;
          if (load_img(image_path.c_str(), &img) == 0 && img) {
            UINT iw = 0, ih = 0;
            if (get_w) get_w(img, &iw);
            if (get_h) get_h(img, &ih);
            HDC mem_dc = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
            if (mem_dc && bmp) {
              HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);
              RECT full{0, 0, w, h};
              FillRect(mem_dc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
              void* gfx = nullptr;
              if (create_gfx(mem_dc, &gfx) == 0 && gfx) {
                if (set_interp) set_interp(gfx, 7);
                int dx = 0, dy = 0, dw = w, dh = h;
                if (iw > 0 && ih > 0) {
                  const double scale = (std::max)(static_cast<double>(w) / iw, static_cast<double>(h) / ih);
                  dw = static_cast<int>(iw * scale + 0.5);
                  dh = static_cast<int>(ih * scale + 0.5);
                  dx = (w - dw) / 2;
                  dy = (h - dh) / 2;
                }
                draw_img(gfx, img, dx, dy, dw, dh);
                delete_gfx(gfx);
              }
              SelectObject(mem_dc, old_bmp);
              s_cached_bmp = bmp;
            } else if (bmp) {
              DeleteObject(bmp);
            }
            if (mem_dc) DeleteDC(mem_dc);
            dispose_img(img);
          }
          shutdown(token);
        }
      }
      FreeLibrary(gdiplus);
    }
  }

  if (s_cached_bmp) {
    HDC src_dc = CreateCompatibleDC(dc);
    if (src_dc) {
      HGDIOBJ old = SelectObject(src_dc, s_cached_bmp);
      BitBlt(dc, rect.left, rect.top, w, h, src_dc, 0, 0, SRCCOPY);
      SelectObject(src_dc, old);
      DeleteDC(src_dc);
    }
  }
}

constexpr size_t kInstructionLines = 2;
constexpr size_t kBrandLine = kInstructionLines;

struct PaintResources {
  HDC dc;
  int saved;
  HICON logo = nullptr;
  HBRUSH key_fill = nullptr;
  HPEN key_border = nullptr;
  std::array<HFONT, kInstructionLines + 1> fonts{};
  ~PaintResources() {
    // Deselect every owned GDI object before releasing it.
    if (saved) RestoreDC(dc, saved);
    for (auto font : fonts)
      if (font) DeleteObject(font);
    if (logo) DestroyIcon(logo);
    if (key_fill) DeleteObject(key_fill);
    if (key_border) DeleteObject(key_border);
  }
};

bool Select(HDC dc, HGDIOBJ object) {
  const auto previous = SelectObject(dc, object);
  return previous && previous != HGDI_ERROR;
}

}  // namespace

bool DrawPrivacyCover(HDC dc, const RECT& rect, UINT dpi, HINSTANCE module,
                      const wchar_t* unlock_hint, PrivacyCoverStyle style) {
  if (!FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH))))
    return false;
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  if (width <= 0 || height <= 0) return false;
  if (style == PrivacyCoverStyle::black) return true;
  std::wstring custom_text_w, custom_image_w;
  bool show_text = true, show_image = true, show_timer = true;
  LoadCustomPrivacyCover(custom_text_w, custom_image_w, show_text, show_image, show_timer);
  if (show_image && !custom_image_w.empty()) {
    DrawBackgroundImageDynamic(dc, rect, custom_image_w);
  }
  if (!show_text) {
    custom_text_w = L" ";
  }
  const bool allow_local_unlock = style == PrivacyCoverStyle::unlock_hint;
  // Scale with the monitor DPI, shrinking the whole group on small displays.
  // All coordinates remain in the owning window's physical-pixel context.
  const double scale = (std::min)({dpi / 96.0, width / 960.0, height / 280.0});
  const auto px = [scale](int value) {
    return (std::max)(1, static_cast<int>(value * scale + 0.5));
  };
  const int margin = px(32);
  const int text_width = px(420);
  const int line_gap = px(16);
  PaintResources resources{dc, SaveDC(dc)};
  if (!resources.saved || !SetBkMode(dc, TRANSPARENT)) return false;

  struct Line {
    const wchar_t* text;
    int size;
    int weight;
    COLORREF color;
    RECT bounds{};
  };
  std::array<Line, kInstructionLines + 1> lines{{
      {unlock_hint, 17, FW_NORMAL, RGB(166, 174, 186)},
      {L"+", 16, FW_SEMIBOLD, RGB(229, 233, 240)},
      {custom_text_w.c_str(), 28, FW_SEMIBOLD, RGB(255, 255, 255)},
  }};
  constexpr UINT flags = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
  constexpr UINT brand_flags = DT_LEFT | DT_SINGLELINE | DT_NOPREFIX;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i < kInstructionLines && !allow_local_unlock) continue;
    auto& line = lines[i];
    resources.fonts[i] =
        CreateFontW(-px(line.size), 0, 0, 0, line.weight, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (!resources.fonts[i] || !Select(dc, resources.fonts[i])) return false;
    const int max_w = (i == kBrandLine) ? (std::max)(text_width, width - 2 * margin - px(80)) : text_width;
    line.bounds = {0, 0, max_w, 0};
    if (!DrawTextW(dc, line.text, -1, &line.bounds,
                   (i == 0 ? flags : brand_flags) | DT_CALCRECT) ||
        line.bounds.right > max_w)
      return false;
  }
  // Keep the logo and status text side by side, aligned along their bottom edge.
  const int logo_size = px(60);
  const int brand_gap = px(8);
  const int brand_width = logo_size + brand_gap +
      static_cast<int>(lines[kBrandLine].bounds.right);
  const int brand_height = (std::max)(logo_size,
      static_cast<int>(lines[kBrandLine].bounds.bottom));
  if (logo_size <= 0 ||
      brand_height + 2 * margin > height ||
      brand_width + 2 * margin > width)
    return false;
  resources.logo = static_cast<HICON>(LoadImageW(
      module, L"IDI_CROSSDESK_LOGO", IMAGE_ICON, logo_size, logo_size, 0));
  if (!resources.logo) return false;
  const int brand_left = rect.left + margin;
  // Keep the corner branding fixed when local unlocking is toggled.
  const int brand_bottom = rect.bottom - margin;
  if (show_text) {
    if (!DrawIconEx(dc, brand_left, brand_bottom - logo_size,
                    resources.logo, logo_size,
                    logo_size, 0, nullptr, DI_NORMAL))
      return false;
    const int brand_text_left = brand_left + logo_size + brand_gap;
    const auto& brand = lines[kBrandLine];
    if (!Select(dc, resources.fonts[kBrandLine])) return false;
    RECT brand_bounds{brand_text_left, brand_bottom - brand.bounds.bottom,
                      brand_text_left + brand.bounds.right, brand_bottom};
    SetTextColor(dc, brand.color);
    if (!DrawTextW(dc, brand.text, -1, &brand_bounds, brand_flags)) return false;
  }
  if (show_timer) {
    static const ULONGLONG s_started_tick = GetTickCount64();
    const ULONGLONG now_tick = GetTickCount64();
    const ULONGLONG elapsed_sec = (now_tick >= s_started_tick) ? (now_tick - s_started_tick) / 1000ULL : 0ULL;
    const unsigned hrs = static_cast<unsigned>(elapsed_sec / 3600ULL);
    const unsigned mins = static_cast<unsigned>((elapsed_sec % 3600ULL) / 60ULL);
    const unsigned secs = static_cast<unsigned>(elapsed_sec % 60ULL);
    wchar_t timer_buf[64]{};
    swprintf_s(timer_buf, L"Tiempo conectado: %02u:%02u:%02u", hrs, mins, secs);
    HFONT tfont = CreateFontW(-px(20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (tfont) {
      HGDIOBJ old_tf = SelectObject(dc, tfont);
      SetTextColor(dc, RGB(125, 211, 252));
      RECT tm_rc{rect.left + margin, rect.top + margin, rect.right - margin, rect.top + margin + px(40)};
      DrawTextW(dc, timer_buf, -1, &tm_rc, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
      if (old_tf) SelectObject(dc, old_tf);
      DeleteObject(tfont);
    }
  }
  if (!allow_local_unlock) return true;

  constexpr std::array<const wchar_t*, 4> keys{L"Ctrl", L"Alt", L"Shift", L"F12"};
  std::array<int, keys.size()> key_widths{};
  const int key_gap = px(28);
  const int key_height = (std::max)(px(44),
      static_cast<int>(lines[1].bounds.bottom) + 2 * px(10));
  int row_width = key_gap * static_cast<int>(keys.size() - 1);
  if (!Select(dc, resources.fonts[1])) return false;
  for (size_t i = 0; i < keys.size(); ++i) {
    SIZE extent{};
    if (!GetTextExtentPoint32W(dc, keys[i], lstrlenW(keys[i]), &extent)) return false;
    key_widths[i] = (std::max)(px(48), static_cast<int>(extent.cx) + 2 * px(14));
    row_width += key_widths[i];
  }
  const int content_height = static_cast<int>(lines[0].bounds.bottom) + line_gap + key_height;
  // Center the instructions independently of the footer, leaving room on short displays.
  const int top = (std::min)(static_cast<int>(rect.top) + (height - content_height) / 2,
      brand_bottom - brand_height - px(32) - content_height);
  if (top < rect.top + margin || (std::max)(row_width, text_width) + 2 * margin > width)
    return false;
  const int hint_left = rect.left + (width - text_width) / 2;
  RECT hint_bounds{hint_left, top, hint_left + text_width, top + lines[0].bounds.bottom};
  if (!Select(dc, resources.fonts[0])) return false;
  SetTextColor(dc, lines[0].color);
  if (!DrawTextW(dc, unlock_hint, -1, &hint_bounds, flags)) return false;

  resources.key_fill = CreateSolidBrush(RGB(16, 19, 24));
  resources.key_border = CreatePen(PS_SOLID, px(1), RGB(52, 58, 68));
  if (!resources.key_fill || !resources.key_border ||
      !Select(dc, resources.key_fill) || !Select(dc, resources.key_border) ||
      !Select(dc, resources.fonts[1]))
    return false;
  const int key_top = top + static_cast<int>(lines[0].bounds.bottom) + line_gap;
  int left = rect.left + (width - row_width) / 2;
  constexpr UINT key_flags = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
  for (size_t i = 0; i < keys.size(); ++i) {
    RECT bounds{left, key_top, left + key_widths[i], key_top + key_height};
    if (!RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, px(16), px(16)))
      return false;
    SetTextColor(dc, lines[1].color);
    if (!DrawTextW(dc, keys[i], -1, &bounds, key_flags)) return false;
    left += key_widths[i];
    if (i + 1 < keys.size()) {
      RECT plus_bounds{left, key_top, left + key_gap, key_top + key_height};
      SetTextColor(dc, lines[0].color);
      if (!DrawTextW(dc, L"+", -1, &plus_bounds, key_flags)) return false;
      left += key_gap;
    }
  }
  return true;
}

}  // namespace crossdesk
