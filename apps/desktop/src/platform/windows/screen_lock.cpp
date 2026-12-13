/*
 * @Author: DI JUNKUN
 * @Date: 2026-10-25
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "screen_lock.h"
#include "service/interactive_desktop.h"

#include <windows.h>
#include <wtsapi32.h>
#ifdef _MSC_VER
#pragma comment(lib, "wtsapi32.lib")
#endif

#include "rd_log.h"

namespace crossdesk {

ScreenLockState QueryScreenLock() {
  std::string reason;
  if (IsCurrentSessionUnlocked(&reason)) return ScreenLockState::unlocked;
  return reason.rfind("session_not_unlocked", 0) == 0 ? ScreenLockState::locked
                                                     : ScreenLockState::unknown;
}

bool LockScreen() {
  if (LockWorkStation()) return true;
  const DWORD direct_err = GetLastError();
  LOG_WARN("LockWorkStation direct failed ({}), trying interactive user session fallback",
           direct_err);

  // Fallback for Windows Service / Session 0 / elevated host: spawn
  // rundll32.exe user32.dll,LockWorkStation inside the active user session.
  DWORD target_session = WTSGetActiveConsoleSessionId();
  if (target_session == 0xFFFFFFFFu) {
    PWTS_SESSION_INFOW sessions = nullptr;
    DWORD count = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
      for (DWORD i = 0; i < count; ++i) {
        if (sessions[i].State == WTSActive && sessions[i].SessionId != 0) {
          target_session = sessions[i].SessionId;
          break;
        }
      }
      WTSFreeMemory(sessions);
    }
  }
  if (target_session != 0xFFFFFFFFu) {
    HANDLE user_token = nullptr;
    if (WTSQueryUserToken(target_session, &user_token)) {
      HANDLE dup_token = nullptr;
      if (DuplicateTokenEx(user_token, MAXIMUM_ALLOWED, nullptr,
                           SecurityIdentification, TokenPrimary, &dup_token)) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");
        PROCESS_INFORMATION pi{};
        wchar_t cmd[] = L"C:\\Windows\\System32\\rundll32.exe user32.dll,LockWorkStation";
        const BOOL ok = CreateProcessAsUserW(
            dup_token, nullptr, cmd, nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        if (ok) {
          CloseHandle(pi.hThread);
          CloseHandle(pi.hProcess);
          CloseHandle(dup_token);
          CloseHandle(user_token);
          return true;
        }
        CloseHandle(dup_token);
      }
      CloseHandle(user_token);
    }
    // On RDP sessions where LockWorkStation is a no-op, disconnecting the RDP session locks it.
    if (WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, target_session, FALSE)) {
      return true;
    }
  }
  return false;
}

}  // namespace crossdesk
