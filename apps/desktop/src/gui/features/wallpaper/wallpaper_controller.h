#ifndef CROSSDESK_GUI_WALLPAPER_CONTROLLER_H_
#define CROSSDESK_GUI_WALLPAPER_CONTROLLER_H_

#include <filesystem>
#include <mutex>
#include <string>

namespace crossdesk {

// TeamViewer-style desktop wallpaper hider (solid black background while controlled,
// automatically restoring the original wallpaper on disconnect or restart).
class WallpaperController {
 public:
  void RecoverIfNeeded(const std::filesystem::path& state_dir);
  void SetHidden(bool hidden, const std::filesystem::path& state_dir);
  bool IsHidden() const;

 private:
  void ApplyBlack(const std::filesystem::path& state_dir);
  void Restore(const std::filesystem::path& state_dir);

  mutable std::mutex mutex_;
  bool hidden_ = false;
};

}  // namespace crossdesk

#endif
