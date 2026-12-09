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
#include "service_host.h"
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
constexpr const wchar_t* kWindowsInstallErrorFile =
    L"C:\\ProgramData\\TorobyteRemote\\printer_install_error.txt";
constexpr const wchar_t* kWindowsInstallScriptFile =
    L"C:\\ProgramData\\TorobyteRemote\\install_printer.ps1";
constexpr const wchar_t* kWindowsInstallLogFile =
    L"C:\\ProgramData\\TorobyteRemote\\printer_install_log.txt";

void WriteInstallDiagnostic(const std::string& msg) {
  std::error_code ec;
  std::filesystem::create_directories(L"C:\\ProgramData\\TorobyteRemote", ec);
  std::ofstream out(std::filesystem::path(kWindowsInstallErrorFile),
                    std::ios::binary | std::ios::trunc);
  if (out) out << msg;
}

void AppendInstallLog(const std::string& msg) {
  std::error_code ec;
  std::filesystem::create_directories(L"C:\\ProgramData\\TorobyteRemote", ec);
  std::ofstream out(std::filesystem::path(kWindowsInstallLogFile),
                    std::ios::binary | std::ios::app);
  if (out) out << msg << "\r\n";
}

std::string ReadInstallDiagnostic() {
  std::ifstream in(std::filesystem::path(kWindowsInstallErrorFile), std::ios::binary);
  if (!in) return {};
  std::string out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return out;
}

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

std::wstring FindInstalledPdfDriverName() {
  DWORD needed = 0, returned = 0;
  EnumPrinterDriversW(nullptr, nullptr, 1, nullptr, 0, &needed, &returned);
  if (needed == 0) return {};
  std::vector<unsigned char> buf(needed);
  if (!EnumPrinterDriversW(nullptr, nullptr, 1, buf.data(), needed, &needed, &returned)) {
    return {};
  }
  const auto* infos = reinterpret_cast<const DRIVER_INFO_1W*>(buf.data());
  for (DWORD i = 0; i < returned; ++i) {
    if (!infos[i].pName) continue;
    if (_wcsicmp(infos[i].pName, L"Microsoft Print To PDF") == 0) {
      return infos[i].pName;
    }
  }
  return {};
}

std::wstring FindPrnms009InfPath() {
  wchar_t windir[MAX_PATH]{};
  if (GetWindowsDirectoryW(windir, MAX_PATH) == 0) {
    wcscpy_s(windir, L"C:\\Windows");
  }
  const std::filesystem::path win_root(windir);
  const std::vector<std::filesystem::path> repos = {
      win_root / L"Sysnative" / L"DriverStore" / L"FileRepository",
      win_root / L"System32" / L"DriverStore" / L"FileRepository",
  };
  std::error_code ec;
  for (const auto& repo : repos) {
    if (!std::filesystem::exists(repo, ec)) continue;
    for (const auto& entry : std::filesystem::directory_iterator(repo, ec)) {
      if (ec) break;
      std::error_code item_ec;
      if (!entry.is_directory(item_ec)) continue;
      const auto fname = entry.path().filename().wstring();
      if (fname.size() >= 12 && _wcsnicmp(fname.c_str(), L"prnms009.inf", 12) == 0) {
        const auto inf = entry.path() / L"prnms009.inf";
        if (std::filesystem::is_regular_file(inf, item_ec)) return inf.wstring();
      }
    }
  }
  const auto fallback = win_root / L"inf" / L"prnms009.inf";
  if (std::filesystem::is_regular_file(fallback, ec)) return fallback.wstring();
  return {};
}

std::wstring NativeSystemTool(const wchar_t* tool_name) {
  wchar_t windir[MAX_PATH]{};
  if (GetWindowsDirectoryW(windir, MAX_PATH) == 0) wcscpy_s(windir, L"C:\\Windows");
  std::error_code ec;
  const auto sysnative = std::filesystem::path(windir) / L"Sysnative" / tool_name;
  if (std::filesystem::is_regular_file(sysnative, ec)) return sysnative.wstring();
  return (std::filesystem::path(windir) / L"System32" / tool_name).wstring();
}

bool EnsureSpoolerRunning(bool restart = false) {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) {
    RunHiddenWindowsCommand(L"sc.exe config Spooler start= auto", 15000);
    if (restart) RunHiddenWindowsCommand(L"net.exe stop Spooler /y", 20000);
    RunHiddenWindowsCommand(L"net.exe start Spooler", 20000);
    return true;
  }
  SC_HANDLE svc = OpenServiceW(scm, L"Spooler",
                               SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP |
                                   SERVICE_CHANGE_CONFIG);
  if (!svc) {
    svc = OpenServiceW(scm, L"Spooler", SERVICE_QUERY_STATUS | SERVICE_START);
  }
  if (!svc) {
    CloseServiceHandle(scm);
    return false;
  }
  ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                       nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
  SERVICE_STATUS_PROCESS ssp{};
  DWORD bytes_needed = 0;
  if (restart && QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                      reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                                      &bytes_needed) &&
      ssp.dwCurrentState != SERVICE_STOPPED) {
    SERVICE_STATUS dummy{};
    ControlService(svc, SERVICE_CONTROL_STOP, &dummy);
    for (int i = 0; i < 40; ++i) {
      Sleep(250);
      if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                               reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                               &bytes_needed) &&
          ssp.dwCurrentState == SERVICE_STOPPED) {
        break;
      }
    }
  }
  if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                           reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                           &bytes_needed) &&
      ssp.dwCurrentState != SERVICE_RUNNING) {
    StartServiceW(svc, 0, nullptr);
    for (int i = 0; i < 40; ++i) {
      Sleep(250);
      if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                               reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                               &bytes_needed) &&
          ssp.dwCurrentState == SERVICE_RUNNING) {
        break;
      }
    }
  }
  const bool running =
      QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                           reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                           &bytes_needed) &&
      ssp.dwCurrentState == SERVICE_RUNNING;
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return running;
}

bool RegisterLocalPortInRegistry(const wchar_t* port_name) {
  HKEY hkey = nullptr;
  const LONG rc = RegOpenKeyExW(
      HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Ports",
      0, KEY_SET_VALUE | KEY_WOW64_64KEY, &hkey);
  if (rc != ERROR_SUCCESS) return false;
  const wchar_t empty[] = L"";
  const LONG set_rc = RegSetValueExW(hkey, port_name, 0, REG_SZ,
                                     reinterpret_cast<const BYTE*>(empty),
                                     sizeof(empty));
  RegCloseKey(hkey);
  return set_rc == ERROR_SUCCESS;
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

#ifdef _WIN32
namespace {
std::wstring NativePowerShellExe() {
  const auto ps = NativeSystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe");
  std::error_code ec;
  if (std::filesystem::is_regular_file(ps, ec)) return ps;
  return L"powershell.exe";
}

bool RunWindowsPrinterPowerShellScript(std::string* error_out) {
  std::error_code ec;
  std::filesystem::create_directories(L"C:\\ProgramData\\TorobyteRemote\\PrintSpool", ec);
  const std::string ps_script = R"PS1(
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$spoolDir = 'C:\ProgramData\TorobyteRemote\PrintSpool'
$portName = 'C:\ProgramData\TorobyteRemote\PrintSpool\torobyte_job.pdf'
$printerName = 'Torobyte Remote Printer'
$errFile = 'C:\ProgramData\TorobyteRemote\printer_install_error.txt'
$logFile = 'C:\ProgramData\TorobyteRemote\printer_install_log.txt'

function Log-Step([string]$msg) {
    try { Add-Content -Path $logFile -Value ("[" + (Get-Date -Format 'HH:mm:ss') + "] " + $msg) -Encoding UTF8 } catch {}
}

try {
    Log-Step "=== Inicio instalacion Torobyte Remote Printer ==="
    if (-not (Test-Path $spoolDir)) {
        New-Item -ItemType Directory -Path $spoolDir -Force | Out-Null
    }
    & icacls.exe $spoolDir /grant '*S-1-1-0:(OI)(CI)F' /grant '*S-1-5-18:(OI)(CI)F' /T /Q 2>&1 | Out-Null

    # 1. Asegurar Print Spooler habilitado y en ejecucion
    try { Set-Service -Name Spooler -StartupType Automatic -ErrorAction SilentlyContinue } catch {}
    $svc = Get-Service -Name Spooler -ErrorAction SilentlyContinue
    if ($svc -and $svc.Status -ne 'Running') {
        Log-Step "Iniciando servicio Spooler..."
        Start-Service -Name Spooler -ErrorAction SilentlyContinue
        $svc.WaitForStatus('Running', (New-TimeSpan -Seconds 20))
        Start-Sleep -Seconds 2
    }

    # Esperar a que Spooler RPC responda
    $rpcReady = $false
    for ($i = 0; $i -lt 10; $i++) {
        try {
            $null = Get-Printer -ErrorAction Stop
            $rpcReady = $true
            break
        } catch {
            Start-Sleep -Milliseconds 600
        }
    }
    Log-Step ("Spooler RPC listo: " + $rpcReady)

    # 2. Asegurar puerto local de archivo
    $existingPort = $null
    try { $existingPort = Get-PrinterPort -Name $portName -ErrorAction SilentlyContinue } catch {}
    if (-not $existingPort) {
        Log-Step "Creando puerto local via Add-PrinterPort..."
        try {
            Add-PrinterPort -Name $portName -ErrorAction Stop
            $existingPort = Get-PrinterPort -Name $portName -ErrorAction SilentlyContinue
        } catch {
            Log-Step ("Add-PrinterPort fallo: " + $_.Exception.Message)
            try {
                $regPath = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Ports'
                New-ItemProperty -Path $regPath -Name $portName -Value '' -PropertyType String -Force | Out-Null
                Log-Step "Puerto agregado en Registro; reiniciando Spooler..."
                Restart-Service -Name Spooler -Force -ErrorAction SilentlyContinue
                Start-Sleep -Seconds 3
                $existingPort = Get-PrinterPort -Name $portName -ErrorAction SilentlyContinue
            } catch {
                Log-Step ("Registro Ports fallo: " + $_.Exception.Message)
            }
        }
    }
    Log-Step ("Puerto presente: " + [bool]$existingPort)

    # Si la impresora ya existe, asegurarnos que use el puerto correcto
    $existingPrinter = $null
    try { $existingPrinter = Get-Printer -Name $printerName -ErrorAction SilentlyContinue } catch {}
    if ($existingPrinter) {
        if ($existingPrinter.PortName -ne $portName) {
            Log-Step "Actualizando puerto de impresora existente..."
            try { Set-Printer -Name $printerName -PortName $portName -ErrorAction Stop } catch {}
        }
        Log-Step "Impresora ya instalada y verificada."
        exit 0
    }

    # 3. Buscar o instalar el controlador Microsoft Print To PDF
    function Find-PdfDriver {
        try {
            $d = Get-PrinterDriver -ErrorAction SilentlyContinue | Where-Object { $_.Name -like '*Print*PDF*' } | Select-Object -First 1
            if ($d) { return $d.Name }
        } catch {}
        try {
            $p = Get-Printer -ErrorAction SilentlyContinue | Where-Object { $_.DriverName -like '*Print*PDF*' } | Select-Object -First 1
            if ($p) { return $p.DriverName }
        } catch {}
        return $null
    }

    $driverName = Find-PdfDriver
    if (-not $driverName) {
        Log-Step "Intentando Add-PrinterDriver 'Microsoft Print To PDF'..."
        try { Add-PrinterDriver -Name 'Microsoft Print To PDF' -ErrorAction Stop } catch { Log-Step ("Add-PrinterDriver fallo: " + $_.Exception.Message) }
        $driverName = Find-PdfDriver
    }

    if (-not $driverName) {
        Log-Step "Habilitando caracteristica Printing-PrintToPDFServices-Features (deteniendo Spooler primero para compatibilidad Server 2025)..."
        try { Stop-Service -Name Spooler -Force -ErrorAction SilentlyContinue } catch {}
        Start-Sleep -Seconds 2
        try {
            Enable-WindowsOptionalFeature -Online -FeatureName 'Printing-PrintToPDFServices-Features' -All -NoRestart -ErrorAction SilentlyContinue | Out-Null
        } catch {
            & dism.exe /Online /Enable-Feature /FeatureName:Printing-PrintToPDFServices-Features /All /NoRestart 2>&1 | Out-Null
        }
        try { Start-Service -Name Spooler -ErrorAction SilentlyContinue } catch {}
        Start-Sleep -Seconds 2
        try { Add-PrinterDriver -Name 'Microsoft Print To PDF' -ErrorAction SilentlyContinue } catch {}
        $driverName = Find-PdfDriver
    }

    $infFile = $null
    try {
        $infObj = Get-ChildItem -Path "$env:SystemRoot\System32\DriverStore\FileRepository" -Filter 'prnms009.inf' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($infObj) { $infFile = $infObj.FullName }
        elseif (Test-Path "$env:SystemRoot\inf\prnms009.inf") { $infFile = "$env:SystemRoot\inf\prnms009.inf" }
        else {
            $sxsObj = Get-ChildItem -Path "$env:SystemRoot\WinSxS" -Filter 'prnms009.inf' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($sxsObj) { $infFile = $sxsObj.FullName }
        }
    } catch {}

    if (-not $driverName -and $infFile) {
        Log-Step ("Instalando driver desde INF: " + $infFile)
        & pnputil.exe /add-driver $infFile /install 2>&1 | Out-Null
        & rundll32.exe printui.dll,PrintUIEntry /ia /m "Microsoft Print To PDF" /f $infFile /q 2>&1 | Out-Null
        try { Add-PrinterDriver -Name 'Microsoft Print To PDF' -ErrorAction SilentlyContinue } catch {}
        $driverName = Find-PdfDriver
    }

    if (-not $driverName) {
        $msg = 'No se encontro el controlador Microsoft Print To PDF en Windows. Habilite "Imprimir en PDF de Microsoft" en Caracteristicas de Windows.'
        Log-Step $msg
        Set-Content -Path $errFile -Value $msg -Encoding UTF8
        exit 2
    }
    Log-Step ("Controlador PDF encontrado: " + $driverName)

    # 4. Registrar Torobyte Remote Printer via Add-Printer (compatible con drivers V4)
    $addErr = ''
    try {
        Add-Printer -Name $printerName -DriverName $driverName -PortName $portName -Comment 'Impresora virtual de Torobyte Remote' -ErrorAction Stop
        Log-Step "Add-Printer completado correctamente."
    } catch {
        $addErr = $_.Exception.Message
        Log-Step ("Add-Printer fallo: " + $addErr)
    }

    # Verificar si quedo instalada
    $verify = $null
    try { $verify = Get-Printer -Name $printerName -ErrorAction SilentlyContinue } catch {}
    if (-not $verify -and $infFile) {
        Log-Step "Intentando PrintUIEntry /if..."
        & rundll32.exe printui.dll,PrintUIEntry /if /b $printerName /f $infFile /r $portName /m $driverName /q 2>&1 | Out-Null
        try { $verify = Get-Printer -Name $printerName -ErrorAction SilentlyContinue } catch {}
    }
    if (-not $verify) {
        Log-Step "Intentando WMI Win32_Printer..."
        try {
            $wmiClass = [wmiclass]'Win32_Printer'
            $wmiPrinter = $wmiClass.CreateInstance()
            $wmiPrinter.Name = $printerName
            $wmiPrinter.DriverName = $driverName
            $wmiPrinter.PortName = $portName
            $wmiPrinter.DeviceID = $printerName
            $wmiPrinter.Local = $true
            $wmiPrinter.Network = $false
            $wmiPrinter.Put() | Out-Null
            $verify = Get-Printer -Name $printerName -ErrorAction SilentlyContinue
        } catch {
            $addErr = ($addErr + ' | WMI: ' + $_.Exception.Message)
            Log-Step ("WMI fallo: " + $_.Exception.Message)
        }
    }

    if ($verify) {
        Log-Step "=== Torobyte Remote Printer instalada correctamente ==="
        if (Test-Path $errFile) { Remove-Item -Path $errFile -Force -ErrorAction SilentlyContinue }
        exit 0
    }

    $finalMsg = if ($addErr) { "No se pudo registrar Torobyte Remote Printer: $addErr" } else { 'No se pudo registrar Torobyte Remote Printer en Windows.' }
    Log-Step $finalMsg
    Set-Content -Path $errFile -Value $finalMsg -Encoding UTF8
    exit 3
} catch {
    $msg = "Error instalando impresora virtual: " + $_.Exception.Message
    Log-Step $msg
    try { Set-Content -Path $errFile -Value $msg -Encoding UTF8 } catch {}
    exit 4
}
)PS1";

  {
    std::ofstream out(std::filesystem::path(kWindowsInstallScriptFile),
                      std::ios::binary | std::ios::trunc);
    if (!out) {
      if (error_out) *error_out = "No se pudo crear el script de instalación en ProgramData.";
      return false;
    }
    out << ps_script;
  }

  const std::wstring cmd =
      L"\"" + NativePowerShellExe() +
      L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" +
      std::wstring(kWindowsInstallScriptFile) + L"\"";
  const bool ps_ok = RunHiddenWindowsCommand(cmd, 120000);
  std::filesystem::remove(std::filesystem::path(kWindowsInstallScriptFile), ec);
  if (ps_ok || RemotePrintManager::IsVirtualPrinterInstalled()) {
    return RemotePrintManager::IsVirtualPrinterInstalled();
  }
  const std::string diag = ReadInstallDiagnostic();
  if (error_out && !diag.empty()) *error_out = diag;
  return false;
}
}  // namespace
#endif

bool RemotePrintManager::InstallVirtualPrinter(std::string* error_out) {
#ifdef _WIN32
  std::error_code ec;
  std::filesystem::remove(std::filesystem::path(kWindowsInstallErrorFile), ec);
  const auto spool = SpoolDirectory();
  std::filesystem::create_directories(spool, ec);
  RunHiddenWindowsCommand(
      L"icacls \"C:\\ProgramData\\TorobyteRemote\\PrintSpool\" /grant *S-1-1-0:(OI)(CI)F /grant *S-1-5-18:(OI)(CI)F /T /Q");

  // 0. Primary path: Native 64-bit PowerShell PrintManagement (handles V4 drivers natively on Win10/11/Server).
  std::string ps_error;
  if (RunWindowsPrinterPowerShellScript(&ps_error)) {
    return true;
  }
  AppendInstallLog("PowerShell path did not complete installation; running Win32 fallback. " + ps_error);

  // 1. Ensure Print Spooler is enabled and actually RUNNING (Windows Server often disables it).
  if (!EnsureSpoolerRunning(false)) {
    const std::string msg = !ps_error.empty()
                                ? ps_error
                                : "El servicio Cola de impresión (Spooler) de Windows no pudo iniciarse.";
    WriteInstallDiagnostic(msg);
    if (error_out) *error_out = msg;
    return false;
  }

  // 2. Register the local file port via XcvMonitor; fall back to Registry + Spooler restart.
  DWORD port_status = 0;
  if (!AddOrDeleteLocalPort(true, kWindowsSpoolPort, &port_status)) {
    AppendInstallLog("XcvData AddPort status=" + std::to_string(port_status) + ", trying Registry Ports");
    if (RegisterLocalPortInRegistry(kWindowsSpoolPort)) {
      EnsureSpoolerRunning(true);
      Sleep(2500);
    }
  }

  // 3. Locate or install the "Microsoft Print To PDF" driver.
  std::wstring driver_name = FindInstalledPdfDriverName();
  std::wstring inf_path = FindPrnms009InfPath();
  if (driver_name.empty() && !inf_path.empty()) {
    AppendInstallLog("Staging prnms009.inf via pnputil and PrintUIEntry");
    RunHiddenWindowsCommand(
        L"\"" + NativeSystemTool(L"pnputil.exe") + L"\" /add-driver \"" + inf_path + L"\" /install",
        60000);
    RunHiddenWindowsCommand(
        L"\"" + NativeSystemTool(L"rundll32.exe") +
            L"\" printui.dll,PrintUIEntry /ia /m \"Microsoft Print To PDF\" /f \"" +
            inf_path + L"\" /q",
        60000);
    driver_name = FindInstalledPdfDriverName();
  }
  if (driver_name.empty()) {
    AppendInstallLog("Stopping Spooler and enabling Printing-PrintToPDFServices-Features via DISM /All");
    RunHiddenWindowsCommand(L"net.exe stop Spooler /y", 20000);
    RunHiddenWindowsCommand(
        L"\"" + NativeSystemTool(L"dism.exe") +
            L"\" /Online /Enable-Feature /FeatureName:Printing-PrintToPDFServices-Features /All /NoRestart",
        120000);
    EnsureSpoolerRunning(false);
    driver_name = FindInstalledPdfDriverName();
    if (driver_name.empty()) {
      inf_path = FindPrnms009InfPath();
      if (!inf_path.empty()) {
        RunHiddenWindowsCommand(
            L"\"" + NativeSystemTool(L"rundll32.exe") +
                L"\" printui.dll,PrintUIEntry /ia /m \"Microsoft Print To PDF\" /f \"" +
                inf_path + L"\" /q",
            60000);
        driver_name = FindInstalledPdfDriverName();
      }
    }
  }
  if (driver_name.empty()) {
    const std::string msg =
        !ps_error.empty()
            ? ps_error
            : "No se encontró el controlador Microsoft Print To PDF en Windows (verifique la característica Imprimir en PDF).";
    WriteInstallDiagnostic(msg);
    if (error_out) *error_out = msg;
    return false;
  }

  if (IsVirtualPrinterInstalled()) {
    return true;
  }

  // 4. Register "Torobyte Remote Printer" via AddPrinterW (V4-compatible null processor/datatype first).
  auto try_add_printer = [&](wchar_t* processor, wchar_t* datatype, DWORD* out_err) -> bool {
    PRINTER_INFO_2W pi2{};
    pi2.pPrinterName = const_cast<wchar_t*>(kWindowsPrinterName);
    pi2.pPortName = const_cast<wchar_t*>(kWindowsSpoolPort);
    pi2.pDriverName = const_cast<wchar_t*>(driver_name.c_str());
    pi2.pPrintProcessor = processor;
    pi2.pDatatype = datatype;
    pi2.pComment = const_cast<wchar_t*>(L"Impresora virtual de Torobyte Remote");
    pi2.Attributes = PRINTER_ATTRIBUTE_LOCAL;
    HANDLE added = AddPrinterW(nullptr, 2, reinterpret_cast<LPBYTE>(&pi2));
    if (added) {
      ClosePrinter(added);
      return true;
    }
    const DWORD e = GetLastError();
    if (out_err) *out_err = e;
    return e == ERROR_PRINTER_ALREADY_EXISTS || IsVirtualPrinterInstalled();
  };

  DWORD err = 0;
  if (try_add_printer(nullptr, nullptr, &err) ||
      try_add_printer(const_cast<wchar_t*>(L"winprint"), const_cast<wchar_t*>(L"XPS_PASS"), &err) ||
      try_add_printer(const_cast<wchar_t*>(L"WinPrint"), const_cast<wchar_t*>(L"RAW"), &err)) {
    AppendInstallLog("Installed Torobyte Remote Printer via Win32 AddPrinterW");
    return true;
  }

  AppendInstallLog("AddPrinterW failed err=" + std::to_string(err) + ", trying PrintUIEntry /if");
  if (!inf_path.empty()) {
    RunHiddenWindowsCommand(
        L"\"" + NativeSystemTool(L"rundll32.exe") +
            L"\" printui.dll,PrintUIEntry /if /b \"Torobyte Remote Printer\" /f \"" +
            inf_path + L"\" /r \"" + kWindowsSpoolPort + L"\" /m \"" + driver_name + L"\" /q",
        60000);
    if (IsVirtualPrinterInstalled()) return true;
  }

  const std::string msg =
      !ps_error.empty()
          ? ps_error
          : ("No se pudo registrar Torobyte Remote Printer (código Win32 " + std::to_string(err) + ").");
  AppendInstallLog("All install methods failed: " + msg);
  WriteInstallDiagnostic(msg);
  if (error_out) *error_out = msg;
  return false;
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
  // 1. Try via CrossDeskService (LocalSystem — installs silently with zero UAC prompt!).
  {
    const std::string reply = QueryCrossDeskService("install_printer", 125000);
    if (IsVirtualPrinterInstalled()) return true;
    (void)reply;
  }
  // 2. Try directly (succeeds if the current process is already Administrator).
  std::string direct_err;
  if (InstallVirtualPrinter(&direct_err)) return true;
  // 3. Fall back to UAC-elevated self-invocation.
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
    if (error_out) {
      const auto diag = ReadInstallDiagnostic();
      *error_out = !diag.empty() ? diag : "Se canceló la autorización de administrador.";
    }
    return false;
  }
  if (sei.hProcess) {
    WaitForSingleObject(sei.hProcess, 125000);
    CloseHandle(sei.hProcess);
  }
  const bool installed = IsVirtualPrinterInstalled();
  if (!installed && error_out) {
    const auto diag = ReadInstallDiagnostic();
    *error_out = !diag.empty() ? diag
                               : (!direct_err.empty() ? direct_err
                                                      : "No se pudo completar la instalación de la impresora virtual.");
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
