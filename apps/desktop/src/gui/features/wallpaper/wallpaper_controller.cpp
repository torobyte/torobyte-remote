#include "features/wallpaper/wallpaper_controller.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>

#include "rd_log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace crossdesk {

#ifdef __APPLE__
std::string MacGetDesktopWallpaperPath();
bool MacSetDesktopWallpaperPath(const std::string& file_path);
#endif

namespace {

constexpr const char* kStateFilename = "torobyte_saved_wallpaper.json";

#ifdef _WIN32
std::string WideToUtf8(const wchar_t* wide) {
  if (!wide || !*wide) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) return {};
  std::string out(static_cast<size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring Utf8ToWide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), needed);
  return out;
}

void WriteSolidBlackBmp(const std::filesystem::path& bmp_path) {
  // Valid 16x16 24-bit uncompressed BMP (all black pixels).
  constexpr uint32_t kW = 16, kH = 16;
  constexpr uint32_t kRowSize = kW * 3;
  constexpr uint32_t kImgSize = kRowSize * kH;
  constexpr uint32_t kFileSize = 54 + kImgSize;
  std::vector<uint8_t> buf(kFileSize, 0);
  buf[0] = 'B'; buf[1] = 'M';
  buf[2] = kFileSize & 0xFF; buf[3] = (kFileSize >> 8) & 0xFF;
  buf[4] = (kFileSize >> 16) & 0xFF; buf[5] = (kFileSize >> 24) & 0xFF;
  buf[10] = 54;
  buf[14] = 40;
  buf[18] = kW; buf[22] = kH;
  buf[26] = 1; buf[28] = 24;
  buf[34] = kImgSize & 0xFF; buf[35] = (kImgSize >> 8) & 0xFF;
  std::ofstream out(bmp_path, std::ios::binary | std::ios::trunc);
  if (out) out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
}
#elif defined(__APPLE__)
// Minimal valid 1x1 solid black PNG (67 bytes).
constexpr unsigned char kBlackPng[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00,
    0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0x60, 0x60, 0x60, 0x00,
    0x00, 0x00, 0x04, 0x00, 0x01, 0x27, 0x34, 0x27, 0x0A, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
#endif

}  // namespace

void WallpaperController::RecoverIfNeeded(const std::filesystem::path& state_dir) {
  std::lock_guard lock(mutex_);
  std::error_code ec;
  if (std::filesystem::exists(state_dir / kStateFilename, ec)) {
    Restore(state_dir);
    active_mode_ = 0;
    active_image_path_.clear();
  }
}

void WallpaperController::SetHidden(bool hidden, const std::filesystem::path& state_dir) {
  SetMode(hidden ? 1 : 0, state_dir);
}

void WallpaperController::SetMode(int mode, const std::filesystem::path& state_dir,
                                  const std::filesystem::path& custom_image_path) {
  std::lock_guard lock(mutex_);
  if (mode < 0 || mode > 2) mode = 0;
  const std::string img_str = custom_image_path.string();
  if (mode == active_mode_ && (mode != 2 || img_str == active_image_path_)) {
    return;
  }
  if (mode == 0) {
    Restore(state_dir);
    active_mode_ = 0;
    active_image_path_.clear();
  } else if (mode == 2 && !img_str.empty() && std::filesystem::exists(custom_image_path)) {
    ApplyCustomImage(state_dir, custom_image_path);
    active_mode_ = 2;
    active_image_path_ = img_str;
  } else {
    ApplyBlack(state_dir);
    active_mode_ = 1;
    active_image_path_.clear();
  }
}

bool WallpaperController::IsHidden() const {
  std::lock_guard lock(mutex_);
  return active_mode_ != 0;
}

int WallpaperController::CurrentMode() const {
  std::lock_guard lock(mutex_);
  return active_mode_;
}

void WallpaperController::SaveOriginalIfNeeded(const std::filesystem::path& state_dir) {
  std::error_code ec;
  std::filesystem::create_directories(state_dir, ec);
  const auto state_path = state_dir / kStateFilename;
  if (std::filesystem::exists(state_path, ec)) return;

#ifdef _WIN32
  wchar_t current[MAX_PATH]{};
  SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, current, 0);
  const COLORREF color = GetSysColor(COLOR_DESKTOP);
  nlohmann::json saved{
      {"wallpaper", WideToUtf8(current)},
      {"color", static_cast<uint32_t>(color)},
  };
  std::ofstream out(state_path, std::ios::binary | std::ios::trunc);
  if (out) out << saved.dump();
#elif defined(__APPLE__)
  const std::string current = MacGetDesktopWallpaperPath();
  nlohmann::json saved{{"wallpaper", current}};
  std::ofstream out(state_path, std::ios::binary | std::ios::trunc);
  if (out) out << saved.dump();
#else
  (void)state_path;
#endif
}

void WallpaperController::ApplyBlack(const std::filesystem::path& state_dir) {
  SaveOriginalIfNeeded(state_dir);
  std::error_code ec;
#ifdef _WIN32
  const auto black_bmp = state_dir / "torobyte_black.bmp";
  if (!std::filesystem::exists(black_bmp, ec)) {
    WriteSolidBlackBmp(black_bmp);
  }
  int element = COLOR_DESKTOP;
  COLORREF black = RGB(0, 0, 0);
  SetSysColors(1, &element, &black);
  std::wstring wpath = Utf8ToWide(black_bmp.string());
  SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, wpath.data(),
                        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
  LOG_INFO("WallpaperController: applied solid black Windows desktop wallpaper");
#elif defined(__APPLE__)
  const auto black_png = state_dir / "torobyte_black.png";
  if (!std::filesystem::exists(black_png, ec)) {
    std::ofstream png(black_png, std::ios::binary | std::ios::trunc);
    if (png) png.write(reinterpret_cast<const char*>(kBlackPng), sizeof(kBlackPng));
  }
  MacSetDesktopWallpaperPath(black_png.string());
  LOG_INFO("WallpaperController: applied solid black macOS desktop wallpaper");
#endif
}

void WallpaperController::ApplyCustomImage(const std::filesystem::path& state_dir,
                                           const std::filesystem::path& custom_image_path) {
  SaveOriginalIfNeeded(state_dir);
#ifdef _WIN32
  std::wstring wpath = Utf8ToWide(custom_image_path.string());
  SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, wpath.data(),
                        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
  LOG_INFO("WallpaperController: applied custom support wallpaper on Windows");
#elif defined(__APPLE__)
  MacSetDesktopWallpaperPath(custom_image_path.string());
  LOG_INFO("WallpaperController: applied custom support wallpaper on macOS");
#else
  (void)custom_image_path;
#endif
}

void WallpaperController::Restore(const std::filesystem::path& state_dir) {
  const auto state_path = state_dir / kStateFilename;
  std::error_code ec;
  if (!std::filesystem::exists(state_path, ec)) return;
  nlohmann::json saved;
  {
    std::ifstream in(state_path, std::ios::binary);
    if (in) {
      saved = nlohmann::json::parse(in, nullptr, false);
    }
  }
  std::filesystem::remove(state_path, ec);
  if (!saved.is_object()) return;

#ifdef _WIN32
  const std::string wallpaper = saved.value("wallpaper", std::string{});
  const uint32_t color_val = saved.value("color", uint32_t{0});
  int element = COLOR_DESKTOP;
  COLORREF color = static_cast<COLORREF>(color_val);
  SetSysColors(1, &element, &color);
  std::wstring wpath = Utf8ToWide(wallpaper);
  SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, wpath.data(),
                        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
  LOG_INFO("WallpaperController: restored original Windows desktop wallpaper");
#elif defined(__APPLE__)
  const std::string wallpaper = saved.value("wallpaper", std::string{});
  if (!wallpaper.empty()) {
    MacSetDesktopWallpaperPath(wallpaper);
    LOG_INFO("WallpaperController: restored original macOS desktop wallpaper");
  }
#endif
}

}  // namespace crossdesk
