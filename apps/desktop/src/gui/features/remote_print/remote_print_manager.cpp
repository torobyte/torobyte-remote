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
constexpr const wchar_t* kWindowsSpoolPort =
    L"C:\\ProgramData\\TorobyteRemote\\PrintSpool\\torobyte_job.pdf";
constexpr const wchar_t* kWindowsPrinterName = L"Torobyte Remote Printer";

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

bool RunHiddenWindowsCommand(const std::wstring& cmdline, DWORD timeout_ms = 30000) {
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  std::wstring mutable_cmd = cmdline;
  if (!CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    return false;
  }
  const DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms);
  DWORD code = 1;
  if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return wait == WAIT_OBJECT_0 && code == 0;
}

bool HasWindowsPrinterDriver(const wchar_t* driver_name) {
  DWORD needed = 0, returned = 0;
  EnumPrinterDriversW(nullptr, nullptr, 1, nullptr, 0, &needed, &returned);
  if (needed == 0) return false;
  std::vector<unsigned char> buf(needed);
  if (!EnumPrinterDriversW(nullptr, nullptr, 1, buf.data(), needed, &needed, &returned)) {
    return false;
  }
  const auto* infos = reinterpret_cast<const DRIVER_INFO_1W*>(buf.data());
  for (DWORD i = 0; i < returned; ++i) {
    if (infos[i].pName && _wcsicmp(infos[i].pName, driver_name) == 0) return true;
  }
  return false;
}

bool AddOrDeleteLocalPort(bool add, const wchar_t* port_name, DWORD* out_status) {
  PRINTER_DEFAULTSW defaults{};
  defaults.DesiredAccess = SERVER_ACCESS_ADMINISTER;
  HANDLE hxcv = nullptr;
  wchar_t monitor_name[] = L",XcvMonitor Local Port";
  if (!OpenPrinterW(monitor_name, &hxcv, &defaults)) {
    if (out_status) *out_status = GetLastError();
    return false;
  }
  const DWORD in_bytes = static_cast<DWORD>((wcslen(port_name) + 1) * sizeof(wchar_t));
  DWORD needed = 0;
  DWORD status = 0;
  const BOOL ok = XcvDataW(
      hxcv, add ? L"AddPort" : L"DeletePort",
      reinterpret_cast<PBYTE>(const_cast<wchar_t*>(port_name)), in_bytes,
      nullptr, 0, &needed, &status);
  ClosePrinter(hxcv);
  if (out_status) *out_status = ok ? status : GetLastError();
  if (!ok) return false;
  return status == ERROR_SUCCESS ||
         (add && status == ERROR_ALREADY_EXISTS) ||
         (!add && status == ERROR_FILE_NOT_FOUND);
}

std::wstring FindSilentPdfPrinterExe(bool* is_sumatra) {
  *is_sumatra = false;
  const wchar_t* sumatra_candidates[] = {
      L"C:\\Program Files\\SumatraPDF\\SumatraPDF.exe",
      L"C:\\Program Files (x86)\\SumatraPDF\\SumatraPDF.exe",
  };
  for (const auto* candidate : sumatra_candidates) {
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
      *is_sumatra = true;
      return candidate;
    }
  }
  const wchar_t* acrobat_candidates[] = {
      L"C:\\Program Files\\Adobe\\Acrobat DC\\Acrobat\\Acrobat.exe",
      L"C:\\Program Files (x86)\\Adobe\\Acrobat Reader DC\\Reader\\AcroRd32.exe",
      L"C:\\Program Files\\Adobe\\Acrobat Reader DC\\Reader\\AcroRd32.exe",
  };
  for (const auto* candidate : acrobat_candidates) {
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
      return candidate;
    }
  }
  return {};
}
#else
void SpawnDetached(const std::string& exe, const std::vector<std::string>& args) {
  const pid_t pid = fork();
  if (pid < 0) return;
  if (pid == 0) {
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

int RunWait(const std::string& exe, const std::vector<std::string>& args) {
  const pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(exe.c_str()));
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    execvp(exe.c_str(), argv.data());
    _exit(127);
  }
  int status = 0;
  if (waitpid(pid, &status, 0) < 0) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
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

bool RemotePrintManager::IsVirtualPrinterInstalled() {
#ifdef _WIN32
  HANDLE hprinter = nullptr;
  if (OpenPrinterW(const_cast<wchar_t*>(kWindowsPrinterName), &hprinter, nullptr)) {
    ClosePrinter(hprinter);
    return true;
  }
  return false;
#elif defined(__APPLE__)
  return RunWait("/usr/bin/lpstat", {"-p", "Torobyte_Remote_Printer"}) == 0;
#else
  return false;
#endif
}

bool RemotePrintManager::InstallVirtualPrinter(std::string* error_out) {
#ifdef _WIN32
  std::error_code ec;
  const auto spool = SpoolDirectory();
  std::filesystem::create_directories(spool, ec);
  RunHiddenWindowsCommand(
      L"icacls \"C:\\ProgramData\\TorobyteRemote\\PrintSpool\" /grant *S-1-1-0:(OI)(CI)F /T /Q");

  // Ensure Print Spooler service is running.
  RunHiddenWindowsCommand(L"sc.exe start Spooler");

  DWORD port_status = 0;
  if (!AddOrDeleteLocalPort(true, kWindowsSpoolPort, &port_status)) {
    LOG_WARN("RemotePrint: XcvData AddPort returned status={}", port_status);
  }

  const wchar_t* driver = L"Microsoft Print To PDF";
  if (!HasWindowsPrinterDriver(driver)) {
    LOG_INFO("RemotePrint: Microsoft Print To PDF missing; attempting DISM feature enable");
    RunHiddenWindowsCommand(
        L"dism.exe /Online /Enable-Feature /FeatureName:Printing-PrintToPDFServices-Features /NoRestart",
        60000);
  }
  if (!HasWindowsPrinterDriver(driver)) {
    if (error_out) {
      *error_out = "Microsoft Print To PDF no está habilitado en este equipo Windows.";
    }
    return false;
  }

  if (IsVirtualPrinterInstalled()) {
    return true;
  }

  PRINTER_INFO_2W pi2{};
  pi2.pPrinterName = const_cast<wchar_t*>(kWindowsPrinterName);
  pi2.pPortName = const_cast<wchar_t*>(kWindowsSpoolPort);
  pi2.pDriverName = const_cast<wchar_t*>(driver);
  pi2.pPrintProcessor = const_cast<wchar_t*>(L"WinPrint");
  pi2.pDatatype = const_cast<wchar_t*>(L"RAW");
  pi2.pComment = const_cast<wchar_t*>(L"Impresora virtual de Torobyte Remote");
  pi2.Attributes = PRINTER_ATTRIBUTE_LOCAL;
  HANDLE added = AddPrinterW(nullptr, 2, reinterpret_cast<LPBYTE>(&pi2));
  if (!added) {
    const DWORD err = GetLastError();
    if (err == ERROR_PRINTER_ALREADY_EXISTS || IsVirtualPrinterInstalled()) {
      return true;
    }
    LOG_ERROR("RemotePrint: AddPrinterW failed with error={}", err);
    if (error_out) {
      *error_out = "No se pudo registrar la impresora virtual (código " +
                   std::to_string(err) + ").";
    }
    return false;
  }
  ClosePrinter(added);
  LOG_INFO("RemotePrint: installed Torobyte Remote Printer on Windows");
  return true;
#elif defined(__APPLE__)
  const std::string script =
      "SPOOL_DIR='/Users/Shared/TorobyteRemotePrintSpool'; "
      "BACKEND='/usr/libexec/cups/backend/torobyte-print'; "
      "/bin/mkdir -p \"$SPOOL_DIR\" && /bin/chmod 1777 \"$SPOOL_DIR\"; "
      "/bin/cat << 'TOROBYTE_EOF' > \"$BACKEND\"\n"
      "#!/bin/sh\n"
      "if [ $# -eq 0 ]; then\n"
      "    echo 'direct torobyte-print \"Torobyte Remote\" \"Torobyte Remote Printer\"'\n"
      "    exit 0\n"
      "fi\n"
      "JOB_ID=\"${1:-0}\"\n"
      "TITLE=\"${3:-documento}\"\n"
      "INPUT_FILE=\"$6\"\n"
      "SPOOL_DIR=\"/Users/Shared/TorobyteRemotePrintSpool\"\n"
      "/bin/mkdir -p \"$SPOOL_DIR\" 2>/dev/null || true\n"
      "SAFE_TITLE=\"$(printf '%s' \"$TITLE\" | /usr/bin/tr -cd 'A-Za-z0-9._-' | /usr/bin/cut -c1-48)\"\n"
      "[ -n \"$SAFE_TITLE\" ] || SAFE_TITLE=\"documento\"\n"
      "TS=\"$(/bin/date +%s)\"\n"
      "TMP_IN=\"${SPOOL_DIR}/.in_${JOB_ID}_${TS}.tmp\"\n"
      "TMP_PDF=\"${SPOOL_DIR}/.out_${JOB_ID}_${TS}.tmp\"\n"
      "OUT_PDF=\"${SPOOL_DIR}/job_${JOB_ID}_${TS}_${SAFE_TITLE}.pdf\"\n"
      "if [ -n \"$INPUT_FILE\" ] && [ -f \"$INPUT_FILE\" ]; then\n"
      "    /bin/cp \"$INPUT_FILE\" \"$TMP_IN\" || exit 1\n"
      "else\n"
      "    /bin/cat > \"$TMP_IN\" || exit 1\n"
      "fi\n"
      "HEADER=\"$(/usr/bin/head -c 5 \"$TMP_IN\" 2>/dev/null)\"\n"
      "if [ \"$HEADER\" = \"%PDF-\" ]; then\n"
      "    /bin/mv \"$TMP_IN\" \"$TMP_PDF\" || exit 1\n"
      "else\n"
      "    /usr/sbin/cupsfilter -m application/pdf \"$TMP_IN\" > \"$TMP_PDF\" 2>/dev/null || { /bin/rm -f \"$TMP_IN\" \"$TMP_PDF\"; exit 1; }\n"
      "    /bin/rm -f \"$TMP_IN\"\n"
      "fi\n"
      "/bin/chmod 0666 \"$TMP_PDF\" 2>/dev/null || true\n"
      "/bin/mv \"$TMP_PDF\" \"$OUT_PDF\" || exit 1\n"
      "exit 0\n"
      "TOROBYTE_EOF\n"
      "/usr/sbin/chown root:wheel \"$BACKEND\" && /bin/chmod 0700 \"$BACKEND\" && "
      "/usr/sbin/lpadmin -p Torobyte_Remote_Printer -E -D 'Torobyte Remote Printer' -L 'Impresion remota Torobyte' -v 'torobyte-print:/' -m 'drv:///sample.drv/generic.ppd'";

  if (geteuid() == 0) {
    const int rc = RunWait("/bin/sh", {"-c", script});
    if (rc == 0) return true;
    if (error_out) *error_out = "No se pudo registrar Torobyte Remote Printer en CUPS.";
    return false;
  }

  // Write temporary installer script and execute with macOS administrator privileges.
  const auto tmp_script = WorkingDirectory() / "install_torobyte_printer.sh";
  {
    std::ofstream out(tmp_script, std::ios::binary | std::ios::trunc);
    out << "#!/bin/sh\n" << script << "\n";
  }
  std::error_code ec;
  std::filesystem::permissions(tmp_script, std::filesystem::perms::owner_all, ec);
  const std::string osa =
      "do shell script \"/bin/sh '" + tmp_script.string() + "'\" with administrator privileges";
  const int rc = RunWait("/usr/bin/osascript", {"-e", osa});
  std::filesystem::remove(tmp_script, ec);
  if (rc == 0 && IsVirtualPrinterInstalled()) return true;
  if (error_out) *error_out = "Se requiere autorización de administrador para instalar la impresora remota.";
  return false;
#else
  if (error_out) *error_out = "Impresión remota no soportada en esta plataforma.";
  return false;
#endif
}

bool RemotePrintManager::UninstallVirtualPrinter(std::string* error_out) {
#ifdef _WIN32
  PRINTER_DEFAULTSW defaults{};
  defaults.DesiredAccess = PRINTER_ALL_ACCESS;
  HANDLE hprinter = nullptr;
  if (OpenPrinterW(const_cast<wchar_t*>(kWindowsPrinterName), &hprinter, &defaults)) {
    DeletePrinter(hprinter);
    ClosePrinter(hprinter);
  }
  DWORD status = 0;
  AddOrDeleteLocalPort(false, kWindowsSpoolPort, &status);
  std::error_code ec;
  std::filesystem::remove_all(SpoolDirectory(), ec);
  (void)error_out;
  return true;
#elif defined(__APPLE__)
  RunWait("/usr/sbin/lpadmin", {"-x", "Torobyte_Remote_Printer"});
  std::error_code ec;
  std::filesystem::remove("/usr/libexec/cups/backend/torobyte-print", ec);
  (void)error_out;
  return true;
#else
  (void)error_out;
  return true;
#endif
}

bool RemotePrintManager::RequestInstallVirtualPrinterElevated(std::string* error_out) {
#ifdef _WIN32
  if (InstallVirtualPrinter(nullptr)) return true;
  wchar_t exe[32768]{};
  if (GetModuleFileNameW(nullptr, exe, 32768) == 0) {
    if (error_out) *error_out = "No se pudo localizar el ejecutable.";
    return false;
  }
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = exe;
  sei.lpParameters = L"--install-remote-printer";
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) {
    if (error_out) *error_out = "Se canceló la autorización de administrador.";
    return false;
  }
  if (sei.hProcess) {
    WaitForSingleObject(sei.hProcess, 60000);
    CloseHandle(sei.hProcess);
  }
  const bool installed = IsVirtualPrinterInstalled();
  if (!installed && error_out) {
    *error_out = "No se pudo completar la instalación de la impresora virtual.";
  }
  return installed;
#else
  return InstallVirtualPrinter(error_out);
#endif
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
        now - last_poll_ < std::chrono::milliseconds(600)) {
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

    const auto cur_size = std::filesystem::file_size(src, item_ec);
    if (item_ec || cur_size < 64) continue;
    {
      std::lock_guard lock(poll_mutex_);
      auto it = observed_sizes_.find(name);
      if (it == observed_sizes_.end() || it->second != cur_size) {
        observed_sizes_[name] = cur_size;
        continue;  // Wait one poll cycle to confirm writer finished flushing.
      }
    }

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
    {
      std::lock_guard lock(poll_mutex_);
      observed_sizes_.erase(name);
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
    (void)target_utf8;
    const std::wstring wpath = target.wstring();
    if (mode == PrintMode::PreviewDialog) {
      ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      return;
    }
    bool is_sumatra = false;
    const std::wstring silent_exe = FindSilentPdfPrinterExe(&is_sumatra);
    if (!silent_exe.empty()) {
      std::wstring cmd;
      if (is_sumatra) {
        if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
          cmd = L"\"" + silent_exe + L"\" -print-to \"" + Utf8ToWide(safe_printer) +
                L"\" -silent \"" + wpath + L"\"";
        } else {
          cmd = L"\"" + silent_exe + L"\" -print-to-default -silent \"" + wpath + L"\"";
        }
      } else {
        if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
          cmd = L"\"" + silent_exe + L"\" /t \"" + wpath + L"\" \"" +
                Utf8ToWide(safe_printer) + L"\"";
        } else {
          cmd = L"\"" + silent_exe + L"\" /p /h \"" + wpath + L"\"";
        }
      }
      if (RunHiddenWindowsCommand(cmd, 60000)) return;
    }
    if (mode == PrintMode::SpecificPrinter && !safe_printer.empty()) {
      const std::wstring params = L"\"" + Utf8ToWide(safe_printer) + L"\"";
      const auto res = reinterpret_cast<intptr_t>(ShellExecuteW(
          nullptr, L"printto", wpath.c_str(), params.c_str(), nullptr, SW_HIDE));
      if (res > 32) return;
    } else {
      const auto res = reinterpret_cast<intptr_t>(ShellExecuteW(
          nullptr, L"print", wpath.c_str(), nullptr, nullptr, SW_HIDE));
      if (res > 32) return;
    }
    // Fallback when Edge/Chrome is default PDF viewer (no shell print verb):
    ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
