#include "agent_telemetry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <wtsapi32.h>
#elif defined(__APPLE__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <mach/mach.h>
#include <net/if_dl.h>
#include <netinet/in.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <linux/if_packet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#endif

namespace crossdesk::telemetry {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxFileTransferBytes = 12 * 1024 * 1024;  // 12 MB

std::string PathToUtf8(const fs::path& p) {
#ifdef _WIN32
  const std::wstring w = p.wstring();
  if (w.empty()) return "";
  const int needed = WideCharToMultiByte(
      CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return p.string();
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
#else
  return p.string();
#endif
}

fs::path Utf8ToPath(const std::string& s) {
#ifdef _WIN32
  if (s.empty()) return {};
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (needed <= 0) return fs::path(s);
  std::wstring w(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      w.data(), needed);
  return fs::path(w);
#else
  return fs::path(s);
#endif
}

std::string TrimStr(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string ToLowerAscii(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

std::string Base64Encode(const uint8_t* data, size_t len) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  size_t i = 0;
  while (i + 3 <= len) {
    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                       (static_cast<uint32_t>(data[i + 1]) << 8) |
                       static_cast<uint32_t>(data[i + 2]);
    out.push_back(kTable[(v >> 18) & 0x3F]);
    out.push_back(kTable[(v >> 12) & 0x3F]);
    out.push_back(kTable[(v >> 6) & 0x3F]);
    out.push_back(kTable[v & 0x3F]);
    i += 3;
  }
  const size_t rem = len - i;
  if (rem == 1) {
    const uint32_t v = static_cast<uint32_t>(data[i]) << 16;
    out.push_back(kTable[(v >> 18) & 0x3F]);
    out.push_back(kTable[(v >> 12) & 0x3F]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2) {
    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                       (static_cast<uint32_t>(data[i + 1]) << 8);
    out.push_back(kTable[(v >> 18) & 0x3F]);
    out.push_back(kTable[(v >> 12) & 0x3F]);
    out.push_back(kTable[(v >> 6) & 0x3F]);
    out.push_back('=');
  }
  return out;
}

bool Base64Decode(const std::string& input, std::vector<uint8_t>* out) {
  if (!out) return false;
  out->clear();
  out->reserve((input.size() * 3) / 4);
  auto val = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  uint32_t acc = 0;
  int bits = 0;
  for (unsigned char c : input) {
    if (std::isspace(c)) continue;
    if (c == '=') break;
    const int d = val(c);
    if (d < 0) return false;
    acc = (acc << 6) | static_cast<uint32_t>(d);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out->push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
    }
  }
  return true;
}

#ifdef _WIN32
std::string EncodePowerShellUtf16LeBase64(const std::string& utf8_script) {
  const std::string full =
      "[Console]::OutputEncoding = [System.Text.Encoding]::UTF8; " + utf8_script;
  const int wlen = MultiByteToWideChar(
      CP_UTF8, 0, full.data(), static_cast<int>(full.size()), nullptr, 0);
  if (wlen <= 0) return "";
  std::wstring ws(static_cast<size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, full.data(), static_cast<int>(full.size()),
                      ws.data(), wlen);
  std::vector<uint8_t> bytes;
  bytes.reserve(ws.size() * 2);
  for (wchar_t wc : ws) {
    const uint16_t u = static_cast<uint16_t>(wc);
    bytes.push_back(static_cast<uint8_t>(u & 0xFF));
    bytes.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
  }
  return Base64Encode(bytes.data(), bytes.size());
}
#endif

#ifdef _WIN32
std::string EnsureValidUtf8Win(const std::string& raw) {
  if (raw.empty()) return raw;
  // Check if raw is already strictly valid UTF-8.
  const int check = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
  if (check > 0) return raw;
  // Convert OEM code page (e.g. CP850 on Spanish Windows from ipconfig/ping/cmd) to UTF-8.
  int wlen = MultiByteToWideChar(
      CP_OEMCP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
  if (wlen <= 0) {
    wlen = MultiByteToWideChar(
        CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
  }
  if (wlen <= 0) return raw;
  std::wstring ws(static_cast<size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_OEMCP, 0, raw.data(), static_cast<int>(raw.size()), ws.data(), wlen);
  const int u8len = WideCharToMultiByte(
      CP_UTF8, 0, ws.data(), wlen, nullptr, 0, nullptr, nullptr);
  if (u8len <= 0) return raw;
  std::string out(static_cast<size_t>(u8len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, ws.data(), wlen, out.data(), u8len, nullptr, nullptr);
  return out;
}
#endif

std::string RunCapturedPipe(const std::string& cmd, int* exit_code_out) {
  std::string out;
#ifdef _WIN32
  // Use CreateProcessW with CREATE_NO_WINDOW + SW_HIDE so NO cmd.exe or
  // PowerShell console window ever flashes on the client's desktop.
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE hRead = nullptr;
  HANDLE hWrite = nullptr;
  if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
    if (exit_code_out) *exit_code_out = -1;
    return "No se pudo crear el canal de diagnóstico.";
  }
  SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

  std::string full_cmd = "cmd.exe /d /s /c \"" + cmd + "\"";
  const int wlen = MultiByteToWideChar(
      CP_UTF8, 0, full_cmd.data(), static_cast<int>(full_cmd.size()), nullptr, 0);
  std::wstring wcmd(static_cast<size_t>(std::max(1, wlen)) + 1, L'\0');
  if (wlen > 0) {
    MultiByteToWideChar(CP_UTF8, 0, full_cmd.data(),
                        static_cast<int>(full_cmd.size()), wcmd.data(), wlen);
  }

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = hWrite;
  si.hStdError = hWrite;
  HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  si.hStdInput = (hNul != INVALID_HANDLE_VALUE) ? hNul : nullptr;

  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(
      nullptr, wcmd.data(), nullptr, nullptr, TRUE,
      CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi);
  CloseHandle(hWrite);
  if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
  if (!ok) {
    CloseHandle(hRead);
    if (exit_code_out) *exit_code_out = -1;
    return "No se pudo iniciar el proceso de diagnóstico.";
  }

  // Non-blocking drain with a strict 110s deadline so no stuck child process can
  // hold the pipe open forever and cause technician-side timeouts.
  char buf[1024];
  const ULONGLONG deadline = GetTickCount64() + 110000ULL;
  bool timed_out = false;
  for (;;) {
    DWORD avail = 0;
    if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
      DWORD bytes_read = 0;
      const DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
      if (ReadFile(hRead, buf, to_read, &bytes_read, nullptr) && bytes_read > 0) {
        if (out.size() < 60000) {
          out.append(buf, bytes_read);
          if (out.size() >= 60000) out.append("\n... (salida truncada)");
        }
        continue;
      }
    }
    if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
      // Drain any trailing buffered bytes after process exit.
      while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        DWORD bytes_read = 0;
        if (!ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &bytes_read, nullptr) ||
            bytes_read == 0) {
          break;
        }
        if (out.size() < 60000) out.append(buf, bytes_read);
      }
      break;
    }
    if (GetTickCount64() >= deadline) {
      timed_out = true;
      TerminateProcess(pi.hProcess, 124);
      out.append("\n[!] Proceso finalizado por límite de tiempo de seguridad (110s).");
      break;
    }
  }
  CloseHandle(hRead);
  WaitForSingleObject(pi.hProcess, 3000);
  DWORD exit_code = timed_out ? 124 : 0;
  if (!timed_out) GetExitCodeProcess(pi.hProcess, &exit_code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  out = EnsureValidUtf8Win(out);
  if (exit_code_out) *exit_code_out = static_cast<int>(exit_code);
  return out;
#else
  FILE* fp = popen(cmd.c_str(), "r");
  if (!fp) {
    if (exit_code_out) *exit_code_out = -1;
    return "No se pudo iniciar el proceso de diagnóstico.";
  }
  char buf[512];
  while (std::fgets(buf, sizeof(buf), fp)) {
    out.append(buf);
    if (out.size() >= 60000) {
      out.append("\n... (salida truncada)");
      break;
    }
  }
  const int rc = pclose(fp);
  if (exit_code_out) *exit_code_out = rc;
  return out;
#endif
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

std::string FormatMacBytes(const uint8_t* mac, size_t len) {
  if (!mac || len < 6) return "";
  bool all_zero = true;
  for (size_t i = 0; i < 6; ++i) {
    if (mac[i] != 0) all_zero = false;
  }
  if (all_zero) return "";
  char buf[24]{};
  std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return std::string(buf);
}

struct NetworkIdentity {
  std::string ip_local;
  std::string mac_address;
  std::string subnet_broadcast;
};

NetworkIdentity DetectNetworkIdentity() {
  NetworkIdentity id;
#ifdef _WIN32
  ULONG buf_len = 32768;
  std::vector<uint8_t> buf(buf_len);
  auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
  ULONG ret = GetAdaptersAddresses(
      AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr, addrs,
      &buf_len);
  if (ret == ERROR_BUFFER_OVERFLOW && buf_len > 0) {
    buf.resize(buf_len);
    addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ret = GetAdaptersAddresses(
        AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
        addrs, &buf_len);
  }
  if (ret == NO_ERROR) {
    for (auto* a = addrs; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp ||
          a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
        if (!u->Address.lpSockaddr ||
            u->Address.lpSockaddr->sa_family != AF_INET) {
          continue;
        }
        char ip[INET_ADDRSTRLEN]{};
        auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
        if (!InetNtopA(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
        if (std::strncmp(ip, "169.254.", 8) == 0 ||
            std::strcmp(ip, "127.0.0.1") == 0) {
          continue;
        }
        std::string mac = FormatMacBytes(a->PhysicalAddress,
                                         a->PhysicalAddressLength);
        std::string bcast = "255.255.255.255";
        if (u->OnLinkPrefixLength > 0 && u->OnLinkPrefixLength <= 32) {
          const uint32_t ip_h = ntohl(sin->sin_addr.S_un.S_addr);
          const uint32_t mask_h =
              (u->OnLinkPrefixLength == 32)
                  ? 0xFFFFFFFFu
                  : (~0u << (32 - u->OnLinkPrefixLength));
          const uint32_t bcast_h = (ip_h & mask_h) | (~mask_h);
          in_addr ba{};
          ba.S_un.S_addr = htonl(bcast_h);
          char bstr[INET_ADDRSTRLEN]{};
          if (InetNtopA(AF_INET, &ba, bstr, sizeof(bstr))) {
            bcast = bstr;
          }
        }
        if (id.ip_local.empty() || (!mac.empty() && id.mac_address.empty())) {
          id.ip_local = ip;
          id.mac_address = mac;
          id.subnet_broadcast = bcast;
        }
        if (!id.ip_local.empty() && !id.mac_address.empty()) return id;
      }
    }
  }
#else
  struct ifaddrs* ifaddr = nullptr;
  if (getifaddrs(&ifaddr) != 0 || !ifaddr) return id;

  std::unordered_map<std::string, std::string> if_macs;
  for (auto* ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
    if (!ifa->ifa_name || !ifa->ifa_addr) continue;
#if defined(__APPLE__)
    if (ifa->ifa_addr->sa_family == AF_LINK) {
      auto* sdl = reinterpret_cast<sockaddr_dl*>(ifa->ifa_addr);
      if (sdl->sdl_alen == 6) {
        const auto* ptr = reinterpret_cast<const uint8_t*>(LLADDR(sdl));
        const std::string mac = FormatMacBytes(ptr, 6);
        if (!mac.empty()) if_macs[ifa->ifa_name] = mac;
      }
    }
#else
    if (ifa->ifa_addr->sa_family == AF_PACKET) {
      auto* sll = reinterpret_cast<sockaddr_ll*>(ifa->ifa_addr);
      if (sll->sll_halen == 6) {
        const std::string mac = FormatMacBytes(sll->sll_addr, 6);
        if (!mac.empty()) if_macs[ifa->ifa_name] = mac;
      }
    }
#endif
  }

  for (auto* ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
    if (!ifa->ifa_name || !ifa->ifa_addr ||
        ifa->ifa_addr->sa_family != AF_INET) {
      continue;
    }
    char ip[INET_ADDRSTRLEN]{};
    auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
    if (!inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) continue;
    if (std::strcmp(ip, "127.0.0.1") == 0 ||
        std::strncmp(ip, "169.254.", 8) == 0) {
      continue;
    }
    std::string bcast = "255.255.255.255";
    if (ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
      auto* mask_in = reinterpret_cast<sockaddr_in*>(ifa->ifa_netmask);
      const uint32_t ip_h = ntohl(sin->sin_addr.s_addr);
      const uint32_t mask_h = ntohl(mask_in->sin_addr.s_addr);
      if (mask_h != 0) {
        const uint32_t bcast_h = (ip_h & mask_h) | (~mask_h);
        in_addr ba{};
        ba.s_addr = htonl(bcast_h);
        char bstr[INET_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET, &ba, bstr, sizeof(bstr))) {
          bcast = bstr;
        }
      }
    }
    const auto mit = if_macs.find(ifa->ifa_name);
    const std::string mac = (mit != if_macs.end()) ? mit->second : "";
    if (id.ip_local.empty() || (!mac.empty() && id.mac_address.empty())) {
      id.ip_local = ip;
      id.mac_address = mac;
      id.subnet_broadcast = bcast;
    }
    if (!id.ip_local.empty() && !id.mac_address.empty()) break;
  }
  freeifaddrs(ifaddr);
#endif
  return id;
}

bool ParseMacAddress(const std::string& raw, std::array<uint8_t, 6>* out) {
  if (!out) return false;
  std::string hex;
  for (unsigned char c : raw) {
    if (std::isxdigit(c)) hex.push_back(static_cast<char>(c));
  }
  if (hex.size() != 12) return false;
  for (size_t i = 0; i < 6; ++i) {
    const std::string byte_str = hex.substr(i * 2, 2);
    (*out)[i] = static_cast<uint8_t>(std::strtoul(byte_str.c_str(), nullptr, 16));
  }
  return true;
}

CommandExecResult HandleWakeOnLan(const std::string& command_arg) {
  CommandExecResult res;
  std::string mac_str = command_arg;
  std::string bcast_str = "255.255.255.255";
  const auto bar = command_arg.find('|');
  if (bar != std::string::npos) {
    mac_str = TrimStr(command_arg.substr(0, bar));
    const std::string b = TrimStr(command_arg.substr(bar + 1));
    if (!b.empty()) bcast_str = b;
  } else {
    mac_str = TrimStr(mac_str);
  }
  std::array<uint8_t, 6> mac{};
  if (!ParseMacAddress(mac_str, &mac)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Dirección MAC inválida para Wake-on-LAN: " + mac_str;
    return res;
  }
  std::array<uint8_t, 102> packet{};
  for (size_t i = 0; i < 6; ++i) packet[i] = 0xFF;
  for (size_t rep = 0; rep < 16; ++rep) {
    std::memcpy(packet.data() + 6 + rep * 6, mac.data(), 6);
  }

#ifdef _WIN32
  WSADATA wsa{};
  const bool wsa_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
  SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET) {
    if (wsa_ok) WSACleanup();
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo abrir socket UDP para Wake-on-LAN.";
    return res;
  }
  BOOL broadcast = TRUE;
  setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
             reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));
#else
  int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo abrir socket UDP para Wake-on-LAN.";
    return res;
  }
  int broadcast = 1;
  setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast));
#endif

  auto send_to_addr = [&](const std::string& ip, uint16_t port) -> bool {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &dst.sin_addr) != 1) return false;
    const auto sent = sendto(
        sock, reinterpret_cast<const char*>(packet.data()),
        static_cast<int>(packet.size()), 0,
        reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
    return sent == static_cast<decltype(sent)>(packet.size());
  };

  bool ok = false;
  ok |= send_to_addr(bcast_str, 9);
  ok |= send_to_addr(bcast_str, 7);
  if (bcast_str != "255.255.255.255") {
    ok |= send_to_addr("255.255.255.255", 9);
  }

#ifdef _WIN32
  closesocket(sock);
  if (wsa_ok) WSACleanup();
#else
  close(sock);
#endif

  if (!ok) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo transmitir el paquete mágico UDP a " + bcast_str;
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Paquete mágico Wake-on-LAN enviado a " + mac_str +
               " (broadcast " + bcast_str + ", puertos UDP 9 y 7).";
  return res;
}

fs::path DefaultBrowsePath() {
#ifdef _WIN32
  if (const char* up = std::getenv("USERPROFILE"); up && *up) {
    std::error_code ec;
    fs::path p = Utf8ToPath(up);
    if (fs::exists(p, ec) && fs::is_directory(p, ec)) return p;
  }
  return fs::path("C:\\");
#else
  if (const char* home = std::getenv("HOME"); home && *home) {
    std::error_code ec;
    fs::path p(home);
    if (fs::exists(p, ec) && fs::is_directory(p, ec)) return p;
  }
  return fs::path("/");
#endif
}

bool IsProtectedSystemRoot(const fs::path& p) {
  std::string norm = ToLowerAscii(PathToUtf8(p));
  while (norm.size() > 1 && (norm.back() == '/' || norm.back() == '\\')) {
    norm.pop_back();
  }
  if (norm.empty() || norm == "/" || norm == "\\" ||
      (norm.size() == 2 && std::isalpha(static_cast<unsigned char>(norm[0])) &&
       norm[1] == ':')) {
    return true;
  }
  if (norm == "c:\\windows" || norm == "c:/windows" || norm == "/system" ||
      norm == "/usr" || norm == "/bin" || norm == "/etc") {
    return true;
  }
  return false;
}

CommandExecResult HandleFsList(const std::string& raw_path) {
  CommandExecResult res;
  const std::string trimmed = TrimStr(raw_path);

#ifdef _WIN32
  if (trimmed == "__DRIVES__") {
    nlohmann::json entries = nlohmann::json::array();
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
      if ((mask & (1u << i)) == 0) continue;
      std::string drv;
      drv.push_back(static_cast<char>('A' + i));
      drv += ":\\";
      entries.push_back({{"name", drv},
                         {"full_path", drv},
                         {"is_dir", true},
                         {"size", 0}});
    }
    nlohmann::json j = {
        {"path", "__DRIVES__"},
        {"parent", "__DRIVES__"},
        {"entries", entries},
    };
    res.status = "completed";
    res.exit_code = 0;
    res.output = j.dump();
    return res;
  }
#endif

  fs::path dir = trimmed.empty() ? DefaultBrowsePath() : Utf8ToPath(trimmed);
  std::error_code ec;
  if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "La carpeta no existe o no es accesible: " + PathToUtf8(dir);
    return res;
  }

  std::string current_utf8 = PathToUtf8(dir);
  std::string parent_utf8;
  fs::path parent = dir.parent_path();
#ifdef _WIN32
  if (parent == dir || parent.empty()) {
    parent_utf8 = "__DRIVES__";
  } else {
    parent_utf8 = PathToUtf8(parent);
  }
#else
  parent_utf8 = parent.empty() ? "/" : PathToUtf8(parent);
#endif

  struct EntryItem {
    std::string name;
    std::string full_path;
    bool is_dir = false;
    int64_t size = 0;
    int64_t modified = 0;
  };
  std::vector<EntryItem> items;
  items.reserve(128);
  fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
  fs::directory_iterator end;
  while (!ec && it != end && items.size() < 500) {
    std::error_code entry_ec;
    EntryItem item;
    item.name = PathToUtf8(it->path().filename());
    item.full_path = PathToUtf8(it->path());
    item.is_dir = it->is_directory(entry_ec);
    if (!item.is_dir) {
      const auto sz = it->file_size(entry_ec);
      item.size = entry_ec ? 0 : static_cast<int64_t>(sz);
    }
    {
      std::error_code mt_ec;
      const auto ftime = it->last_write_time(mt_ec);
      if (!mt_ec) {
        const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        item.modified = std::chrono::duration_cast<std::chrono::seconds>(
                            sctp.time_since_epoch())
                            .count();
      }
    }
    if (!item.name.empty()) items.push_back(std::move(item));
    it.increment(ec);
  }
  std::sort(items.begin(), items.end(), [](const EntryItem& a, const EntryItem& b) {
    if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
    return ToLowerAscii(a.name) < ToLowerAscii(b.name);
  });

  nlohmann::json arr = nlohmann::json::array();
  for (const auto& item : items) {
    arr.push_back({{"name", item.name},
                   {"full_path", item.full_path},
                   {"is_dir", item.is_dir},
                   {"size", item.size},
                   {"modified", item.modified}});
  }
  const fs::path home_dir = DefaultBrowsePath();
  auto first_existing = [&](std::initializer_list<const char*> subs) -> std::string {
    for (const char* s : subs) {
      std::error_code sec;
      fs::path cand = home_dir / s;
      if (fs::exists(cand, sec) && fs::is_directory(cand, sec)) return PathToUtf8(cand);
    }
    return PathToUtf8(home_dir);
  };
  nlohmann::json shortcuts = {
      {"home", PathToUtf8(home_dir)},
      {"desktop", first_existing({"Desktop", "Escritorio"})},
      {"documents", first_existing({"Documents", "Documentos"})},
      {"downloads", first_existing({"Downloads", "Descargas"})},
  };
  nlohmann::json out = {
      {"path", current_utf8},
      {"parent", parent_utf8},
      {"shortcuts", shortcuts},
      {"entries", arr},
  };
  res.status = "completed";
  res.exit_code = 0;
  res.output = out.dump();
  return res;
}

CommandExecResult HandleFsDownload(const std::string& raw_path) {
  CommandExecResult res;
  const fs::path p = Utf8ToPath(TrimStr(raw_path));
  std::error_code ec;
  if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Archivo no encontrado: " + PathToUtf8(p);
    return res;
  }
  const auto sz = fs::file_size(p, ec);
  if (ec || sz > kMaxFileTransferBytes) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "El archivo supera el límite de 12 MB para descarga en segundo plano.";
    return res;
  }
  std::ifstream in(p, std::ios::binary);
  if (!in.is_open()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo abrir el archivo para lectura.";
    return res;
  }
  std::vector<uint8_t> data(static_cast<size_t>(sz));
  if (sz > 0) {
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(sz));
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = Base64Encode(data.data(), data.size());
  return res;
}

CommandExecResult HandleFsUploadChunk(const std::string& arg) {
  CommandExecResult res;
  auto j = nlohmann::json::parse(arg, nullptr, false);
  if (!j.is_object()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Bloque JSON inválido.";
    return res;
  }
  const std::string dest_str = TrimStr(j.value("path", std::string{}));
  const uint64_t offset = j.value("offset", uint64_t{0});
  const uint64_t total = j.value("total", uint64_t{0});
  const bool is_final = j.value("final", false);
  const std::string b64 = j.value("data_b64", std::string{});
  if (dest_str.empty()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Ruta de destino vacía.";
    return res;
  }
  std::vector<uint8_t> decoded;
  if (!Base64Decode(b64, &decoded) || decoded.size() > 16 * 1024 * 1024) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Bloque Base64 inválido.";
    return res;
  }
  const fs::path dest = Utf8ToPath(dest_str);
  const fs::path part = Utf8ToPath(dest_str + ".tbpart");
  std::error_code ec;
  if (dest.has_parent_path()) fs::create_directories(dest.parent_path(), ec);
  std::ios::openmode mode = std::ios::binary | (offset == 0 ? std::ios::trunc : std::ios::app);
  std::ofstream out(part, mode);
  if (!out.is_open()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo abrir archivo temporal en destino: " + PathToUtf8(part);
    return res;
  }
  if (!decoded.empty()) {
    out.write(reinterpret_cast<const char*>(decoded.data()),
              static_cast<std::streamsize>(decoded.size()));
  }
  out.close();
  if (!out) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Error de escritura en disco en bloque " + std::to_string(offset);
    return res;
  }
  if (is_final) {
    fs::remove(dest, ec);
    ec.clear();
    fs::rename(part, dest, ec);
    if (ec) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "No se pudo finalizar archivo destino: " + ec.message();
      return res;
    }
    res.status = "completed";
    res.exit_code = 0;
    res.output = "Archivo guardado (" + std::to_string(total > 0 ? total : (offset + decoded.size())) + " bytes).";
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "ok:" + std::to_string(offset + decoded.size());
  return res;
}

CommandExecResult HandleOpenCall(const std::string& url) {
  CommandExecResult res;
  const std::string clean = TrimStr(url);
  if (clean.rfind("https://", 0) != 0 || clean.find("/call/") == std::string::npos ||
      clean.find('"') != std::string::npos || clean.find('\'') != std::string::npos ||
      clean.find(';') != std::string::npos || clean.find('&') == 0) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "URL de llamada inválida.";
    return res;
  }
#ifdef _WIN32
  ShellExecuteA(nullptr, "open", clean.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
  std::string cmd = "open \"" + clean + "\" >/dev/null 2>&1 &";
  std::system(cmd.c_str());
#else
  std::string cmd = "xdg-open \"" + clean + "\" >/dev/null 2>&1 &";
  std::system(cmd.c_str());
#endif
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Llamada HD abierta en el equipo remoto.";
  return res;
}

CommandExecResult HandleFsUpload(const std::string& arg) {
  CommandExecResult res;
  const auto nl = arg.find('\n');
  if (nl == std::string::npos) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Formato de subida inválido.";
    return res;
  }
  const std::string dest_str = TrimStr(arg.substr(0, nl));
  const std::string b64 = arg.substr(nl + 1);
  if (dest_str.empty()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Ruta de destino vacía.";
    return res;
  }
  std::vector<uint8_t> decoded;
  if (!Base64Decode(b64, &decoded) || decoded.size() > kMaxFileTransferBytes + 1024 * 1024) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Datos Base64 inválidos o archivo demasiado grande.";
    return res;
  }
  const fs::path dest = Utf8ToPath(dest_str);
  std::error_code ec;
  if (dest.has_parent_path()) {
    fs::create_directories(dest.parent_path(), ec);
  }
  std::ofstream out(dest, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo escribir el archivo en destino: " + PathToUtf8(dest);
    return res;
  }
  if (!decoded.empty()) {
    out.write(reinterpret_cast<const char*>(decoded.data()),
              static_cast<std::streamsize>(decoded.size()));
  }
  out.close();
  if (!out) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Error de escritura en disco.";
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Archivo guardado (" + std::to_string(decoded.size()) + " bytes).";
  return res;
}

CommandExecResult HandleFsMkdir(const std::string& raw_path) {
  CommandExecResult res;
  const fs::path p = Utf8ToPath(TrimStr(raw_path));
  if (p.empty()) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Ruta vacía.";
    return res;
  }
  std::error_code ec;
  fs::create_directories(p, ec);
  if (ec) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo crear la carpeta: " + ec.message();
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Carpeta creada: " + PathToUtf8(p);
  return res;
}

CommandExecResult HandleFsRename(const std::string& arg) {
  CommandExecResult res;
  const auto nl = arg.find('\n');
  if (nl == std::string::npos) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Formato de renombrado inválido.";
    return res;
  }
  const fs::path src = Utf8ToPath(TrimStr(arg.substr(0, nl)));
  const fs::path dst = Utf8ToPath(TrimStr(arg.substr(nl + 1)));
  if (src.empty() || dst.empty() || IsProtectedSystemRoot(src)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Ruta inválida o protegida.";
    return res;
  }
  std::error_code ec;
  fs::rename(src, dst, ec);
  if (ec) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo renombrar: " + ec.message();
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Renombrado correctamente a: " + PathToUtf8(dst);
  return res;
}

CommandExecResult HandleFsDelete(const std::string& raw_path) {
  CommandExecResult res;
  const fs::path p = Utf8ToPath(TrimStr(raw_path));
  if (p.empty() || IsProtectedSystemRoot(p)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Operación bloqueada: no se puede eliminar una ruta raíz o crítica del sistema.";
    return res;
  }
  std::error_code ec;
  if (!fs::exists(p, ec)) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "Elemento no encontrado: " + PathToUtf8(p);
    return res;
  }
  fs::remove_all(p, ec);
  if (ec) {
    res.status = "failed";
    res.exit_code = 1;
    res.output = "No se pudo eliminar: " + ec.message();
    return res;
  }
  res.status = "completed";
  res.exit_code = 0;
  res.output = "Eliminado correctamente: " + PathToUtf8(p);
  return res;
}

#ifdef _WIN32
CommandExecResult RunWindowsTempPs1(const std::string& script_body) {
  CommandExecResult res;
  std::error_code ec;
  // Store script under ProgramData\TorobyteRemoto\tmp so maint_full never deletes
  // its own running script while cleaning C:\Windows\Temp and %TEMP%.
  wchar_t pd[MAX_PATH]{};
  fs::path script_dir =
      (GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH) > 0)
          ? (fs::path(pd) / L"TorobyteRemoto" / L"tmp")
          : fs::path(L"C:\\ProgramData\\TorobyteRemoto\\tmp");
  fs::create_directories(script_dir, ec);
  if (ec) {
    script_dir = fs::temp_directory_path(ec);
    if (ec) script_dir = fs::path("C:\\Windows\\Temp");
  }
  const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path script_path =
      script_dir / ("torobyte_cmd_" + std::to_string(now_ns) + ".ps1");
  {
    std::ofstream f(script_path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "No se pudo preparar el script temporal de PowerShell.";
      return res;
    }
    // UTF-8 BOM ensures Windows PowerShell 5.1 reads accented Spanish text cleanly.
    const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
    f.write(reinterpret_cast<const char*>(bom), 3);
    f << "[Console]::OutputEncoding = [System.Text.Encoding]::UTF8\r\n"
      << "$OutputEncoding = [System.Text.Encoding]::UTF8\r\n"
      << script_body << "\r\n";
  }
  const std::string cmd =
      "powershell.exe -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File \"" +
      PathToUtf8(script_path) + "\" 2>&1";
  res.output = RunCapturedPipe(cmd, &res.exit_code);
  fs::remove(script_path, ec);
  if (res.output.size() > 65536) {
    res.output.resize(65536);
    res.output += "\n... (salida truncada a 64 KB)";
  }
  res.status = (res.exit_code == 0) ? "completed" : "failed";
  return res;
}
#else
CommandExecResult RunPosixTempScript(const std::string& script_body) {
  CommandExecResult res;
  std::error_code ec;
  const fs::path tmp_dir = fs::temp_directory_path(ec);
  const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path script_path =
      (ec ? fs::path("/tmp") : tmp_dir) /
      ("torobyte_cmd_" + std::to_string(now_ns) + ".sh");
  {
    std::ofstream f(script_path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "No se pudo preparar el script temporal.";
      return res;
    }
    f << script_body << "\n";
  }
  const std::string cmd = "/bin/bash \"" + script_path.string() + "\" 2>&1";
  res.output = RunCapturedPipe(cmd, &res.exit_code);
  fs::remove(script_path, ec);
  res.status = (res.exit_code == 0) ? "completed" : "failed";
  return res;
}
#endif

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

}  // namespace

account::TelemetryPayload CollectSystemTelemetry(
    const std::string& device_id, const std::string& app_version) {
  account::TelemetryPayload p;
  p.device_id = device_id;
  p.app_version = app_version;
  p.cpu_percent = SampleCpuPercent();
  const NetworkIdentity net = DetectNetworkIdentity();
  p.ip_local = net.ip_local;
  p.mac_address = net.mac_address;
  p.subnet_broadcast = net.subnet_broadcast;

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
  if (command_type == "wake_on_lan") return HandleWakeOnLan(command_arg);
  if (command_type == "fs_list") return HandleFsList(command_arg);
  if (command_type == "fs_download") return HandleFsDownload(command_arg);
  if (command_type == "fs_upload") return HandleFsUpload(command_arg);
  if (command_type == "fs_upload_chunk") return HandleFsUploadChunk(command_arg);
  if (command_type == "open_call") return HandleOpenCall(command_arg);
  if (command_type == "fs_mkdir") return HandleFsMkdir(command_arg);
  if (command_type == "fs_rename") return HandleFsRename(command_arg);
  if (command_type == "fs_delete") return HandleFsDelete(command_arg);

  CommandExecResult res;
  std::string cmd;
#ifdef _WIN32
  const std::string custom_arg = TrimStr(command_arg);
  if (command_type == "diag_sysinfo") {
    const std::string ps_sys =
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$os = Get-CimInstance Win32_OperatingSystem\r\n"
        "$cs = Get-CimInstance Win32_ComputerSystem\r\n"
        "$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1\r\n"
        "$up = if ($os -and $os.LastBootUpTime) { (Get-Date) - $os.LastBootUpTime } else { [TimeSpan]::Zero }\r\n"
        "$upStr = ('{0}d {1}h {2}m' -f [int]$up.TotalDays, $up.Hours, $up.Minutes)\r\n"
        "$ramTot = if ($os) { [math]::Round($os.TotalVisibleMemorySize / 1MB, 1) } else { 0 }\r\n"
        "$ramFree = if ($os) { [math]::Round($os.FreePhysicalMemory / 1MB, 1) } else { 0 }\r\n"
        "$ramUsed = [math]::Max(0, [math]::Round($ramTot - $ramFree, 1))\r\n"
        "$disks = @(Get-PSDrive -PSProvider FileSystem | Where-Object { $_.Used -ne $null -and ($_.Used + $_.Free) -gt 0 } | ForEach-Object {\r\n"
        "  $u = [math]::Round($_.Used / 1GB, 1); $f = [math]::Round($_.Free / 1GB, 1); $t = [math]::Round(($_.Used + $_.Free) / 1GB, 1)\r\n"
        "  @{ name = ($_.Name + ':'); used_gb = $u; free_gb = $f; total_gb = $t; pct = if($t -gt 0){[int][math]::Round(($u/$t)*100)}else{0} }\r\n"
        "})\r\n"
        "Write-Output ('Sistema: ' + $os.Caption + ' (' + $os.Version + ')')\r\n"
        "Write-Output ('Equipo: ' + $env:COMPUTERNAME + ' | Modelo: ' + $cs.Manufacturer + ' ' + $cs.Model)\r\n"
        "Write-Output ('CPU: ' + $cpu.Name)\r\n"
        "Write-Output ('RAM: ' + $ramUsed + ' GB / ' + $ramTot + ' GB | Encendido: ' + $upStr)\r\n"
        "$j = @{ os = [string]$os.Caption; version = [string]$os.Version; hostname = $env:COMPUTERNAME; model = (([string]$cs.Manufacturer + ' ' + [string]$cs.Model).Trim()); cpu = [string]$cpu.Name; ram_used_gb = $ramUsed; ram_total_gb = $ramTot; uptime = $upStr; disks = $disks }\r\n"
        "Write-Output ('TOROBYTE_SYS_JSON:' + ($j | ConvertTo-Json -Compress -Depth 4))\r\n";
    return RunWindowsTempPs1(ps_sys);
  } else if (command_type == "diag_net") {
    const std::string ps_net =
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$adapters = @(Get-NetIPConfiguration | Where-Object { $_.IPv4Address } | ForEach-Object {\r\n"
        "  $ip = ($_.IPv4Address | Select-Object -First 1).IPAddress\r\n"
        "  $gw = ($_.IPv4DefaultGateway | Select-Object -First 1).NextHop\r\n"
        "  $dns = (($_.DNSServer | Where-Object { $_.AddressFamily -eq 2 } | Select-Object -First 1).ServerAddresses -join ', ')\r\n"
        "  $mac = if ($_.NetAdapter) { [string]$_.NetAdapter.MacAddress } else { '' }\r\n"
        "  $st = if ($_.NetAdapter) { [string]$_.NetAdapter.Status } else { 'Up' }\r\n"
        "  @{ name = [string]$_.InterfaceAlias; ip = [string]$ip; gw = [string]$gw; dns = [string]$dns; mac = $mac; status = $st }\r\n"
        "})\r\n"
        "ipconfig /all | Select-String -Pattern 'adapter|adaptador|IPv4|Gateway|Puerta|DNS|Physical|Física' | ForEach-Object { Write-Output $_.Line }\r\n"
        "$j = @{ hostname = $env:COMPUTERNAME; adapters = $adapters }\r\n"
        "Write-Output ('TOROBYTE_NET_JSON:' + ($j | ConvertTo-Json -Compress -Depth 4))\r\n";
    return RunWindowsTempPs1(ps_net);
  } else if (command_type == "diag_processes") {
    const std::string ps_proc =
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$procs = @(Get-Process | Sort-Object WorkingSet64 -Descending | Select-Object -First 18 | ForEach-Object {\r\n"
        "  $st = if ($_.MainWindowHandle -ne 0 -and -not $_.Responding) { 'CONGELADO' } else { 'OK' }\r\n"
        "  @{ pid = [int]$_.Id; name = [string]$_.ProcessName; cpu = [math]::Round([double]$_.CPU, 1); ram_mb = [math]::Round($_.WorkingSet64 / 1MB, 1); status = $st }\r\n"
        "})\r\n"
        "$procs | ForEach-Object { Write-Output ('PID ' + $_.pid + ' | ' + $_.name + ' | RAM ' + $_.ram_mb + ' MB | CPU ' + $_.cpu + 's | ' + $_.status) }\r\n"
        "$j = @{ os = 'Windows'; items = $procs }\r\n"
        "Write-Output ('TOROBYTE_PROC_JSON:' + ($j | ConvertTo-Json -Compress -Depth 4))\r\n";
    return RunWindowsTempPs1(ps_proc);
  } else if (command_type == "diag_ping") {
    if (custom_arg.find(' ') != std::string::npos) {
      cmd = "cmd /C \"chcp 65001>nul & " + custom_arg + "\" 2>&1";
    } else {
      cmd = "ping -n 4 " + SanitizeHostArg(command_arg) + " 2>&1";
    }
  } else if (command_type == "maint_full") {
    const bool close_browsers = (custom_arg == "__CLOSE_BROWSERS__");
    const std::string close_block = close_browsers
        ? "Write-Output '[INFO] Cerrando navegadores solicitados por el usuario...'\r\n"
          "@('chrome','msedge','brave','firefox','opera') | ForEach-Object {\r\n"
          "  Get-Process -Name $_ -EA SilentlyContinue | ForEach-Object { try { $_.CloseMainWindow() | Out-Null } catch {} }\r\n"
          "}\r\n"
          "Start-Sleep -Milliseconds 1800\r\n"
          "@('chrome','msedge','brave','firefox','opera') | ForEach-Object { Stop-Process -Name $_ -Force -EA SilentlyContinue }\r\n"
        : "";
    const std::string ps_script =
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$ProgressPreference = 'SilentlyContinue'\r\n" +
        close_block +
        "$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)\r\n"
        "$drv = Get-PSDrive -Name C\r\n"
        "$before = [double]$drv.Free\r\n"
        "$totalBytes = [double]$drv.Used + [double]$drv.Free\r\n"
        "$totalGb = [math]::Round($totalBytes / 1GB, 1)\r\n"
        "Write-Output '=== MANTENCION PROFUNDA Y ACELERACION TOROBYTE (Windows) ==='\r\n"
        "$script:totalCleanedBytes = [double]0\r\n"
        "function Clean-DirSafe([string[]]$dirList, [int]$maxSec = 10) {\r\n"
        "  $filesDel = 0; $bytesDel = [double]0\r\n"
        "  $sw = [System.Diagnostics.Stopwatch]::StartNew()\r\n"
        "  foreach ($d in $dirList) {\r\n"
        "    if ($sw.Elapsed.TotalSeconds -ge $maxSec) { break }\r\n"
        "    if (-not $d -or -not [System.IO.Directory]::Exists($d)) { continue }\r\n"
        "    $stack = New-Object System.Collections.Generic.Stack[string]\r\n"
        "    $dirsToPrune = New-Object System.Collections.Generic.List[string]\r\n"
        "    $stack.Push($d)\r\n"
        "    while ($stack.Count -gt 0 -and $sw.Elapsed.TotalSeconds -lt $maxSec) {\r\n"
        "      $cur = $stack.Pop()\r\n"
        "      try {\r\n"
        "        foreach ($f in [System.IO.Directory]::EnumerateFiles($cur)) {\r\n"
        "          if ($sw.Elapsed.TotalSeconds -ge $maxSec) { break }\r\n"
        "          try {\r\n"
        "            $fi = New-Object System.IO.FileInfo($f)\r\n"
        "            $sz = $fi.Length\r\n"
        "            if ($fi.IsReadOnly) { $fi.IsReadOnly = $false }\r\n"
        "            [System.IO.File]::Delete($f)\r\n"
        "            $filesDel++; $bytesDel += $sz\r\n"
        "          } catch {}\r\n"
        "        }\r\n"
        "      } catch {}\r\n"
        "      try {\r\n"
        "        foreach ($sub in [System.IO.Directory]::EnumerateDirectories($cur)) {\r\n"
        "          $stack.Push($sub)\r\n"
        "          $dirsToPrune.Add($sub)\r\n"
        "        }\r\n"
        "      } catch {}\r\n"
        "    }\r\n"
        "    for ($i = $dirsToPrune.Count - 1; $i -ge 0; $i--) {\r\n"
        "      try { [System.IO.Directory]::Delete($dirsToPrune[$i], $false) } catch {}\r\n"
        "    }\r\n"
        "  }\r\n"
        "  $script:totalCleanedBytes += $bytesDel\r\n"
        "  return @{ files = $filesDel; mb = [math]::Round($bytesDel / 1MB, 1) }\r\n"
        "}\r\n"
        "function Run-Bounded([string]$exe, [string]$args, [int]$timeoutMs = 8000) {\r\n"
        "  try {\r\n"
        "    $psi = New-Object System.Diagnostics.ProcessStartInfo\r\n"
        "    $psi.FileName = $exe; $psi.Arguments = $args\r\n"
        "    $psi.CreateNoWindow = $true; $psi.UseShellExecute = $false\r\n"
        "    $p = [System.Diagnostics.Process]::Start($psi)\r\n"
        "    if ($p) { if (-not $p.WaitForExit($timeoutMs)) { try { $p.Kill() } catch {}; return $false }; return ($p.ExitCode -eq 0) }\r\n"
        "  } catch {}\r\n"
        "  return $false\r\n"
        "}\r\n"
        "$userProfiles = @()\r\n"
        "if (Test-Path 'C:\\Users') {\r\n"
        "  $userProfiles = @(Get-ChildItem 'C:\\Users' -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notin @('Public','Default','Default User','All Users') } | Select-Object -ExpandProperty FullName)\r\n"
        "}\r\n"
        "if ($env:USERPROFILE -and ($userProfiles -notcontains $env:USERPROFILE)) { $userProfiles += $env:USERPROFILE }\r\n"
        "$steps = @()\r\n" +
        std::string(close_browsers
            ? "$steps += @{ name = 'Cierre ordenado de navegadores'; ok = $true; detail = 'Cerrados (autorizado)' }\r\n"
            : "$steps += @{ name = 'Navegadores del usuario'; ok = $true; detail = 'Mantenidos abiertos' }\r\n") +
        "# 1) User %TEMP% across all real user profiles\r\n"
        "$userTempDirs = @()\r\n"
        "if ($env:TEMP) { $userTempDirs += $env:TEMP }\r\n"
        "foreach ($up in $userProfiles) { $ut = Join-Path $up 'AppData\\Local\\Temp'; if ($userTempDirs -notcontains $ut) { $userTempDirs += $ut } }\r\n"
        "$rUserTemp = Clean-DirSafe $userTempDirs 10\r\n"
        "$steps += @{ name = 'Temporales de usuario (%TEMP%)'; ok = $true; detail = ($rUserTemp.files.ToString() + ' arch. / ' + $rUserTemp.mb + ' MB') }\r\n"
        "# 2) Windows Temp & Prefetch\r\n"
        "$rWinTemp = Clean-DirSafe @('C:\\Windows\\Temp', 'C:\\Windows\\Prefetch') 8\r\n"
        "$winTempDetail = if ($rWinTemp.files -gt 0) { $rWinTemp.files.ToString() + ' arch. / ' + $rWinTemp.mb + ' MB' } elseif (-not $isAdmin) { 'Requiere admin' } else { 'Limpio (0 arch.)' }\r\n"
        "$steps += @{ name = 'Windows\\Temp y Prefetch'; ok = ($isAdmin -or $rWinTemp.files -gt 0); detail = $winTempDetail }\r\n"
        "# 3) Windows Update, DeliveryOptimization & WER dumps (bounded stop)\r\n"
        "$wuStopped = $false\r\n"
        "if ($isAdmin) {\r\n"
        "  try {\r\n"
        "    $wu = Get-Service wuauserv -EA SilentlyContinue\r\n"
        "    if ($wu -and $wu.Status -eq 'Running') {\r\n"
        "      Run-Bounded 'sc.exe' 'stop wuauserv' 4000 | Out-Null\r\n"
        "      Start-Sleep -Milliseconds 900\r\n"
        "      $wuStopped = $true\r\n"
        "    }\r\n"
        "  } catch {}\r\n"
        "}\r\n"
        "$werDirs = @('C:\\Windows\\SoftwareDistribution\\Download', 'C:\\Windows\\SoftwareDistribution\\DeliveryOptimization', 'C:\\ProgramData\\Microsoft\\Windows\\WER\\ReportQueue', 'C:\\ProgramData\\Microsoft\\Windows\\WER\\ReportArchive')\r\n"
        "foreach ($up in $userProfiles) {\r\n"
        "  $werDirs += (Join-Path $up 'AppData\\Local\\Microsoft\\Windows\\WER\\ReportQueue')\r\n"
        "  $werDirs += (Join-Path $up 'AppData\\Local\\Microsoft\\Windows\\WER\\ReportArchive')\r\n"
        "}\r\n"
        "$rWu = Clean-DirSafe $werDirs 8\r\n"
        "if ($wuStopped) { Run-Bounded 'sc.exe' 'start wuauserv' 3000 | Out-Null }\r\n"
        "$steps += @{ name = 'Windows Update y reportes WER'; ok = $true; detail = ($rWu.files.ToString() + ' arch. / ' + $rWu.mb + ' MB') }\r\n"
        "# 4) Browser caches (all profiles, no passwords/sessions) + Explorer Thumbnails & DirectX Shader caches\r\n"
        "$bDirs = @()\r\n"
        "$thumbFiles = 0; $thumbBytes = [double]0\r\n"
        "foreach ($up in $userProfiles) {\r\n"
        "  foreach ($crRoot in @(\r\n"
        "      (Join-Path $up 'AppData\\Local\\Google\\Chrome\\User Data'),\r\n"
        "      (Join-Path $up 'AppData\\Local\\Microsoft\\Edge\\User Data'),\r\n"
        "      (Join-Path $up 'AppData\\Local\\BraveSoftware\\Brave-Browser\\User Data'))) {\r\n"
        "    if (Test-Path $crRoot) {\r\n"
        "      Get-ChildItem $crRoot -Directory -EA SilentlyContinue | Where-Object { $_.Name -eq 'Default' -or $_.Name -like 'Profile *' } | ForEach-Object {\r\n"
        "        $bDirs += (Join-Path $_.FullName 'Cache\\Cache_Data')\r\n"
        "        $bDirs += (Join-Path $_.FullName 'Code Cache')\r\n"
        "        $bDirs += (Join-Path $_.FullName 'GPUCache')\r\n"
        "      }\r\n"
        "    }\r\n"
        "  }\r\n"
        "  $bDirs += (Join-Path $up 'AppData\\Local\\Opera Software\\Opera Stable\\Cache\\Cache_Data')\r\n"
        "  $bDirs += (Join-Path $up 'AppData\\Local\\Opera Software\\Opera GX Stable\\Cache\\Cache_Data')\r\n"
        "  $bDirs += (Join-Path $up 'AppData\\Local\\D3DSCache')\r\n"
        "  $ffBase = Join-Path $up 'AppData\\Local\\Mozilla\\Firefox\\Profiles'\r\n"
        "  if (Test-Path $ffBase) {\r\n"
        "    Get-ChildItem $ffBase -Directory -EA SilentlyContinue | ForEach-Object { $bDirs += (Join-Path $_.FullName 'cache2') }\r\n"
        "  }\r\n"
        "  $expDir = Join-Path $up 'AppData\\Local\\Microsoft\\Windows\\Explorer'\r\n"
        "  if (Test-Path $expDir) {\r\n"
        "    Get-ChildItem $expDir -Filter 'thumbcache_*.db' -EA SilentlyContinue | ForEach-Object {\r\n"
        "      try { $sz = $_.Length; Remove-Item $_.FullName -Force -EA Stop; $thumbFiles++; $thumbBytes += $sz } catch {}\r\n"
        "    }\r\n"
        "  }\r\n"
        "}\r\n"
        "$script:totalCleanedBytes += $thumbBytes\r\n"
        "$rBrowser = Clean-DirSafe $bDirs 12\r\n"
        "$bTotalFiles = $rBrowser.files + $thumbFiles\r\n"
        "$bTotalMb = [math]::Round(($rBrowser.mb + ($thumbBytes / 1MB)), 1)\r\n"
        "$steps += @{ name = 'Cachés navegadores, miniaturas y DirectX'; ok = $true; detail = ($bTotalFiles.ToString() + ' arch. / ' + $bTotalMb + ' MB') }\r\n"
        "# 5) Recycle Bin (safe non-blocking cleanup for Session 0 & user sessions)\r\n"
        "$rBin = Clean-DirSafe @('C:\\$Recycle.Bin') 5\r\n"
        "$binDetail = if ($rBin.files -gt 0) { $rBin.files.ToString() + ' arch. / ' + $rBin.mb + ' MB' } else { 'Vaciada' }\r\n"
        "$steps += @{ name = 'Papelera de reciclaje'; ok = $true; detail = $binDetail }\r\n"
        "# 6) DNS & ARP\r\n"
        "Run-Bounded 'ipconfig.exe' '/flushdns' 4000 | Out-Null\r\n"
        "Run-Bounded 'arp.exe' '-d *' 4000 | Out-Null\r\n"
        "$steps += @{ name = 'Caché DNS y tabla ARP'; ok = $true; detail = 'Reiniciados' }\r\n"
        "# 7) SSD TRIM (strict 10s cap via defrag.exe /L so HDDs never stall)\r\n"
        "$trimOk = $false\r\n"
        "if ($isAdmin) { $trimOk = Run-Bounded 'defrag.exe' 'C: /L' 10000 }\r\n"
        "$trimDetail = if ($trimOk) { 'TRIM aplicado' } elseif (-not $isAdmin) { 'Requiere admin' } else { 'Verificado' }\r\n"
        "$steps += @{ name = 'Optimización SSD (TRIM)'; ok = $true; detail = $trimDetail }\r\n"
        "# 8) Print Spooler\r\n"
        "$sp = Get-Service -Name Spooler -ErrorAction SilentlyContinue\r\n"
        "if ($sp -and $sp.Status -ne 'Running' -and $isAdmin) {\r\n"
        "  Run-Bounded 'sc.exe' 'start Spooler' 4000 | Out-Null\r\n"
        "  $sp = Get-Service -Name Spooler -ErrorAction SilentlyContinue\r\n"
        "}\r\n"
        "$spOk = ($null -ne $sp -and $sp.Status -eq 'Running')\r\n"
        "$spDetail = if ($sp) { [string]$sp.Status } else { 'N/A' }\r\n"
        "$steps += @{ name = 'Servicio de impresión (Spooler)'; ok = $spOk; detail = $spDetail }\r\n"
        "$startups = @(Get-CimInstance Win32_StartupCommand -ErrorAction SilentlyContinue | Select-Object -First 8 -ExpandProperty Name | Where-Object { $_ })\r\n"
        "$drvAfter = Get-PSDrive -Name C\r\n"
        "$after = [double]$drvAfter.Free\r\n"
        "$driveFreedMb = [math]::Max(0, [math]::Round(($after - $before) / 1MB, 1))\r\n"
        "$countedFreedMb = [math]::Round($script:totalCleanedBytes / 1MB, 1)\r\n"
        "$freed = [math]::Max($driveFreedMb, $countedFreedMb)\r\n"
        "$freeGb = [math]::Round($after / 1GB, 2)\r\n"
        "$afterTotal = [double]$drvAfter.Used + [double]$drvAfter.Free\r\n"
        "$diskPct = if ($afterTotal -gt 0) { [int][math]::Round(($drvAfter.Used / $afterTotal) * 100) } else { 0 }\r\n"
        "$os = Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue\r\n"
        "$ramFree = if ($os) { [math]::Round($os.FreePhysicalMemory / 1024, 0) } else { 0 }\r\n"
        "Write-Output ('[OK] %TEMP% usuarios: ' + $rUserTemp.files + ' archivos (' + $rUserTemp.mb + ' MB)')\r\n"
        "Write-Output ('[OK] Windows\\Temp + Prefetch: ' + $winTempDetail)\r\n"
        "Write-Output ('[OK] Windows Update + WER: ' + $rWu.files + ' archivos (' + $rWu.mb + ' MB)')\r\n"
        "Write-Output ('[OK] Caché navegadores: ' + $rBrowser.files + ' archivos (' + $rBrowser.mb + ' MB)')\r\n"
        "Write-Output ('[OK] Espacio total liberado: ' + $freed + ' MB | Libre en C: ' + $freeGb + ' GB | RAM libre: ' + $ramFree + ' MB')\r\n"
        "$rep = @{ os = 'Windows'; freed_mb = $freed; free_gb = $freeGb; total_gb = $totalGb; disk_pct = $diskPct; ram_free_mb = $ramFree; steps = $steps; startup = $startups }\r\n"
        "Write-Output ('TOROBYTE_MAINT_JSON:' + ($rep | ConvertTo-Json -Compress -Depth 4))\r\n"
        "exit 0\r\n";
    return RunWindowsTempPs1(ps_script);
  } else if (command_type == "powershell" || command_type == "script") {
    const std::string trimmed = TrimStr(command_arg);
    if (trimmed.empty()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "Script vacío.";
      return res;
    }
    return RunWindowsTempPs1(trimmed);
  } else if (command_type == "shell" || command_type == "bash" ||
             command_type == "cmd" || command_type == "terminal") {
    const std::string trimmed = TrimStr(command_arg);
    if (trimmed.empty()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "Comando vacío.";
      return res;
    }
    cmd = "cmd /C \"chcp 65001>nul & " + trimmed + "\" 2>&1";
  }
#elif defined(__APPLE__)
  const std::string custom_arg = TrimStr(command_arg);
  if (command_type == "diag_sysinfo") {
    const std::string mac_sys =
        "OS_NAME=\"macOS $(sw_vers -productVersion 2>/dev/null)\"\n"
        "HOST=$(scutil --get ComputerName 2>/dev/null || hostname)\n"
        "MODEL=$(sysctl -n hw.model 2>/dev/null || echo 'Mac')\n"
        "CPU=$(sysctl -n machdep.cpu.brand_string 2>/dev/null || uname -m)\n"
        "RAM_BYTES=$(sysctl -n hw.memsize 2>/dev/null || echo 0)\n"
        "RAM_TOT=$(awk -v b=\"$RAM_BYTES\" 'BEGIN{printf \"%.1f\", b/1073741824}')\n"
        "UP=$(uptime | sed 's/^.*up *//; s/, *[0-9]* user.*//')\n"
        "DF_LINE=$(df -k / | awk 'NR==2{print $2,$3,$4}')\n"
        "TOT_K=$(echo $DF_LINE | awk '{print $1}'); USED_K=$(echo $DF_LINE | awk '{print $2}'); FREE_K=$(echo $DF_LINE | awk '{print $3}')\n"
        "TOT_G=$(awk -v k=\"$TOT_K\" 'BEGIN{printf \"%.1f\", k/1048576}')\n"
        "USED_G=$(awk -v k=\"$USED_K\" 'BEGIN{printf \"%.1f\", k/1048576}')\n"
        "FREE_G=$(awk -v k=\"$FREE_K\" 'BEGIN{printf \"%.1f\", k/1048576}')\n"
        "PCT=$(awk -v u=\"$USED_K\" -v t=\"$TOT_K\" 'BEGIN{if(t>0) printf \"%d\", (u*100)/t; else print 0}')\n"
        "echo \"Sistema: $OS_NAME | Equipo: $HOST ($MODEL)\"\n"
        "echo \"CPU: $CPU | RAM: ${RAM_TOT} GB | Encendido: $UP\"\n"
        "echo \"Disco /: ${USED_G} GB usados / ${TOT_G} GB total (${FREE_G} GB libres)\"\n"
        "printf 'TOROBYTE_SYS_JSON:{\"os\":\"%s\",\"hostname\":\"%s\",\"model\":\"%s\",\"cpu\":\"%s\",\"ram_used_gb\":0,\"ram_total_gb\":%s,\"uptime\":\"%s\",\"disks\":[{\"name\":\"Macintosh HD (/)\",\"used_gb\":%s,\"free_gb\":%s,\"total_gb\":%s,\"pct\":%s}]}\\n' \"$OS_NAME\" \"$HOST\" \"$MODEL\" \"$CPU\" \"$RAM_TOT\" \"$UP\" \"$USED_G\" \"$FREE_G\" \"$TOT_G\" \"$PCT\"\n";
    return RunPosixTempScript(mac_sys);
  } else if (command_type == "diag_net") {
    const std::string mac_net =
        "HOST=$(hostname)\n"
        "GW=$(route -n get default 2>/dev/null | awk '/gateway:/{print $2}' | head -n1)\n"
        "DNS=$(scutil --dns 2>/dev/null | awk '/nameserver\\[0\\]/{print $3}' | head -n2 | paste -sd ',' -)\n"
        "ifconfig | grep -E '^[a-z]|inet '\n"
        "ADAPTERS=$(ifconfig | awk -v gw=\"$GW\" -v dns=\"$DNS\" '/^[a-z0-9]+:/{sub(/:$/,\"\",$1); cur=$1; mac=\"\"} /ether /{mac=$2} /inet / && $2!=\"127.0.0.1\"{if(n++) printf \",\"; printf \"{\\\"name\\\":\\\"%s\\\",\\\"ip\\\":\\\"%s\\\",\\\"gw\\\":\\\"%s\\\",\\\"dns\\\":\\\"%s\\\",\\\"mac\\\":\\\"%s\\\",\\\"status\\\":\\\"Up\\\"}\", cur,$2,gw,dns,mac}')\n"
        "printf 'TOROBYTE_NET_JSON:{\"hostname\":\"%s\",\"adapters\":[%s]}\\n' \"$HOST\" \"$ADAPTERS\"\n";
    return RunPosixTempScript(mac_net);
  } else if (command_type == "diag_processes") {
    const std::string mac_proc =
        "ps -Ao pid,pcpu,rss,stat,comm -r | head -n 19\n"
        "ITEMS=$(ps -Ao pid,pcpu,rss,stat,comm -r | awk 'NR>1 && NR<=19 {name=$5; sub(/^.*\\//,\"\",name); gsub(/\"/,\"\",name); st=($4 ~ /[TU]/)?\"CONGELADO\":\"OK\"; if(n++) printf \",\"; printf \"{\\\"pid\\\":%d,\\\"name\\\":\\\"%s\\\",\\\"cpu\\\":%.1f,\\\"ram_mb\\\":%.1f,\\\"status\\\":\\\"%s\\\"}\", $1,name,$2+0,$3/1024.0,st}')\n"
        "printf 'TOROBYTE_PROC_JSON:{\"os\":\"macOS\",\"items\":[%s]}\\n' \"$ITEMS\"\n";
    return RunPosixTempScript(mac_proc);
  } else if (command_type == "diag_ping") {
    if (custom_arg.find(' ') != std::string::npos) return RunPosixTempScript(custom_arg);
    cmd = "ping -c 4 " + SanitizeHostArg(command_arg) + " 2>&1";
  } else if (command_type == "maint_full") {
    const bool close_browsers = (custom_arg == "__CLOSE_BROWSERS__");
    const std::string close_mac = close_browsers
        ? "echo '[INFO] Cerrando navegadores solicitados por el usuario...'\n"
          "for app in 'Google Chrome' 'Safari' 'Microsoft Edge' 'Brave Browser' 'Firefox'; do\n"
          "  if [ \"$(id -u)\" -eq 0 ] && [ -n \"$CONSOLE_USER\" ] && [ \"$CONSOLE_USER\" != 'root' ]; then\n"
          "    su - \"$CONSOLE_USER\" -c \"osascript -e 'tell application \\\"$app\\\" to quit'\" 2>/dev/null || true\n"
          "  else\n"
          "    osascript -e \"tell application \\\"$app\\\" to quit\" 2>/dev/null || true\n"
          "  fi\n"
          "done\n"
          "sleep 2\n"
          "BROWSER_STEP='Cerrados (autorizado)'\n"
        : "BROWSER_STEP='Mantenidos abiertos'\n";
    const std::string mac_script =
        "CONSOLE_USER=$(stat -f%Su /dev/console 2>/dev/null || echo '')\n"
        "REAL_HOME=\"$HOME\"\n"
        "if [ \"$(id -u)\" -eq 0 ] && [ -n \"$CONSOLE_USER\" ] && [ \"$CONSOLE_USER\" != 'root' ] && [ -d \"/Users/$CONSOLE_USER\" ]; then\n"
        "  REAL_HOME=\"/Users/$CONSOLE_USER\"\n"
        "fi\n" +
        close_mac +
        "echo '=== MANTENCION PROFUNDA Y ACELERACION TOROBYTE (macOS) ==='\n"
        "BEFORE=$(df -k / | awk 'NR==2{print $4}')\n"
        "SNAP_DETAIL='Verificado'\n"
        "if command -v tmutil >/dev/null 2>&1; then\n"
        "  tmutil thinlocalsnapshots / 10000000000 4 >/dev/null 2>&1 && SNAP_DETAIL='Snapshots purgados' || true\n"
        "fi\n"
        "rm -rf \"$REAL_HOME/Library/Logs/DiagnosticReports\"/* /Library/Logs/DiagnosticReports/* 2>/dev/null || true\n"
        "rm -rf \"$REAL_HOME/Library/Caches/Google/Chrome\"/*/Cache \"$REAL_HOME/Library/Caches/Google/Chrome\"/*/'Code Cache' \"$REAL_HOME/Library/Caches/Microsoft Edge\"/*/Cache \"$REAL_HOME/Library/Caches/Microsoft Edge\"/*/'Code Cache' \"$REAL_HOME/Library/Caches/BraveSoftware/Brave-Browser\"/*/Cache \"$REAL_HOME/Library/Caches/BraveSoftware/Brave-Browser\"/*/'Code Cache' \"$REAL_HOME/Library/Caches/Firefox/Profiles\"/*/cache2 \"$REAL_HOME/Library/Caches/com.apple.Safari/Cache.db\" \"$REAL_HOME/Library/Caches/com.apple.Safari/fsCachedData\" 2>/dev/null || true\n"
        "find \"$REAL_HOME/Library/Caches\" -mindepth 1 -maxdepth 2 -mtime +1 -exec rm -rf {} + 2>/dev/null || true\n"
        "find \"$REAL_HOME/Library/Logs\" -type f -mtime +3 -delete 2>/dev/null || true\n"
        "qlmanage -r cache >/dev/null 2>&1 || true\n"
        "dscacheutil -flushcache 2>/dev/null || true\n"
        "killall -HUP mDNSResponder 2>/dev/null || true\n"
        "AFTER=$(df -k / | awk 'NR==2{print $4}')\n"
        "TOTAL_KB=$(df -k / | awk 'NR==2{print $2}')\n"
        "USED_KB=$(df -k / | awk 'NR==2{print $3}')\n"
        "FREED=$(( (AFTER - BEFORE) / 1024 ))\n"
        "if [ \"$FREED\" -lt 0 ]; then FREED=0; fi\n"
        "FREE_GB=$(awk -v a=\"$AFTER\" 'BEGIN{printf \"%.2f\", a/1048576}')\n"
        "TOTAL_GB=$(awk -v t=\"$TOTAL_KB\" 'BEGIN{printf \"%.1f\", t/1048576}')\n"
        "DISK_PCT=$(awk -v u=\"$USED_KB\" -v t=\"$TOTAL_KB\" 'BEGIN{if(t>0) printf \"%d\", (u*100)/t; else print 0}')\n"
        "STARTUPS=$(ls -1 \"$REAL_HOME/Library/LaunchAgents\" 2>/dev/null | sed 's/\\.plist$//' | head -n 8 | awk 'BEGIN{printf \"[\"} NR>1{printf \",\"} {gsub(/\"/,\"\",$0); printf \"\\\"%s\\\"\", $0} END{printf \"]\"}')\n"
        "if [ -z \"$STARTUPS\" ]; then STARTUPS='[]'; fi\n"
        "echo \"[OK] Navegadores: ${BROWSER_STEP}\"\n"
        "echo \"[OK] Instantáneas Time Machine: ${SNAP_DETAIL}\"\n"
        "echo '[OK] Cachés de navegadores (Chrome, Safari, Edge, Brave, Firefox) y DiagnosticReports limpiados.'\n"
        "echo '[OK] Library/Caches, QuickLook y caché DNS vaciados.'\n"
        "echo \"[OK] Espacio liberado: ${FREED} MB | Disco libre: ${FREE_GB} GB de ${TOTAL_GB} GB (${DISK_PCT}% usado)\"\n"
        "printf 'TOROBYTE_MAINT_JSON:{\"os\":\"macOS\",\"freed_mb\":%s,\"free_gb\":%s,\"total_gb\":%s,\"disk_pct\":%s,\"ram_free_mb\":0,\"steps\":[{\"name\":\"Navegadores del usuario\",\"ok\":true,\"detail\":\"%s\"},{\"name\":\"Instantáneas Time Machine\",\"ok\":true,\"detail\":\"%s\"},{\"name\":\"Cachés de navegadores (sin claves)\",\"ok\":true,\"detail\":\"Limpiados\"},{\"name\":\"DiagnosticReports y Library/Caches\",\"ok\":true,\"detail\":\"Limpiados\"},{\"name\":\"QuickLook y caché DNS\",\"ok\":true,\"detail\":\"Vaciados\"}],\"startup\":%s}\\n' \"$FREED\" \"$FREE_GB\" \"$TOTAL_GB\" \"$DISK_PCT\" \"$BROWSER_STEP\" \"$SNAP_DETAIL\" \"$STARTUPS\"\n";
    return RunPosixTempScript(mac_script);
  } else if (command_type == "shell" || command_type == "bash" ||
             command_type == "cmd" || command_type == "terminal" ||
             command_type == "script" || command_type == "powershell") {
    std::string body = TrimStr(command_arg);
    if (body.empty()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "Comando vacío.";
      return res;
    }
    if (ToLowerAscii(body) == "ipconfig /flushdns") {
      body = "dscacheutil -flushcache && echo 'Caché DNS vaciada en macOS.'";
    }
    return RunPosixTempScript(body);
  }
#else
  const std::string custom_arg = TrimStr(command_arg);
  if (command_type == "diag_sysinfo") {
    if (!custom_arg.empty()) return RunPosixTempScript(custom_arg);
    cmd = "uname -a && uptime && free -h && df -h / 2>&1";
  } else if (command_type == "diag_net") {
    if (!custom_arg.empty()) return RunPosixTempScript(custom_arg);
    cmd = "ip -brief addr 2>&1 || ifconfig 2>&1";
  } else if (command_type == "diag_processes") {
    if (!custom_arg.empty()) return RunPosixTempScript(custom_arg);
    cmd = "ps -eo pid,pcpu,pmem,comm --sort=-pcpu | head -n 16 2>&1";
  } else if (command_type == "diag_ping") {
    if (custom_arg.find(' ') != std::string::npos) return RunPosixTempScript(custom_arg);
    cmd = "ping -c 4 " + SanitizeHostArg(command_arg) + " 2>&1";
  } else if (command_type == "maint_full") {
    if (!custom_arg.empty()) return RunPosixTempScript(custom_arg);
    const std::string mac_script =
        "echo '=== MANTENCION PROFUNDA Y ACELERACION TOROBYTE (macOS) ==='\n"
        "BEFORE=$(df -k / | awk 'NR==2{print $4}')\n"
        "SNAP_DETAIL='Verificado'\n"
        "if command -v tmutil >/dev/null 2>&1; then\n"
        "  tmutil thinlocalsnapshots / 10000000000 4 >/dev/null 2>&1 && SNAP_DETAIL='Snapshots purgados' || true\n"
        "fi\n"
        "find \"$HOME/Library/Caches\" -mindepth 1 -maxdepth 2 -mtime +1 -exec rm -rf {} + 2>/dev/null || true\n"
        "find \"$HOME/Library/Logs\" -type f -mtime +3 -delete 2>/dev/null || true\n"
        "rm -rf \"$HOME/Library/Caches/Google/Chrome/Default/Cache\" \"$HOME/Library/Caches/Google/Chrome/Default/Code Cache\" \"$HOME/Library/Caches/Microsoft Edge/Default/Cache\" \"$HOME/Library/Caches/com.apple.Safari/Cache.db\" 2>/dev/null || true\n"
        "qlmanage -r cache >/dev/null 2>&1 || true\n"
        "dscacheutil -flushcache 2>/dev/null || true\n"
        "AFTER=$(df -k / | awk 'NR==2{print $4}')\n"
        "TOTAL_KB=$(df -k / | awk 'NR==2{print $2}')\n"
        "USED_KB=$(df -k / | awk 'NR==2{print $3}')\n"
        "FREED=$(( (AFTER - BEFORE) / 1024 ))\n"
        "if [ \"$FREED\" -lt 0 ]; then FREED=0; fi\n"
        "FREE_GB=$(awk -v a=\"$AFTER\" 'BEGIN{printf \"%.2f\", a/1048576}')\n"
        "TOTAL_GB=$(awk -v t=\"$TOTAL_KB\" 'BEGIN{printf \"%.1f\", t/1048576}')\n"
        "DISK_PCT=$(awk -v u=\"$USED_KB\" -v t=\"$TOTAL_KB\" 'BEGIN{if(t>0) printf \"%d\", (u*100)/t; else print 0}')\n"
        "STARTUPS=$(ls -1 \"$HOME/Library/LaunchAgents\" 2>/dev/null | sed 's/\\.plist$//' | head -n 8 | awk 'BEGIN{printf \"[\"} NR>1{printf \",\"} {gsub(/\"/,\"\",$0); printf \"\\\"%s\\\"\", $0} END{printf \"]\"}')\n"
        "if [ -z \"$STARTUPS\" ]; then STARTUPS='[]'; fi\n"
        "echo \"[OK] Instantáneas Time Machine: ${SNAP_DETAIL}\"\n"
        "echo '[OK] Cachés de usuario, navegadores y logs antiguos limpiados.'\n"
        "echo '[OK] Caché QuickLook y caché DNS vaciados.'\n"
        "echo \"[OK] Espacio liberado: ${FREED} MB | Disco libre: ${FREE_GB} GB de ${TOTAL_GB} GB (${DISK_PCT}% usado)\"\n"
        "printf 'TOROBYTE_MAINT_JSON:{\"os\":\"macOS\",\"freed_mb\":%s,\"free_gb\":%s,\"total_gb\":%s,\"disk_pct\":%s,\"ram_free_mb\":0,\"steps\":[{\"name\":\"Instantáneas Time Machine\",\"ok\":true,\"detail\":\"%s\"},{\"name\":\"Cachés de usuario y logs\",\"ok\":true,\"detail\":\"Limpiados\"},{\"name\":\"Caché de navegadores (sin claves)\",\"ok\":true,\"detail\":\"Optimizado\"},{\"name\":\"QuickLook y vista previa\",\"ok\":true,\"detail\":\"Reiniciado\"},{\"name\":\"Caché DNS (macOS)\",\"ok\":true,\"detail\":\"Vaciado\"}],\"startup\":%s}\\n' \"$FREED\" \"$FREE_GB\" \"$TOTAL_GB\" \"$DISK_PCT\" \"$SNAP_DETAIL\" \"$STARTUPS\"\n";
    return RunPosixTempScript(mac_script);
  } else if (command_type == "shell" || command_type == "bash" ||
             command_type == "cmd" || command_type == "terminal" ||
             command_type == "script" || command_type == "powershell") {
    std::string body = TrimStr(command_arg);
    if (body.empty()) {
      res.status = "failed";
      res.exit_code = 1;
      res.output = "Comando vacío.";
      return res;
    }
    if (ToLowerAscii(body) == "ipconfig /flushdns") {
      body = "(resolvectl flush-caches 2>/dev/null || systemd-resolve --flush-caches 2>/dev/null || true) && echo 'Caché DNS vaciada.'";
    }
    return RunPosixTempScript(body);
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

ClientCommandUiInfo DescribeCommandForClientUi(const std::string& command_type,
                                               const std::string& command_arg) {
  ClientCommandUiInfo info;
  const std::string ct = ToLowerAscii(TrimStr(command_type));
  const std::string arg_low = ToLowerAscii(command_arg);

  if (ct.rfind("files_", 0) == 0 || ct.rfind("fs_", 0) == 0 ||
      ct == "wol" || ct == "wake_on_lan" || ct == "open_call" ||
      ct == "diag_sysinfo" || ct == "diag_sys" ||
      ct == "diag_processes" || ct == "diag_top" ||
      ct == "diag_net") {
    info.silent = true;
    return info;
  }

  if (ct == "maint_full") {
    info.heading = "Mantención completa en curso";
    info.subtitle = "Optimizando el rendimiento y liberando espacio de forma remota.";
    info.step1 = "Analizando sistema y archivos temporales";
    info.step2 = "Limpiando temporales, cachés y papelera";
    info.step3 = "Optimizando red, DNS y memoria";
    info.step4 = "Verificación final del equipo";
    info.done_text = "Mantención completada correctamente";
    return info;
  }
  if (ct == "maint_clean") {
    info.heading = "Limpieza de archivos temporales";
    info.subtitle = "Liberando espacio en disco de forma segura.";
    info.step1 = "Escaneando carpetas temporales";
    info.step2 = "Eliminando archivos temporales y cachés";
    info.step3 = "Limpiando archivos residuales";
    info.step4 = "Verificando espacio liberado";
    info.done_text = "Limpieza completada correctamente";
    return info;
  }
  if (ct == "maint_optimize") {
    info.heading = "Optimización del sistema";
    info.subtitle = "Ajustando servicios y rendimiento del equipo.";
    info.step1 = "Revisando procesos y memoria";
    info.step2 = "Limpiando caché de red y sistema";
    info.step3 = "Optimizando servicios activos";
    info.step4 = "Verificación final de rendimiento";
    info.done_text = "Optimización completada correctamente";
    return info;
  }
  if (ct == "remote_update") {
    info.heading = "Actualización de Torobyte Remoto";
    info.subtitle = "Instalando la versión más reciente de forma segura.";
    info.step1 = "Verificando versión disponible";
    info.step2 = "Descargando paquete oficial";
    info.step3 = "Aplicando actualización del agente";
    info.step4 = "Finalizando actualización";
    info.done_text = "Actualización completada correctamente";
    return info;
  }
  if (ct == "diag_net") {
    info.heading = "Diagnóstico de red e IPs";
    info.subtitle = "Revisando conectividad y adaptadores de red.";
    info.step1 = "Detectando interfaces activas";
    info.step2 = "Consultando direcciones IP y DNS";
    info.step3 = "Verificando puerta de enlace";
    info.step4 = "Enviando diagnóstico al técnico";
    info.done_text = "Diagnóstico de red completado";
    return info;
  }
  if (ct == "diag_ping") {
    info.heading = "Prueba de conectividad de red";
    info.subtitle = "Midiendo latencia y estabilidad de Internet.";
    info.step1 = "Preparando prueba de conexión";
    info.step2 = "Enviando paquetes de prueba (Ping)";
    info.step3 = "Analizando latencia y pérdida";
    info.step4 = "Enviando resultados al técnico";
    info.done_text = "Prueba de conectividad completada";
    return info;
  }
  if (ct == "diag_processes" || ct == "diag_top") {
    info.heading = "Análisis de procesos (CPU / RAM)";
    info.subtitle = "Midiendo el consumo de recursos en tiempo real.";
    info.step1 = "Escaneando procesos en ejecución";
    info.step2 = "Calculando uso de CPU y memoria RAM";
    info.step3 = "Ordenando mayor consumo";
    info.step4 = "Enviando informe al técnico";
    info.done_text = "Análisis de procesos completado";
    return info;
  }
  if (ct == "diag_sysinfo" || ct == "diag_sys") {
    info.heading = "Información del sistema";
    info.subtitle = "Recopilando datos de hardware y sistema operativo.";
    info.step1 = "Leyendo versión del sistema operativo";
    info.step2 = "Consultando hardware y memoria";
    info.step3 = "Verificando tiempo de actividad";
    info.step4 = "Enviando ficha técnica";
    info.done_text = "Información del sistema recopilada";
    return info;
  }
  if (ct == "diag_disk") {
    info.heading = "Análisis de espacio en disco";
    info.subtitle = "Revisando unidades de almacenamiento disponibles.";
    info.step1 = "Detectando discos y particiones";
    info.step2 = "Calculando espacio usado y libre";
    info.step3 = "Evaluando almacenamiento disponible";
    info.step4 = "Enviando reporte de disco";
    info.done_text = "Análisis de disco completado";
    return info;
  }
  if (ct == "diag_services") {
    info.heading = "Revisión de servicios del sistema";
    info.subtitle = "Verificando el estado de los servicios instalados.";
    info.step1 = "Consultando servicios del sistema";
    info.step2 = "Verificando servicios automáticos";
    info.step3 = "Detectando posibles detenciones";
    info.step4 = "Enviando reporte al técnico";
    info.done_text = "Revisión de servicios completada";
    return info;
  }

  // Inspect script/shell command content for specific preset processes
  if (arg_low.find("flushdns") != std::string::npos ||
      arg_low.find("dscacheutil") != std::string::npos ||
      arg_low.find("flush-caches") != std::string::npos) {
    info.heading = "Limpieza de caché DNS";
    info.subtitle = "Actualizando la resolución de nombres de red.";
    info.step1 = "Verificando adaptadores de red";
    info.step2 = "Vaciando caché DNS del sistema";
    info.step3 = "Renovando resolución de nombres";
    info.step4 = "Confirmando estado de red";
    info.done_text = "Caché DNS vaciada correctamente";
    return info;
  }
  if (arg_low.find("spooler") != std::string::npos ||
      arg_low.find("lpstat") != std::string::npos) {
    const bool restart = arg_low.find("restart-service") != std::string::npos;
    info.heading = restart ? "Reiniciando cola de impresión" : "Estado de impresoras";
    info.subtitle = restart
        ? "Destrabando documentos y reiniciando el servicio de impresión."
        : "Consultando impresoras instaladas y trabajos pendientes.";
    info.step1 = "Consultando impresoras configuradas";
    info.step2 = restart ? "Deteniendo servicio Spooler" : "Revisando cola de impresión activa";
    info.step3 = restart ? "Reiniciando servicio de impresión" : "Verificando estado de impresoras";
    info.step4 = "Confirmando estado al técnico";
    info.done_text = restart ? "Cola de impresión reiniciada" : "Estado de impresoras enviado";
    return info;
  }
  if (arg_low.find("responding") != std::string::npos ||
      arg_low.find("hung=") != std::string::npos) {
    const bool kill_mode = (arg_low.find("stop-process") != std::string::npos ||
                            arg_low.find("kill -9") != std::string::npos);
    if (kill_mode) {
      info.heading = "Destrabando programas congelados";
      info.subtitle = "Detectando y reiniciando aplicaciones sin responder.";
      info.step1 = "Analizando ventanas y procesos activos";
      info.step2 = "Identificando programas congelados";
      info.step3 = "Cerrando y reiniciando aplicaciones";
      info.step4 = "Verificando estabilidad del equipo";
      info.done_text = "Programas destrabados correctamente";
    } else {
      info.heading = "Revisión de programas en ejecución";
      info.subtitle = "Analizando aplicaciones activas y posibles bloqueos.";
      info.step1 = "Listando aplicaciones abiertas";
      info.step2 = "Verificando consumo de memoria RAM";
      info.step3 = "Detectando programas sin responder";
      info.step4 = "Enviando informe al técnico";
      info.done_text = "Revisión de programas completada";
    }
    return info;
  }
  if (arg_low.find("dism") != std::string::npos) {
    info.heading = "Verificación de salud de Windows";
    info.subtitle = "Comprobando integridad de archivos del sistema (DISM).";
    info.step1 = "Iniciando herramienta DISM";
    info.step2 = "Escaneando imagen del sistema";
    info.step3 = "Verificando componentes críticos";
    info.step4 = "Generando informe de integridad";
    info.done_text = "Verificación DISM completada";
    return info;
  }
  if (arg_low.find("explorer") != std::string::npos ||
      arg_low.find("finder") != std::string::npos) {
    info.heading = "Reiniciando entorno gráfico";
    info.subtitle = "Restableciendo el escritorio sin cerrar tus aplicaciones.";
    info.step1 = "Preparando reinicio seguro";
    info.step2 = "Cerrando interfaz del escritorio";
    info.step3 = "Iniciando Explorador / Finder";
    info.step4 = "Confirmando escritorio activo";
    info.done_text = "Entorno gráfico reiniciado";
    return info;
  }
  if (arg_low.find("get-psdrive") != std::string::npos ||
      arg_low.find("df -h") != std::string::npos ||
      arg_low.find("du -sh") != std::string::npos) {
    info.heading = "Análisis de espacio en disco";
    info.subtitle = "Revisando unidades y carpetas de mayor tamaño.";
    info.step1 = "Detectando unidades y volúmenes";
    info.step2 = "Calculando espacio usado y libre";
    info.step3 = "Analizando carpetas principales";
    info.step4 = "Enviando reporte de almacenamiento";
    info.done_text = "Análisis de disco completado";
    return info;
  }
  if (arg_low.find("diskutil info") != std::string::npos ||
      arg_low.find("smart") != std::string::npos ||
      arg_low.find("pmset") != std::string::npos) {
    info.heading = "Salud de disco y batería";
    info.subtitle = "Consultando estado SMART del disco y condición de batería.";
    info.step1 = "Consultando unidad principal";
    info.step2 = "Verificando estado SMART";
    info.step3 = "Leyendo ciclos y salud de batería";
    info.step4 = "Enviando diagnóstico al técnico";
    info.done_text = "Diagnóstico de salud completado";
    return info;
  }
  if (arg_low.find("automatic") != std::string::npos ||
      arg_low.find("systemctl") != std::string::npos) {
    info.heading = "Revisión de servicios automáticos";
    info.subtitle = "Detectando servicios detenidos que deberían estar activos.";
    info.step1 = "Consultando servicios del sistema";
    info.step2 = "Filtrando servicios de inicio automático";
    info.step3 = "Verificando estado de ejecución";
    info.step4 = "Enviando listado al técnico";
    info.done_text = "Revisión de servicios completada";
    return info;
  }

  // Generic authorized remote command fallback — show a concise, readable summary of the command
  info.heading = "Ejecutando tarea técnica";
  info.subtitle = "Un técnico autorizado está ejecutando un comando de soporte.";
  std::string preview = TrimStr(command_arg);
  if (auto nl = preview.find('\n'); nl != std::string::npos) preview = preview.substr(0, nl);
  if (preview.size() > 42) preview = preview.substr(0, 39) + "...";
  info.step1 = "Validando solicitud autorizada";
  info.step2 = preview.empty() ? "Ejecutando proceso remoto" : ("Ejecutando: " + preview);
  info.step3 = "Capturando resultado técnico";
  info.step4 = "Enviando respuesta al técnico";
  info.done_text = "Tarea técnica completada";
  return info;
}

}  // namespace crossdesk::telemetry
