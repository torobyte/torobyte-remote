#ifndef CROSSDESK_GUI_REMOTE_PRINT_MANAGER_H_
#define CROSSDESK_GUI_REMOTE_PRINT_MANAGER_H_

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace crossdesk {

class RemotePrintManager {
 public:
  static constexpr std::string_view kWirePrefix = "__torobyte_print__";
  static constexpr const char* kVirtualPrinterName = "Torobyte Remote Printer";

  enum class PrintMode {
    DefaultPrinter = 0,
    PreviewDialog = 1,
    SpecificPrinter = 2,
  };

  static bool IsRemotePrintFile(std::string_view filename);
  static std::string DisplayJobName(std::string_view wire_name);
  static std::filesystem::path SpoolDirectory();
  static std::filesystem::path WorkingDirectory();

  // Virtual printer driver management (Windows Win32 XcvMonitor Local Port / macOS CUPS).
  static bool IsVirtualPrinterInstalled();
  static bool InstallVirtualPrinter(std::string* error_out = nullptr);
  static bool UninstallVirtualPrinter(std::string* error_out = nullptr);
  // Triggers OS elevation (UAC on Windows / AppleScript admin prompt on macOS) if needed.
  static bool RequestInstallVirtualPrinterElevated(std::string* error_out = nullptr);

  // Host side: returns staged PDF paths prefixed with kWirePrefix ready to send.
  std::vector<std::filesystem::path> PollReadyHostJobs();

  // Controller side: enumerates installed local printers (excluding virtual printer).
  static std::vector<std::string> ListLocalPrinters();

  // Controller side: moves received PDF out of Downloads/Desktop and prints/opens it.
  // Returns a user-facing Spanish/English status message.
  static std::string DispatchIncomingPrintJob(
      const std::filesystem::path& received_path,
      const std::string& wire_name,
      PrintMode mode,
      const std::string& printer_name,
      bool english);

  static void CleanupStaleFiles(const std::filesystem::path& dir,
                                std::chrono::seconds max_age);

 private:
  static bool IsCompletePdf(const std::filesystem::path& path);
  static std::string SanitizeFilename(std::string_view raw);

  std::mutex poll_mutex_;
  std::chrono::steady_clock::time_point last_poll_{};
  std::unordered_map<std::string, uintmax_t> observed_sizes_;
  std::atomic<uint64_t> job_sequence_{0};
};

}  // namespace crossdesk

#endif
