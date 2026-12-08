#include "features/remote_print/remote_print_manager.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <thread>

#include "rd_log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <winspool.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace crossdesk {
namespace {

bool EqualsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool IsTorobyteVirtualPrinter(std::string_view name) {
  return EqualsIgnoreCase(name, "Torobyte Remote Printer") ||
         EqualsIgnoreCase(name, "Torobyte_Remote_Printer");
}

#ifdef _WIN32
std::string WideToUtf8(const wchar_t* wide) {
  if (!wide || !*wide) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) return {};
  std::string out(static_cast<size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), needed);
  return out;
}

bool TryLockExclusively(const std::filesystem::path& path) {
  HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  CloseHandle(handle);
  return true;
}
#else
void SpawnDetached(const std::string& exe, const std::vector<std::string>& args) {
  const pid_t pid = fork();
  if (pid < 0) return;
  if (pid == 0) {
    // Double-fork so child is reparented to init/launchd and never becomes a zombie.
    const pid_t grand = fork();
    if (grand == 0) {
      std::vector<char*> argv;
      argv.reserve(args.size() + 2);
      argv.push_back(const_cast<char*>(exe.c_str()));
      for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
      argv.push_back(nullptr);
      execvp(exe.c_str(), argv.data());
      _exit(127);
    }
    _exit(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
}
#endif

}  // namespace

bool RemotePrintManager::IsRemotePrintFile(std::string_view filename) {
  return filename.size() > kWirePrefix.size() &&
         filename.substr(0, kWirePrefix.size()) == kWirePrefix;
}

std::string RemotePrintManager::DisplayJobName(std::string_view wire_name) {
  std::string_view stripped = wire_name;
  if (IsRemotePrintFile(stripped)) {
    stripped.remove_prefix(kWirePrefix.size());
  }
  // Skip leading "<timestamp>_<seq>_" prefix if present.
  const auto first_sep = stripped.find('_');
  if (first_sep != std::string_view::npos && first_sep + 1 < stripped.size()) {
    const auto second_sep = stripped.find('_', first_sep + 1);
    if (second_sep != std::string_view::npos && second_sep + 1 < stripped.size()) {
      stripped.remove_prefix(second_sep + 1);
    }
  }
  return stripped.empty() ? "documento.pdf" : std::string(stripped);
}

std::filesystem::path RemotePrintManager::SpoolDirectory() {
#ifdef _WIN32
  return std::filesystem::path(L"C:\\ProgramData\\TorobyteRemote\\PrintSpool");
#elif defined(__APPLE__)
  return std::filesystem::path("/Users/Shared/TorobyteRemotePrintSpool");
#else
  return std::filesystem::temp_directory_path() / "torobyte_remote_print_spool";
#endif
}

std::filesystem::path RemotePrintManager::WorkingDirectory() {
  std::error_code ec;
  auto base = std::filesystem::temp_directory_path(ec);
  if (ec || base.empty()) base = std::filesystem::path(".");
  auto dir = base / "torobyte_remote_print";
  std::filesystem::create_directories(dir, ec);
  return dir;
}

std::string RemotePrintManager::SanitizeFilename(std::string_view raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 64));
  for (unsigned char c : raw) {
    if (out.size() >= 64) break;
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('_');
    }
  }
  while (!out.empty() && out.front() == '.') out.erase(out.begin());
  if (out.empty()) out = "documento.pdf";
  if (out.size() < 4 || !EqualsIgnoreCase(out.substr(out.size() - 4), ".pdf")) {
    out += ".pdf";
  }
  return out;
}

bool RemotePrintManager::IsCompletePdf(const std::filesystem::path& path) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec || size < 64 || size > 100ull * 1024ull * 1024ull) return false;
#ifdef _WIN32
  if (!TryLockExclusively(path)) return false;
#endif
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  char header[5]{};
  in.read(header, 5);
  if (in.gcount() != 5 || std::string_view(header, 5) != "%PDF-") {
    return false;
  }
  const std::streamoff tail_size = static_cast<std::streamoff>(std::min<uintmax_t>(size, 2048));
  in.seekg(static_cast<std::streamoff>(size) - tail_size, std::ios::beg);
  std::string tail(static_cast<size_t>(tail_size), '\0');
  in.read(tail.data(), tail_size);
  return tail.find("%%EOF") != std::string::npos;
}

void RemotePrintManager::CleanupStaleFiles(const std::filesystem::path& dir,
                                           std::chrono::seconds max_age) {
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec)) return;
  const auto now = std::filesystem::file_time_type::clock::now();
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    std::error_code item_ec;
    if (!entry.is_regular_file(item_ec)) continue;
    const auto mtime = entry.last_write_time(item_ec);
    if (item_ec) continue;
    if (now > mtime &&
        std::chrono::duration_cast<std::chrono::seconds>(now - mtime) > max_age) {
      std::filesystem::remove(entry.path(), item_ec);
    }
  }
}

std::vector<std::filesystem::path> RemotePrintManager::PollReadyHostJobs() {
  std::vector<std::filesystem::path> ready;
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard lock(poll_mutex_);
    if (last_poll_.time_since_epoch().count() != 0 &&
        now - last_poll_ < std::chrono::milliseconds(900)) {
      return ready;
    }
    last_poll_ = now;
  }

  const auto spool = SpoolDirectory();
  std::error_code ec;
  if (!std::filesystem::exists(spool, ec)) return ready;

  const auto staging = WorkingDirectory() / "outgoing";
  std::filesystem::create_directories(staging, ec);
  CleanupStaleFiles(staging, std::chrono::minutes(15));

  for (const auto& entry : std::filesystem::directory_iterator(spool, ec)) {
    if (ec) break;
    std::error_code item_ec;
    if (!entry.is_regular_file(item_ec)) continue;
    const auto src = entry.path();
    const auto ext_u8 = src.extension().u8string();
    const std::string ext(ext_u8.begin(), ext_u8.end());
    if (!EqualsIgnoreCase(ext, ".pdf")) continue;
    const auto name_u8 = src.filename().u8string();
    const std::string name(name_u8.begin(), name_u8.end());
    if (!name.empty() && name.front() == '.') continue;

    if (!IsCompletePdf(src)) continue;

    const auto epoch = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    const uint64_t seq = ++job_sequence_;
    const std::string staged_name =
        std::string(kWirePrefix) + std::to_string(epoch) + "_" +
        std::to_string(seq) + "_" + SanitizeFilename(name);
    const auto dst = staging / staged_name;

    std::filesystem::rename(src, dst, item_ec);
    if (item_ec) {
      item_ec.clear();
      std::filesystem::copy_file(
          src, dst, std::filesystem::copy_options::overwrite_existing, item_ec);
      if (item_ec) {
        LOG_WARN("RemotePrint: failed to stage spool file: {}", item_ec.message());
        continue;
      }
      std::filesystem::remove(src, item_ec);
    }
    LOG_INFO("RemotePrint: queued remote print job {}", staged_name);
    ready.push_back(dst);
  }
  return ready;
}

std::vector<std::string> RemotePrintManager::ListLocalPrinters() {
  std::vector<std::string> printers;
#ifdef _WIN32
  DWORD needed = 0;
  DWORD returned = 0;
  const DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
  EnumPrintersW(flags, nullptr, 2, nullptr, 0, &needed, &returned);
  if (needed > 0) {
    std::vector<unsigned char> buffer(needed);
    if (EnumPrintersW(flags, nullptr, 2, buffer.data(), needed, &needed, &returned)) {
      const auto* infos = reinterpret_cast<const PRINTER_INFO_2W*>(buffer.data());
      for (DWORD i = 0; i < returned; ++i) {
        if (!infos[i].pPrinterName) continue;
        std::string name = WideToUtf8(infos[i].pPrinterName);
        if (name.empty() || IsTorobyteVirtualPrinter(name)) continue;
        if (std::find(printers.begin(), printers.end(), name) == printers.end()) {
          printers.push_back(std::move(name));
        }
      }
    }
  }
#elif defined(__APPLE__) || (defined(__linux__) && !defined(__OHOS__))
  const char* cmd =
#ifdef __APPLE__
      "/usr/bin/lpstat -a 2>/dev/null";
#else
      "lpstat -a 2>/dev/null";
#endif
  FILE* pipe = popen(cmd, "r");
  if (pipe) {
    char line[512]{};
    while (fgets(line, sizeof(line), pipe) != nullptr) {
      std::string_view view(line);
      const auto space = view.find_first_of(" \t\r\n");
      if (space == 0 || space == std::string_view::npos) continue;
      std::string name(view.substr(0, space));
      if (name.empty() || IsTorobyteVirtualPrinter(name)) continue;
      if (std::find(printers.begin(), printers.end(), name) == printers.end()) {
        printers.push_back(std::move(name));
      }
    }
    pclose(pipe);
  }
#endif
  return printers;
}

std::string RemotePrintManager::DispatchIncomingPrintJob(
    const std::filesystem::path& received_path,
    const std::string& wire_name,
    PrintMode mode,
    const std::string& printer_name,
    bool english) {
  const std::string display_name = DisplayJobName(wire_name);
  const auto incoming_dir = WorkingDirectory() / "incoming";
  std::error_code ec;
  std::filesystem::create_directories(incoming_dir, ec);
  CleanupStaleFiles(incoming_dir, std::chrono::hours(1));

  const auto epoch = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
  const auto target =
      incoming_dir / (std::to_string(epoch) + "_" + SanitizeFilename(display_name));

  std::filesystem::rename(received_path, target, ec);
  if (ec) {
    ec.clear();
    std::filesystem::copy_file(
        received_path, target,
        std::filesystem::copy_options::overwrite_existing, ec);
    if (!ec) {
      std::error_code rm_ec;
      std::filesystem::remove(received_path, rm_ec);
    } else {
      LOG_WARN("RemotePrint: failed to relocate received PDF: {}", ec.message());
      return english ? "Failed to receive print job"
                     : "No se pudo recibir el trabajo de impresión";
    }
  }

  const auto target_u8 = target.u8string();
  const std::string target_utf8(target_u8.begin(), target_u8.end());
  const std::string safe_printer =
      IsTorobyteVirtualPrinter(printer_name) ? std::string{} : printer_name;

  std::thread([target, target_utf8, mode, safe_printer]() {
#ifdef _WIN32
    const std::wstring wpath = target.wstring();
    if (mode == PrintMode::PreviewDialog) {
      ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
      const std::wstring params = L"\"" + Utf8ToWide(safe_printer) + L"\"";
      const auto res = reinterpret_cast<intptr_t>(ShellExecuteW(
          nullptr, L"printto", wpath.c_str(), params.c_str(), nullptr, SW_HIDE));
      if (res <= 32) {
        // Fallback: open viewer if no PDF handler registers printto verb.
        ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      }
    } else {
      const auto res = reinterpret_cast<intptr_t>(ShellExecuteW(
          nullptr, L"print", wpath.c_str(), nullptr, nullptr, SW_HIDE));
      if (res <= 32) {
        ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      }
    }
#elif defined(__APPLE__)
    if (mode == PrintMode::PreviewDialog) {
      SpawnDetached("/usr/bin/open", {"-a", "Preview", "--", target_utf8});
    } else if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
      SpawnDetached("/usr/bin/lp", {"-d", safe_printer, "--", target_utf8});
    } else {
      SpawnDetached("/usr/bin/lp", {"--", target_utf8});
    }
#elif defined(__linux__) && !defined(__OHOS__)
    if (mode == PrintMode::PreviewDialog) {
      SpawnDetached("xdg-open", {target_utf8});
    } else if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
      SpawnDetached("lp", {"-d", safe_printer, "--", target_utf8});
    } else {
      SpawnDetached("lp", {"--", target_utf8});
    }
#endif
  }).detach();

  if (mode == PrintMode::PreviewDialog) {
    return (english ? "Opened to print: " : "Abierto para imprimir: ") + display_name;
  }
  if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
    return (english ? "Sent to " : "Enviado a ") + safe_printer + ": " + display_name;
  }
  return (english ? "Sent to default printer: " : "Enviado a impresora predeterminada: ") +
         display_name;
}

}  // namespace crossdesk
