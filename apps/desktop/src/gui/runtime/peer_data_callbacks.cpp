#include <SDL3/SDL_timer.h>

#include "runtime/peer_event_handler.h"

#include <app_version.h>
#include <remote_action.h>
#include <stream_names.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "device_controller.h"
#include "file_transfer.h"
#include "localization.h"
#include "filesystem_utf8.h"
#include "platform.h"
#include "rd_log.h"
#include "runtime/gui_runtime.h"
#include "screen_capturer.h"
#include "web_clipboard_protocol.h"
#ifdef __OHOS__
#include "platform/harmony/input/system_shortcuts.h"
#endif

#if _WIN32
#include "desktop_transition_policy.h"
#include "interactive_desktop.h"
#include "service_host.h"
#include "session_helper_shared.h"
#include "unattended_config.h"
#endif

namespace crossdesk {

namespace {
#if _WIN32
constexpr uint32_t kSecureDesktopInputLogIntervalMs = 2000;

bool BuildAbsoluteMousePosition(const std::vector<DisplayInfo> &displays,
                                int display_index, float normalized_x,
                                float normalized_y, int *absolute_x_out,
                                int *absolute_y_out) {
  if (absolute_x_out == nullptr || absolute_y_out == nullptr ||
      display_index < 0 || display_index >= static_cast<int>(displays.size())) {
    return false;
  }

  const DisplayInfo &display = displays[display_index];
  if (display.width <= 0 || display.height <= 0) {
    return false;
  }

  const float clamped_x = std::clamp(normalized_x, 0.0f, 1.0f);
  const float clamped_y = std::clamp(normalized_y, 0.0f, 1.0f);
  *absolute_x_out = static_cast<int>(clamped_x * display.width) + display.left;
  *absolute_y_out = static_cast<int>(clamped_y * display.height) + display.top;
  return true;
}

void LogSecureDesktopInputBlocked(uint32_t *last_tick, const char *side,
                                  const char *stage) {
  if (last_tick == nullptr) {
    return;
  }

  const uint32_t now = static_cast<uint32_t>(SDL_GetTicks());
  if (*last_tick != 0 && now - *last_tick < kSecureDesktopInputLogIntervalMs) {
    return;
  }

  *last_tick = now;
  LOG_WARN("{} secure-desktop input blocked, stage={}, normal SendInput path "
           "cannot drive the Windows password UI",
           side != nullptr ? side : "unknown", stage != nullptr ? stage : "");
}

#endif

} // namespace

bool PeerEventHandler::QueueEarlyData(const char* data, size_t size,
                                      const char* label, size_t label_size) {
  if (!direct_bound_) return false;
  auto session = direct_.lock();
  if (!session || session->closing) return true;
  std::lock_guard lock(early_data_mutex_);
  if (session->authorized) return false;
  // Keep bounded reliable metadata until the manager commits Connected. Mouse,
  // keyboard, clipboard and files never enter this pre-authorization queue.
  if (std::string_view(label, label_size) != owner_.control_data_label_)
    return true;
  if (size > 8192 || early_data_.size() >= 16 ||
      early_data_bytes_ + size > 65536) {
    session->failed = true;
    return true;
  }
  early_data_bytes_ += size;
  early_data_.emplace_back(data, size);
  return true;
}
void PeerEventHandler::FlushEarlyData() {
  std::vector<std::string> queued;
  {
    std::lock_guard lock(early_data_mutex_);
    queued.swap(early_data_);
    early_data_bytes_ = 0;
  }
  const auto session = direct_.lock();
  if (!session || !session->authorized || session->closing) return;
  const auto& label = owner_.control_data_label_;
  for (const auto& data : queued)
    OnReceiveDataBuffer(data.data(), data.size(), session->remote_id.data(),
                        session->remote_id.size(), label.data(), label.size(),
                        this);
}

void PeerEventHandler::OnReceiveDataBuffer(
    const char *data, size_t size, const char *user_id, size_t user_id_size,
    const char *src_id, size_t src_id_size, void *user_data) {
  auto *handler = static_cast<PeerEventHandler *>(user_data);
  if (!handler) return;
  auto callback = handler->EnterCallback();
  if (!callback || handler->QueueEarlyData(data, size, src_id, src_id_size) ||
      !handler->DataAllowed())
    return;
  GuiRuntime* runtime = &handler->owner_;

  std::string source_id = std::string(src_id, src_id_size);
  const auto remote_id = handler->ConnectionKey(user_id, user_id_size);
  if (source_id == runtime->control_data_label_ &&
      runtime->HandleDeviceTrustMessage(remote_id, handler, data, size)) return;
  const auto viewer = runtime->FindRemoteSession(remote_id);
  if (viewer && viewer->peer_events_.get() != handler) return;
  if (!viewer) {
    const bool trusted = runtime->TrustedControllerAllowed(remote_id);
#ifdef _WIN32
    if (runtime->unattended_host_ &&
        runtime->ForwardUserSessionData(remote_id, source_id, data, size, trusted)) return;
#endif
    if (!trusted) return;
  }
  // The service-owned host runs as SYSTEM. Do not expose filesystem or
  // clipboard operations in that security context. Allow file_feedback_label_
  // only when no user-session GUI is attached so outgoing Remote Print jobs
  // can receive transfer ACKs.
#ifdef _WIN32
  const bool block_feedback =
      source_id == runtime->file_feedback_label_ && runtime->local_gui_ready_.load();
#else
  const bool block_feedback = source_id == runtime->file_feedback_label_;
#endif
  if (runtime->unattended_host_ &&
      (source_id == runtime->file_label_ ||
       block_feedback ||
       source_id == runtime->clipboard_label_ ||
       source_id == kClipboardFilesStream ||
       source_id == web_clipboard::kStream))
    return;
  // MiniRTC reports the browser's reliable control channel as data-stream.
  if ((source_id == runtime->control_data_label_ || source_id == kWebControlStream) &&
      runtime->transfers_.HandleBrowser(data, size, handler, remote_id)) return;
  if (source_id == web_clipboard::kStream) {
    runtime->clipboard_.ReceiveWeb(
        data, size, remote_id, handler);
    return;
  }
  if (source_id == kClipboardFilesStream) {
    runtime->clipboard_.ReceiveFiles(data, size, remote_id, handler);
    return;
  }
  if (source_id == runtime->file_label_) {
    runtime->transfers_.Receive(data, size, handler, remote_id);
    return;
  } else if (source_id == runtime->clipboard_label_) {
    runtime->clipboard_.ReceiveNativeText(data, size, remote_id, *handler, viewer);
    return;
  } else if (source_id == runtime->file_feedback_label_) {
    runtime->transfers_.HandleAck(data, size, handler, remote_id);
    return;
  }

  const std::string wire_id = handler->WireId(remote_id);
  MiniRtcPeerPtr* bound_peer =
      handler->IsDirect() ? handler->DirectPeer() : runtime->peer_;
  std::string json_str(data, size);
  if (viewer && source_id == viewer->control_data_label_ &&
      json_str.find("\"automation_result\"") != std::string::npos) {
    const auto reply = nlohmann::json::parse(json_str, nullptr, false);
    if (reply.is_object() && reply.value("type", nlohmann::json{}) == "automation_result") {
      const auto id = reply.find("id");
      if (reply.value("version", nlohmann::json{}) == 1 && id != reply.end() &&
          id->is_number_unsigned() && id->get<uint64_t>() <= INT64_MAX) {
        const auto result = reply.find("result");
        const bool applied = reply.value("ok", nlohmann::json{}) == true && result != reply.end() &&
            result->is_object() && result->value("state", nlohmann::json{}) == "applied";
        viewer->legacy_display_input_.Acknowledge(id->get<int64_t>(), applied);
      }
      return;
    }
  }
  if (json_str.find("\"torobyte_") != std::string::npos) {
    const auto msg = nlohmann::json::parse(json_str, nullptr, false);
    if (msg.is_object() && msg.contains("type") && msg["type"].is_string()) {
      const std::string msg_type = msg["type"].get<std::string>();
      if (msg_type == "torobyte_chat") {
        const std::string text = msg.value("text", std::string{});
        const std::string sender = msg.value("sender", std::string{});
        const std::string ts = msg.value("ts", std::string{});
        if (!text.empty()) {
          if (auto props = runtime->FindRemoteSession(remote_id);
              props && source_id == props->control_data_label_) {
            runtime->HandleIncomingChat(remote_id, true, sender, text, ts);
          } else if (source_id == runtime->control_data_label_ &&
                     runtime->IsAuthorizedController(remote_id)) {
            runtime->HandleIncomingChat(remote_id, false, sender, text, ts);
          }
        }
        return;
      }
      if (msg_type == "torobyte_wallpaper") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id)) {
          int mode = msg.contains("mode")
                         ? msg.value("mode", 0)
                         : (msg.value("hidden", false) ? 1 : 0);
          runtime->SetHostWallpaperMode(remote_id, mode);
        }
        return;
      }
      if (msg_type == "torobyte_wallpaper_image_chunk") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id)) {
          static std::mutex s_wp_mu;
          static std::string s_wp_name;
          static std::vector<std::string> s_wp_chunks;
          static int s_wp_total = 0;
          static int s_wp_recv = 0;
          const std::string fname = msg.value("name", std::string{"support_wallpaper.jpg"});
          const int idx = msg.value("idx", -1);
          const int total = msg.value("total", 0);
          const std::string data_part = msg.value("data", std::string{});
          if (idx >= 0 && total > 0 && total <= 256 && idx < total) {
            std::string full_b64;
            {
              std::lock_guard lk(s_wp_mu);
              if (idx == 0 || s_wp_name != fname || s_wp_total != total) {
                s_wp_name = fname;
                s_wp_total = total;
                s_wp_recv = 0;
                s_wp_chunks.assign(static_cast<size_t>(total), std::string{});
              }
              if (s_wp_chunks[static_cast<size_t>(idx)].empty() && !data_part.empty()) {
                s_wp_chunks[static_cast<size_t>(idx)] = data_part;
                ++s_wp_recv;
              }
              if (s_wp_recv == s_wp_total) {
                size_t total_len = 0;
                for (const auto& c : s_wp_chunks) total_len += c.size();
                full_b64.reserve(total_len);
                for (const auto& c : s_wp_chunks) full_b64 += c;
                s_wp_chunks.clear();
                s_wp_total = 0;
                s_wp_recv = 0;
              }
            }
            if (!full_b64.empty()) {
              static const int kDec[256] = {
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                  -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                  -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1};
              std::string raw;
              raw.reserve((full_b64.size() * 3) / 4);
              int val = 0, valb = -8;
              for (unsigned char c : full_b64) {
                if (c >= 128 || kDec[c] == -1) continue;
                val = (val << 6) + kDec[c];
                valb += 6;
                if (valb >= 0) {
                  raw.push_back(static_cast<char>((val >> valb) & 0xFF));
                  valb -= 8;
                }
              }
              if (raw.size() > 64) {
                std::error_code ec;
                const auto dir = std::filesystem::path(runtime->cache_path_);
                std::filesystem::create_directories(dir, ec);
                // Use a content-hashed filename so macOS NSWorkspace never ignores
                // an updated custom wallpaper at the same path.
                const size_t h = std::hash<std::string>{}(raw);
                for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                  const std::string en = entry.path().filename().string();
                  if (en.rfind("remote_support_wallpaper_", 0) == 0) {
                    std::filesystem::remove(entry.path(), ec);
                  }
                }
                const auto dst = dir / ("remote_support_wallpaper_" + std::to_string(h) + ".jpg");
                std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                if (out) {
                  out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
                  out.close();
                  runtime->SetRemoteSupportWallpaperPath(dst.string());
                  runtime->SetHostWallpaperMode(remote_id, 2);
                }
              }
            }
          }
        }
        return;
      }
      if (msg_type == "torobyte_block_input") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id)) {
          runtime->SetHostInputBlocked(remote_id, msg.value("blocked", false));
        }
        return;
      }
      if (msg_type == "torobyte_privacy_image_chunk") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id) &&
            runtime->config_center_) {
          static std::mutex s_chunk_mu;
          static std::string s_chunk_name;
          static std::vector<std::string> s_chunks;
          static int s_chunk_total = 0;
          static int s_chunk_received = 0;
          const std::string fname = msg.value("name", std::string{"privacy_bg.png"});
          const int idx = msg.value("idx", -1);
          const int total = msg.value("total", 0);
          const std::string data_part = msg.value("data", std::string{});
          if (idx >= 0 && total > 0 && total <= 256 && idx < total) {
            std::string full_b64;
            {
              std::lock_guard lk(s_chunk_mu);
              if (idx == 0 || s_chunk_name != fname || s_chunk_total != total) {
                s_chunk_name = fname;
                s_chunk_total = total;
                s_chunk_received = 0;
                s_chunks.assign(static_cast<size_t>(total), std::string{});
              }
              if (s_chunks[static_cast<size_t>(idx)].empty() && !data_part.empty()) {
                s_chunks[static_cast<size_t>(idx)] = data_part;
                ++s_chunk_received;
              }
              if (s_chunk_received == s_chunk_total) {
                size_t total_len = 0;
                for (const auto& c : s_chunks) total_len += c.size();
                full_b64.reserve(total_len);
                for (const auto& c : s_chunks) full_b64 += c;
                s_chunks.clear();
                s_chunk_total = 0;
                s_chunk_received = 0;
              }
            }
            if (!full_b64.empty()) {
              static const int kDec[256] = {
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                  -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                  -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1};
              std::string raw;
              raw.reserve((full_b64.size() * 3) / 4);
              int val = 0, valb = -8;
              for (unsigned char c : full_b64) {
                if (c >= 128 || kDec[c] == -1) continue;
                val = (val << 6) + kDec[c];
                valb += 6;
                if (valb >= 0) {
                  raw.push_back(static_cast<char>((val >> valb) & 0xFF));
                  valb -= 8;
                }
              }
              if (!raw.empty()) {
                try {
                  std::string safe_name;
                  for (char c : fname) {
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')
                      safe_name.push_back(c);
                  }
                  if (safe_name.empty()) safe_name = "privacy_bg.png";
#ifdef _WIN32
                  std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
#else
                  std::filesystem::path dir = runtime->cache_path_.empty()
                      ? std::filesystem::temp_directory_path()
                      : std::filesystem::path(runtime->cache_path_);
#endif
                  std::error_code ec;
                  std::filesystem::create_directories(dir, ec);
                  auto dst = dir / ("remote_privacy_" + safe_name);
                  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                  if (out) {
                    out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
                    out.close();
                    runtime->config_center_->SetPrivacyCustomImage(dst.string());
                    runtime->SyncPrivacyScreenSettings();
                  }
                } catch (...) {}
              }
            }
          }
        }
        return;
      }
      if (msg_type == "torobyte_privacy_config") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id) &&
            runtime->config_center_) {
          if (msg.contains("show_text"))
            runtime->config_center_->SetPrivacyShowText(msg.value("show_text", true));
          if (msg.contains("show_image"))
            runtime->config_center_->SetPrivacyShowImage(msg.value("show_image", true));
          if (msg.contains("show_timer"))
            runtime->config_center_->SetPrivacyShowTimer(msg.value("show_timer", true));
          if (msg.contains("theme"))
            runtime->config_center_->SetPrivacyTheme(msg.value("theme", 0));
          if (msg.contains("show_technician"))
            runtime->config_center_->SetPrivacyShowTechnician(msg.value("show_technician", true));
          if (msg.contains("technician_name"))
            runtime->config_center_->SetPrivacyTechnicianName(msg.value("technician_name", std::string{}));
          if (msg.contains("image_opacity"))
            runtime->config_center_->SetPrivacyImageOpacity(msg.value("image_opacity", 100));
          if (msg.contains("allow_local_unlock"))
            runtime->config_center_->SetPrivacyLocalUnlock(msg.value("allow_local_unlock", true));
          if (msg.contains("custom_text"))
            runtime->config_center_->SetPrivacyCustomText(msg.value("custom_text", std::string{}));
          if (msg.value("image_clear", false)) {
            runtime->config_center_->SetPrivacyCustomImage("");
          }
          if (msg.contains("image_b64") && msg["image_b64"].is_string()) {
            const std::string b64 = msg["image_b64"].get<std::string>();
            const std::string fname = msg.value("image_name", std::string{"privacy_bg.png"});
            if (b64.empty()) {
              runtime->config_center_->SetPrivacyCustomImage("");
            } else {
              static const int kDec[256] = {
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                  -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
                  -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
                  -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1};
              std::string raw;
              raw.reserve((b64.size() * 3) / 4);
              int val = 0, valb = -8;
              for (unsigned char c : b64) {
                if (c >= 128 || kDec[c] == -1) continue;
                val = (val << 6) + kDec[c];
                valb += 6;
                if (valb >= 0) {
                  raw.push_back(static_cast<char>((val >> valb) & 0xFF));
                  valb -= 8;
                }
              }
              if (!raw.empty()) {
                try {
                  std::string safe_name;
                  for (char c : fname) {
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')
                      safe_name.push_back(c);
                  }
                  if (safe_name.empty()) safe_name = "privacy_bg.png";
#ifdef _WIN32
                  std::filesystem::path dir("C:\\ProgramData\\TorobyteRemote");
#else
                  std::filesystem::path dir = runtime->cache_path_.empty()
                      ? std::filesystem::temp_directory_path()
                      : std::filesystem::path(runtime->cache_path_);
#endif
                  std::error_code ec;
                  std::filesystem::create_directories(dir, ec);
                  auto dst = dir / ("remote_privacy_" + safe_name);
                  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
                  if (out) {
                    out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
                    out.close();
                    runtime->config_center_->SetPrivacyCustomImage(dst.string());
                  }
                } catch (...) {}
              }
            }
          }
#if defined(_WIN32) || defined(__APPLE__)
          if (msg.contains("black_screen") || msg.contains("display_off")) {
            const bool disp_off = msg.value("display_off", false);
            const bool black = msg.value("black_screen", false);
            runtime->config_center_->SetPrivacyScreenMode(
                disp_off ? PrivacyScreenMode::display_off
                         : (black ? PrivacyScreenMode::black : PrivacyScreenMode::cover));
          }
#endif
          runtime->SyncPrivacyScreenSettings();
        }
        return;
      }
      if (msg_type == "torobyte_query_printer" ||
          msg_type == "torobyte_install_printer") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id)) {
          runtime->HandleRemotePrinterCommand(remote_id, msg_type);
        }
        return;
      }
      if (msg_type == "torobyte_printer_status") {
        if (auto props = runtime->FindRemoteSession(remote_id);
            props && source_id == props->control_data_label_) {
          runtime->HandleRemotePrinterStatus(
              remote_id, msg.value("installed", false),
              msg.value("message", std::string{}));
        }
        return;
      }
      if (msg_type == "torobyte_sys_action") {
        if (source_id == runtime->control_data_label_ &&
            runtime->IsAuthorizedController(remote_id)) {
          runtime->HandleIncomingSystemAction(remote_id, msg.value("action", std::string{}));
        }
        return;
      }
      if (msg_type == "torobyte_call_ctrl") {
        if (viewer && (source_id == viewer->control_data_label_ ||
                       source_id == kWebControlStream)) {
          runtime->HandleIncomingCallControl(remote_id, true, msg);
        } else if ((source_id == runtime->control_data_label_ ||
                    source_id == kWebControlStream) &&
                   runtime->IsAuthorizedController(remote_id)) {
          runtime->HandleIncomingCallControl(remote_id, false, msg);
        }
        return;
      }
      if (msg_type == "torobyte_call_audio") {
        const std::string data = msg.value("d", std::string{});
        if (viewer && (source_id == viewer->control_data_label_ ||
                       source_id == kWebControlStream)) {
          runtime->HandleIncomingCallAudio(remote_id, true, data);
        } else if ((source_id == runtime->control_data_label_ ||
                    source_id == kWebControlStream) &&
                   runtime->IsAuthorizedController(remote_id)) {
          runtime->HandleIncomingCallAudio(remote_id, false, data);
        }
        return;
      }
      if (msg_type == "torobyte_call_video") {
        const int w = msg.value("w", 0);
        const int h = msg.value("h", 0);
        const std::string data = msg.value("d", std::string{});
        if (viewer && (source_id == viewer->control_data_label_ ||
                       source_id == kWebControlStream)) {
          runtime->HandleIncomingCallVideo(remote_id, true, w, h, data);
        } else if ((source_id == runtime->control_data_label_ ||
                    source_id == kWebControlStream) &&
                   runtime->IsAuthorizedController(remote_id)) {
          runtime->HandleIncomingCallVideo(remote_id, false, w, h, data);
        }
        return;
      }
    }
  }
  if (json_str.find("\"automation\"") != std::string::npos) {
    const auto request = nlohmann::json::parse(json_str, nullptr, false);
    if (request.is_object() && request.value("type", nlohmann::json{}) == "automation") {
      if (source_id == runtime->control_data_label_ && runtime->IsAuthorizedController(remote_id))
        runtime->HandleAutomation(remote_id, request);
      return;
    }
  }
  const auto preview_json =
      json_str.find("\"deskhub_preview") != std::string::npos
          ? nlohmann::json::parse(json_str, nullptr, false)
          : nlohmann::json{};
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) == "deskhub_preview") {
    if (source_id != runtime->control_data_label_ ||
        !runtime->IsAuthorizedController(remote_id))
      return;
    const auto subscription = PreviewSubscription::Parse(preview_json);
    if (!subscription) return;
    if (runtime->managed_host_frontend_ && !handler->IsDirect()) {
      runtime->preview_subscriptions_.Set(remote_id, *subscription);
      if (subscription->audio) runtime->devices_.StartSpeakerCapturer();
      return;  // The persistent host has already applied/acknowledged this.
    }
    const auto previous = runtime->preview_subscriptions_.Get(remote_id);
    bool accepted = subscription->frame_rate <= 60 || ScreenCapturer::kSupportsHighFrameRate;
    // Apply encoder quality to this controller only; other controllers retain
    // their own demand. MiniRTC owns per-peer video/audio pause state.
    if (accepted && (!previous || subscription->IsNewerThan(*previous))) {
      if (subscription->fps > 0)
        accepted = MiniRtcUpdateVideoSettings(
                       bound_peer, wire_id.data(), wire_id.size(),
                       static_cast<MiniRtcVideoQuality>(subscription->quality),
                       subscription->frame_rate,
                       static_cast<MiniRtcVideoDegradationPreference>(
                           subscription->EncoderPreference())) == 0;
      if (accepted && (!previous || previous->max_bitrate_bps.value_or(0) !=
                                       subscription->max_bitrate_bps.value_or(0)))
        accepted = MiniRtcUpdateVideoBitrateLimit(
                       bound_peer, wire_id.data(), wire_id.size(),
                       subscription->max_bitrate_bps.value_or(0)) == 0;
      // Rebalancing bandwidth alone must not force every device to send a
      // keyframe. The pause API requests its own keyframes on resume.
      if (accepted && (!previous || previous->width != subscription->width ||
                       previous->height != subscription->height))
        accepted = MiniRtcUpdateVideoResolution(bound_peer, wire_id.data(),
                                         wire_id.size(), subscription->width,
                                         subscription->height) == 0;
      if (accepted)
        accepted =
            MiniRtcSetVideoSendPaused(bound_peer, wire_id.data(), wire_id.size(),
                               subscription->fps == 0) == 0;
      if (accepted)
        accepted =
            MiniRtcSetAudioSendPaused(bound_peer, wire_id.data(), wire_id.size(),
                               !subscription->audio) == 0;
      if (accepted && subscription->audio)
        runtime->devices_.StartSpeakerCapturer();
    }
    if (accepted) runtime->preview_subscriptions_.Set(remote_id, *subscription);
    const auto reply = nlohmann::json{
        {"type", "deskhub_preview_status"},
        {"version", subscription->version},
        {"request_id", subscription->request_id},
        {"accepted",
         accepted}}.dump();
    PeerSendReliableDataFrameToPeer(bound_peer, reply.data(), reply.size(),
                                runtime->control_data_label_.c_str(),
                                wire_id.data(), wire_id.size());
    return;
  }
  if (preview_json.is_object() &&
      preview_json.value("type", nlohmann::json{}) ==
          "deskhub_preview_status") {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_) {
      try {
        if ((preview_json.at("version") == 1 ||
             preview_json.at("version") == 2) &&
            preview_json.at("request_id").is_number_unsigned() &&
            preview_json.at("request_id").get<uint64_t>() > 0 &&
            preview_json.at("request_id").get<uint64_t>() <= UINT32_MAX &&
            preview_json.at("accepted").is_boolean()) {
          std::lock_guard lock(props->video_settings_mutex_);
          if (props->preview_subscription_supported_)
            props->confirmed_frame_rate_.PreviewReply(
                preview_json.at("request_id").get<uint32_t>(),
                preview_json.at("accepted").get<bool>());
        }
      } catch (...) {
      }
    }
    return;
  }
  RemoteAction remote_action{};
  if (!remote_action.from_json(json_str)) {
    if (remote_action.type == ControlType::cursor_image)
      LOG_WARN("Invalid cursor image packet");
    else
      LOG_ERROR("Failed to parse RemoteAction JSON payload");
    return;
  }

  if (remote_action.type == ControlType::display_windows) {
    if (viewer || source_id != runtime->control_data_label_ ||
        !runtime->IsAuthorizedController(remote_id) ||
        !runtime->devices_.SupportsDisplayWindows()) return;
    std::unique_lock lock(runtime->connection_status_mutex_);
    if (!runtime->controller_connection_epochs_.contains(remote_id)) return;
    if (remote_action.window_displays.empty())
      runtime->controller_display_windows_.erase(remote_id);
    else
      runtime->controller_display_windows_[remote_id] = std::move(remote_action.window_displays);
    return;
  }
  if (remote_action.type == ControlType::microphone_request) {
    if (!viewer && source_id == runtime->control_data_label_)
      runtime->HandleMicrophoneRequest(remote_id, handler, remote_action.microphone);
    return;
  }
  if (remote_action.type == ControlType::microphone_status) {
    if (viewer && source_id == viewer->control_data_label_) {
      std::lock_guard lock(viewer->microphone_reply_mutex_);
      if (viewer->microphone_request_id_ == remote_action.microphone.request_id)
        viewer->microphone_reply_ = remote_action.microphone.state;
    }
    return;
  }

  if (remote_action.type == ControlType::display_resolution_status) {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_ && !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      std::lock_guard lock(props->display_resolution_mutex_);
      const auto confirmed = props->display_resolution_.Complete(
          remote_action.resolution_change, std::move(remote_action.display_resolutions));
      if (confirmed && !runtime->remote_resolutions_.Remember(props->device_preference_key_, *confirmed))
        LOG_WARN("Could not save remote display resolution");
    }
    return;
  }
  if (remote_action.type == ControlType::display_resolution) {
    if (source_id == runtime->control_data_label_ || source_id == kWebControlStream)
      runtime->QueueDisplayResolutionChange(remote_id, handler, remote_action.resolution_change);
    return;
  }
  if (remote_action.type == ControlType::video_codec_status) {
    if (auto props = runtime->FindRemoteSession(remote_id);
        props && source_id == props->control_data_label_ &&
        !props->closing_ &&
        props->connection_status_ == MiniRtcConnectionStatus::MiniRtcConnectionConnected) {
      props->net_traffic_stats_.StoreRemoteVideoEncoder(remote_action.vcs.encoder,
                                                      remote_action.vcs.hevc_timeout_stream);
    }
    return;
  }

  if (remote_action.type == ControlType::video_settings_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      if (source_id != props->control_data_label_) return;
      std::lock_guard lock(props->video_settings_mutex_);
      if (!props->video_settings_supported_ ||
          (remote_action.vs.frame_rate > 60 && !props->high_frame_rate_supported_)) return;
      if (remote_action.vs.accepted &&
          (!props->applied_video_settings_.accepted ||
           static_cast<int32_t>(remote_action.vs.request_id -
                                props->applied_video_settings_.request_id) > 0)) {
        props->applied_video_settings_ = remote_action.vs;
        props->confirmed_frame_rate_.SetEncoderRate(remote_action.vs.frame_rate);
      }
      if (remote_action.vs.request_id != props->video_settings_.request_id) return;
      props->video_settings_pending_ = false;
      props->video_settings_failed_ = !remote_action.vs.accepted;
      if (remote_action.vs.accepted) {
        props->video_settings_ = remote_action.vs;
        props->applied_video_settings_ = remote_action.vs;
      } else {
        const auto request_id = props->video_settings_.request_id;
        props->video_settings_ = props->applied_video_settings_;
        props->video_settings_.request_id = request_id;
      }
    }
    return;
  }
  if (remote_action.type == ControlType::video_settings) {
    // Web multiplexes its reliable control actions on a single DataChannel.
    // Accept that transport's source alias while retaining controller admission.
    if ((source_id != runtime->control_data_label_ &&
         source_id != kWebControlStream) ||
        !runtime->IsAuthorizedController(remote_id))
      return;
    const auto& settings = remote_action.vs;
    remote_action.vs.accepted =
        (settings.frame_rate <= 60 || ScreenCapturer::kSupportsHighFrameRate) &&
        MiniRtcUpdateVideoSettings(
            bound_peer, wire_id.data(), wire_id.size(),
            static_cast<MiniRtcVideoQuality>(settings.quality), settings.frame_rate,
            static_cast<MiniRtcVideoDegradationPreference>(settings.preference)) == 0;
    if (remote_action.vs.accepted)
      runtime->preview_subscriptions_.SetVideoFrameRate(remote_id, settings.frame_rate);
    LOG_INFO(
        "Video settings: source={} request={} quality={} fps={} preference={} "
        "accepted={}",
        source_id, settings.request_id, settings.quality, settings.frame_rate,
        settings.preference, remote_action.vs.accepted);
    remote_action.type = ControlType::video_settings_status;
    const auto message = remote_action.to_json();
    PeerSendReliableDataFrameToPeer(bound_peer, message.data(), message.size(),
                                runtime->control_data_label_.c_str(),
                                wire_id.data(), wire_id.size());
    return;
  }
  if (remote_action.type == ControlType::privacy_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      if (source_id != props->control_data_label_) return;
      std::lock_guard lock(props->privacy_status_mutex_);
      if (!props->privacy_status_received_ ||
          static_cast<int32_t>(remote_action.ps.revision - props->privacy_status_.revision) >= 0) {
        if (props->privacy_status_received_ &&
            static_cast<int32_t>(remote_action.ps.local_unlock_revision -
                                 props->privacy_status_.local_unlock_revision) > 0)
          props->privacy_unlock_notice_ = true;
        if (remote_action.ps.state == PrivacyState::on)
          props->privacy_unlock_notice_ = false;
        props->privacy_status_ = remote_action.ps;
        props->privacy_status_received_ = true;
        props->privacy_status_tick_ = SDL_GetTicks();
        if (static_cast<int32_t>(remote_action.ps.revision - props->privacy_request_revision_) > 0 &&
            remote_action.ps.state != PrivacyState::starting &&
            remote_action.ps.state != PrivacyState::stopping)
          props->privacy_command_pending_ = false;
      }
    }
    return;
  }
  if (remote_action.type == ControlType::privacy_command) {
    if (runtime->unattended_host_) return;
    if (source_id == runtime->control_data_label_)
      runtime->QueuePrivacyCommand(remote_id, remote_action.pc);
    return;
  }
  if (RemoteInputDispatcher::Accepts(remote_action)) {
    if (!runtime->IsAuthorizedController(remote_id)) return;
    if (remote_action.type == ControlType::touch_frame && source_id != runtime->mouse_label_) return;
    if (remote_action.type == ControlType::text_input &&
        source_id != runtime->keyboard_label_) return;
    if (runtime->remote_input_.Push(remote_id, remote_action) ==
        RemoteInputDispatcher::Result::overflow)
      LOG_WARN(
          "Remote input queue overflow: clearing stale input and releasing "
          "keys/buttons");
    return;
  }
  if (remote_action.type == ControlType::audio_capture) {
    if (!runtime->IsAuthorizedController(remote_id)) return;
#ifdef _WIN32
    if (runtime->privacy_.Engaged() && !IsWindowsPrivacyDesktopAvailable())
      runtime->privacy_.SuspendForDesktop();
#endif
  }
  if (remote_action.type == ControlType::service_status) {
    if (auto props = runtime->FindRemoteSession(remote_id)) {
      runtime->ApplyRemoteServiceStatus(*props, remote_action.ss);
    }
    return;
  }

  if (remote_action.type == ControlType::cursor_image) {
    if (!viewer || (source_id != viewer->mouse_label_ &&
                    source_id != kCursorImageStream)) return;
    std::function<void()> refresh;
    {
      std::lock_guard lock(viewer->remote_cursor_state_mutex_);
      const auto id = remote_action.cursor_bitmap.image_id;
      // Repeated references do not change admission order. The sender has no
      // image-cache acknowledgement, so keeping both caches FIFO prevents
      // their eviction order from diverging.
      if (viewer->cursor_images_.Find(id)) return;
      auto bitmap = DecodeCursorImage(remote_action.cursor_bitmap);
      if (!bitmap) LOG_WARN("Failed to decode cursor image: id={}", id);
      if (bitmap && viewer->remote_cursor_state_.image_id == id)
        refresh = viewer->refresh_cursor_image_;
      // Keep failed entries in wire LRU order. A later state referencing one
      // can still display the semantic cursor.
      viewer->cursor_images_.Insert(id, std::move(bitmap));
    }
    if (refresh) refresh();
    return;
  }

  if (remote_action.type == ControlType::cursor_state) {
    const auto& props = viewer;
    if (!props || source_id != props->mouse_label_) return;

    std::lock_guard lock(props->remote_cursor_state_mutex_);
    const uint32_t previous_seq = props->remote_cursor_state_.seq;
    const bool is_newer =
        !props->remote_cursor_state_received_ ||
        static_cast<int32_t>(remote_action.cs.seq - previous_seq) > 0;
    if (is_newer) {
      const bool changed =
          !props->remote_cursor_state_received_ ||
          props->remote_cursor_state_.visible != remote_action.cs.visible ||
          props->remote_cursor_state_.shape != remote_action.cs.shape ||
          props->remote_cursor_state_.render_mode !=
              remote_action.cs.render_mode ||
          props->remote_cursor_state_.hidden_reason !=
              remote_action.cs.hidden_reason;
      CursorState merged = remote_action.cs;
      if (!remote_action.cs.position_update &&
          props->remote_cursor_state_received_) {
        merged.position_valid = props->remote_cursor_state_.position_valid;
        merged.x = props->remote_cursor_state_.x;
        merged.y = props->remote_cursor_state_.y;
        merged.display_id = props->remote_cursor_state_.display_id;
      }
      props->remote_cursor_state_ = merged;
      props->remote_cursor_state_received_ = true;
      props->cursor_presentation_.Observe(merged, SDL_GetTicks());
      if (changed) {
        LOG_DEBUG("Received cursor state: seq={}, visible={}, shape={}, "
                 "mode={}, reason={}",
                 remote_action.cs.seq, remote_action.cs.visible,
                 static_cast<int>(remote_action.cs.shape),
                 static_cast<int>(remote_action.cs.render_mode),
                 static_cast<int>(remote_action.cs.hidden_reason));
      }
    }
    return;
  }

  if (remote_action.type == ControlType::host_infomation) {
    if (source_id == runtime->control_data_label_ || source_id == kWebControlStream) {
      handler->ClipboardText().SetSupport(remote_id, remote_action.i.supports_chunked_clipboard_text);
      runtime->transfers_.SetBrowserSupport(handler, remote_id,
          remote_action.i.supports_file_browser, remote_action.i.platform);
      runtime->clipboard_.SetFileSupport(remote_id, handler,
          remote_action.i.supports_file_clipboard && remote_action.i.file_clipboard_version == 2);
    }
    bool is_client_mode = false;
    std::shared_ptr<GuiRuntime::RemoteSession> props;
    {
      std::shared_lock lock(runtime->remote_sessions_mutex_);
      auto props_it = runtime->remote_sessions_.find(remote_id);
      if (props_it != runtime->remote_sessions_.end()) {
        is_client_mode = true;
        props = props_it->second;
      }
    }

    if (is_client_mode) {
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->display_resolution_mutex_);
        props->display_resolution_.displays = std::move(remote_action.display_resolutions);
      }
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->remote_version_mutex_);
        props->remote_host_info_received_ = true;
        props->wayland_share_ended_ = remote_action.i.wayland_share_ended;
        props->display_windows_supported_ = remote_action.i.supports_display_windows;
        props->display_input_supported_ = remote_action.i.supports_display_input;
        props->display_windows_reported_ = remote_action.i.display_windows_reported;
        props->relative_mouse_supported_ = remote_action.i.supports_relative_mouse;
        props->precise_wheel_supported_ = remote_action.i.supports_precise_wheel;
        const auto platform = remote_action.i.platform;
        // Preserve Windows-to-Windows and Mac-to-Mac physical key handling.
        props->layout_text_supported_ = remote_action.i.supports_text_input &&
            (platform == HostPlatform::Linux
#if defined(__linux__) && !defined(__OHOS__)
             || platform == HostPlatform::Windows || platform == HostPlatform::MacOS
#elif defined(_WIN32)
             || platform == HostPlatform::MacOS
#endif
            );
        props->microphone_supported_ = remote_action.i.supports_microphone;
        props->remote_platform_ = remote_action.i.platform;
        props->recent_platform_ = remote_action.i.platform;
        props->remote_app_version_ = IsValidAppVersion(remote_action.i.app_version)
                                        ? remote_action.i.app_version : "";
      }
      // Negotiate live settings only on the reliable control stream. Old
      // hosts omit this capability and retain their existing video behavior.
      if (props && source_id == props->control_data_label_) {
        std::lock_guard lock(props->video_settings_mutex_);
        const bool first_advertisement = !props->video_settings_supported_;
        props->preview_subscription_supported_ =
            remote_action.i.supports_deskhub_preview;
        props->preview_resolution_supported_ =
            remote_action.i.supports_deskhub_resolution;
        props->high_frame_rate_supported_ = remote_action.i.supports_high_frame_rate;
        if (!props->high_frame_rate_supported_) {
          props->video_settings_.frame_rate = std::min(60, props->video_settings_.frame_rate);
          props->applied_video_settings_.frame_rate = std::min(60, props->applied_video_settings_.frame_rate);
        }
        props->preview_fps15_supported_ = remote_action.i.supports_deskhub_fps15;
        props->preview_bandwidth_supported_ = remote_action.i.supports_deskhub_bandwidth;
        props->video_settings_supported_ =
            remote_action.i.supports_video_settings;
        if (first_advertisement && props->video_settings_supported_) {
          // Seed initial session quality from server-managed /admin video policy
          {
            std::lock_guard wlk(runtime->host_wallpaper_mutex_);
            props->video_settings_.quality = std::clamp(runtime->server_video_quality_, 0, 2);
            props->video_settings_.frame_rate =
                props->high_frame_rate_supported_
                    ? std::clamp(runtime->server_video_fps_, 15, 60)
                    : std::min(60, std::clamp(runtime->server_video_fps_, 15, 60));
            props->video_settings_.preference = std::clamp(runtime->server_video_degradation_, 0, 2);
          }
          RemoteAction settings{};
          settings.type = ControlType::video_settings;
          ++props->video_settings_.request_id;
          props->video_settings_pending_ = true;
          props->video_settings_request_tick_ = SDL_GetTicks();
          settings.vs = props->video_settings_;
          const auto message = settings.to_json();
          MiniRtcSendReliableDataFrame(
              handler->IsDirect() ? handler->DirectPeer() : props->peer_,
              message.data(), message.size(),
              props->control_data_label_.c_str());
        }
      }
      // client mode
      if (props) {
        std::lock_guard lock(props->remote_version_mutex_);
        if (props->remote_host_name_.empty()) {
          props->remote_host_name_ = std::string(remote_action.i.host_name,
                                                 remote_action.i.host_name_size);
          LOG_DEBUG("Remote hostname: [{}]", props->remote_host_name_);
        }
        // Preserve legacy hosts' initial display list on their original data
        // channel; live topology updates use the reliable control channel.
        if (source_id == props->control_data_label_ ||
            (source_id == props->data_label_ && !props->remote_host_info_received_ &&
             props->display_info_list_.empty())) {
          props->display_info_list_.clear();
          for (int i = 0; i < remote_action.i.display_num; i++) {
            props->display_info_list_.push_back(
                DisplayInfo(remote_action.i.display_list[i],
                            remote_action.i.left[i], remote_action.i.top[i],
                            remote_action.i.right[i], remote_action.i.bottom[i]));
          }
        }
        props->recent_connection_dirty_ = true;
      }
      FreeRemoteAction(remote_action);
    } else {
      // server mode
      std::string host_name(remote_action.i.host_name,
                            remote_action.i.host_name_size);
      {
        std::unique_lock lock(runtime->connection_status_mutex_);
        runtime->connection_host_names_[remote_id] = host_name;
        if (handler->incoming_history_) {
          auto& history = runtime->controller_history_[remote_id];
          auto& record = history.record;
          if (record.remote_host_name != host_name || record.platform != remote_action.i.platform) {
            record.remote_host_name = host_name;
            record.platform = remote_action.i.platform;
            if (history.store) runtime->QueueIncomingHistory(history);
          }
        }
        runtime->incoming_controllers_changed_ = true;
        if (source_id == runtime->control_data_label_) {
          if (remote_action.i.supports_cursor_image)
            runtime->cursor_image_controllers_.insert(remote_id);
          else
            runtime->cursor_image_controllers_.erase(remote_id);
          if (remote_action.i.supports_video_codec_status)
            runtime->codec_status_controllers_.insert(remote_id);
          else
            runtime->codec_status_controllers_.erase(remote_id);
        }
      }
      LOG_DEBUG("Remote hostname: [{}]", host_name);
      if (source_id == runtime->control_data_label_) {
        // Admit automatic privacy before the same hello can release capture.
        runtime->SetControllerPrivacySupport(
            remote_id, remote_action.i.supports_privacy_screen);
        runtime->ReceiveDisplayResolutionStartup(remote_id, handler,
            std::move(remote_action.preferred_display_resolutions));
      }
      FreeRemoteAction(remote_action);
    }
  } else {
    if (remote_action.type == ControlType::audio_capture) {
      runtime->preview_subscriptions_.SetLegacyAudio(remote_id, remote_action.a);
      if (runtime->managed_host_frontend_ && !handler->IsDirect()) {
        if (remote_action.a) runtime->devices_.StartSpeakerCapturer();
        return;
      }
      // A negotiated subscription remains authoritative if a legacy capture
      // command arrives after it (e.g. when unmuting an inactive window).
      const auto subscription = runtime->preview_subscriptions_.Get(remote_id);
      const bool paused = subscription ? !subscription->audio : !remote_action.a;
      const int ret = MiniRtcSetAudioSendPaused(bound_peer, wire_id.data(),
                                         wire_id.size(), paused);
      if (remote_action.a)
        runtime->devices_.StartSpeakerCapturer();
      else if (ret != 0 && !runtime->preview_subscriptions_.WantsAudio(runtime->ConnectedControllers()))
        // On legacy transports stop shared capture only after the last listener.
        runtime->devices_.StopSpeakerCapturer();
    }
  }
}

InputOutcome GuiRuntime::ApplyRemoteInput(const std::string& remote_id,
                                  const RemoteAction& remote_action) {
  if (!IsAuthorizedController(remote_id)) return InputOutcome::ignored;
  if (!IsSoporteRapidoControllerApproved(remote_id)) return InputOutcome::ignored;
  if (remote_action.type == ControlType::mouse && remote_action.m.relative &&
      !HostSupportsRelativeMouse())
    return InputOutcome::ignored;
  if (remote_action.type == ControlType::text_input) {
    return keyboard_.ApplyRemoteText(remote_id, remote_action.text);
  }
#ifdef _WIN32
  const bool keyboard_input = remote_action.type == ControlType::keyboard ||
                              remote_action.type == ControlType::keyboard_state;
  if (!keyboard_input && privacy_.Engaged() &&
      !IsWindowsPrivacyDesktopAvailable())
    privacy_.SuspendForDesktop();
#endif
  if (remote_action.type == ControlType::service_command) {
    if (privacy_.Engaged()) {
      privacy_.Fail(
          "Security shortcut requested; privacy screen will turn off");
    }
#if _WIN32
    if (remote_action.c.flag == ServiceCommandFlag::send_sas) {
      pending_windows_service_sas_.store(true, std::memory_order_relaxed);
      return InputOutcome::applied;
    } else if (remote_action.c.flag == ServiceCommandFlag::lock_workstation) {
      if (!LockWorkStation()) {
        LOG_WARN("Remote lock workstation request failed, error={}",
                 GetLastError());
        return InputOutcome::failed;
      }
      return InputOutcome::applied;
    }
#elif defined(__OHOS__)
    if (!SendHarmonySystemShortcut(remote_action.c.flag)) {
      LOG_WARN(
          "Harmony system shortcut unsupported or unauthorized, command={}",
          static_cast<int>(remote_action.c.flag));
      return InputOutcome::failed;
    }
    return InputOutcome::applied;
#endif
    return InputOutcome::ignored;
  }

  const int display = selected_display_.load();
  if (remote_action.type == ControlType::touch_frame)
    return devices_.ApplyTouch(remote_id, remote_action, display);
  if (is_server_mode_ && remote_action.type == ControlType::mouse) {
    std::lock_guard lock(remote_pointer_input_mutex_);
    const auto now = std::chrono::steady_clock::now();
    auto [position, first] = last_remote_pointer_input_time_.try_emplace(remote_id, now);
    // Relative input has no predicted screen position. Its sender needs the
    // host's actual hotspot to point at menus while its own mouse is captured.
    position->second = remote_action.m.relative ? std::chrono::steady_clock::time_point{} : now;
    if (first) LOG_INFO("Remote pointer input received");
  }

  if (remote_action.type == ControlType::mouse) {
    return devices_.ApplyRemoteMouse(remote_id, remote_action.m.flag,
        [this, &remote_id, &remote_action, display] {
          return InjectRemoteMouse(remote_id, remote_action,
              remote_action.mouse_display >= 0 ? remote_action.mouse_display : display);
        });
  } else if (remote_action.type == ControlType::keyboard) {
    return keyboard_.ApplyRemoteEvent(remote_id, remote_action);
  } else if (remote_action.type == ControlType::keyboard_state) {
    return keyboard_.ApplyRemoteState(remote_id, remote_action);
  } else if (remote_action.type == ControlType::display_id) {
    const int ret = devices_.SwitchDisplay(remote_action.d);
    if (ret == 0) {
      selected_display_ = remote_action.d;
      return InputOutcome::applied;
    } else {
      LOG_WARN("Display switch skipped, invalid display_id={}",
               remote_action.d);
      return InputOutcome::failed;
    }
  }
  return InputOutcome::ignored;
}

InputOutcome GuiRuntime::InjectRemoteMouse(const std::string& remote_id,
                                          RemoteAction remote_action, int display) {
#if _WIN32
  auto& mouse = remote_action.m;
  POINT anchor{};
  const HWND locked = mouse.relative ? nullptr : GetLockedMouseWindow(anchor);
  bool translated = false;
  if (locked) {
    const auto displays = devices_.display_info_list();
    if (display < 0 || display >= static_cast<int>(displays.size())) return InputOutcome::failed;
    const auto& target = displays[display];
    if (anchor.x >= target.left && anchor.x < target.right &&
        anchor.y >= target.top && anchor.y < target.bottom) {
      if (!std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return InputOutcome::failed;
      mouse = locked_mouse_motion_[remote_id].Translate(mouse, locked, target);
      translated = true;
    }
  }
  if (!translated) locked_mouse_motion_.erase(remote_id);
  if (is_server_mode_) {
    static const bool process_elevated = IsAdministratorProcess();
    std::string response;
    bool attempted_user_input = false;
    const bool delivered = DispatchDesktopInput(
        [&] {
          return PreferUserDesktopInput(
              IsCurrentSessionUserDesktopActive(), windows_consent_ui_.load(),
              local_service_available_.load(), process_elevated);
        },
        [&] {
          attempted_user_input = true;
          SetLastError(ERROR_SUCCESS);
          const bool sent = devices_.SendMouseCommand(remote_action, display);
          const DWORD error = GetLastError();
          const bool blocked =
              error == ERROR_ACCESS_DENIED || error == ERROR_GEN_FAILURE;
          return DesktopInputResult{
              sent, IsDesktopTransitionInputError(error) || blocked, blocked};
        },
        [&]() -> DesktopInputResult {
          int x = 0, y = 0;
          if (mouse.relative) {
            if (mouse.flag == MouseFlag::move) {
              if (!std::isfinite(mouse.dx) || !std::isfinite(mouse.dy)) return {};
              x = std::lround(std::clamp(mouse.dx, -kMaxRelativeMouseDelta,
                                         kMaxRelativeMouseDelta));
              y = std::lround(std::clamp(mouse.dy, -kMaxRelativeMouseDelta,
                                         kMaxRelativeMouseDelta));
            }
          } else if (!BuildAbsoluteMousePosition(devices_.display_info_list(), display,
                                                 mouse.x, mouse.y, &x, &y)) {
            LOG_WARN(
                "Secure desktop mouse injection skipped, invalid display "
                "mapping: display_index={}, x={}, y={}",
                display, remote_action.m.x, remote_action.m.y);
            return {};
          }

          int flag = static_cast<int>(mouse.flag);
          int wheel = mouse.s;
          if (mouse.wheel_delta != 0) {
            flag = mouse.flag == MouseFlag::wheel_vertical
                       ? kServicePreciseWheelVertical : kServicePreciseWheelHorizontal;
            wheel = mouse.wheel_delta;
          }
          response = devices_.SendServiceMouseCommand(x, y, wheel, flag, mouse.relative);
          auto json = nlohmann::json::parse(response, nullptr, false);
          const bool sent = json.is_object() && json.value("ok", false);
          static thread_local bool logged_service_input = false;
          if (sent && !logged_service_input) {
            logged_service_input = true;
            LOG_INFO("Secure desktop pointer injection succeeded: stage='{}', desktop='{}'",
                     WindowsInputStage(), json.value("desktop", ""));
          }
          const std::string error =
              json.is_object() ? json.value("error", "") : "";
          // An older service explicitly rejected the new command before injection.
          if (mouse.relative && !attempted_user_input && error == "unknown_command" &&
              PreferUserDesktopInput(IsCurrentSessionUserDesktopActive(),
                                     windows_consent_ui_.load()))
            return {devices_.SendMouseCommand(remote_action, display)};
          return {sent, IsDesktopInputSetupPending(error)};
        });
    if (!delivered && !response.empty()) {
      LogSecureDesktopInputBlocked(&last_local_secure_input_block_log_tick_,
                                   "local", WindowsInputStage().c_str());
      LOG_WARN(
          "Secure desktop mouse injection failed, x={}, y={}, wheel={}, "
          "flag={}, response={}",
          remote_action.m.x, remote_action.m.y, remote_action.m.s,
          static_cast<int>(remote_action.m.flag), response);
    }
    return delivered ? InputOutcome::applied : InputOutcome::failed;
  }
#endif
  uint64_t modifier_flags = 0;
#ifdef __APPLE__
  modifier_flags = keyboard_.RemotePointerModifierFlags(remote_id);
#endif
  return devices_.SendMouseCommand(remote_action, display, modifier_flags)
      ? InputOutcome::applied : InputOutcome::failed;
}

}  // namespace crossdesk
