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
                            bool& show_text, bool& show_image, bool& show_timer,
                            int& out_theme, bool& show_technician, std::wstring& out_technician,
                            int& out_image_opacity) {
  out_text = L"Modo de privacidad activo";
  out_image.clear();
  show_text = true;
  show_image = true;
  show_timer = true;
  out_theme = 0;
  show_technician = true;
  out_technician.clear();
  out_image_opacity = 100;
  std::ifstream in("C:\\ProgramData\\TorobyteRemote\\privacy_cover.txt", std::ios::binary);
  if (!in) return;
  auto clean = [](std::string& s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
  };
  std::string line1, line2, line3, line4, line5, line6, line7, line8, line9;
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
  if (std::getline(in, line6)) {
    clean(line6);
    if (line6 == "1") out_theme = 1;
    else if (line6 == "2") out_theme = 2;
    else out_theme = 0;
  }
  if (std::getline(in, line7)) { clean(line7); show_technician = (line7 != "0"); }
  if (std::getline(in, line8)) {
    clean(line8);
    if (!line8.empty()) out_technician = Utf8ToWideLocal(line8);
  }
  if (std::getline(in, line9)) {
    clean(line9);
    try {
      int v = std::stoi(line9);
      out_image_opacity = (std::max)(10, (std::min)(100, v));
    } catch (...) {}
  }
}

void DrawBackgroundImageDynamic(HDC dc, const RECT& rect, const std::wstring& image_path, int opacity_pct = 100) {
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
      const int op = (std::max)(10, (std::min)(100, opacity_pct));
      bool blended = false;
      if (op < 100) {
        using AlphaBlendFn = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION);
        static HMODULE s_msimg = LoadLibraryW(L"msimg32.dll");
        static auto s_alpha = s_msimg ? reinterpret_cast<AlphaBlendFn>(GetProcAddress(s_msimg, "AlphaBlend")) : nullptr;
        if (s_alpha) {
          BLENDFUNCTION bf{AC_SRC_OVER, 0, static_cast<BYTE>((op * 255) / 100), 0};
          blended = s_alpha(dc, rect.left, rect.top, w, h, src_dc, 0, 0, w, h, bf) != FALSE;
        }
      }
      if (!blended) {
        BitBlt(dc, rect.left, rect.top, w, h, src_dc, 0, 0, SRCCOPY);
      }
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

void FillSolidRect(HDC dc, const RECT& r, COLORREF color) {
  HBRUSH br = CreateSolidBrush(color);
  if (br) {
    FillRect(dc, &r, br);
    DeleteObject(br);
  }
}

void DrawRoundedBox(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border, int border_w) {
  HBRUSH br = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, (std::max)(1, border_w), border);
  HGDIOBJ old_b = SelectObject(dc, br);
  HGDIOBJ old_p = SelectObject(dc, pen);
  RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
  if (old_b) SelectObject(dc, old_b);
  if (old_p) SelectObject(dc, old_p);
  if (br) DeleteObject(br);
  if (pen) DeleteObject(pen);
}

void DrawShieldLockWin(HDC dc, int cx, int cy, int s_w, COLORREF fill, COLORREF border) {
  const int hw = s_w / 2;
  const int hh = static_cast<int>(s_w * 0.57);
  POINT pts[6] = {
      {cx, cy - hh},
      {cx + hw, cy - hh + static_cast<int>(hh * 0.34)},
      {cx + hw, cy + static_cast<int>(hh * 0.14)},
      {cx, cy + hh},
      {cx - hw, cy + static_cast<int>(hh * 0.14)},
      {cx - hw, cy - hh + static_cast<int>(hh * 0.34)},
  };
  HBRUSH br = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, (std::max)(2, s_w / 26), border);
  HGDIOBJ old_b = SelectObject(dc, br);
  HGDIOBJ old_p = SelectObject(dc, pen);
  Polygon(dc, pts, 6);
  if (old_b) SelectObject(dc, old_b);
  if (old_p) SelectObject(dc, old_p);
  DeleteObject(br);
  DeleteObject(pen);

  // White padlock inside shield
  const int bw = static_cast<int>(s_w * 0.38);
  const int bh = static_cast<int>(s_w * 0.28);
  const int bx = cx - bw / 2;
  const int by = cy - bh / 4;
  HPEN shackle_pen = CreatePen(PS_SOLID, (std::max)(2, s_w / 18), RGB(255, 255, 255));
  HGDIOBJ old_sp = SelectObject(dc, shackle_pen);
  HGDIOBJ old_nb = SelectObject(dc, GetStockObject(NULL_BRUSH));
  const int sr = bw / 3;
  Arc(dc, cx - sr, by - sr, cx + sr, by + sr, cx + sr, by, cx - sr, by);
  if (old_sp) SelectObject(dc, old_sp);
  if (old_nb) SelectObject(dc, old_nb);
  DeleteObject(shackle_pen);

  RECT body_r{bx, by, bx + bw, by + bh};
  DrawRoundedBox(dc, body_r, (std::max)(4, s_w / 10), RGB(255, 255, 255), RGB(255, 255, 255), 1);
  RECT hole_r{cx - (std::max)(2, bw / 9), by + bh / 3, cx + (std::max)(2, bw / 9), by + bh / 3 + (std::max)(4, bh / 3)};
  FillSolidRect(dc, hole_r, fill);
}

void DrawPrivacyText(HDC dc, const std::wstring& txt, const RECT& r, int px_size,
                     int weight, COLORREF color, UINT flags) {
  HFONT f = CreateFontW(-px_size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  if (!f) return;
  HGDIOBJ old_f = SelectObject(dc, f);
  SetTextColor(dc, color);
  RECT rc = r;
  DrawTextW(dc, txt.c_str(), -1, &rc, flags | DT_NOPREFIX);
  if (old_f) SelectObject(dc, old_f);
  DeleteObject(f);
}

bool DrawPrivacyCover(HDC dc, const RECT& rect, UINT dpi, HINSTANCE module,
                      const wchar_t* unlock_hint, PrivacyCoverStyle style) {
  (void)module;
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  if (width <= 0 || height <= 0) return false;
  if (style == PrivacyCoverStyle::black) {
    return FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH))) != FALSE;
  }

  std::wstring custom_text_w, custom_image_w, tech_w;
  bool show_text = true, show_image = true, show_timer = true, show_tech = true;
  int theme = 0;
  int image_opacity = 100;
  LoadCustomPrivacyCover(custom_text_w, custom_image_w, show_text, show_image, show_timer,
                         theme, show_tech, tech_w, image_opacity);

  const COLORREF bg_col = (theme == 1) ? RGB(15, 23, 42)
                        : (theme == 2) ? RGB(18, 14, 10)
                                       : RGB(6, 15, 36);
  FillSolidRect(dc, rect, bg_col);
  if (show_image && !custom_image_w.empty()) {
    DrawBackgroundImageDynamic(dc, rect, custom_image_w, image_opacity);
  }

  const bool allow_local_unlock = style == PrivacyCoverStyle::unlock_hint;
  const double scale = (std::min)({dpi / 96.0, width / 1280.0, height / 720.0});
  const auto px = [scale](int value) {
    return (std::max)(1, static_cast<int>(value * scale + 0.5));
  };
  const int saved = SaveDC(dc);
  if (!saved || !SetBkMode(dc, TRANSPARENT)) {
    if (saved) RestoreDC(dc, saved);
    return false;
  }

  static const ULONGLONG s_started_tick = GetTickCount64();
  const ULONGLONG now_tick = GetTickCount64();
  const ULONGLONG elapsed_sec = (now_tick >= s_started_tick) ? (now_tick - s_started_tick) / 1000ULL : 0ULL;
  wchar_t clock_buf[32]{};
  swprintf_s(clock_buf, L"%02u:%02u:%02u",
             static_cast<unsigned>(elapsed_sec / 3600ULL),
             static_cast<unsigned>((elapsed_sec % 3600ULL) / 60ULL),
             static_cast<unsigned>(elapsed_sec % 60ULL));
  const std::wstring clock_w(clock_buf);

  const std::wstring subtitle_w = (show_tech && !tech_w.empty())
      ? (L"El equipo está siendo atendido por " + tech_w + L" (técnico autorizado).")
      : L"El equipo está siendo atendido por un técnico autorizado.";
  const std::wstring hint_w = (unlock_hint && *unlock_hint)
      ? std::wstring(unlock_hint)
      : L"Para desactivar la pantalla de privacidad, presione";

  const int margin = px(28);
  const int cx = rect.left + width / 2;

  auto draw_shortcut_box = [&](int top_y, int box_w, COLORREF box_bg, COLORREF box_bd,
                               COLORREF key_bg, COLORREF key_bd) {
    const int box_h = px(106);
    RECT box_r{cx - box_w / 2, top_y, cx + box_w / 2, top_y + box_h};
    DrawRoundedBox(dc, box_r, px(18), box_bg, box_bd, px(2));
    RECT cap_r{box_r.left + px(14), box_r.top + px(12), box_r.right - px(14), box_r.top + px(38)};
    DrawPrivacyText(dc, hint_w, cap_r, px(15), FW_MEDIUM, RGB(226, 232, 240), DT_CENTER | DT_SINGLELINE);

    constexpr std::array<const wchar_t*, 4> keys{L"Ctrl", L"Alt", L"Shift", L"F12"};
    const int key_h = px(40);
    const int key_w = px(74);
    const int gap = px(24);
    const int row_w = key_w * 4 + gap * 3;
    int kx = cx - row_w / 2;
    const int ky = box_r.top + px(48);
    for (size_t i = 0; i < keys.size(); ++i) {
      RECT kr{kx, ky, kx + key_w, ky + key_h};
      DrawRoundedBox(dc, kr, px(12), key_bg, key_bd, px(2));
      DrawPrivacyText(dc, keys[i], kr, px(15), FW_BOLD, RGB(255, 255, 255),
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      kx += key_w;
      if (i + 1 < keys.size()) {
        RECT pr{kx, ky, kx + gap, ky + key_h};
        DrawPrivacyText(dc, L"+", pr, px(16), FW_SEMIBOLD, RGB(186, 230, 253),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        kx += gap;
      }
    }
  };

  auto draw_bottom_pill = [&](const std::wstring& lbl, COLORREF bg, COLORREF bd, COLORREF ic) {
    const int pw = px(208);
    const int ph = px(46);
    RECT pr{rect.left + margin, rect.bottom - margin - ph, rect.left + margin + pw, rect.bottom - margin};
    DrawRoundedBox(dc, pr, ph, bg, bd, px(2));
    RECT lock_r{pr.left + px(18), pr.top + px(15), pr.left + px(32), pr.bottom - px(13)};
    DrawRoundedBox(dc, lock_r, px(4), ic, ic, 1);
    RECT div_r{pr.left + px(44), pr.top + px(11), pr.left + px(45), pr.bottom - px(11)};
    FillSolidRect(dc, div_r, RGB(90, 120, 130));
    RECT tx_r{pr.left + px(56), pr.top, pr.right - px(14), pr.bottom};
    DrawPrivacyText(dc, lbl, tx_r, px(15), FW_SEMIBOLD, RGB(255, 255, 255),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  };

  if (theme == 1) {
    const int card_w = (std::min)(width - margin * 2, px(640));
    const int card_h = allow_local_unlock ? px(385) : px(275);
    RECT card{cx - card_w / 2, rect.top + (height - card_h) / 2,
              cx + card_w / 2, rect.top + (height + card_h) / 2};
    DrawRoundedBox(dc, card, px(22), RGB(15, 23, 42), RGB(71, 85, 105), px(2));
    RECT accent{card.left + px(16), card.top + px(2), card.right - px(16), card.top + px(6)};
    FillSolidRect(dc, accent, RGB(59, 130, 246));

    int cy = card.top + px(52);
    DrawShieldLockWin(dc, cx, cy, px(58), RGB(37, 99, 235), RGB(147, 197, 253));
    cy += px(46);
    if (show_text) {
      RECT tr{card.left + px(24), cy, card.right - px(24), cy + px(40)};
      DrawPrivacyText(dc, custom_text_w, tr, px(28), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
      cy += px(38);
    }
    if (show_text || (show_tech && !tech_w.empty())) {
      RECT sr{card.left + px(24), cy, card.right - px(24), cy + px(42)};
      DrawPrivacyText(dc, subtitle_w, sr, px(15), FW_NORMAL, RGB(203, 213, 225), DT_CENTER | DT_WORDBREAK);
      cy += px(36);
    }
    if (show_timer) {
      const int tw = px(250);
      RECT chip{cx - tw / 2, cy, cx + tw / 2, cy + px(34)};
      DrawRoundedBox(dc, chip, px(34), RGB(30, 41, 59), RGB(59, 130, 246), px(1));
      DrawPrivacyText(dc, L"Tiempo conectado  " + clock_w, chip, px(15), FW_SEMIBOLD,
                      RGB(147, 197, 253), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      cy += px(46);
    }
    if (allow_local_unlock) {
      draw_shortcut_box(cy, card_w - px(48), RGB(30, 41, 59), RGB(100, 116, 139),
                        RGB(15, 23, 42), RGB(148, 163, 184));
    }
    draw_bottom_pill(L"Sesión cifrada E2E", RGB(15, 23, 42), RGB(59, 130, 246), RGB(96, 165, 250));
  } else if (theme == 2) {
    const int bar_h = px(54);
    RECT bar{rect.left, rect.top, rect.right, rect.top + bar_h};
    FillSolidRect(dc, bar, RGB(28, 22, 14));
    RECT line{rect.left, rect.top + bar_h - px(2), rect.right, rect.top + bar_h};
    FillSolidRect(dc, line, RGB(245, 158, 11));
    RECT left_r{rect.left + margin, rect.top, rect.right - margin, rect.top + bar_h};
    DrawPrivacyText(dc, L"SOPORTE TÉCNICO EN PROGRESO  ·  TOROBYTE REMOTO", left_r,
                    px(14), FW_BOLD, RGB(251, 191, 36), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (show_timer) {
      DrawPrivacyText(dc, L"Tiempo conectado  " + clock_w, left_r,
                      px(16), FW_BOLD, RGB(255, 255, 255), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    const int mid_y = rect.top + static_cast<int>(height * 0.45);
    DrawShieldLockWin(dc, cx, mid_y - px(74), px(72), RGB(217, 119, 6), RGB(253, 230, 138));
    if (show_text) {
      RECT tr{rect.left + margin, mid_y - px(20), rect.right - margin, mid_y + px(28)};
      DrawPrivacyText(dc, custom_text_w, tr, px(36), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
    }
    if (show_text || (show_tech && !tech_w.empty())) {
      RECT sr{rect.left + margin, mid_y + px(30), rect.right - margin, mid_y + px(70)};
      DrawPrivacyText(dc, subtitle_w, sr, px(17), FW_MEDIUM, RGB(254, 243, 199), DT_CENTER | DT_WORDBREAK);
    }
    if (allow_local_unlock) {
      draw_shortcut_box(mid_y + px(82), (std::min)(width - margin * 2, px(510)),
                        RGB(28, 22, 14), RGB(245, 158, 11), RGB(18, 14, 10), RGB(251, 191, 36));
    }
    draw_bottom_pill(L"Sesión protegida", RGB(28, 22, 14), RGB(245, 158, 11), RGB(251, 191, 36));
  } else {
    if (show_timer) {
      const int pw = px(236);
      const int ph = px(70);
      RECT pill{rect.right - margin - pw, rect.top + margin, rect.right - margin, rect.top + margin + ph};
      DrawRoundedBox(dc, pill, px(20), RGB(8, 20, 44), RGB(56, 189, 248), px(2));
      HPEN cp = CreatePen(PS_SOLID, px(2), RGB(125, 211, 252));
      HGDIOBJ op = SelectObject(dc, cp);
      HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
      const int icx = pill.left + px(32);
      const int icy = pill.top + ph / 2;
      const int ir = px(13);
      Ellipse(dc, icx - ir, icy - ir, icx + ir, icy + ir);
      MoveToEx(dc, icx, icy - px(7), nullptr);
      LineTo(dc, icx, icy);
      LineTo(dc, icx + px(5), icy + px(3));
      if (op) SelectObject(dc, op);
      if (ob) SelectObject(dc, ob);
      DeleteObject(cp);

      RECT lbl_r{pill.left + px(58), pill.top + px(11), pill.right - px(14), pill.top + px(29)};
      DrawPrivacyText(dc, L"Tiempo conectado", lbl_r, px(12), FW_MEDIUM, RGB(186, 230, 253),
                      DT_LEFT | DT_SINGLELINE);
      RECT clk_r{pill.left + px(58), pill.top + px(28), pill.right - px(14), pill.bottom - px(8)};
      DrawPrivacyText(dc, clock_w, clk_r, px(25), FW_BOLD, RGB(255, 255, 255),
                      DT_LEFT | DT_SINGLELINE);
    }

    const int mid_y = rect.top + static_cast<int>(height * 0.45);
    DrawShieldLockWin(dc, cx, mid_y - px(76), px(74), RGB(14, 165, 233), RGB(186, 230, 253));

    if (show_text) {
      RECT tr{rect.left + margin, mid_y - px(20), rect.right - margin, mid_y + px(30)};
      DrawPrivacyText(dc, custom_text_w, tr, px(38), FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
    }
    if (show_text || (show_tech && !tech_w.empty())) {
      RECT sr{rect.left + margin, mid_y + px(32), rect.right - margin, mid_y + px(72)};
      DrawPrivacyText(dc, subtitle_w, sr, px(17), FW_MEDIUM, RGB(226, 232, 240), DT_CENTER | DT_WORDBREAK);
    }

    if (allow_local_unlock) {
      draw_shortcut_box(mid_y + px(84), (std::min)(width - margin * 2, px(510)),
                        RGB(7, 23, 52), RGB(56, 189, 248), RGB(10, 28, 62), RGB(125, 211, 252));
    }

    draw_bottom_pill(L"Sesión segura", RGB(6, 28, 36), RGB(16, 185, 129), RGB(52, 211, 153));
  }

  RestoreDC(dc, saved);
  return true;
}

}  // namespace crossdesk
