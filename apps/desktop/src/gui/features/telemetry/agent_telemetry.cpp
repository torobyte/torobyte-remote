#include "agent_telemetry.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <wtsapi32.h>
#elif defined(__APPLE__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <mach/mach.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#endif

namespace crossdesk::telemetry {
namespace {

std::string RunCapturedPipe(const std::string& cmd, int* exit_code_out) {
  std::string out;
#ifdef _WIN32
  FILE* fp = _popen(cmd.c_str(), "r");
#else
  FILE* fp = popen(cmd.c_str(), "r");
#endif
  if (!fp) {
    if (exit_code_out) *exit_code_out = -1;
    return "No se pudo iniciar el proceso de diagnóstico.";
  }
  char buf[512];
  while (std::fgets(buf, sizeof(buf), fp)) {
    out.append(buf);
    if (out.size() >= 28000) {
      out.append("\n... (salida truncada)");
      break;
    }
  }
#ifdef _WIN32
  const int rc = _pclose(fp);
#else
  const int rc = pclose(fp);
#endif
  if (exit_code_out) *exit_code_out = rc;
  return out;
}

std::string SanitizeHostArg(const std::string& raw) {
  std::string out;
  for (unsigned char c : raw) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':') {
      out.push_back(static_cast<char>(c));
    }
    if (out.size() >= 80) break;
  }
  return out.empty() ? "8.8.8.8" : out;
}

double SampleCpuPercent() {
#ifdef _WIN32
  static uint64_t prev_idle = 0, prev_kernel = 0, prev_user = 0;
  auto read_times = [](uint64_t& idle, uint64_t& kernel, uint64_t& user) -> bool {
    FILETIME idle_ft{}, kernel_ft{}, user_ft{};
    if (!GetSystemTimes(&idle_ft, &kernel_ft, &user_ft)) return false;
    auto to_u64 = [](const FILETIME& ft) -> uint64_t {
      return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    idle = to_u64(idle_ft);
    kernel = to_u64(kernel_ft);
    user = to_u64(user_ft);
    return true;
  };
  if (prev_kernel == 0 && prev_user == 0) {
    if (!read_times(prev_idle, prev_kernel, prev_user)) return 0.0;
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
  }
  uint64_t idle = 0, kernel = 0, user = 0;
  if (!read_times(idle, kernel, user)) return 0.0;
  double pct = 0.0;
  const uint64_t d_idle = idle >= prev_idle ? (idle - prev_idle) : 0;
  const uint64_t d_total =
      (kernel >= prev_kernel ? (kernel - prev_kernel) : 0) +
      (user >= prev_user ? (user - prev_user) : 0);
  if (d_total > 0 && d_total >= d_idle) {
    pct = (static_cast<double>(d_total - d_idle) * 100.0) /
          static_cast<double>(d_total);
  }
  prev_idle = idle;
  prev_kernel = kernel;
  prev_user = user;
  return std::clamp(pct, 0.0, 100.0);
#elif defined(__APPLE__)
  static uint64_t prev_total = 0, prev_idle = 0;
  auto read_cpu = [](uint64_t& total, uint64_t& idle) -> bool {
    host_cpu_load_info_data_t cpuinfo{};
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO,
                        reinterpret_cast<host_info_t>(&cpuinfo),
                        &count) != KERN_SUCCESS) {
      return false;
    }
    total = static_cast<uint64_t>(cpuinfo.cpu_ticks[CPU_STATE_USER]) +
            static_cast<uint64_t>(cpuinfo.cpu_ticks[CPU_STATE_SYSTEM]) +
            static_cast<uint64_t>(cpuinfo.cpu_ticks[CPU_STATE_NICE]) +
            static_cast<uint64_t>(cpuinfo.cpu_ticks[CPU_STATE_IDLE]);
    idle = static_cast<uint64_t>(cpuinfo.cpu_ticks[CPU_STATE_IDLE]);
    return true;
  };
  if (prev_total == 0) {
    if (!read_cpu(prev_total, prev_idle)) return 0.0;
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
  }
  uint64_t total = 0, idle = 0;
  if (!read_cpu(total, idle)) return 0.0;
  double pct = 0.0;
  if (total > prev_total) {
    const uint64_t dt = total - prev_total;
    const uint64_t di = idle >= prev_idle ? (idle - prev_idle) : 0;
    if (dt >= di) pct = (static_cast<double>(dt - di) * 100.0) / static_cast<double>(dt);
  }
  prev_total = total;
  prev_idle = idle;
  return std::clamp(pct, 0.0, 100.0);
#else
  return 0.0;
#endif
}

std::string DetectLocalIp() {
#ifdef _WIN32
  ULONG buf_len = 16384;
  std::vector<uint8_t> buf(buf_len);
  auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
                           nullptr, addrs, &buf_len) == NO_ERROR) {
    for (auto* a = addrs; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
        if (u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET) {
          char ip[INET_ADDRSTRLEN]{};
          auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
          if (InetNtopA(AF_INET, &sin->sin_addr, ip, sizeof(ip))) {
            if (std::strncmp(ip, "169.254.", 8) != 0) return std::string(ip);
          }
        }
      }
    }
  }
  return "";
#else
  struct ifaddrs* ifaddr = nullptr;
  if (getifaddrs(&ifaddr) != 0 || !ifaddr) return "";
  std::string best;
  for (auto* ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
    char ip[INET_ADDRSTRLEN]{};
    auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
    if (!inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
    if (std::strcmp(ip, "127.0.0.1") == 0 || std::strncmp(ip, "169.254.", 8) == 0) continue;
    best = ip;
    break;
  }
  freeifaddrs(ifaddr);
  return best;
#endif
}

}  // namespace

account::TelemetryPayload CollectSystemTelemetry(
    const std::string& device_id, const std::string& app_version) {
  account::TelemetryPayload p;
  p.device_id = device_id;
  p.app_version = app_version;
  p.cpu_percent = SampleCpuPercent();
  p.ip_local = DetectLocalIp();

#ifdef _WIN32
  p.os_name = "Windows";
  {
    HKEY hkey = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                      0, KEY_READ | KEY_WOW64_64KEY, &hkey) == ERROR_SUCCESS) {
      auto read_reg_str = [&](const char* val) -> std::string {
        char buf[128]{};
        DWORD sz = sizeof(buf) - 1;
        DWORD type = 0;
        if (RegQueryValueExA(hkey, val, nullptr, &type,
                             reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ)) {
          return std::string(buf);
        }
        return "";
      };
      std::string prod = read_reg_str("ProductName");
      std::string disp = read_reg_str("DisplayVersion");
      std::string bld = read_reg_str("CurrentBuildNumber");
      RegCloseKey(hkey);
      int bld_num = bld.empty() ? 0 : std::atoi(bld.c_str());
      if (bld_num >= 22000 && prod.find("Windows 10") != std::string::npos &&
          prod.find("Server") == std::string::npos) {
        prod.replace(prod.find("Windows 10"), 10, "Windows 11");
      }
      if (!prod.empty()) {
        p.os_version = prod;
        if (!disp.empty()) p.os_version += " " + disp;
      } else if (!bld.empty()) {
        p.os_version = "Build " + bld;
      }
    }
  }
  char hbuf[256]{};
  DWORD hlen = sizeof(hbuf);
  if (GetComputerNameA(hbuf, &hlen) && hlen > 0) p.hostname = hbuf;
  {
    const DWORD active_sid = WTSGetActiveConsoleSessionId();
    LPSTR wts_user = nullptr;
    DWORD wts_bytes = 0;
    if (active_sid != 0xFFFFFFFF &&
        WTSQuerySessionInformationA(WTS_CURRENT_SERVER_HANDLE, active_sid,
                                    WTSUserName, &wts_user, &wts_bytes) &&
        wts_user && *wts_user) {
      p.logged_user = wts_user;
    }
    if (wts_user) WTSFreeMemory(wts_user);
    if (p.logged_user.empty()) {
      char ubuf[256]{};
      DWORD ulen = sizeof(ubuf);
      if (GetUserNameA(ubuf, &ulen) && ulen > 0) p.logged_user = ubuf;
    }
  }
  p.uptime_seconds = static_cast<int64_t>(GetTickCount64() / 1000ULL);
  MEMORYSTATUSEX mem{};
  mem.dwLength = sizeof(mem);
  if (GlobalMemoryStatusEx(&mem)) {
    p.ram_total_mb = static_cast<int64_t>(mem.ullTotalPhys / (1024ULL * 1024ULL));
    p.ram_used_mb = static_cast<int64_t>((mem.ullTotalPhys - mem.ullAvailPhys) / (1024ULL * 1024ULL));
  }
  ULARGE_INTEGER free_b{}, total_b{}, total_free{};
  if (GetDiskFreeSpaceExW(L"C:\\", &free_b, &total_b, &total_free) && total_b.QuadPart > 0) {
    const double gb = 1024.0 * 1024.0 * 1024.0;
    p.disk_total_gb = static_cast<double>(total_b.QuadPart) / gb;
    p.disk_used_gb = static_cast<double>(total_b.QuadPart - free_b.QuadPart) / gb;
  }
#elif defined(__APPLE__)
  p.os_name = "macOS";
  char osv[64]{};
  size_t osv_len = sizeof(osv);
  if (sysctlbyname("kern.osproductversion", osv, &osv_len, nullptr, 0) == 0) {
    p.os_version = osv;
  }
  char hbuf[256]{};
  if (gethostname(hbuf, sizeof(hbuf) - 1) == 0) p.hostname = hbuf;
  if (const char* user = std::getenv("USER"); user && *user) p.logged_user = user;
  struct timeval boottime{};
  size_t bt_len = sizeof(boottime);
  int mib[2] = {CTL_KERN, KERN_BOOTTIME};
  if (sysctl(mib, 2, &boottime, &bt_len, nullptr, 0) == 0 && boottime.tv_sec > 0) {
    const auto now = std::time(nullptr);
    if (now > boottime.tv_sec) p.uptime_seconds = static_cast<int64_t>(now - boottime.tv_sec);
  }
  uint64_t memsize = 0;
  size_t ms_len = sizeof(memsize);
  if (sysctlbyname("hw.memsize", &memsize, &ms_len, nullptr, 0) == 0) {
    p.ram_total_mb = static_cast<int64_t>(memsize / (1024ULL * 1024ULL));
    vm_size_t page_size = 4096;
    host_page_size(mach_host_self(), &page_size);
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                          reinterpret_cast<host_info64_t>(&vm),
                          &count) == KERN_SUCCESS) {
      const uint64_t used_pages =
          static_cast<uint64_t>(vm.active_count) +
          static_cast<uint64_t>(vm.wire_count) +
          static_cast<uint64_t>(vm.compressor_page_count);
      p.ram_used_mb = std::min(
          p.ram_total_mb,
          static_cast<int64_t>((used_pages * static_cast<uint64_t>(page_size)) /
                               (1024ULL * 1024ULL)));
    }
  }
  struct statvfs st{};
  if (statvfs("/", &st) == 0 && st.f_blocks > 0) {
    const double gb = 1024.0 * 1024.0 * 1024.0;
    const double total = static_cast<double>(st.f_blocks) * static_cast<double>(st.f_frsize);
    const double avail = static_cast<double>(st.f_bavail) * static_cast<double>(st.f_frsize);
    p.disk_total_gb = total / gb;
    p.disk_used_gb = std::max(0.0, (total - avail) / gb);
  }
#else
  p.os_name = "Linux";
  char hbuf[256]{};
  if (gethostname(hbuf, sizeof(hbuf) - 1) == 0) p.hostname = hbuf;
  if (const char* user = std::getenv("USER"); user && *user) p.logged_user = user;
  struct sysinfo si{};
  if (sysinfo(&si) == 0) {
    p.uptime_seconds = static_cast<int64_t>(si.uptime);
    const uint64_t unit = si.mem_unit ? si.mem_unit : 1;
    p.ram_total_mb = static_cast<int64_t>((static_cast<uint64_t>(si.totalram) * unit) / (1024ULL * 1024ULL));
    p.ram_used_mb = static_cast<int64_t>((static_cast<uint64_t>(si.totalram - si.freeram) * unit) / (1024ULL * 1024ULL));
  }
#endif
  return p;
}

CommandExecResult ExecuteHeadlessCommand(const std::string& command_type,
                                         const std::string& command_arg) {
  CommandExecResult res;
  std::string cmd;
#ifdef _WIN32
  if (command_type == "diag_sysinfo") {
    cmd = "cmd /C \"systeminfo | findstr /B /C:\"OS\" /C:\"Nombre\" /C:\"System\" /C:\"Memoria\" /C:\"Total\"\" 2>&1";
  } else if (command_type == "diag_net") {
    cmd = "cmd /C \"ipconfig /all\" 2>&1";
  } else if (command_type == "diag_processes") {
    cmd = "powershell -NoProfile -Command \"Get-Process | Sort-Object CPU -Descending | Select-Object -First 15 Name,Id,CPU,@{N='RAM_MB';E={[math]::Round($_.WorkingSet64/1MB,1)}} | Format-Table -AutoSize\" 2>&1";
  } else if (command_type == "diag_ping") {
    cmd = "ping -n 4 " + SanitizeHostArg(command_arg) + " 2>&1";
  } else if (command_type == "shell") {
    cmd = "cmd /C \"" + command_arg + "\" 2>&1";
  }
#elif defined(__APPLE__)
  if (command_type == "diag_sysinfo") {
    cmd = "sw_vers && uname -a && uptime && df -h / 2>&1";
  } else if (command_type == "diag_net") {
    cmd = "ifconfig | grep -E '^[a-z]|inet ' 2>&1";
  } else if (command_type == "diag_processes") {
    cmd = "ps -Ao pid,pcpu,pmem,comm -r | head -n 16 2>&1";
  } else if (command_type == "diag_ping") {
    cmd = "ping -c 4 " + SanitizeHostArg(command_arg) + " 2>&1";
  } else if (command_type == "shell") {
    cmd = "/bin/sh -c \"" + command_arg + "\" 2>&1";
  }
#else
  if (command_type == "diag_sysinfo") {
    cmd = "uname -a && uptime && free -h && df -h / 2>&1";
  } else if (command_type == "diag_net") {
    cmd = "ip -brief addr 2>&1 || ifconfig 2>&1";
  } else if (command_type == "diag_processes") {
    cmd = "ps -eo pid,pcpu,pmem,comm --sort=-pcpu | head -n 16 2>&1";
  } else if (command_type == "diag_ping") {
    cmd = "ping -c 4 " + SanitizeHostArg(command_arg) + " 2>&1";
  } else if (command_type == "shell") {
    cmd = "/bin/sh -c \"" + command_arg + "\" 2>&1";
  }
#endif
  if (cmd.empty()) {
    res.status = "failed";
    res.output = "Tipo de comando no soportado.";
    res.exit_code = 1;
    return res;
  }
  res.output = RunCapturedPipe(cmd, &res.exit_code);
  res.status = (res.exit_code == 0) ? "completed" : "failed";
  return res;
}

}  // namespace crossdesk::telemetry
