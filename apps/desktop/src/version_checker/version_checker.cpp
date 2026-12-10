/*
 * @Author: DI JUNKUN
 * @Date: 2025-11-11
 * Copyright (c) 2025 by DI JUNKUN, All Rights Reserved.
 */

#include "version_checker.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include "rd_log.h"
#include "linux_update_download.h"
#ifndef __OHOS__
#include "updater/update_core.h"
#include "updater/update_platform.h"
#endif

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crossdesk {

namespace {

void LogHttpError(const httplib::Result& result) {
  LOG_WARN("Failed to fetch version.json: error={}, message={}",
           static_cast<int>(result.error()), httplib::to_string(result.error()));
  // The 0.22 header used on Win32 has neither the version-number macro
  // nor the per-request OpenSSL diagnostics.
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(CPPHTTPLIB_VERSION_NUM)
  LOG_WARN("version.json SSL error={}, OpenSSL error={}", result.ssl_error(),
           result.ssl_openssl_error());
#endif
}

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
bool PathExists(const std::string& path) {
  if (path.empty()) {
    return false;
  }

  std::error_code ec;
  return std::filesystem::exists(path, ec);
}

std::string GetEnvPathIfExists(const char* key) {
  const char* value = std::getenv(key);
  if (!value) {
    return "";
  }

  const std::string path = value;
  return PathExists(path) ? path : "";
}

std::string FindFirstExistingPath(
    const std::vector<std::string>& candidates) {
  for (const auto& candidate : candidates) {
    if (PathExists(candidate)) {
      return candidate;
    }
  }
  return "";
}

void ConfigureLinuxCaCerts(httplib::Client* cli) {
  const std::string ca_file = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_FILE");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
    });
  }();

  const std::string ca_dir = [&]() {
    const std::string env_path = GetEnvPathIfExists("SSL_CERT_DIR");
    if (!env_path.empty()) {
      return env_path;
    }

    return FindFirstExistingPath({
        "/etc/ssl/certs",
        "/etc/pki/tls/certs",
        "/etc/openssl/certs",
    });
  }();

  if (ca_file.empty() && ca_dir.empty()) {
    LOG_WARN("No Linux CA bundle found for version.json request; relying on OpenSSL defaults");
    return;
  }

  cli->set_ca_cert_path(ca_file, ca_dir);
  LOG_DEBUG("Configured version.json TLS CA bundle: file={}, dir={}",
            ca_file.empty() ? "<none>" : ca_file,
            ca_dir.empty() ? "<none>" : ca_dir);
}
#endif

}  // namespace

UpdateCheckResult CheckUpdate() {
#ifndef __OHOS__
  const auto platform = updater::PlatformKey(updater::ExecutablePath(),
#if CROSSDESK_PORTABLE
                                             true
#else
                                             false
#endif
  );
#endif

  // 1. Primary: Torobyte server's own /version.json (cached, zero GitHub rate limits,
  //    supports per-platform desktop-vX.Y.Z tags seamlessly).
  {
    httplib::Client tb_cli("https://remoto.torobyte.com");
    tb_cli.set_connection_timeout(5);
    tb_cli.set_read_timeout(8);
    tb_cli.set_write_timeout(5);
    tb_cli.set_max_timeout(std::chrono::seconds(12));
    tb_cli.set_follow_location(true);
#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
    ConfigureLinuxCaCerts(&tb_cli);
#endif
    httplib::Headers tb_headers = {{"User-Agent", "Torobyte-Remote-Updater"}};
    if (auto res = tb_cli.Get("/version.json", tb_headers); res && res->status == 200) {
      try {
        const auto doc = nlohmann::json::parse(res->body);
        std::string ver = doc.value("latest_version", doc.value("version", std::string{}));
        if (IsValidAppVersion(ver)) {
          VersionInfo info{};
          info.version = ver;
          const std::string pub = doc.value("releaseDate", std::string{});
          info.release_date = pub.size() >= 10 ? pub.substr(0, 10) : pub;
          info.download_url = "https://remoto.torobyte.com/";
          info.release_name = "v" + ver;
          const std::string notes = doc.value("releaseNotes", std::string{});
          if (!notes.empty()) info.release_notes = notes;
#ifndef __OHOS__
          if (doc.contains("desktop_assets") && doc["desktop_assets"].is_object() &&
              doc["desktop_assets"].contains(platform) && doc["desktop_assets"][platform].is_object()) {
            const auto& asset = doc["desktop_assets"][platform];
            const std::string url = asset.value("url", std::string{});
            const std::string fname = asset.value("filename", std::string{});
            const std::uint64_t size = asset.value("size", std::uint64_t{0});
            const std::string sha256 = asset.value("sha256", std::string{});
            const std::string aver = asset.value("version", ver);
            if (IsValidAppVersion(aver)) info.version = aver;
            if (!url.empty()) {
              info.download_url = url;
#if !CROSSDESK_PORTABLE
              if (size > 0 && !fname.empty()) {
                info.update_envelope = nlohmann::json{
                    {"schema", 2},
                    {"source", "torobyte-manifest"},
                    {"platform", platform},
                    {"version", info.version},
                    {"filename", fname},
                    {"url", url},
                    {"size", size},
                    {"sha256", sha256},
                }.dump();
              }
#endif
            }
          }
#endif
          LOG_INFO("Fetched Torobyte version.json: version={}, url={}",
                   info.version, info.download_url);
          return std::move(info);
        }
      } catch (const std::exception& e) {
        LOG_WARN("Failed to parse Torobyte version.json: {}", e.what());
      }
    }
  }

  // 2. Fallback: GitHub Releases list (supports both vX.Y.Z and desktop-vX.Y.Z)
  httplib::Client cli(std::string("https://") + kUpdateServerHost);

  cli.set_connection_timeout(5);
  cli.set_read_timeout(8);
  cli.set_write_timeout(5);
  cli.set_max_timeout(std::chrono::seconds(15));
  cli.set_follow_location(true);

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && defined(__linux__)
  ConfigureLinuxCaCerts(&cli);
#endif

  httplib::Headers headers = {
      {"User-Agent", "Torobyte-Remote-Updater"},
      {"Accept", "application/vnd.github+json"},
  };
  auto res = cli.Get("/repos/torobyte/torobyte-remote/releases?per_page=10", headers);
  if (res) {
    if (res->status == 200) {
      try {
        const auto releases_arr = nlohmann::json::parse(res->body);
        auto extract_ver = [](std::string t) -> std::string {
          for (const char* pref : {"desktop-v", "android-v", "ios-v", "v", "V"}) {
            const size_t n = std::strlen(pref);
            if (t.rfind(pref, 0) == 0) { t.erase(0, n); break; }
          }
          return t;
        };
        nlohmann::json release;
        if (releases_arr.is_array()) {
          int best_a = -1, best_b = -1, best_c = -1;
          for (const auto& r : releases_arr) {
            if (!r.is_object() || r.value("draft", false) || r.value("prerelease", false)) continue;
            const std::string t = r.value("tag_name", std::string{});
            if (t.rfind("android-", 0) == 0 || t.rfind("ios-", 0) == 0) continue;
            const std::string v = extract_ver(t);
            if (!IsValidAppVersion(v)) continue;
            int a = 0, b = 0, c = 0;
            std::sscanf(v.c_str(), "%d.%d.%d", &a, &b, &c);
            if (a > best_a || (a == best_a && b > best_b) || (a == best_a && b == best_b && c > best_c)) {
              best_a = a; best_b = b; best_c = c;
              release = r;
            }
          }
        }
        std::string tag = release.is_object() ? extract_ver(release.value("tag_name", std::string{})) : std::string{};
        if (IsValidAppVersion(tag)) {
          VersionInfo info{};
          info.version = tag;
          const std::string published = release.value("published_at", std::string{});
          info.release_date = published.size() >= 10 ? published.substr(0, 10) : published;
          info.download_url = "https://remoto.torobyte.com/";
          info.release_name = release.value("name", std::string{});
          const std::string body = release.value("body", std::string{});
          if (!body.empty()) {
            info.release_notes = body;
          }

#ifndef __OHOS__
          auto matches_platform = [&](const std::string& name) -> bool {
            const auto starts = [&](const char* p) { return name.rfind(p, 0) == 0; };
            const auto ends = [&](const char* s) {
              const size_t n = std::strlen(s);
              return name.size() >= n && name.compare(name.size() - n, n, s) == 0;
            };
            if (platform == "windows-x64")
              return starts("torobyte-remote-win-x64-v") && ends(".exe");
            if (platform == "windows-x86")
              return starts("torobyte-remote-win-x86-v") && ends(".exe");
            if (platform == "windows-x64-host")
              return starts("torobyte-remote-host-win-x64-v") && ends(".exe");
            if (platform == "windows-x86-host")
              return starts("torobyte-remote-host-win-x86-v") && ends(".exe");
            if (platform == "windows-x64-portable")
              return starts("torobyte-remote-win-x64-portable-v") && ends(".zip");
            if (platform == "windows-x86-portable")
              return starts("torobyte-remote-win-x86-portable-v") && ends(".zip");
            if (platform == "macos-arm64")
              return starts("torobyte-remote-macos-arm64-v") && ends(".pkg");
            if (platform == "macos-x64")
              return starts("torobyte-remote-macos-x64-v") && ends(".pkg");
            if (platform == "macos-arm64-host")
              return starts("torobyte-remote-host-macos-arm64-v") && ends(".pkg");
            if (platform == "macos-x64-host")
              return starts("torobyte-remote-host-macos-x64-v") && ends(".pkg");
            return false;
          };

          if (release.contains("assets") && release["assets"].is_array()) {
            for (const auto& asset : release["assets"]) {
              if (!asset.is_object()) continue;
              const std::string name = asset.value("name", std::string{});
              const std::string url = asset.value("browser_download_url", std::string{});
              const std::uint64_t size = asset.value("size", std::uint64_t{0});
              if (!matches_platform(name) || url.empty() || size == 0) continue;
              info.download_url = url;
              std::string sha256;
              if (asset.contains("digest") && asset["digest"].is_string()) {
                const std::string digest = asset["digest"].get<std::string>();
                if (digest.rfind("sha256:", 0) == 0 && digest.size() == 71) {
                  sha256 = digest.substr(7);
                }
              }
#if !CROSSDESK_PORTABLE
              info.update_envelope = nlohmann::json{
                  {"schema", 2},
                  {"source", "github-torobyte"},
                  {"platform", platform},
                  {"version", info.version},
                  {"filename", name},
                  {"url", url},
                  {"size", size},
                  {"sha256", sha256},
              }.dump();
#endif
              break;
            }
          }
#endif
          LOG_INFO("Fetched GitHub latest release: version={}, date={}, url={}",
                   info.version, info.release_date, info.download_url);
          return std::move(info);
        }
        LOG_WARN("GitHub release tag is not a valid app version: {}", tag);
      } catch (const std::exception& e) {
        LOG_WARN("Failed to parse GitHub release JSON: {}", e.what());
      }
    } else {
      LOG_WARN("Failed to fetch GitHub latest release: HTTP status={}", res->status);
    }
  } else {
    LogHttpError(res);
    if (res.error() == httplib::Error::SSLServerVerification ||
        res.error() == httplib::Error::SSLServerHostnameVerification) {
      return UpdateCheckError::CertificateVerification;
    }
  }
  return UpdateCheckError::Failed;
}

}  // namespace crossdesk
