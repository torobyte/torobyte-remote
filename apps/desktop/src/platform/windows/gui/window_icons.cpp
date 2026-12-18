#include "window_icons.h"

#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace crossdesk {
namespace {

constexpr UINT_PTR kIconSubclassId = 1;
std::mutex g_custom_ico_mutex;
std::wstring g_custom_ico_path;

std::wstring GetCustomIcoPath() {
  std::lock_guard<std::mutex> lock(g_custom_ico_mutex);
  return g_custom_ico_path;
}

bool WritePngAsIco(const std::filesystem::path& png_path,
                   const std::filesystem::path& ico_path) {
  std::ifstream in(png_path, std::ios::binary);
  if (!in) return false;
  std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
  if (png.size() < 24 || png[0] != 0x89 || png[1] != 'P' || png[2] != 'N' ||
      png[3] != 'G') {
    return false;
  }
  const uint32_t w = (uint32_t(png[16]) << 24) | (uint32_t(png[17]) << 16) |
                     (uint32_t(png[18]) << 8) | uint32_t(png[19]);
  const uint32_t h = (uint32_t(png[20]) << 24) | (uint32_t(png[21]) << 16) |
                     (uint32_t(png[22]) << 8) | uint32_t(png[23]);
  const uint32_t sz = static_cast<uint32_t>(png.size());
  uint8_t hdr[22]{};
  // ICONDIR: reserved(2)=0, type(2)=1(ICO), count(2)=1
  hdr[2] = 1;
  hdr[4] = 1;
  // ICONDIRENTRY: w(1), h(1), colorCount(1), reserved(1), planes(2)=1, bpp(2)=32, size(4), offset(4)=22
  hdr[6] = (w >= 256) ? 0 : static_cast<uint8_t>(w);
  hdr[7] = (h >= 256) ? 0 : static_cast<uint8_t>(h);
  hdr[10] = 1;
  hdr[12] = 32;
  hdr[14] = static_cast<uint8_t>(sz & 0xFF);
  hdr[15] = static_cast<uint8_t>((sz >> 8) & 0xFF);
  hdr[16] = static_cast<uint8_t>((sz >> 16) & 0xFF);
  hdr[17] = static_cast<uint8_t>((sz >> 24) & 0xFF);
  hdr[18] = 22;

  std::ofstream out(ico_path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
  out.write(reinterpret_cast<const char*>(png.data()),
            static_cast<std::streamsize>(png.size()));
  return out.good();
}

void UpdateShortcutIconIfExists(const std::filesystem::path& lnk_path,
                                const std::wstring& ico_path) {
  std::error_code ec;
  if (!std::filesystem::exists(lnk_path, ec)) return;
  IShellLinkW* psl = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IShellLinkW, reinterpret_cast<void**>(&psl))) ||
      !psl) {
    return;
  }
  IPersistFile* ppf = nullptr;
  if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile,
                                    reinterpret_cast<void**>(&ppf))) &&
      ppf) {
    if (SUCCEEDED(ppf->Load(lnk_path.wstring().c_str(), STGM_READWRITE))) {
      psl->SetIconLocation(ico_path.c_str(), 0);
      ppf->Save(lnk_path.wstring().c_str(), TRUE);
    }
    ppf->Release();
  }
  psl->Release();
}

struct WindowIcons {
  HICON small_icon = nullptr;
  HICON large_icon = nullptr;

  ~WindowIcons() {
    if (small_icon) DestroyIcon(small_icon);
    if (large_icon) DestroyIcon(large_icon);
  }

  bool Load(UINT dpi) {
    const int cx_sm = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    const int cy_sm = GetSystemMetricsForDpi(SM_CYSMICON, dpi);
    const int cx_lg = GetSystemMetricsForDpi(SM_CXICON, dpi);
    const int cy_lg = GetSystemMetricsForDpi(SM_CYICON, dpi);
    const std::wstring custom = GetCustomIcoPath();
    if (!custom.empty()) {
      small_icon = static_cast<HICON>(LoadImageW(
          nullptr, custom.c_str(), IMAGE_ICON, cx_sm, cy_sm, LR_LOADFROMFILE));
      large_icon = static_cast<HICON>(LoadImageW(
          nullptr, custom.c_str(), IMAGE_ICON, cx_lg, cy_lg, LR_LOADFROMFILE));
      if (small_icon && large_icon) return true;
      if (small_icon) { DestroyIcon(small_icon); small_icon = nullptr; }
      if (large_icon) { DestroyIcon(large_icon); large_icon = nullptr; }
    }
    const HMODULE module = GetModuleHandleW(nullptr);
    small_icon = static_cast<HICON>(LoadImageW(
        module, L"IDI_ICON1", IMAGE_ICON, cx_sm, cy_sm, 0));
    large_icon = static_cast<HICON>(LoadImageW(
        module, L"IDI_ICON1", IMAGE_ICON, cx_lg, cy_lg, 0));
    return small_icon && large_icon;
  }

  void Apply(HWND window) const {
    // Do not destroy the replaced handles: Slint/winit owns those images.
    SendMessageW(window, WM_SETICON, ICON_SMALL,
                 reinterpret_cast<LPARAM>(small_icon));
    SendMessageW(window, WM_SETICON, ICON_BIG,
                 reinterpret_cast<LPARAM>(large_icon));
  }
};

LRESULT CALLBACK IconSubclassProc(HWND window, UINT message, WPARAM wparam,
                                  LPARAM lparam, UINT_PTR subclass_id,
                                  DWORD_PTR reference_data) {
  auto* icons = reinterpret_cast<WindowIcons*>(reference_data);
  if (message == WM_SETICON) {
    // Slint supplies the same PNG for both sizes, including during deferred
    // window initialization. Keep using the matching frames from our ICO.
    if (wparam == ICON_SMALL) {
      lparam = reinterpret_cast<LPARAM>(icons->small_icon);
    } else if (wparam == ICON_BIG) {
      lparam = reinterpret_cast<LPARAM>(icons->large_icon);
    }
    return DefSubclassProc(window, message, wparam, lparam);
  }
  if (message == WM_DPICHANGED) {
    WindowIcons next;
    if (next.Load(HIWORD(wparam))) {
      std::swap(icons->small_icon, next.small_icon);
      std::swap(icons->large_icon, next.large_icon);
      icons->Apply(window);
      // 'next' releases the previous pair only after both were replaced.
    }
  }
  if (message == WM_NCDESTROY) {
    const LRESULT result = DefSubclassProc(window, message, wparam, lparam);
    RemoveWindowSubclass(window, IconSubclassProc, subclass_id);
    delete icons;
    return result;
  }
  return DefSubclassProc(window, message, wparam, lparam);
}

}  // namespace

bool ConfigureWindowsWindowIcons(HWND window) {
  if (!window) {
    return false;
  }
  DWORD_PTR existing = 0;
  if (GetWindowSubclass(window, IconSubclassProc, kIconSubclassId, &existing)) {
    return true;
  }
  auto icons = std::make_unique<WindowIcons>();
  const UINT dpi = GetDpiForWindow(window);
  if (!dpi || !icons->Load(dpi) ||
      !SetWindowSubclass(window, IconSubclassProc, kIconSubclassId,
                         reinterpret_cast<DWORD_PTR>(icons.get()))) {
    return false;
  }
  // The subclass owns the pair until WM_NCDESTROY, even if Slint hides and
  // recreates its native window while the component itself stays alive.
  auto* installed = icons.release();
  installed->Apply(window);
  return true;
}

bool ApplyWindowsCustomAppIcon(HWND window, const std::string& png_path) {
  if (png_path.empty()) return false;
  const std::filesystem::path src(png_path);
  const std::filesystem::path ico = src.parent_path() / L"brand_app_icon.ico";
  if (!WritePngAsIco(src, ico)) return false;
  {
    std::lock_guard<std::mutex> lock(g_custom_ico_mutex);
    g_custom_ico_path = ico.wstring();
  }
  if (window) {
    DWORD_PTR existing = 0;
    if (GetWindowSubclass(window, IconSubclassProc, kIconSubclassId, &existing) &&
        existing) {
      auto* icons = reinterpret_cast<WindowIcons*>(existing);
      const UINT dpi = GetDpiForWindow(window);
      WindowIcons next;
      if (dpi && next.Load(dpi)) {
        std::swap(icons->small_icon, next.small_icon);
        std::swap(icons->large_icon, next.large_icon);
        icons->Apply(window);
      }
    } else {
      ConfigureWindowsWindowIcons(window);
    }
  }
  // Refresh user Desktop & Start Menu shortcuts if present
  PWSTR desktop = nullptr;
  PWSTR programs = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop)) && desktop) {
    UpdateShortcutIconIfExists(std::filesystem::path(desktop) / L"Torobyte Remoto.lnk", ico.wstring());
    CoTaskMemFree(desktop);
  }
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs)) && programs) {
    UpdateShortcutIconIfExists(std::filesystem::path(programs) / L"Torobyte Remoto.lnk", ico.wstring());
    CoTaskMemFree(programs);
  }
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  return true;
}

}  // namespace crossdesk
