#include "features/wallpaper/wallpaper_controller.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <vector>

#include "rd_log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace crossdesk {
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
#elif defined(__APPLE__)
// Minimal valid 1x1 solid black PNG (67 bytes).
constexpr unsigned char kBlackPng[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00,
    0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0x60, 0x60, 0x60, 0x00,
    0x00, 0x00, 0x04, 0x00, 0x01, 0x27, 0x34, 0x27, 0x0A, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};

std::string RunCapture(const char* cmd) {
  FILE* pipe = popen(cmd, "r");
  if (!pipe) return {};
  std::string out;
  char buf[512]{};
  while (fgets(buf, sizeof(buf), pipe) != nullptr) out += buf;
  pclose(pipe);
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return out;
}

void RunOsascript(const std::string& script) {
  const pid_t pid = fork();
  if (pid < 0) return;
  if (pid == 0) {
    execl("/usr/bin/osascript", "osascript", "-e", script.c_str(), nullptr);
    _exit(127);
  }
  int status = 0;
  waitpid(pid, &status, 0);
}

std::string EscapeAppleScript(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    if (c == '\\' || c == '"') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}
#endif

}  // namespace

void WallpaperController::RecoverIfNeeded(const std::filesystem::path& state_dir) {
  std::lock_guard lock(mutex_);
  std::error_code ec;
  if (std::filesystem::exists(state_dir / kStateFilename, ec)) {
    Restore(state_dir);
    hidden_ = false;
  }
}

void WallpaperController::SetHidden(bool hidden, const std::filesystem::path& state_dir) {
  std::lock_guard lock(mutex_);
  if (hidden == hidden_) return;
  if (hidden) {
    ApplyBlack(state_dir);
    hidden_ = true;
  } else {
    Restore(state_dir);
    hidden_ = false;
  }
}

bool WallpaperController::IsHidden() const {
  std::lock_guard lock(mutex_);
  return hidden_;
}

void WallpaperController::ApplyBlack(const std::filesystem::path& state_dir) {
  std::error_code ec;
  std::filesystem::create_directories(state_dir, ec);
  const auto state_path = state_dir / kStateFilename;

#ifdef _WIN32
  if (!std::filesystem::exists(state_path, ec)) {
    wchar_t current[MAX_PATH]{};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, current, 0);
    const COLORREF color = GetSysColor(COLOR_DESKTOP);
    nlohmann::json saved{
        {"wallpaper", WideToUtf8(current)},
        {"color", static_cast<uint32_t>(color)},
    };
    std::ofstream out(state_path, std::ios::binary | std::ios::trunc);
    if (out) out << saved.dump();
  }
  wchar_t empty_path[] = L"";
  SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, empty_path, SPIF_SENDCHANGE);
  int element = COLOR_DESKTOP;
  COLORREF black = RGB(0, 0, 0);
  SetSysColors(1, &element, &black);
  LOG_INFO("WallpaperController: applied solid black desktop background");
#elif defined(__APPLE__)
  const auto black_png = state_dir / "torobyte_black.png";
  if (!std::filesystem::exists(black_png, ec)) {
    std::ofstream png(black_png, std::ios::binary | std::ios::trunc);
    if (png) png.write(reinterpret_cast<const char*>(kBlackPng), sizeof(kBlackPng));
  }
  if (!std::filesystem::exists(state_path, ec)) {
    const std::string current = RunCapture(
        "/usr/bin/osascript -e 'tell application \"System Events\" to get picture of desktop 1' 2>/dev/null");
    nlohmann::json saved{{"wallpaper", current}};
    std::ofstream out(state_path, std::ios::binary | std::ios::trunc);
    if (out) out << saved.dump();
  }
  const std::string esc = EscapeAppleScript(black_png.string());
  RunOsascript(
      "tell application \"System Events\" to tell every desktop to set picture to POSIX file \"" +
      esc + "\"");
  LOG_INFO("WallpaperController: applied solid black macOS desktop background");
#else
  (void)state_path;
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
  SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, wpath.data(), SPIF_SENDCHANGE);
  LOG_INFO("WallpaperController: restored original Windows desktop wallpaper");
#elif defined(__APPLE__)
  const std::string wallpaper = saved.value("wallpaper", std::string{});
  if (!wallpaper.empty()) {
    const std::string esc = EscapeAppleScript(wallpaper);
    RunOsascript(
        "tell application \"System Events\" to tell every desktop to set picture to POSIX file \"" +
        esc + "\"");
    LOG_INFO("WallpaperController: restored original macOS desktop wallpaper");
  }
#endif
}

}  // namespace crossdesk
