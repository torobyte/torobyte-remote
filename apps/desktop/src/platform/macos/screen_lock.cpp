/*
 * @Author: DI JUNKUN
 * @Date: 2026-10-25
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "screen_lock.h"

#include <cstdlib>
#include <dlfcn.h>
#include <ApplicationServices/ApplicationServices.h>

#include "rd_log.h"

namespace crossdesk {

ScreenLockState QueryScreenLock() {
  const auto session = CGSessionCopyCurrentDictionary();
  if (!session) return ScreenLockState::unknown;
  const auto console = CFDictionaryGetValue(session, kCGSessionOnConsoleKey);
  const auto locked = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
  const auto state = locked == kCFBooleanTrue ? ScreenLockState::locked
      : console == kCFBooleanTrue ? ScreenLockState::unlocked : ScreenLockState::unknown;
  CFRelease(session);
  return state;
}

bool LockScreen() {
  // macOS has no public immediate-lock API. Resolve login.framework at
  // runtime so an OS without this private entry point fails gracefully.
  static void* framework = dlopen(
      "/System/Library/PrivateFrameworks/login.framework/login",
      RTLD_LAZY | RTLD_LOCAL);
  using LockScreenFunction = int (*)();
  static const auto lock = framework
      ? reinterpret_cast<LockScreenFunction>(
            dlsym(framework, "SACLockScreenImmediate"))
      : nullptr;
  if (lock) {
    const int result = lock();
    if (result == 0) return true;
    LOG_WARN("SACLockScreenImmediate failed ({}), trying fallbacks", result);
  }
  if (std::system("\"/System/Library/CoreServices/Menu Extras/User.menu/Contents/Resources/CGSession\" -suspend >/dev/null 2>&1") == 0) {
    return true;
  }
  if (std::system("/usr/bin/pmset displaysleepnow >/dev/null 2>&1") == 0) {
    return true;
  }
  LOG_WARN("macOS screen lock request failed across all methods");
  return false;
}

}  // namespace crossdesk
