#include "account_client.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "rd_log.h"

namespace crossdesk::account {
namespace {

constexpr char kSessionFileName[] = "torobyte_account.json";

std::string CleanServerHost(std::string host) {
  auto pos = host.find("://");
  if (pos != std::string::npos) {
    host = host.substr(pos + 3);
  }
  auto slash = host.find('/');
  if (slash != std::string::npos) {
    host = host.substr(0, slash);
  }
  while (!host.empty() && (host.back() == ' ' || host.back() == '\t')) {
    host.pop_back();
  }
  return host;
}

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
void ConfigureLinuxCaCerts(httplib::Client* cli) {
  auto exists = [](const std::string& p) {
    if (p.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(p, ec);
  };
  std::string ca_file;
  if (const char* env = std::getenv("SSL_CERT_FILE"); env && exists(env)) {
    ca_file = env;
  } else {
    for (const char* c : {"/etc/ssl/certs/ca-certificates.crt",
                          "/etc/pki/tls/certs/ca-bundle.crt",
                          "/etc/ssl/cert.pem"}) {
      if (exists(c)) {
        ca_file = c;
        break;
      }
    }
  }
  std::string ca_dir;
  if (const char* env = std::getenv("SSL_CERT_DIR"); env && exists(env)) {
    ca_dir = env;
  } else if (exists("/etc/ssl/certs")) {
    ca_dir = "/etc/ssl/certs";
  }
  if (!ca_file.empty() || !ca_dir.empty()) {
    cli->set_ca_cert_path(ca_file, ca_dir);
  }
}
#endif

httplib::Client MakeClient(const std::string& host, int port) {
  std::string clean_host = CleanServerHost(host);
  if (clean_host.empty()) clean_host = "remoto.torobyte.com";
  if (port <= 0 || port > 65535) port = 9099;
  std::string base_url =
      "https://" + clean_host + ":" + std::to_string(port);
  httplib::Client cli(base_url);
  cli.set_connection_timeout(6);
  cli.set_read_timeout(12);
  cli.set_write_timeout(10);
  cli.set_max_timeout(std::chrono::seconds(20));
  cli.set_follow_location(false);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigureLinuxCaCerts(&cli);
#endif
  return cli;
}

httplib::Headers AuthHeaders(const std::string& token) {
  httplib::Headers headers;
  if (!token.empty()) {
    headers.emplace("Authorization", "Bearer " + token);
  }
  return headers;
}

ApiError ExtractError(const httplib::Result& res) {
  ApiError err;
  if (!res) {
    err.code = "network_error";
    err.message = httplib::to_string(res.error());
    LOG_WARN("Account API request failed: {}", err.message);
    return err;
  }
  err.http_status = res->status;
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (parsed.is_object() && parsed.contains("error") &&
      parsed["error"].is_string()) {
    err.code = parsed["error"].get<std::string>();
  } else {
    err.code = "http_" + std::to_string(res->status);
  }
  return err;
}

UserInfo ParseUser(const nlohmann::json& j) {
  UserInfo u;
  u.id = j.value("id", int64_t{0});
  u.username = j.value("username", "");
  u.display_name = j.value("display_name", "");
  u.role = j.value("role", "technician");
  if (u.role.empty()) u.role = "technician";
  u.totp_enabled = j.value("totp_enabled", false);
  u.company_name = j.value("company_name", "");
  u.plan_name = j.value("plan_name", "Pro");
  if (u.plan_name.empty()) u.plan_name = "Pro";
  u.max_devices = j.value("max_devices", int64_t{0});
  u.expires_at = j.value("expires_at", int64_t{0});
  return u;
}

MutationResponse DoPostMutation(const std::string& host, int port,
                                const std::string& token,
                                const std::string& path,
                                const nlohmann::json& payload) {
  MutationResponse out;
  auto cli = MakeClient(host, port);
  auto res = cli.Post(path, AuthHeaders(token), payload.dump(),
                      "application/json; charset=utf-8");
  if (!res || res->status < 200 || res->status >= 300) {
    out.error = ExtractError(res);
    return out;
  }
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  out.ok = true;
  if (parsed.is_object()) {
    out.created_id = parsed.value("id", int64_t{0});
  }
  return out;
}

}  // namespace

std::optional<SavedSession> LoadSession(const std::string& cache_path) {
  if (cache_path.empty()) return std::nullopt;
  std::filesystem::path file_path =
      std::filesystem::path(cache_path) / kSessionFileName;
  std::ifstream in(file_path, std::ios::binary);
  if (!in) return std::nullopt;
  auto parsed = nlohmann::json::parse(in, nullptr, false);
  if (!parsed.is_object()) return std::nullopt;
  SavedSession s;
  s.server_host = parsed.value("server_host", "");
  s.server_port = parsed.value("server_port", 9099);
  s.token = parsed.value("token", "");
  if (s.token.empty()) return std::nullopt;
  if (parsed.contains("user") && parsed["user"].is_object()) {
    s.user = ParseUser(parsed["user"]);
  }
  return s;
}

bool SaveSession(const std::string& cache_path, const SavedSession& session) {
  if (cache_path.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(cache_path, ec);
  std::filesystem::path file_path =
      std::filesystem::path(cache_path) / kSessionFileName;
  nlohmann::json doc = {
      {"server_host", session.server_host},
      {"server_port", session.server_port},
      {"token", session.token},
      {"user",
       {{"id", session.user.id},
        {"username", session.user.username},
        {"display_name", session.user.display_name},
        {"role", session.user.role},
        {"totp_enabled", session.user.totp_enabled},
        {"company_name", session.user.company_name},
        {"plan_name", session.user.plan_name},
        {"max_devices", session.user.max_devices},
        {"expires_at", session.user.expires_at}}}};
  std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out << doc.dump(2);
  out.close();
#ifndef _WIN32
  chmod(file_path.c_str(), 0600);
#endif
  return true;
}

void ClearSession(const std::string& cache_path) {
  if (cache_path.empty()) return;
  std::error_code ec;
  std::filesystem::remove(std::filesystem::path(cache_path) / kSessionFileName,
                          ec);
}

LoginResponse Login(const std::string& host, int port,
                    const std::string& username, const std::string& password,
                    const std::string& totp_code) {
  LoginResponse out;
  auto cli = MakeClient(host, port);
  nlohmann::json body = {{"username", username}, {"password", password}};
  if (!totp_code.empty()) body["totp_code"] = totp_code;
  auto res = cli.Post("/api/account/login", body.dump(),
                      "application/json; charset=utf-8");
  if (!res || res->status != 200) {
    out.error = ExtractError(res);
    if (res) {
      auto err_j = nlohmann::json::parse(res->body, nullptr, false);
      if (err_j.is_object() && err_j.value("requires_2fa", false)) {
        out.requires_2fa = true;
      }
    }
    if (out.error.code == "2fa_required" || out.error.code == "invalid_2fa_code") {
      out.requires_2fa = true;
    }
    return out;
  }
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (!parsed.is_object() || !parsed.contains("token") ||
      !parsed["token"].is_string()) {
    out.error = {res->status, "invalid_response", ""};
    return out;
  }
  out.ok = true;
  out.session.server_host = CleanServerHost(host);
  out.session.server_port = port;
  out.session.token = parsed["token"].get<std::string>();
  if (parsed.contains("user") && parsed["user"].is_object()) {
    out.session.user = ParseUser(parsed["user"]);
  }
  return out;
}

void Logout(const std::string& host, int port, const std::string& token) {
  if (token.empty()) return;
  auto cli = MakeClient(host, port);
  (void)cli.Post("/api/account/logout", AuthHeaders(token), "{}",
                 "application/json; charset=utf-8");
}

namespace {
std::string DecodeDataUriToFile(const std::string& uri,
                                const std::filesystem::path& dir,
                                const std::string& stem) {
  if (uri.rfind("data:image/", 0) != 0) return "";
  std::string ext = ".png";
  if (uri.rfind("data:image/svg+xml", 0) == 0) ext = ".svg";
  else if (uri.rfind("data:image/gif", 0) == 0) ext = ".gif";
  else if (uri.rfind("data:image/jpeg", 0) == 0 || uri.rfind("data:image/jpg", 0) == 0) ext = ".jpg";
  else if (uri.rfind("data:image/webp", 0) == 0) ext = ".webp";
  const auto b64_pos = uri.find(";base64,");
  std::string bytes;
  if (b64_pos != std::string::npos) {
    const std::string b64 = uri.substr(b64_pos + 8);
    static constexpr int kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
    bytes.reserve((b64.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : b64) {
      int d = kDec[c];
      if (d == -1) continue;
      val = (val << 6) + d;
      valb += 6;
      if (valb >= 0) {
        bytes.push_back(static_cast<char>((val >> valb) & 0xFF));
        valb -= 8;
      }
    }
  } else {
    const auto comma = uri.find(',');
    if (comma != std::string::npos) bytes = uri.substr(comma + 1);
  }
  if (bytes.size() < 24) return "";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const auto dst = dir / (stem + ext);
  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
  if (!out) return "";
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close();
  return dst.string();
}
}  // namespace

std::optional<PublicBranding> FetchPublicBranding(const std::string& host,
                                                  int port) {
  auto cli = MakeClient(host, port);
  auto res = cli.Get("/api/account/branding");
  if (!res || res->status != 200) return std::nullopt;
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
  PublicBranding b;
  b.brand_name = parsed.value("brand_name", std::string("Torobyte Remoto"));
  b.tagline = parsed.value("tagline", std::string{});
  b.primary_color = parsed.value("primary_color", std::string("#0284c7"));
  b.accent_color = parsed.value("accent_color", std::string("#0b224b"));
  b.logo_url = parsed.value("logo_url", std::string{});
  b.app_icon_url = parsed.value("app_icon_url", std::string{});
  b.mascot_url = parsed.value("mascot_url", std::string{});
  b.show_mascot = parsed.value("show_mascot", true);
  b.mascot_sprite_url = parsed.value("mascot_sprite_url", std::string{});
  b.mascot_sprite_frames = std::clamp(parsed.value("mascot_sprite_frames", 0), 0, 240);
  b.mascot_sprite_fps = std::clamp(parsed.value("mascot_sprite_fps", 15), 1, 60);
  b.updated_at = parsed.value("updated_at", int64_t{0});
  int limit = parsed.value("guest_session_limit_seconds", 60);
  if (limit < 0) limit = 0;
  if (limit > 86400) limit = 86400;
  b.guest_session_limit_seconds = limit;
  b.video_profile = parsed.value("video_profile", std::string("ultra"));
  b.video_codec = parsed.value("video_codec", std::string("h265"));
  b.video_quality = std::clamp(parsed.value("video_quality", 2), 0, 2);
  b.video_fps = parsed.value("video_fps", 30) >= 50 ? 60 : 30;
  b.video_degradation = std::clamp(parsed.value("video_degradation", 1), 0, 2);
  b.video_direct_start_mbps = std::clamp(parsed.value("video_direct_start_mbps", 8), 1, 20);
  b.video_relay_start_mbps = std::clamp(parsed.value("video_relay_start_mbps", 5), 1, 15);
  b.video_max_bitrate_mbps = std::clamp(parsed.value("video_max_bitrate_mbps", 18), 0, 30);
  b.video_encoding_mode = parsed.value("video_encoding_mode", 1) != 0 ? 1 : 0;
  return b;
}

std::optional<PublicBranding> LoadCachedBranding(const std::string& cache_dir) {
  if (cache_dir.empty()) return std::nullopt;
  const auto meta = std::filesystem::path(cache_dir) / "branding" / "branding.json";
  std::ifstream in(meta, std::ios::binary);
  if (!in) return std::nullopt;
  auto j = nlohmann::json::parse(in, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return std::nullopt;
  PublicBranding b;
  b.brand_name = j.value("brand_name", std::string("Torobyte Remoto"));
  b.tagline = j.value("tagline", std::string{});
  b.primary_color = j.value("primary_color", std::string("#0284c7"));
  b.accent_color = j.value("accent_color", std::string("#0b224b"));
  b.local_logo_path = j.value("local_logo_path", std::string{});
  b.local_app_icon_path = j.value("local_app_icon_path", std::string{});
  b.local_mascot_path = j.value("local_mascot_path", std::string{});
  b.local_mascot_sprite_path = j.value("local_mascot_sprite_path", std::string{});
  b.mascot_sprite_frames = std::clamp(j.value("mascot_sprite_frames", 0), 0, 240);
  b.mascot_sprite_fps = std::clamp(j.value("mascot_sprite_fps", 15), 1, 60);
  b.show_mascot = j.value("show_mascot", true);
  b.updated_at = j.value("updated_at", int64_t{0});
  b.guest_session_limit_seconds = j.value("guest_session_limit_seconds", 60);
  b.video_profile = j.value("video_profile", std::string("ultra"));
  b.video_codec = j.value("video_codec", std::string("h265"));
  b.video_quality = std::clamp(j.value("video_quality", 2), 0, 2);
  b.video_fps = j.value("video_fps", 30) >= 50 ? 60 : 30;
  b.video_degradation = std::clamp(j.value("video_degradation", 1), 0, 2);
  b.video_direct_start_mbps = std::clamp(j.value("video_direct_start_mbps", 8), 1, 20);
  b.video_relay_start_mbps = std::clamp(j.value("video_relay_start_mbps", 5), 1, 15);
  b.video_max_bitrate_mbps = std::clamp(j.value("video_max_bitrate_mbps", 18), 0, 30);
  b.video_encoding_mode = j.value("video_encoding_mode", 1) != 0 ? 1 : 0;
  std::error_code ec;
  if (!b.local_logo_path.empty() && !std::filesystem::exists(b.local_logo_path, ec)) {
    b.local_logo_path.clear();
  }
  if (!b.local_app_icon_path.empty() && !std::filesystem::exists(b.local_app_icon_path, ec)) {
    b.local_app_icon_path.clear();
  }
  if (!b.local_mascot_path.empty() && !std::filesystem::exists(b.local_mascot_path, ec)) {
    b.local_mascot_path.clear();
  }
  if (!b.local_mascot_sprite_path.empty() && !std::filesystem::exists(b.local_mascot_sprite_path, ec)) {
    b.local_mascot_sprite_path.clear();
  }
  return b;
}

void SaveCachedBranding(const std::string& cache_dir, PublicBranding* b) {
  if (cache_dir.empty() || !b) return;
  const auto bdir = std::filesystem::path(cache_dir) / "branding";
  std::error_code ec;
  std::filesystem::create_directories(bdir, ec);
  if (b->logo_url.rfind("data:image/", 0) == 0) {
    b->local_logo_path = DecodeDataUriToFile(b->logo_url, bdir, "brand_logo");
  } else {
    b->local_logo_path.clear();
  }
  if (b->app_icon_url.rfind("data:image/", 0) == 0) {
    b->local_app_icon_path = DecodeDataUriToFile(b->app_icon_url, bdir, "brand_app_icon");
  } else {
    b->local_app_icon_path.clear();
  }
  if (b->mascot_url.rfind("data:image/", 0) == 0) {
    b->local_mascot_path = DecodeDataUriToFile(b->mascot_url, bdir, "brand_mascot");
  } else {
    b->local_mascot_path.clear();
  }
  if (b->mascot_sprite_url.rfind("data:image/", 0) == 0 && b->mascot_sprite_frames > 1) {
    b->local_mascot_sprite_path = DecodeDataUriToFile(b->mascot_sprite_url, bdir, "brand_mascot_sheet");
  } else {
    b->local_mascot_sprite_path.clear();
  }
  nlohmann::json j = {
      {"brand_name", b->brand_name},
      {"tagline", b->tagline},
      {"primary_color", b->primary_color},
      {"accent_color", b->accent_color},
      {"local_logo_path", b->local_logo_path},
      {"local_app_icon_path", b->local_app_icon_path},
      {"local_mascot_path", b->local_mascot_path},
      {"local_mascot_sprite_path", b->local_mascot_sprite_path},
      {"mascot_sprite_frames", b->mascot_sprite_frames},
      {"mascot_sprite_fps", b->mascot_sprite_fps},
      {"show_mascot", b->show_mascot},
      {"updated_at", b->updated_at},
      {"guest_session_limit_seconds", b->guest_session_limit_seconds},
      {"video_profile", b->video_profile},
      {"video_codec", b->video_codec},
      {"video_quality", b->video_quality},
      {"video_fps", b->video_fps},
      {"video_degradation", b->video_degradation},
      {"video_direct_start_mbps", b->video_direct_start_mbps},
      {"video_relay_start_mbps", b->video_relay_start_mbps},
      {"video_max_bitrate_mbps", b->video_max_bitrate_mbps},
      {"video_encoding_mode", b->video_encoding_mode},
  };
  std::ofstream out(bdir / "branding.json", std::ios::binary | std::ios::trunc);
  if (out) out << j.dump();
}

AddressBookResponse FetchAddressBook(const std::string& host, int port,
                                     const std::string& token) {
  AddressBookResponse out;
  auto cli = MakeClient(host, port);
  auto res = cli.Get("/api/account/addressbook", AuthHeaders(token));
  if (!res || res->status != 200) {
    out.error = ExtractError(res);
    return out;
  }
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (!parsed.is_object()) {
    out.error = {res->status, "invalid_response", ""};
    return out;
  }
  if (parsed.contains("user") && parsed["user"].is_object()) {
    out.user = ParseUser(parsed["user"]);
  }
  if (parsed.contains("show_wol") && parsed["show_wol"].is_boolean()) {
    out.show_wol = parsed["show_wol"].get<bool>();
  }
  if (parsed.contains("folders") && parsed["folders"].is_array()) {
    for (const auto& fj : parsed["folders"]) {
      if (!fj.is_object()) continue;
      FolderInfo f;
      f.id = fj.value("id", int64_t{0});
      f.parent_id = fj.value("parent_id", int64_t{0});
      f.name = fj.value("name", "");
      f.color = fj.value("color", "");
      f.owned = fj.value("owned", false);
      f.permission = fj.value("permission", "view");
      f.owner_username = fj.value("owner_username", "");
      f.owner_display_name = fj.value("owner_display_name", "");
      if (fj.contains("shares") && fj["shares"].is_array()) {
        for (const auto& sj : fj["shares"]) {
          if (!sj.is_object()) continue;
          ShareInfo sh;
          sh.user_id = sj.value("user_id", int64_t{0});
          sh.username = sj.value("username", "");
          sh.display_name = sj.value("display_name", "");
          sh.permission = sj.value("permission", "view");
          f.shares.push_back(std::move(sh));
        }
      }
      if (fj.contains("devices") && fj["devices"].is_array()) {
        for (const auto& dj : fj["devices"]) {
          if (!dj.is_object()) continue;
          DeviceInfo d;
          d.id = dj.value("id", int64_t{0});
          d.folder_id = dj.value("folder_id", f.id);
          d.name = dj.value("name", "");
          d.device_id = dj.value("device_id", "");
          d.password = dj.value("password", "");
          d.has_password = dj.value("has_password", !d.password.empty());
          d.win_username = dj.value("win_username", "");
          d.win_password = dj.value("win_password", "");
          d.has_win_password = dj.value("has_win_password", !d.win_password.empty());
          d.win_auto_unlock = dj.value("win_auto_unlock", false);
          d.notes = dj.value("notes", "");
          d.is_favorite = dj.value("is_favorite", false);
          d.online = dj.value("online", false);
          if (dj.contains("telemetry") && dj["telemetry"].is_object()) {
            const auto& tj = dj["telemetry"];
            d.has_telemetry = true;
            d.os_name = tj.value("os_name", "");
            d.app_version = tj.value("app_version", "");
            while (!d.app_version.empty() &&
                   (d.app_version.front() == 'v' || d.app_version.front() == 'V')) {
              d.app_version.erase(0, 1);
            }
            d.ip_local = tj.value("ip_local", "");
            d.mac_address = tj.value("mac_address", "");
            d.hostname = tj.value("hostname", "");
            d.logged_user = tj.value("logged_user", "");
            d.cpu_percent = tj.value("cpu_percent", 0.0);
            d.ram_used_mb = tj.value("ram_used_mb", int64_t{0});
            d.ram_total_mb = tj.value("ram_total_mb", int64_t{0});
            d.disk_used_gb = tj.value("disk_used_gb", 0.0);
            d.disk_total_gb = tj.value("disk_total_gb", 0.0);
            if (d.ram_total_mb > 0) {
              d.ram_percent = static_cast<int>(
                  (static_cast<double>(d.ram_used_mb) * 100.0) /
                  static_cast<double>(d.ram_total_mb) + 0.5);
            }
            if (d.disk_total_gb > 0.0) {
              d.disk_percent = static_cast<int>(
                  (d.disk_used_gb * 100.0) / d.disk_total_gb + 0.5);
            }
          }
          f.devices.push_back(std::move(d));
        }
      }
      out.folders.push_back(std::move(f));
    }
  }
  out.ok = true;
  return out;
}

TechniciansResponse FetchTechnicians(const std::string& host, int port,
                                     const std::string& token) {
  TechniciansResponse out;
  auto cli = MakeClient(host, port);
  auto res = cli.Get("/api/account/users", AuthHeaders(token));
  if (!res || res->status != 200) {
    out.error = ExtractError(res);
    return out;
  }
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (!parsed.is_object()) {
    out.error = {res->status, "invalid_response", ""};
    return out;
  }
  if (parsed.contains("users") && parsed["users"].is_array()) {
    for (const auto& uj : parsed["users"]) {
      if (uj.is_object()) out.users.push_back(ParseUser(uj));
    }
  }
  out.ok = true;
  return out;
}

MutationResponse CreateFolder(const std::string& host, int port,
                              const std::string& token,
                              const std::string& name,
                              int64_t parent_id) {
  return DoPostMutation(host, port, token, "/api/account/folders",
                        {{"name", name}, {"parent_id", parent_id}});
}

MutationResponse RenameFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name) {
  return DoPostMutation(
      host, port, token,
      "/api/account/folders/" + std::to_string(folder_id) + "/rename",
      {{"name", name}});
}

MutationResponse UpdateFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name,
                              const std::string& color) {
  MutationResponse out;
  auto cli = MakeClient(host, port);
  httplib::Headers hdrs = {{"Authorization", "Bearer " + token}};
  nlohmann::json body = nlohmann::json::object();
  if (!name.empty()) body["name"] = name;
  body["color"] = color;
  auto res = cli.Put("/api/account/folders/" + std::to_string(folder_id), hdrs,
                     body.dump(), "application/json");
  if (!res) {
    out.error = {0, "network_error", "No se pudo conectar con el servidor."};
    return out;
  }
  if (res->status >= 200 && res->status < 300) {
    out.ok = true;
    return out;
  }
  out.error = {res->status, "update_failed", ""};
  return out;
}

UserPreferences FetchUserPreferences(const std::string& host, int port,
                                     const std::string& token) {
  UserPreferences out;
  auto cli = MakeClient(host, port);
  httplib::Headers hdrs = {{"Authorization", "Bearer " + token}};
  auto res = cli.Get("/api/account/preferences", hdrs);
  if (!res || res->status != 200) return out;
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (!parsed.is_object() || !parsed.contains("preferences") ||
      !parsed["preferences"].is_object())
    return out;
  const auto& p = parsed["preferences"];
  out.ok = true;
  out.show_wol = p.value("show_wol", true);
  out.has_app_settings = p.contains("theme_mode") || p.contains("video_codec") ||
                         p.contains("clipboard_sync") || p.contains("language");
  out.theme_mode = std::clamp(p.value("theme_mode", 0), 0, 2);
  out.language = std::clamp(p.value("language", 0), 0, 1);
  out.notify_device_status = p.value("notify_device_status", false);
  out.save_remote_previews = p.value("save_remote_previews", true);
  out.show_recent_connections = p.value("show_recent_connections", true);
  out.ip_direct_enabled = p.value("ip_direct_enabled", false);
  out.deskhub_enabled = p.value("deskhub_enabled", false);
  out.video_codec = std::clamp(p.value("video_codec", 1), 0, 2);
  out.desktop_realtime_rate_control = p.value("desktop_realtime_rate_control", false);
  out.force_relay = p.value("force_relay", false);
  out.clipboard_sync = p.value("clipboard_sync", true);
  out.use_remote_cursor = p.value("use_remote_cursor", true);
  out.pause_video_when_minimized = p.value("pause_video_when_minimized", true);
  out.swap_macos_ctrl_cmd = p.value("swap_macos_ctrl_cmd", false);
  out.mute_local_audio = p.value("mute_local_audio", false);
  out.auto_record_sessions = p.value("auto_record_sessions", false);
  out.auto_virtual_display = p.value("auto_virtual_display", true);
  out.macos_immersive_fullscreen = p.value("macos_immersive_fullscreen", true);
  out.trusted_devices_only = p.value("trusted_devices_only", false);
  out.has_privacy_flags = p.contains("privacy_show_text") || p.contains("privacy_on_connect");
  out.privacy_on_connect = p.value("privacy_on_connect", false);
  out.privacy_mode = p.value("privacy_mode", 0);
  out.privacy_theme = p.value("privacy_theme", 0);
  out.privacy_show_text = p.value("privacy_show_text", true);
  out.privacy_show_image = p.value("privacy_show_image", true);
  out.privacy_show_timer = p.value("privacy_show_timer", true);
  out.privacy_show_technician = p.value("privacy_show_technician", true);
  out.privacy_image_opacity = std::clamp(p.value("privacy_image_opacity", 100), 10, 100);
  out.privacy_local_unlock = p.value("privacy_local_unlock", true);
  out.lock_on_disconnect = p.value("lock_on_disconnect", false);
  out.privacy_custom_text = p.value("privacy_custom_text", "");
  out.privacy_custom_image_name = p.value("privacy_custom_image_name", "");
  out.privacy_custom_image_b64 = p.value("privacy_custom_image_b64", "");
  out.call_bg_mode = p.value("call_bg_mode", 0);
  out.call_bg_image_name = p.value("call_bg_image_name", "");
  out.call_bg_image_b64 = p.value("call_bg_image_b64", "");
  out.wallpaper_mode = std::clamp(p.value("wallpaper_mode", 0), 0, 2);
  out.wallpaper_custom_image_name = p.value("wallpaper_custom_image_name", "");
  out.wallpaper_custom_image_b64 = p.value("wallpaper_custom_image_b64", "");
  return out;
}

bool SaveUserPreferences(const std::string& host, int port,
                         const std::string& token,
                         const nlohmann::json& patch) {
  auto cli = MakeClient(host, port);
  httplib::Headers hdrs = {{"Authorization", "Bearer " + token}};
  auto res = cli.Post("/api/account/preferences", hdrs, patch.dump(),
                      "application/json");
  return res && res->status >= 200 && res->status < 300;
}

bool PostCallRoomSignal(const std::string& host, int port,
                        const std::string& room_id,
                        const std::string& peer_id,
                        const std::string& kind,
                        const nlohmann::json& payload) {
  std::string clean_host = CleanServerHost(host);
  if (clean_host.empty()) clean_host = "remoto.torobyte.com";
  if (port <= 0 || port > 65535) port = 9099;
  thread_local std::string cached_host;
  thread_local int cached_port = 0;
  thread_local std::unique_ptr<httplib::SSLClient> cached_cli;
  if (!cached_cli || cached_host != clean_host || cached_port != port) {
    cached_cli = std::make_unique<httplib::SSLClient>(clean_host, port);
    cached_cli->enable_server_certificate_verification(false);
    cached_cli->set_connection_timeout(4, 0);
    cached_cli->set_read_timeout(5, 0);
    cached_cli->set_write_timeout(5, 0);
    cached_cli->set_keep_alive(true);
    cached_host = clean_host;
    cached_port = port;
  }
  nlohmann::json body = {{"peer_id", peer_id}, {"kind", kind}, {"payload", payload}};
  auto res = cached_cli->Post("/api/account/call/room/" + room_id + "/signal",
                              body.dump(), "application/json");
  if (!res) {
    cached_cli.reset();
    return false;
  }
  return res->status >= 200 && res->status < 300;
}

std::vector<CallRoomEvent> PollCallRoomEvents(const std::string& host, int port,
                                              const std::string& room_id,
                                              const std::string& peer_id,
                                              int64_t since_seq,
                                              int64_t* out_seq) {
  std::vector<CallRoomEvent> out;
  std::string clean_host = CleanServerHost(host);
  if (clean_host.empty()) clean_host = "remoto.torobyte.com";
  if (port <= 0 || port > 65535) port = 9099;
  thread_local std::string cached_host;
  thread_local int cached_port = 0;
  thread_local std::unique_ptr<httplib::SSLClient> cached_cli;
  if (!cached_cli || cached_host != clean_host || cached_port != port) {
    cached_cli = std::make_unique<httplib::SSLClient>(clean_host, port);
    cached_cli->enable_server_certificate_verification(false);
    cached_cli->set_connection_timeout(4, 0);
    cached_cli->set_read_timeout(12, 0);
    cached_cli->set_write_timeout(5, 0);
    cached_cli->set_keep_alive(true);
    cached_host = clean_host;
    cached_port = port;
  }
  const std::string path = "/api/account/call/room/" + room_id +
                           "/events?peer_id=" + peer_id +
                           "&since=" + std::to_string(since_seq);
  auto res = cached_cli->Get(path);
  if (!res) {
    cached_cli.reset();
    return out;
  }
  if (res->status != 200) return out;
  auto parsed = nlohmann::json::parse(res->body, nullptr, false);
  if (!parsed.is_object()) return out;
  if (out_seq && parsed.contains("seq") && parsed["seq"].is_number_integer()) {
    *out_seq = parsed["seq"].get<int64_t>();
  }
  if (parsed.contains("events") && parsed["events"].is_array()) {
    for (const auto& ej : parsed["events"]) {
      if (!ej.is_object()) continue;
      CallRoomEvent ev;
      ev.seq = ej.value("seq", int64_t{0});
      ev.from_peer = ej.value("from_peer", ej.value("from", std::string{}));
      ev.kind = ej.value("kind", "");
      if (ej.contains("payload")) ev.payload = ej["payload"];
      out.push_back(std::move(ev));
    }
  }
  return out;
}

MutationResponse DeleteFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id) {
  return DoPostMutation(
      host, port, token,
      "/api/account/folders/" + std::to_string(folder_id) + "/delete",
      nlohmann::json::object());
}

MutationResponse ShareFolder(const std::string& host, int port,
                             const std::string& token, int64_t folder_id,
                             const std::string& target_username,
                             const std::string& permission) {
  return DoPostMutation(
      host, port, token,
      "/api/account/folders/" + std::to_string(folder_id) + "/shares",
      {{"username", target_username}, {"permission", permission}});
}

MutationResponse UnshareFolder(const std::string& host, int port,
                               const std::string& token, int64_t folder_id,
                               int64_t target_user_id) {
  return DoPostMutation(
      host, port, token,
      "/api/account/folders/" + std::to_string(folder_id) + "/shares/" +
          std::to_string(target_user_id) + "/delete",
      nlohmann::json::object());
}

MutationResponse CreateDevice(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name,
                              const std::string& device_id,
                              const std::string& password,
                              const std::string& notes,
                              const std::string& win_username,
                              const std::string& win_password,
                              bool win_auto_unlock) {
  return DoPostMutation(host, port, token, "/api/account/devices",
                        {{"folder_id", folder_id},
                         {"name", name},
                         {"device_id", device_id},
                         {"password", password},
                         {"notes", notes},
                         {"win_username", win_username},
                         {"win_password", win_password},
                         {"win_auto_unlock", win_auto_unlock}});
}

MutationResponse UpdateDevice(const std::string& host, int port,
                              const std::string& token, int64_t device_row_id,
                              int64_t folder_id, const std::string& name,
                              const std::string& device_id,
                              const std::string& password, bool keep_password,
                              const std::string& notes,
                              const std::string& win_username,
                              const std::string& win_password,
                              bool keep_win_password,
                              bool win_auto_unlock,
                              bool send_win_fields) {
  nlohmann::json payload = {
      {"folder_id", folder_id},
      {"name", name},
      {"device_id", device_id},
      {"password", password},
      {"keep_password", keep_password},
      {"notes", notes},
  };
  if (send_win_fields) {
    payload["win_username"] = win_username;
    payload["win_password"] = win_password;
    payload["keep_win_password"] = keep_win_password;
    payload["win_auto_unlock"] = win_auto_unlock;
  }
  return DoPostMutation(
      host, port, token,
      "/api/account/devices/" + std::to_string(device_row_id) + "/update",
      payload);
}

MutationResponse DeleteDevice(const std::string& host, int port,
                              const std::string& token, int64_t device_row_id) {
  return DoPostMutation(
      host, port, token,
      "/api/account/devices/" + std::to_string(device_row_id) + "/delete",
      nlohmann::json::object());
}

MutationResponse SetDeviceFavorite(const std::string& host, int port,
                                   const std::string& token,
                                   int64_t device_row_id, bool is_favorite) {
  return DoPostMutation(
      host, port, token,
      "/api/account/devices/" + std::to_string(device_row_id) + "/favorite",
      {{"is_favorite", is_favorite}});
}

std::string TranslateErrorSpanish(const ApiError& error) {
  if (error.code == "invalid_credentials") {
    return "Usuario o contraseña incorrectos.";
  }
  if (error.code == "2fa_required") {
    return "Ingresa el código de 6 dígitos de tu app Authenticator (2FA).";
  }
  if (error.code == "invalid_2fa_code") {
    return "Código 2FA incorrecto o vencido. Verifica tu Authenticator.";
  }
  if (error.code == "viewer_readonly") {
    return "Tu cuenta tiene rol Solo visualización.";
  }
  if (error.code == "account_disabled") {
    return "Esta cuenta está deshabilitada. Contacta al administrador.";
  }
  if (error.code == "plan_expired") {
    return "Tu licencia venció. Contacta al administrador para renovarla.";
  }
  if (error.code == "device_limit_reached") {
    return "Alcanzaste el límite de equipos de tu plan actual.";
  }
  if (error.code == "duplicate_device_id") {
    return "Ya existe un equipo registrado con ese mismo ID en tu cuenta.";
  }
  if (error.code == "too_many_attempts") {
    return "Demasiados intentos fallidos. Espera unos minutos.";
  }
  if (error.code == "unauthorized") {
    return "Tu sesión expiró. Vuelve a iniciar sesión.";
  }
  if (error.code == "forbidden") {
    return "No tienes permisos para modificar esta carpeta.";
  }
  if (error.code == "user_not_found") {
    return "No se encontró un técnico activo con ese usuario.";
  }
  if (error.code == "cannot_share_with_self") {
    return "No puedes compartir una carpeta contigo mismo.";
  }
  if (error.code == "invalid_folder_name") {
    return "Ingresa un nombre válido para la empresa o carpeta.";
  }
  if (error.code == "invalid_device_name") {
    return "Ingresa un nombre válido para el equipo.";
  }
  if (error.code == "invalid_device_id") {
    return "El ID del equipo debe tener exactamente 9 dígitos.";
  }
  if (error.code == "invalid_device_password") {
    return "La contraseña del equipo puede tener hasta 32 caracteres.";
  }
  if (error.code == "network_error") {
    return "No se pudo conectar con el servidor de Torobyte. Revisa tu conexión.";
  }
  return "No se pudo completar la operación (" + error.code + ").";
}

namespace {
constexpr int64_t kChatRetentionSeconds = 15LL * 24 * 3600;

int64_t NowEpochSeconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string NormalizeDigits9(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (c >= '0' && c <= '9') out.push_back(static_cast<char>(c));
  }
  return out;
}

std::filesystem::path ChatHistoryDir(const std::string& cache_path) {
  return std::filesystem::path(cache_path) / "chat_history";
}
}  // namespace

std::optional<RelayChatMessage> SendChatRelay(
    const std::string& host, int port, const std::string& sender_id,
    const std::string& recipient_id, const std::string& sender_name,
    const std::string& text) {
  auto cli = MakeClient(host, port);
  nlohmann::json body = {
      {"sender_id", NormalizeDigits9(sender_id)},
      {"recipient_id", NormalizeDigits9(recipient_id)},
      {"sender_name", sender_name},
      {"text", text},
  };
  auto res = cli.Post("/api/account/chat/send", body.dump(), "application/json");
  if (!res || res->status != 200) return std::nullopt;
  try {
    const auto j = nlohmann::json::parse(res->body);
    if (!j.contains("message") || !j["message"].is_object()) return std::nullopt;
    const auto& m = j["message"];
    RelayChatMessage rec;
    rec.id = m.value("id", int64_t{0});
    rec.sender_id = m.value("sender_id", std::string{});
    rec.recipient_id = m.value("recipient_id", std::string{});
    rec.sender_name = m.value("sender_name", std::string{});
    rec.text = m.value("text", std::string{});
    rec.created_at = m.value("created_at", NowEpochSeconds());
    return rec;
  } catch (...) {
    return std::nullopt;
  }
}

ChatPollResponse PollChatRelay(const std::string& host, int port,
                               const std::string& my_id,
                               const std::string& peer_id, int64_t since_id) {
  ChatPollResponse out;
  auto cli = MakeClient(host, port);
  cli.set_read_timeout(6);
  nlohmann::json body = {
      {"my_id", NormalizeDigits9(my_id)},
      {"peer_id", NormalizeDigits9(peer_id)},
      {"since_id", since_id},
  };
  auto res = cli.Post("/api/account/chat/poll", body.dump(), "application/json");
  if (!res) {
    out.error.code = "network_error";
    return out;
  }
  if (res->status != 200) {
    out.error.http_status = res->status;
    out.error.code = "http_" + std::to_string(res->status);
    return out;
  }
  try {
    const auto j = nlohmann::json::parse(res->body);
    if (j.contains("messages") && j["messages"].is_array()) {
      for (const auto& m : j["messages"]) {
        if (!m.is_object()) continue;
        RelayChatMessage rec;
        rec.id = m.value("id", int64_t{0});
        rec.sender_id = m.value("sender_id", std::string{});
        rec.recipient_id = m.value("recipient_id", std::string{});
        rec.sender_name = m.value("sender_name", std::string{});
        rec.text = m.value("text", std::string{});
        rec.created_at = m.value("created_at", int64_t{0});
        if (!rec.text.empty()) out.messages.push_back(std::move(rec));
      }
    }
    out.ok = true;
  } catch (...) {
    out.error.code = "invalid_json";
  }
  return out;
}

std::vector<RelayChatMessage> LoadLocalChatHistory(
    const std::string& cache_path, const std::string& raw_peer_id) {
  std::vector<RelayChatMessage> result;
  const std::string peer_id = NormalizeDigits9(raw_peer_id);
  if (cache_path.empty() || peer_id.size() != 9) return result;
  const auto file = ChatHistoryDir(cache_path) / (peer_id + ".json");
  std::ifstream in(file, std::ios::binary);
  if (!in) return result;
  const int64_t cutoff = NowEpochSeconds() - kChatRetentionSeconds;
  bool pruned = false;
  try {
    nlohmann::json arr;
    in >> arr;
    if (!arr.is_array()) return result;
    for (const auto& m : arr) {
      if (!m.is_object()) continue;
      RelayChatMessage rec;
      rec.id = m.value("id", int64_t{0});
      rec.sender_id = m.value("sender_id", std::string{});
      rec.recipient_id = m.value("recipient_id", std::string{});
      rec.sender_name = m.value("sender_name", std::string{});
      rec.text = m.value("text", std::string{});
      rec.created_at = m.value("created_at", int64_t{0});
      if (rec.text.rfind("__TB_CALL__:", 0) == 0 ||
          rec.text.rfind("__TB_CALL_END__:", 0) == 0) {
        pruned = true;
        continue;
      }
      if (rec.created_at > 0 && rec.created_at < cutoff) {
        pruned = true;
        continue;
      }
      if (!rec.text.empty()) result.push_back(std::move(rec));
    }
  } catch (...) {
    return {};
  }
  if (pruned) {
    SaveLocalChatHistory(cache_path, peer_id, result);
  }
  return result;
}

void SaveLocalChatHistory(const std::string& cache_path,
                          const std::string& raw_peer_id,
                          const std::vector<RelayChatMessage>& messages) {
  const std::string peer_id = NormalizeDigits9(raw_peer_id);
  if (cache_path.empty() || peer_id.size() != 9) return;
  const int64_t cutoff = NowEpochSeconds() - kChatRetentionSeconds;
  std::vector<RelayChatMessage> kept;
  kept.reserve(messages.size());
  for (const auto& m : messages) {
    if (m.text.empty()) continue;
    if (m.text.rfind("__TB_CALL__:", 0) == 0 ||
        m.text.rfind("__TB_CALL_END__:", 0) == 0) continue;
    if (m.created_at > 0 && m.created_at < cutoff) continue;
    kept.push_back(m);
  }
  if (kept.size() > 400) {
    kept.erase(kept.begin(), kept.begin() + static_cast<ptrdiff_t>(kept.size() - 400));
  }
  const auto dir = ChatHistoryDir(cache_path);
  const auto file = dir / (peer_id + ".json");
  std::error_code ec;
  if (kept.empty()) {
    std::filesystem::remove(file, ec);
    return;
  }
  std::filesystem::create_directories(dir, ec);
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& m : kept) {
    arr.push_back({
        {"id", m.id},
        {"sender_id", m.sender_id},
        {"recipient_id", m.recipient_id},
        {"sender_name", m.sender_name},
        {"text", m.text},
        {"created_at", m.created_at},
    });
  }
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (out) out << arr.dump();
}

void PruneAllExpiredChatHistory(const std::string& cache_path) {
  if (cache_path.empty()) return;
  const auto dir = ChatHistoryDir(cache_path);
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec)) return;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    if (!entry.is_regular_file()) continue;
    const auto stem = entry.path().stem().string();
    if (stem.size() == 9) {
      (void)LoadLocalChatHistory(cache_path, stem);
    }
  }
}

namespace {
bool ParseSrConfigJson(const std::string& json_text, SoporteRapidoRuntimeConfig* out) {
  auto j = nlohmann::json::parse(json_text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return false;
  std::string tok;
  for (unsigned char ch : j.value("token", std::string{})) {
    if (std::isalnum(ch)) tok.push_back(static_cast<char>(std::toupper(ch)));
  }
  if (tok.size() < 4) return false;
  out->active = true;
  out->token = tok;
  out->slug = j.value("slug", std::string{});
  out->module_name = j.value("module_name", std::string{});
  out->window_title = j.value("window_title", std::string{"Mi QuickSupport"});
  out->title = j.value("title", std::string{});
  out->welcome = j.value("welcome", j.value("welcome_message", std::string{}));
  out->accent_color = j.value("accent", j.value("accent_color", std::string{"#0284c7"}));
  out->bg_color = j.value("bg_color", std::string{"#ffffff"});
  out->text_color = j.value("text_color", std::string{"#1e293b"});
  out->logo_url = j.value("logo_url", std::string{});
  out->website_url = j.value("website_url", std::string{"https://remoto.torobyte.com"});
  out->allow_description = j.value("allow_description", false);
  out->allow_chat = j.value("allow_chat", true);
  out->show_csat = j.value("show_csat", false);
  out->disclaimer_enabled = j.value("disclaimer_enabled", false);
  out->disclaimer_text = j.value("disclaimer_text", std::string{});
  out->technician = j.value("technician", j.value("technician_name", std::string{}));
  return true;
}
}  // namespace

SoporteRapidoRuntimeConfig LoadSoporteRapidoConfig(const std::string& exe_path) {
  SoporteRapidoRuntimeConfig cfg;
  if (const char* env_tok = std::getenv("TOROBYTE_SR_TOKEN");
      env_tok && std::strlen(env_tok) >= 4) {
    cfg.active = true;
    for (size_t i = 0; env_tok[i]; ++i) {
      unsigned char ch = static_cast<unsigned char>(env_tok[i]);
      if (std::isalnum(ch)) cfg.token.push_back(static_cast<char>(std::toupper(ch)));
    }
    return cfg;
  }
  auto read_overlay = [&](const std::filesystem::path& bin_path) -> bool {
    std::ifstream bin(bin_path, std::ios::binary | std::ios::ate);
    if (!bin) return false;
    const auto total = bin.tellg();
    if (total <= 64) return false;
    const std::streamoff tail_len =
        std::min<std::streamoff>(static_cast<std::streamoff>(total), 65536);
    bin.seekg(total - tail_len, std::ios::beg);
    std::string tail(static_cast<size_t>(tail_len), '\0');
    bin.read(tail.data(), tail_len);
    const std::string kBegin = std::string("TOROBYTE_SR_") + "CFG_BEGIN:";
    const std::string kEnd = std::string(":TOROBYTE_SR_") + "CFG_END";
    const auto bpos = tail.rfind(kBegin);
    if (bpos != std::string::npos) {
      const auto epos = tail.find(kEnd, bpos + kBegin.size());
      if (epos != std::string::npos && epos > bpos + kBegin.size()) {
        return ParseSrConfigJson(
            tail.substr(bpos + kBegin.size(), epos - (bpos + kBegin.size())), &cfg);
      }
    }
    return false;
  };
  auto parse_code_from_path = [&](const std::filesystem::path& p) -> bool {
    const std::string stem = p.stem().string();
    std::string lower = stem;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const std::string kPref = "torobyteqs-";
    const auto pos = lower.find(kPref);
    if (pos == std::string::npos) return false;
    std::string code;
    for (size_t i = pos + kPref.size(); i < stem.size(); ++i) {
      unsigned char ch = static_cast<unsigned char>(stem[i]);
      if (std::isalnum(ch)) {
        code.push_back(static_cast<char>(std::toupper(ch)));
        if (code.size() == 6) break;
      } else {
        break;
      }
    }
    if (code.size() >= 4) {
      cfg.active = true;
      cfg.token = code;
      return true;
    }
    return false;
  };
  if (const char* parent_exe = std::getenv("TOROBYTE_SR_PARENT_EXE");
      parent_exe && *parent_exe) {
    const std::filesystem::path pp(parent_exe);
    if (parse_code_from_path(pp)) return cfg;
    if (read_overlay(pp)) return cfg;
  }
  if (exe_path.empty()) return cfg;
  std::error_code ec;
  const std::filesystem::path exe(exe_path);
  const std::vector<std::filesystem::path> sidecars = {
      exe.parent_path() / "soporte_rapido.json",
      exe.parent_path().parent_path() / "Resources" / "soporte_rapido.json",
      exe.parent_path().parent_path().parent_path().parent_path() / "soporte_rapido.json",
  };
  for (const auto& sc : sidecars) {
    std::ifstream in(sc, std::ios::binary);
    if (!in) continue;
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    if (ParseSrConfigJson(text, &cfg)) return cfg;
  }
  if (parse_code_from_path(exe)) return cfg;
  read_overlay(exe);
  return cfg;
}

bool LoadSavedSrLink(const std::string& cache_dir, SoporteRapidoRuntimeConfig* out) {
  if (cache_dir.empty() || !out) return false;
  std::ifstream in(std::filesystem::path(cache_dir) / "sr_linked_code.json", std::ios::binary);
  if (!in) return false;
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return ParseSrConfigJson(text, out);
}

void SaveSrLink(const std::string& cache_dir, const SoporteRapidoRuntimeConfig& cfg) {
  if (cache_dir.empty() || cfg.token.size() < 4) return;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(cache_dir), ec);
  nlohmann::json j = {
      {"token", cfg.token},
      {"slug", cfg.slug},
      {"technician", cfg.technician},
      {"window_title", cfg.window_title},
      {"welcome", cfg.welcome},
      {"accent", cfg.accent_color},
      {"bg_color", cfg.bg_color},
      {"text_color", cfg.text_color},
      {"website_url", cfg.website_url},
      {"allow_description", cfg.allow_description},
      {"disclaimer_enabled", cfg.disclaimer_enabled},
      {"disclaimer_text", cfg.disclaimer_text},
  };
  std::ofstream out(std::filesystem::path(cache_dir) / "sr_linked_code.json",
                    std::ios::binary | std::ios::trunc);
  if (out) out << j.dump();
}

namespace {
bool ApplyPublicSrJson(const std::string& body, SoporteRapidoRuntimeConfig* out) {
  try {
    const auto j = nlohmann::json::parse(body);
    if (!j.contains("profile") || !j["profile"].is_object()) return false;
    const auto& p = j["profile"];
    if (p.contains("slug") && p["slug"].is_string() && !p["slug"].get<std::string>().empty())
      out->slug = p["slug"].get<std::string>();
    if (p.contains("window_title") && p["window_title"].is_string() && !p["window_title"].get<std::string>().empty())
      out->window_title = p["window_title"].get<std::string>();
    if (p.contains("module_name") && p["module_name"].is_string())
      out->module_name = p["module_name"].get<std::string>();
    if (p.contains("title") && p["title"].is_string())
      out->title = p["title"].get<std::string>();
    if (p.contains("welcome_message") && p["welcome_message"].is_string())
      out->welcome = p["welcome_message"].get<std::string>();
    if (p.contains("accent_color") && p["accent_color"].is_string() && !p["accent_color"].get<std::string>().empty())
      out->accent_color = p["accent_color"].get<std::string>();
    if (p.contains("bg_color") && p["bg_color"].is_string() && !p["bg_color"].get<std::string>().empty())
      out->bg_color = p["bg_color"].get<std::string>();
    if (p.contains("text_color") && p["text_color"].is_string() && !p["text_color"].get<std::string>().empty())
      out->text_color = p["text_color"].get<std::string>();
    if (p.contains("logo_url") && p["logo_url"].is_string())
      out->logo_url = p["logo_url"].get<std::string>();
    if (p.contains("website_url") && p["website_url"].is_string() && !p["website_url"].get<std::string>().empty())
      out->website_url = p["website_url"].get<std::string>();
    out->allow_description = p.value("allow_description", out->allow_description);
    out->allow_chat = p.value("allow_chat", out->allow_chat);
    out->show_csat = p.value("show_csat", out->show_csat);
    out->disclaimer_enabled = p.value("disclaimer_enabled", out->disclaimer_enabled);
    if (p.contains("disclaimer_text") && p["disclaimer_text"].is_string())
      out->disclaimer_text = p["disclaimer_text"].get<std::string>();
    if (p.contains("technician_name") && p["technician_name"].is_string() && !p["technician_name"].get<std::string>().empty())
      out->technician = p["technician_name"].get<std::string>();
    return true;
  } catch (...) {
    return false;
  }
}
}  // namespace

bool FetchSoporteRapidoPublicProfile(const std::string& host, int port,
                                     const std::string& slug,
                                     SoporteRapidoRuntimeConfig* out) {
  if (slug.empty() || !out) return false;
  auto cli = MakeClient(host, port);
  auto res = cli.Get(("/api/account/sr/public/" + slug).c_str());
  if (!res || res->status != 200) return false;
  return ApplyPublicSrJson(res->body, out);
}

bool FetchSoporteRapidoPublicProfileByCode(const std::string& host, int port,
                                           const std::string& code,
                                           SoporteRapidoRuntimeConfig* out) {
  if (code.size() < 4 || !out) return false;
  auto cli = MakeClient(host, port);
  auto res = cli.Get(("/api/account/sr/public-by-code/" + code).c_str());
  if (!res || res->status != 200) return false;
  return ApplyPublicSrJson(res->body, out);
}

bool CheckinSoporteRapido(const std::string& host, int port,
                          const std::string& token,
                          const std::string& device_id,
                          const std::string& device_name,
                          const std::string& password,
                          const std::string& platform,
                          const std::string& description,
                          std::string* technician_name_out,
                          std::string* folder_name_out) {
  std::string norm_tok;
  for (unsigned char ch : token) {
    if (std::isalnum(ch)) norm_tok.push_back(static_cast<char>(std::toupper(ch)));
  }
  if (norm_tok.size() < 4) return false;
  auto cli = MakeClient(host, port);
  nlohmann::json body = {
      {"token", norm_tok},
      {"device_id", NormalizeDigits9(device_id)},
      {"device_name", device_name},
      {"password", password},
      {"platform", platform},
      {"description", description},
  };
  auto res = cli.Post("/api/account/sr/checkin", body.dump(), "application/json");
  if (!res || res->status != 200) return false;
  try {
    const auto j = nlohmann::json::parse(res->body);
    if (technician_name_out) {
      *technician_name_out = j.value("technician_name", std::string{});
    }
    if (folder_name_out) {
      *folder_name_out = j.value("folder_name", std::string{});
    }
    return j.value("ok", false);
  } catch (...) {
    return false;
  }
}

std::string ReportSessionStart(const std::string& host, int port,
                               const std::string& token,
                               const std::string& device_id,
                               const std::string& device_name,
                               const std::string& folder_name,
                               bool view_only) {
  if (token.empty()) return "";
  const std::string dev9 = NormalizeDigits9(device_id);
  if (dev9.size() != 9) return "";
  auto cli = MakeClient(host, port);
  nlohmann::json body = {
      {"device_id", dev9},
      {"device_name", device_name},
      {"folder_name", folder_name},
      {"source", "desktop"},
      {"view_only", view_only},
  };
  auto res = cli.Post("/api/account/sessions/start", AuthHeaders(token),
                      body.dump(), "application/json; charset=utf-8");
  if (!res || res->status != 200) return "";
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (j.is_object() && j.contains("session") && j["session"].is_object()) {
    return j["session"].value("session_uid", std::string{});
  }
  return "";
}

bool ReportSessionEnd(const std::string& host, int port,
                      const std::string& token,
                      const std::string& session_uid,
                      int64_t duration_seconds,
                      const std::string& notes) {
  if (token.empty() || session_uid.empty()) return false;
  auto cli = MakeClient(host, port);
  nlohmann::json body = {
      {"session_uid", session_uid},
      {"duration_seconds", std::max<int64_t>(1, duration_seconds)},
      {"notes", notes},
  };
  auto res = cli.Post("/api/account/sessions/end", AuthHeaders(token),
                      body.dump(), "application/json; charset=utf-8");
  return res && res->status == 200;
}

std::vector<PendingRemoteCommand> SendTelemetryHeartbeat(
    const std::string& host, int port, const TelemetryPayload& p) {
  std::vector<PendingRemoteCommand> cmds;
  const std::string dev9 = NormalizeDigits9(p.device_id);
  if (dev9.size() != 9) return cmds;
  auto cli = MakeClient(host, port);
  nlohmann::json body = {
      {"device_id", dev9},
      {"hostname", p.hostname},
      {"os_name", p.os_name},
      {"os_version", p.os_version},
      {"app_version", p.app_version},
      {"cpu_percent", p.cpu_percent},
      {"ram_used_mb", p.ram_used_mb},
      {"ram_total_mb", p.ram_total_mb},
      {"disk_used_gb", p.disk_used_gb},
      {"disk_total_gb", p.disk_total_gb},
      {"uptime_seconds", p.uptime_seconds},
      {"logged_user", p.logged_user},
      {"ip_local", p.ip_local},
      {"mac_address", p.mac_address},
      {"subnet_broadcast", p.subnet_broadcast},
  };
  auto res = cli.Post("/api/account/telemetry", body.dump(),
                      "application/json; charset=utf-8");
  if (!res) {
    LOG_WARN("SendTelemetryHeartbeat network error to {}:{}: {}",
             host, port, static_cast<int>(res.error()));
    return cmds;
  }
  if (res->status != 200) {
    LOG_WARN("SendTelemetryHeartbeat HTTP {} from {}:{}: {}",
             res->status, host, port, res->body);
    return cmds;
  }
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (!j.is_object() || !j.contains("commands") || !j["commands"].is_array()) {
    return cmds;
  }
  for (const auto& cj : j["commands"]) {
    if (!cj.is_object()) continue;
    PendingRemoteCommand c;
    c.id = cj.value("id", int64_t{0});
    c.command_type = cj.value("command_type", std::string{});
    c.command_arg = cj.value("command_arg", std::string{});
    c.requested_by = cj.value("requested_by", std::string{});
    if (c.id > 0 && !c.command_type.empty()) cmds.push_back(std::move(c));
  }
  return cmds;
}

std::vector<PendingRemoteCommand> WaitForPendingCommands(
    const std::string& host, int port, const std::string& device_id, int timeout_sec) {
  std::vector<PendingRemoteCommand> out;
  const std::string dev9 = NormalizeDigits9(device_id);
  if (dev9.size() != 9) return out;
  auto cli = MakeClient(host, port);
  cli.set_connection_timeout(5);
  cli.set_read_timeout(timeout_sec + 10);
  cli.set_max_timeout(std::chrono::seconds(timeout_sec + 12));
  auto res = cli.Get("/api/account/telemetry/wait?device_id=" + dev9 +
                     "&timeout=" + std::to_string(timeout_sec));
  if (!res || res->status != 200) return out;
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (!j.is_object() || !j.contains("commands") || !j["commands"].is_array()) return out;
  for (const auto& cj : j["commands"]) {
    if (!cj.is_object()) continue;
    PendingRemoteCommand c;
    c.id = cj.value("id", int64_t{0});
    c.command_type = cj.value("command_type", std::string{});
    c.command_arg = cj.value("command_arg", std::string{});
    c.requested_by = cj.value("requested_by", std::string{});
    if (c.id > 0 && !c.command_type.empty()) out.push_back(std::move(c));
  }
  return out;
}

bool ReportCommandResult(const std::string& host, int port,
                         int64_t command_id, const std::string& device_id,
                         const std::string& status, const std::string& output,
                         int exit_code) {
  const std::string dev9 = NormalizeDigits9(device_id);
  if (command_id <= 0 || dev9.size() != 9) return false;
  auto cli = MakeClient(host, port);
  cli.set_write_timeout(30);
  cli.set_read_timeout(30);
  cli.set_max_timeout(std::chrono::seconds(45));
  try {
    nlohmann::json body = {
        {"command_id", command_id},
        {"device_id", dev9},
        {"status", status},
        {"output", output},
        {"exit_code", exit_code},
    };
    const std::string dumped =
        body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    auto res = cli.Post("/api/account/telemetry/result", dumped,
                        "application/json; charset=utf-8");
    return res && res->status == 200;
  } catch (...) {
    return false;
  }
}

std::vector<SavedScriptInfo> FetchSavedScripts(const std::string& host, int port,
                                               const std::string& token) {
  std::vector<SavedScriptInfo> out;
  auto cli = MakeClient(host, port);
  auto res = cli.Get("/api/account/scripts", AuthHeaders(token));
  if (!res || res->status != 200) return out;
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (!j.is_object() || !j.contains("scripts") || !j["scripts"].is_array()) return out;
  for (const auto& sj : j["scripts"]) {
    if (!sj.is_object()) continue;
    SavedScriptInfo s;
    s.id = sj.value("id", int64_t{0});
    s.name = sj.value("name", "");
    s.description = sj.value("description", "");
    s.category = sj.value("category", std::string("Personalizado"));
    s.os_target = sj.value("os_target", std::string("all"));
    s.command_type = sj.value("command_type", "powershell");
    s.command_text = sj.value("command_text", "");
    s.is_builtin = sj.value("is_builtin", false);
    s.enabled = sj.value("enabled", true);
    s.icon_kind = sj.value("icon_kind", 0);
    s.color_hex = sj.value("color_hex", std::string("#0ea5e9"));
    s.warn_confirm = sj.value("warn_confirm", false);
    s.sort_order = sj.value("sort_order", 100);
    s.preset_key = sj.value("preset_key", std::string(""));
    if (!s.name.empty()) out.push_back(std::move(s));
  }
  return out;
}

MutationResponse EnqueueRemoteCommand(const std::string& host, int port,
                                      const std::string& token,
                                      const std::string& device_id,
                                      const std::string& command_type,
                                      const std::string& command_arg) {
  MutationResponse out;
  const std::string dev9 = NormalizeDigits9(device_id);
  if (dev9.size() != 9) {
    out.error = {400, "invalid_device_id", ""};
    return out;
  }
  auto cli = MakeClient(host, port);
  cli.set_write_timeout(30);
  cli.set_read_timeout(30);
  cli.set_max_timeout(std::chrono::seconds(45));
  nlohmann::json body = {{"command_type", command_type}, {"command_arg", command_arg}};
  auto res = cli.Post("/api/account/devices/" + dev9 + "/command",
                      AuthHeaders(token), body.dump(),
                      "application/json; charset=utf-8");
  if (!res || (res->status != 200 && res->status != 201)) {
    out.error = ExtractError(res);
    return out;
  }
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (j.is_object()) {
    if (j.contains("command") && j["command"].is_object()) {
      out.created_id = j["command"].value("id", int64_t{0});
    } else {
      out.created_id = j.value("id", int64_t{0});
    }
  }
  out.ok = true;
  return out;
}

std::vector<RemoteCommandResultInfo> FetchDeviceCommands(
    const std::string& host, int port, const std::string& token,
    const std::string& device_id) {
  std::vector<RemoteCommandResultInfo> out;
  const std::string dev9 = NormalizeDigits9(device_id);
  if (dev9.size() != 9) return out;
  auto cli = MakeClient(host, port);
  cli.set_read_timeout(30);
  auto res = cli.Get("/api/account/devices/" + dev9 + "/diagnostics", AuthHeaders(token));
  if (!res || res->status != 200) return out;
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  if (!j.is_object() || !j.contains("commands") || !j["commands"].is_array()) return out;
  for (const auto& cj : j["commands"]) {
    if (!cj.is_object()) continue;
    RemoteCommandResultInfo r;
    r.id = cj.value("id", int64_t{0});
    r.command_type = cj.value("command_type", "");
    r.command_arg = cj.value("command_arg", "");
    r.status = cj.value("status", "");
    r.output = cj.value("output", "");
    r.exit_code = cj.value("exit_code", 0);
    r.created_at = cj.value("created_at", int64_t{0});
    out.push_back(std::move(r));
  }
  return out;
}

WolResult TriggerWakeOnLan(const std::string& host, int port,
                           const std::string& token,
                           const std::string& device_id) {
  WolResult out;
  const std::string dev9 = NormalizeDigits9(device_id);
  if (dev9.size() != 9) {
    out.error_code = "invalid_device_id";
    out.message = "ID de equipo inválido.";
    return out;
  }
  auto cli = MakeClient(host, port);
  auto res = cli.Post("/api/account/devices/" + dev9 + "/wol",
                      AuthHeaders(token), "{}", "application/json; charset=utf-8");
  if (!res || res->status != 200) {
    auto err = ExtractError(res);
    out.error_code = err.code;
    out.message = (err.code == "no_online_lan_bridge")
                      ? "No hay otro equipo en línea en la misma empresa para actuar como puente Wake-on-LAN."
                      : "No se pudo enviar Wake-on-LAN (" + err.code + ").";
    return out;
  }
  auto j = nlohmann::json::parse(res->body, nullptr, false);
  out.ok = true;
  out.message = "Paquete Wake-on-LAN enviado a " + j.value("mac_address", "") +
                " vía " + j.value("bridge_device_name", "puente LAN") + ".";
  return out;
}

bool ProbeTcpPort(const std::string& ip, int port, int timeout_ms) {
  if (ip.empty() || port <= 0 || port > 65535) return false;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) return false;

#ifdef _WIN32
  SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd == INVALID_SOCKET) return false;
  u_long nonblock = 1;
  ioctlsocket(fd, FIONBIO, &nonblock);
  int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  bool ok = (rc == 0);
  if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (::select(0, nullptr, &wfds, nullptr, &tv) > 0) {
      int err = 0;
      int len = sizeof(err);
      if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) == 0 && err == 0) {
        ok = true;
      }
    }
  }
  closesocket(fd);
  return ok;
#else
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  bool ok = (rc == 0);
  if (!ok && errno == EINPROGRESS) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (::select(fd + 1, nullptr, &wfds, nullptr, &tv) > 0) {
      int err = 0;
      socklen_t len = sizeof(err);
      if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) {
        ok = true;
      }
    }
  }
  ::close(fd);
  return ok;
#endif
}

}  // namespace crossdesk::account
