#ifndef _CROSSDESK_WALLPAPER_CONTROLLER_H_
#define _CROSSDESK_WALLPAPER_CONTROLLER_H_

#include <filesystem>
#include <mutex>
#include <string>

namespace crossdesk {

// TeamViewer-style desktop wallpaper controller:
// mode 0 = normal (restore original wallpaper)
// mode 1 = solid black background
// mode 2 = custom technician support wallpaper image
class WallpaperController {
 public:
  void RecoverIfNeeded(const std::filesystem::path& state_dir);
  void SetHidden(bool hidden, const std::filesystem::path& state_dir);
  void SetMode(int mode, const std::filesystem::path& state_dir,
               const std::filesystem::path& custom_image_path = {});
  bool IsHidden() const;
  int CurrentMode() const;

 private:
  void SaveOriginalIfNeeded(const std::filesystem::path& state_dir);
  void ApplyBlack(const std::filesystem::path& state_dir);
  void ApplyCustomImage(const std::filesystem::path& state_dir,
                        const std::filesystem::path& custom_image_path);
  void Restore(const std::filesystem::path& state_dir);

  mutable std::mutex mutex_;
  int active_mode_ = 0;
  std::string active_image_path_;
};

}  // namespace crossdesk

#endif  // _CROSSDESK_WALLPAPER_CONTROLLER_H_
