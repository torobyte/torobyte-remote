#ifndef CROSSDESK_WINDOWS_WINDOW_ICONS_H_
#define CROSSDESK_WINDOWS_WINDOW_ICONS_H_

#include <windows.h>
#include <string>

namespace crossdesk {

// Call on the window's UI thread once its native handle exists. Repeated calls
// are harmless. Icons follow DPI changes and are released with the window.
bool ConfigureWindowsWindowIcons(HWND window);

// Wraps a downloaded PNG branding icon into a local .ico, applies it to the
// window (and future windows), and updates Torobyte desktop/Start Menu shortcuts.
bool ApplyWindowsCustomAppIcon(HWND window, const std::string& png_path);

}  // namespace crossdesk

#endif  // CROSSDESK_WINDOWS_WINDOW_ICONS_H_
