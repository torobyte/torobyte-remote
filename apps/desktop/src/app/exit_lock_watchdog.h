#ifndef TOROBYTE_EXIT_LOCK_WATCHDOG_H_
#define TOROBYTE_EXIT_LOCK_WATCHDOG_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "config_center.h"
#include "path_manager.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
extern char** environ;
#else
#include <signal.h>
#include <spawn.h>
#include <unistd.h>
extern char** environ;
#endif

namespace crossdesk {
namespace exit_lock {

inline std::filesystem::path AuthorizedExitFlagPath() {
  PathManager paths("CrossDesk");
  return paths.GetCachePath() / "exit_authorized.flag";
}

inline void ClearAuthorizedExitFlag() {
  std::error_code ec;
  std::filesystem::remove(AuthorizedExitFlagPath(), ec);
}

inline void MarkAuthorizedExit() {
  std::error_code ec;
  const auto flag = AuthorizedExitFlagPath();
  std::filesystem::create_directories(flag.parent_path(), ec);
  std::ofstream out(flag, std::ios::trunc);
  if (out) {
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    out << now << "\n";
  }
}

inline bool ConsumeAuthorizedExitFlag() {
  std::error_code ec;
  const auto flag = AuthorizedExitFlagPath();
  if (!std::filesystem::is_regular_file(flag, ec)) return false;
  int64_t ts = 0;
  {
    std::ifstream in(flag);
    in >> ts;
  }
  std::filesystem::remove(flag, ec);
  const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  return ts > 0 && (now - ts) <= 30 && (ts - now) <= 30;
}

inline std::string CurrentExecutablePath() {
#ifdef _WIN32
  wchar_t buf[MAX_PATH * 2]{};
  DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (len == 0) return {};
  int utf8_len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
  if (utf8_len <= 0) return {};
  std::string out(static_cast<size_t>(utf8_len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), utf8_len, nullptr, nullptr);
  return out;
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  if (size == 0) return {};
  std::string out(size, '\0');
  if (_NSGetExecutablePath(out.data(), &size) != 0) return {};
  out.resize(std::strlen(out.c_str()));
  return out;
#else
  char buf[4096]{};
  ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (len <= 0) return {};
  return std::string(buf, static_cast<size_t>(len));
#endif
}

inline void EnsureWatchdogSpawned() {
  static std::atomic<bool> spawned{false};
  if (spawned.exchange(true)) return;
  ClearAuthorizedExitFlag();
  const std::string exe = CurrentExecutablePath();
  if (exe.empty()) return;
#ifdef _WIN32
  const DWORD pid = GetCurrentProcessId();
  int wlen = MultiByteToWideChar(CP_UTF8, 0, exe.c_str(), -1, nullptr, 0);
  if (wlen <= 0) return;
  std::wstring wexe(static_cast<size_t>(wlen - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, exe.c_str(), -1, wexe.data(), wlen);
  std::wstring cmd = L"\"" + wexe + L"\" --exit-watchdog " + std::to_wstring(pid);
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(wexe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                     CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
#else
  const std::string pid_str = std::to_string(static_cast<long long>(getpid()));
  std::string arg0 = exe;
  std::string arg1 = "--exit-watchdog";
  std::string arg2 = pid_str;
  char* argv[] = {arg0.data(), arg1.data(), arg2.data(), nullptr};
  pid_t child = 0;
  posix_spawn(&child, exe.c_str(), nullptr, nullptr, argv, environ);
#endif
}

inline int RunWatchdogLoop(int64_t target_pid) {
  if (target_pid <= 0) return 0;
#ifdef _WIN32
  HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(target_pid));
  if (proc) {
    WaitForSingleObject(proc, INFINITE);
    CloseHandle(proc);
  }
#else
  while (kill(static_cast<pid_t>(target_pid), 0) == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  }
#endif
  // Brief grace period to let authorized-exit flag flush to disk.
  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  if (ConsumeAuthorizedExitFlag()) {
    return 0;
  }
  PathManager paths("CrossDesk");
  ConfigCenter cfg((paths.GetCachePath() / "config.ini").string(),
                   ConfigCenter::LoadMode::ReadOnly);
  if (!cfg.IsExitLockEnabled()) {
    return 0;
  }
  // Relaunch Torobyte Remoto automatically after a force-kill.
  const std::string exe = CurrentExecutablePath();
  if (exe.empty()) return 0;
#ifdef _WIN32
  int wlen = MultiByteToWideChar(CP_UTF8, 0, exe.c_str(), -1, nullptr, 0);
  if (wlen > 0) {
    std::wstring wexe(static_cast<size_t>(wlen - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, exe.c_str(), -1, wexe.data(), wlen);
    std::wstring cmd = L"\"" + wexe + L"\" --autostart";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(wexe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
    }
  }
#else
  std::string arg0 = exe;
  std::string arg1 = "--autostart";
  char* argv[] = {arg0.data(), arg1.data(), nullptr};
  pid_t child = 0;
  posix_spawn(&child, exe.c_str(), nullptr, nullptr, argv, environ);
#endif
  return 0;
}

}  // namespace exit_lock
}  // namespace crossdesk

#endif  // TOROBYTE_EXIT_LOCK_WATCHDOG_H_
