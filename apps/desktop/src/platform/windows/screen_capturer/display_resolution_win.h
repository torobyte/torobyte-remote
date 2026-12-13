/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-11
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _DISPLAY_RESOLUTION_WIN_H_
#define _DISPLAY_RESOLUTION_WIN_H_

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "display_info.h"
#include "display_label.h"
#include <display_resolution.h>

namespace crossdesk {

// Injectable Win32 calls keep mode selection and failure handling testable
// without changing the developer's desktop.
struct WindowsResolutionApi {
  decltype(&EnumDisplaySettingsW) enumerate = &EnumDisplaySettingsW;
  decltype(&ChangeDisplaySettingsExW) change = &ChangeDisplaySettingsExW;
};

inline std::vector<DEVMODEW>
WindowsResolutionModes(const wchar_t *device, const DEVMODEW &current,
                       const WindowsResolutionApi &api = {}) {
  std::map<std::pair<int, int>, DEVMODEW> modes;
  for (DWORD index = 0; index < 16384; ++index) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!api.enumerate(device, index, &mode))
      break;
    if (mode.dmBitsPerPel != current.dmBitsPerPel ||
        (mode.dmDisplayFlags & DM_INTERLACED) || mode.dmPelsWidth > 32768 ||
        mode.dmPelsHeight > 32768 ||
        !ValidDisplayResolution(
            {int(mode.dmPelsWidth), int(mode.dmPelsHeight)}))
      continue;
    // Keep orientation, placement and scaling while choosing the nearest
    // supported refresh rate to the existing desktop mode.
    mode.dmPosition = current.dmPosition;
    mode.dmDisplayOrientation = current.dmDisplayOrientation;
    mode.dmDisplayFixedOutput = current.dmDisplayFixedOutput;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL |
                    DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY |
                    (current.dmFields & (DM_POSITION | DM_DISPLAYORIENTATION |
                                         DM_DISPLAYFIXEDOUTPUT));
    const auto key =
        std::make_pair(int(mode.dmPelsWidth), int(mode.dmPelsHeight));
    const auto found = modes.find(key);
    if (found == modes.end() ||
        std::abs(double(mode.dmDisplayFrequency) - current.dmDisplayFrequency) <
            std::abs(double(found->second.dmDisplayFrequency) -
                     current.dmDisplayFrequency))
      modes[key] = mode;
  }
  std::vector<DEVMODEW> result;
  for (auto it = modes.rbegin(); it != modes.rend(); ++it) {
    result.push_back(it->second);
    if (result.size() == kMaxDisplayResolutionModes)
      break;
  }
  // On headless/VPS virtual display adapters (Hyper-V, KVM/QEMU, RDP, Basic Display),
  // EnumDisplaySettingsW may only report the single active mode even though the driver
  // accepts additional standard modes via CDS_TEST. Probe common desktop resolutions.
  if (result.size() <= 1) {
    // Try raw mode enumeration first (many virtual/VPS adapters hide modes unless EDS_RAWMODE is set).
    for (DWORD index = 0; index < 4096; ++index) {
      DEVMODEW mode{};
      mode.dmSize = sizeof(mode);
      if (!EnumDisplaySettingsExW(device, index, &mode, EDS_RAWMODE)) break;
      if ((mode.dmDisplayFlags & DM_INTERLACED) || mode.dmPelsWidth > 32768 ||
          mode.dmPelsHeight > 32768 ||
          !ValidDisplayResolution({int(mode.dmPelsWidth), int(mode.dmPelsHeight)}))
        continue;
      if (mode.dmBitsPerPel == 0) mode.dmBitsPerPel = current.dmBitsPerPel ? current.dmBitsPerPel : 32;
      mode.dmPosition = current.dmPosition;
      mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL |
                      (current.dmFields & DM_POSITION);
      modes[{int(mode.dmPelsWidth), int(mode.dmPelsHeight)}] = mode;
    }
    static constexpr std::pair<int, int> kVpsFallbackModes[] = {
        {2560, 1440}, {1920, 1200}, {1920, 1080}, {1680, 1050}, {1600, 900},
        {1440, 900},  {1366, 768},  {1280, 1024}, {1280, 800},  {1280, 720},
        {1024, 768}};
    for (const auto& [w, h] : kVpsFallbackModes) {
      if (modes.count({w, h})) continue;
      DEVMODEW probe = current;
      probe.dmPelsWidth = static_cast<DWORD>(w);
      probe.dmPelsHeight = static_cast<DWORD>(h);
      probe.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
      if (api.change(device, &probe, nullptr, CDS_TEST, nullptr) ==
              DISP_CHANGE_SUCCESSFUL ||
          api.change(nullptr, &probe, nullptr, CDS_TEST, nullptr) ==
              DISP_CHANGE_SUCCESSFUL) {
        modes[{w, h}] = probe;
      }
    }
    result.clear();
    for (auto it = modes.rbegin(); it != modes.rend(); ++it) {
      result.push_back(it->second);
      if (result.size() == kMaxDisplayResolutionModes)
        break;
    }
  }
  return result;
}

inline bool ApplyWindowsResolutionMode(const wchar_t *device,
                                       DisplayResolution requested,
                                       const WindowsResolutionApi &api = {}) {
  if (!ValidDisplayResolution(requested))
    return false;
  DEVMODEW current{};
  current.dmSize = sizeof(current);
  if (!api.enumerate(device, ENUM_CURRENT_SETTINGS, &current))
    return false;
  if (current.dmPelsWidth == static_cast<DWORD>(requested.width) &&
      current.dmPelsHeight == static_cast<DWORD>(requested.height))
    return true;

  auto verify_applied = [&]() -> bool {
    for (int attempt = 0; attempt < 5; ++attempt) {
      DEVMODEW applied{};
      applied.dmSize = sizeof(applied);
      if (api.enumerate(device, ENUM_CURRENT_SETTINGS, &applied) &&
          applied.dmPelsWidth == static_cast<DWORD>(requested.width) &&
          applied.dmPelsHeight == static_cast<DWORD>(requested.height)) {
        return true;
      }
      if (attempt < 4) Sleep(40);
    }
    return false;
  };

  auto try_apply = [&](const wchar_t *target_dev, DEVMODEW mode, DWORD flags) -> bool {
    if (api.change(target_dev, &mode, nullptr, flags, nullptr) !=
        DISP_CHANGE_SUCCESSFUL)
      return false;
    return verify_applied();
  };

  auto try_apply_two_step = [&](const wchar_t *target_dev, DEVMODEW mode) -> bool {
    if (api.change(target_dev, &mode, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET,
                   nullptr) != DISP_CHANGE_SUCCESSFUL)
      return false;
    if (api.change(nullptr, nullptr, nullptr, 0, nullptr) != DISP_CHANGE_SUCCESSFUL)
      return false;
    return verify_applied();
  };

  // 1. Try matched enumerated mode first (cleanest on physical displays).
  for (auto mode : WindowsResolutionModes(device, current, api)) {
    if (mode.dmPelsWidth != static_cast<DWORD>(requested.width) ||
        mode.dmPelsHeight != static_cast<DWORD>(requested.height))
      continue;
    if (api.change(device, &mode, nullptr, CDS_TEST, nullptr) ==
            DISP_CHANGE_SUCCESSFUL &&
        (try_apply(device, mode, 0) || try_apply_two_step(device, mode)))
      return true;
  }

  // 2. Fallback for VPS / Hyper-V / KVM / RDP / virtual display adapters:
  // strip frequency/flags/position and apply minimal DM_PELSWIDTH|DM_PELSHEIGHT.
  DEVMODEW minimal{};
  minimal.dmSize = sizeof(minimal);
  minimal.dmPelsWidth = static_cast<DWORD>(requested.width);
  minimal.dmPelsHeight = static_cast<DWORD>(requested.height);
  minimal.dmBitsPerPel = current.dmBitsPerPel ? current.dmBitsPerPel : 32;
  minimal.dmPosition = current.dmPosition;
  minimal.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL |
                     (current.dmFields & DM_POSITION);
  if (try_apply(device, minimal, 0) ||
      try_apply_two_step(device, minimal) ||
      try_apply(device, minimal, CDS_RESET) ||
      try_apply(device, minimal, CDS_UPDATEREGISTRY) ||
      try_apply(device, minimal, CDS_UPDATEREGISTRY | CDS_RESET) ||
      try_apply(nullptr, minimal, 0) ||
      try_apply_two_step(nullptr, minimal) ||
      try_apply(nullptr, minimal, CDS_UPDATEREGISTRY | CDS_RESET)) {
    return true;
  }

  // 3. Final attempt: width/height only without bpp/position constraint.
  minimal.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
  if (try_apply(device, minimal, 0) ||
      try_apply_two_step(device, minimal) ||
      try_apply(device, minimal, CDS_UPDATEREGISTRY | CDS_RESET) ||
      try_apply(nullptr, minimal, 0) ||
      try_apply_two_step(nullptr, minimal) ||
      try_apply(nullptr, minimal, CDS_UPDATEREGISTRY | CDS_RESET)) {
    return true;
  }

  api.change(device, &current, nullptr, 0, nullptr);
  return false;
}

inline bool WindowsResolutionDeviceKey(const std::wstring &device,
                                       std::string &key) {
  DISPLAY_DEVICEW target{};
  target.cb = sizeof(target);
  if (EnumDisplayDevicesW(device.c_str(), 0, &target,
                          EDD_GET_DEVICE_INTERFACE_NAME) &&
      target.DeviceID[0]) {
    key = WideToUtf8(device) + "|" + WideToUtf8(target.DeviceID);
    return true;
  }
  // Virtual / VPS / RDP display adapters often do not expose a PnP monitor
  // interface name; fall back to the adapter device identity so resolution
  // switching still works on Windows Server VPS hosts.
  target = {};
  target.cb = sizeof(target);
  if (EnumDisplayDevicesW(device.c_str(), 0, &target, 0) &&
      target.DeviceID[0]) {
    key = WideToUtf8(device) + "|" + WideToUtf8(target.DeviceID);
    return true;
  }
  if (!device.empty()) {
    key = WideToUtf8(device) + "|virtual";
    return true;
  }
  return false;
}

inline bool ResolveWindowsResolutionDisplay(const DisplayInfo &display,
                                            std::wstring &device,
                                            std::string &key) {
  if (display.width <= 0 || display.height <= 0)
    return false;
  MONITORINFOEXW monitor{};
  monitor.cbSize = sizeof(monitor);
  if (display.handle &&
      GetMonitorInfoW(static_cast<HMONITOR>(display.handle), &monitor)) {
    if (GetDisplayLabel(monitor.szDevice) != display.name)
      return false;
    device = monitor.szDevice;
  } else {
    // A mode change can invalidate HMONITOR before capture publishes its new
    // geometry. Resolve the same native output; the interface key below still
    // protects change requests against a different monitor occupying the slot.
    for (DWORD index = 0; index < 256; ++index) {
      DISPLAY_DEVICEW adapter{};
      adapter.cb = sizeof(adapter);
      if (!EnumDisplayDevicesW(nullptr, index, &adapter, 0))
        break;
      if ((adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
          GetDisplayLabel(adapter.DeviceName) == display.name) {
        device = adapter.DeviceName;
        break;
      }
    }
    if (device.empty()) {
      // Fallback to primary attached display on VPS/virtual display hosts where
      // monitor label formatting may differ from display.name.
      for (DWORD index = 0; index < 32; ++index) {
        DISPLAY_DEVICEW adapter{};
        adapter.cb = sizeof(adapter);
        if (!EnumDisplayDevicesW(nullptr, index, &adapter, 0)) break;
        if (adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) {
          device = adapter.DeviceName;
          break;
        }
      }
      if (device.empty()) return false;
    }
  }
  return WindowsResolutionDeviceKey(device, key);
}

inline bool SameWindowsResolutionMode(const DEVMODEW &mode,
                                      const DEVMODEW &original) {
  return mode.dmPelsWidth == original.dmPelsWidth &&
         mode.dmPelsHeight == original.dmPelsHeight &&
         mode.dmBitsPerPel == original.dmBitsPerPel &&
         mode.dmDisplayFrequency == original.dmDisplayFrequency &&
         mode.dmDisplayFlags == original.dmDisplayFlags &&
         (!(original.dmFields & DM_DISPLAYORIENTATION) ||
          mode.dmDisplayOrientation == original.dmDisplayOrientation) &&
         (!(original.dmFields & DM_DISPLAYFIXEDOUTPUT) ||
          mode.dmDisplayFixedOutput == original.dmDisplayFixedOutput);
}

inline std::function<bool()> CaptureWindowsDisplayResolution(
    const std::vector<DisplayInfo> &displays,
    const DisplayResolutionChange &change,
    const WindowsResolutionApi &api = {}) {
  if (change.display_id < 0 || change.display_id >= int(displays.size()))
    return {};
  std::wstring device;
  std::string key;
  if (!ResolveWindowsResolutionDisplay(displays[change.display_id], device, key) ||
      key != change.display_key)
    return {};
  DEVMODEW original{};
  original.dmSize = sizeof(original);
  if (!api.enumerate(device.c_str(), ENUM_CURRENT_SETTINGS, &original)) return {};
  return [device, key, original, api] {
    std::string current_key;
    // Resolve the native output, not a capture slot or stale HMONITOR. Never
    // apply a saved mode to a different monitor plugged into the same output.
    if (!WindowsResolutionDeviceKey(device, current_key) || current_key != key)
      return false;
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!api.enumerate(device.c_str(), ENUM_CURRENT_SETTINGS, &current)) return false;
    if (SameWindowsResolutionMode(current, original)) return true;
    auto mode = original;
    if (api.change(device.c_str(), &mode, nullptr, CDS_TEST, nullptr) !=
            DISP_CHANGE_SUCCESSFUL ||
        api.change(device.c_str(), &mode, nullptr, 0, nullptr) !=
            DISP_CHANGE_SUCCESSFUL)
      return false;
    return api.enumerate(device.c_str(), ENUM_CURRENT_SETTINGS, &current) &&
           SameWindowsResolutionMode(current, original);
  };
}

inline std::vector<DisplayResolutionInfo>
QueryWindowsDisplayResolutions(const std::vector<DisplayInfo> &displays) {
  std::vector<DisplayResolutionInfo> result;
  for (int index = 0;
       index < int(displays.size()) && index < kMaxResolutionDisplays;
       ++index) {
    DisplayResolutionInfo info;
    info.display_id = index;
    std::wstring device;
    if (!ResolveWindowsResolutionDisplay(displays[index], device,
                                         info.display_key))
      continue;
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &current))
      continue;
    info.current = {int(current.dmPelsWidth), int(current.dmPelsHeight)};
    if (!ValidDisplayResolution(info.current))
      continue;
    for (const auto &mode : WindowsResolutionModes(device.c_str(), current))
      info.modes.push_back({int(mode.dmPelsWidth), int(mode.dmPelsHeight)});
    result.push_back(std::move(info));
  }
  return result;
}

inline bool
ApplyWindowsDisplayResolution(const std::vector<DisplayInfo> &displays,
                              const DisplayResolutionChange &change) {
  if (change.display_id < 0 || change.display_id >= int(displays.size()))
    return false;
  std::wstring device;
  std::string key;
  if (!ResolveWindowsResolutionDisplay(displays[change.display_id], device,
                                       key) ||
      key != change.display_key)
    return false;
  return ApplyWindowsResolutionMode(device.c_str(), change.resolution);
}

} // namespace crossdesk

#endif
