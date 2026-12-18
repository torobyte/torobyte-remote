/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _GUI_RUNTIME_H_
#define _GUI_RUNTIME_H_

#include <atomic>
#include <functional>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <string>

#if defined(_WIN32) || defined(__linux__)
namespace crossdesk::unlock { struct HostExchange; }
#endif

#include "desktop_automation.h"
#include "features/clipboard/clipboard_controller.h"
#include "features/devices/session_device_manager.h"
#include "features/devices/microphone_capture.h"
#include "features/devices/virtual_microphone.h"
#include "features/file_transfer/file_transfer_manager.h"
#include "features/account/account_client.h"
#include "features/remote_print/remote_print_manager.h"
#include "features/wallpaper/wallpaper_controller.h"
#include "features/support_call/support_call_manager.h"
#include "features/input/keyboard_controller.h"
#include "features/input/remote_input_dispatcher.h"
#include "features/settings/settings_manager.h"
#include "features/settings/remote_resolution_store.h"
#include "network/lan/lan_discovery.h"
#include "network/lan/lan_session_manager.h"
#include "privacy_controller.h"
#include "runtime/gui_state.h"
#include "runtime/disconnect_lock_policy.h"
#include "runtime/display_resolution_restoration.h"
#include "runtime/announcement_inbox.h"
#include "runtime/peer_event_handler.h"
#include "runtime/peer_transport.h"
#include "runtime/privacy_session_policy.h"
#include "runtime/trusted_devices.h"
#ifdef __APPLE__
#include "platform/macos/gui/runtime/mac_permission_migration.h"
#endif
#ifdef _WIN32
#include "local_host_channel.h"
#include "platform/windows/input/locked_mouse_motion.h"
#include "runtime/host_ip_policy.h"
#include "runtime/local_host_status.h"
#endif

namespace crossdesk {

// Shared GUI runtime. It owns subsystem controllers and cross-cutting session
// state, but no window lifecycle, UI view, or transport callback methods.
class GuiRuntime : protected gui_detail::GuiState {
 protected:
  using FileTransferState = gui_detail::FileTransferState;
  using RemoteSession = gui_detail::RemoteSession;

  enum class RemoteUnlockState {
    none,
    service_unavailable,
    lock_screen,
    credential_ui,
    secure_desktop,
  };

  GuiRuntime();
  ~GuiRuntime();

  std::filesystem::path LanDirectory() const;
  void InitializeLan();
  void ApplyLanSettings();
  bool LanAvailable() const;
  void TickLan();
  void BeginShutdown();
  bool ShutdownDrained();
  void RegisterStreams(MiniRtcPeerPtr* peer, size_t display_count);
  void ConnectLan(const std::string& address, unsigned port,
                  std::string password, bool remember_password, bool background);
  int WithController(
      const std::string& id,
      const std::function<int(MiniRtcPeerPtr*, const std::string&)>& operation,
      bool require_trusted = true);
  int SendControllerData(const std::string& id, const char* data, size_t size,
                         const char* label);
  std::shared_ptr<PeerEventHandler> ControllerEvents(const std::string& id);
  std::vector<std::string> ConnectedControllers(uint64_t* newest_epoch = nullptr);
  std::unique_ptr<lan::SessionManager> lan_;
  lan::LanDiscoveryResponder lan_discovery_;
  std::mutex lan_adv_mutex_;
  std::string lan_adv_id9_;
  std::atomic<unsigned> lan_active_port_{52888};
  std::atomic<bool> lan_accepting_state_{false};
  std::atomic<bool> lan_personal_pw_synced_{false};
  std::string lan_error_, lan_expected_key_;
  std::string lan_fallback_remote_id_, lan_fallback_password_;
  bool lan_saved_password_ = false;
  std::shared_ptr<lan::Session> lan_connecting_;
  bool lan_stopping_ = false;
  bool stopping_ = false;
  std::chrono::steady_clock::time_point shutdown_report_at_{};
  struct LanController {
    std::shared_ptr<lan::Session> session;
    std::shared_ptr<PeerEventHandler> events;
  };
  // Protected by remote_sessions_mutex_; snapshots acquire callback leases
  // before releasing that lock, so removal cannot race a raw Peer use.
  std::map<std::string, LanController> lan_controllers_;
  int CreateConnectionPeer();
  // Called only on the owning GUI/host thread. A managed frontend may keep
  // its local IPC proxy but must not start independent ID viewer peers.
  bool IdConnectionsAllowed() const;
  struct IdPeerClose {
    std::function<void()> destroy;
    // An invalid future retains a failed teardown for the next policy change.
    std::shared_future<void> completion;
  };
  std::vector<IdPeerClose> id_peer_closes_;
  std::shared_future<void> QueueIdPeerClose(MiniRtcPeerPtr* peer,
      std::shared_ptr<PeerEventHandler> events, std::string transmission_id);
  void PollIdPeerCloses();
  void RetryFailedIdPeerCloses();
  bool IdPeerCleanupFailed() const;
  bool IdConnectionsStopped() const;
  bool DetachedHostFrontend() const {
#ifdef _WIN32
    return managed_host_frontend_ && local_host_ && !local_host_->Connected();
#else
    return false;
#endif
  }
  int ConnectTo(const std::string& remote_id, const char* password,
                bool remember_password, bool bypass_presence_check = false,
                bool background = false);
  // UI thread: mute this receiver without stopping audio for other controllers.
  void MuteRemoteAudio(const std::shared_ptr<RemoteSession>& props);
  void UnmuteRemoteAudio(const std::shared_ptr<RemoteSession>& props);
  void ToggleMicrophone(const std::shared_ptr<RemoteSession>& session);
  void TickMicrophone();
  void StopMicrophone(RemoteSession::MicrophoneUi result = RemoteSession::MicrophoneUi::off);
  void HandleMicrophoneRequest(const std::string& id, PeerEventHandler* source,
                               MicrophoneControl request);
  void ReceiveMicrophoneAudio(const std::string& id, PeerEventHandler* source,
                              const char* data, size_t size, uint32_t ipc_request = 0);
  void ReleaseIncomingMicrophone(const std::string& id);
  void HandleMicrophoneDeviceRemoved(uint32_t device);
  void SendMicrophoneStatus(const std::string& id, MicrophoneControl status);
  MicrophoneCapture microphone_capture_;
  std::shared_ptr<RemoteSession> microphone_target_;  // UI thread.
  uint32_t next_microphone_request_ = 0;
  std::chrono::steady_clock::time_point microphone_reply_deadline_{};
  bool microphone_capture_started_ = false;
  std::mutex incoming_microphone_mutex_;
  VirtualMicrophone virtual_microphone_;
  std::string incoming_microphone_controller_;
  uint32_t incoming_microphone_request_ = 0;
  int RequestSingleDevicePresence(const std::string& remote_id,
                                  const char* password, bool remember_password);
  bool CanRegisterDevice();
  void TickSignalReconnect();
  int ForceSignalReconnect(bool register_device = false);

  void HandleRecentConnections();
  void QueueIncomingHistory(const IncomingHistory& history);
  void FlushIncomingHistory();
  void ReloadRecentConnections();
  void HandleConnectionStatusChange();
  void HandlePendingRejoins();
  void CancelPendingConnection(const std::string& remote_id);
  void HandlePendingPresenceProbe();
  void HandlePresenceProbeTimeout();
  bool HasActiveSession();
  void HandleServerControllerDisconnected(const std::string& remote_id,
                                          const char* reason);
  void HandleWindowsServiceIntegration();
  void ProcessAutomationRequests();
  void HandlePrivacy();
  void SyncPrivacyScreenSettings();
  void HandleScreenLock();
  bool IsAuthorizedController(const std::string& remote_id);
  void InitializeTrustedDevices(const std::filesystem::path& directory);
  bool PublishSharedIdentity(bool include_config = false);
#ifdef _WIN32
  bool AttachExistingGuiIdentity(bool interactive, std::string& error);
  bool PrepareUnattendedLan();
  bool SetGuiAutostart(bool enabled, std::string& error);
#endif
  bool TrustedControllerAllowed(const std::string& remote_id);
  bool BeginControllerTrust(const std::string& remote_id, PeerEventHandler* events);
  void ForgetControllerTrust(const std::string& remote_id, PeerEventHandler* events);
  bool HandleDeviceTrustMessage(const std::string& remote_id, PeerEventHandler* events,
                               const char* data, size_t size);
  void TickControllerTrust();
  void HandleSessionUnlockMessage(const std::string& id, PeerEventHandler* events,
                                  const nlohmann::json& message);
  void SubmitSessionUnlock(const std::shared_ptr<RemoteSession>& session,
                           std::shared_ptr<unlock::Secret> password, bool remember);
#if defined(_WIN32) || defined(__linux__)
  void TickSessionUnlock();
#endif
  std::optional<TrustedDevices::Device> VerifiedController(const std::string& remote_id);
  bool TrustController(const std::string& remote_id, const std::string& expected_key);
  bool AddTrustedDevice(const TrustedDevices::Device& device);
  bool RemoveTrustedDevice(const std::string& public_key);
  int SendTrustMessage(const std::string& remote_id, const nlohmann::json& message);
  std::unique_ptr<TrustedDevices> trusted_devices_;
  struct ControllerTrust {
    PeerEventHandler* events = nullptr;
    std::string nonce;
    std::optional<TrustedDevices::Device> verified;
    std::string early_host_info;
    const char* failure_reason = nullptr;
    std::chrono::steady_clock::time_point deadline{}, next_challenge{};
    std::optional<std::chrono::steady_clock::time_point> rejection_close_at;
    bool supports_rejection_notice = false;
#if defined(_WIN32) || defined(__linux__)
    std::shared_ptr<unlock::HostExchange> unlock;
#ifdef __linux__
    std::string locked_session;
#endif
    bool locked_on_connect = false;
    bool unlock_requested = false;
#endif
    bool pending = false, invalid = false, closing = false, capable = false;
    bool IsTrusted(const TrustedDevices* devices) const {
      return devices && !invalid && !closing && verified &&
             devices->Contains(verified->public_key);
    }
  };
  std::mutex controller_trust_mutex_;
  std::map<std::string, ControllerTrust> controller_trust_;
  void SetControllerPrivacySupport(const std::string& remote_id, bool supported);
  // Caller holds connection_status_mutex_ exclusively. Turns privacy off when
  // any connected controller lacks support, or on for the first automatic one.
  void ApplyPrivacyAdmission(bool automatic_enable);
  void QueuePrivacyCommand(const std::string& remote_id, const PrivacyCommand& command);
  std::vector<DisplayResolutionInfo> QueryHostDisplayResolutions();
  void QueueDisplayResolutionChange(const std::string& id,
                                    PeerEventHandler* source,
                                    const DisplayResolutionChange& change);
  void HandleDisplayResolutionChanges();
  void RestoreHostDisplayResolutions(bool force = false);
  bool ApplyHostDisplayResolution(const DisplayResolutionChange& change,
                                  std::optional<DisplayResolution> pixel_size = std::nullopt);
  void BeginDisplayResolutionStartup(const std::string& id, PeerEventHandler* source);
  void ReceiveDisplayResolutionStartup(const std::string& id, PeerEventHandler* source,
      std::vector<DisplayResolutionPreference> preferences);
  bool DisplayResolutionsReadyForCapture(const std::string& id = {});

  void CloseRemoteSession(std::shared_ptr<RemoteSession> props);
  void CloseAllRemoteSessions();
  void CloseConnectionPeer();
  void CloseServerController(const std::string& remote_id);
  void ResetRemoteSessionResources(std::shared_ptr<RemoteSession> props);
  void HandleSessionCleanup();
  void WaitForSessionCleanup();
  std::shared_ptr<RemoteSession> FindRemoteSession(
      const std::string& remote_id);
  // UI thread: send mapped mouse/keyboard input to the current control target,
  // or every connected session while that target leads DeskHub group control.
  void SendRemoteInput(RemoteAction action, float wheel_delta = 0, bool precise_scroll = false);
  InputOutcome ApplyRemoteInput(const std::string& remote_id, const RemoteAction& action);
  void HandleAutomation(const std::string& remote_id, const nlohmann::json& request);
  void HandleIncomingRemotePrint(const std::string& remote_id,
                                 const std::string& wire_name,
                                 const std::string& received_path);
  void PollRemotePrintSpool();
  void SyncHostWallpaperState();
  void SetHostWallpaperOverride(const std::string& remote_id, bool hidden);
  void SetHostWallpaperMode(const std::string& remote_id, int mode);
  void SetRemoteSupportWallpaperPath(const std::string& path);
  void SetHostInputBlocked(const std::string& remote_id, bool blocked);
  void SyncHostInputBlockState();
  void HandleIncomingChat(const std::string& remote_id, bool is_controller_side,
                          const std::string& sender, const std::string& text,
                          const std::string& timestamp);
  void SendHostChatMessage(const std::string& text);
  void SendControllerChatMessage(const std::shared_ptr<RemoteSession>& props,
                                 const std::string& text);
  void PersistChatHistoryEntry(const std::string& peer_id,
                               const std::string& sender_id,
                               const std::string& recipient_id,
                               const std::string& sender_name,
                               const std::string& text,
                               int64_t created_at,
                               int64_t server_id = 0);
  void LoadPeerChatHistoryIntoSession(const std::shared_ptr<RemoteSession>& props);
  void SendSessionControlJson(const std::shared_ptr<RemoteSession>& props,
                              const nlohmann::json& payload);
  void HandleRemotePrinterCommand(const std::string& remote_id,
                                  const std::string& op);
  void HandleRemotePrinterStatus(const std::string& remote_id, bool installed,
                                 const std::string& message);
  void SendRemoteSystemAction(const std::shared_ptr<RemoteSession>& props,
                              const std::string& action);
  void HandleIncomingSystemAction(const std::string& remote_id,
                                  const std::string& action);
  void HandleIncomingCallControl(const std::string& remote_id,
                                 bool is_controller_side,
                                 const nlohmann::json& msg);
  void HandleIncomingCallAudio(const std::string& remote_id,
                               bool is_controller_side,
                               const std::string& b64_ulaw);
  void HandleIncomingCallVideo(const std::string& remote_id,
                               bool is_controller_side,
                               int width, int height,
                               const std::string& b64_qoi);
  void SendHostCallJson(const nlohmann::json& payload);
  void ApplySavedCallVideoConfig(SupportCallManager& mgr);
  void StartControllerSupportCall(const std::shared_ptr<RemoteSession>& props, bool with_video);
  void AcceptControllerSupportCall(const std::shared_ptr<RemoteSession>& props, bool with_video);
  void EndControllerSupportCall(const std::shared_ptr<RemoteSession>& props, bool notify_peer);
  void StartHostSupportCall(bool with_video);
  void AcceptHostSupportCall(bool with_video);
  void EndHostSupportCall(bool notify_peer);
  RemotePrintManager remote_print_;
  WallpaperController wallpaper_;
  SupportCallManager host_support_call_;
  std::mutex host_call_mutex_;
  int host_call_state_ = 0;  // 0 = idle, 1 = incoming_ringing, 2 = active
  bool host_call_incoming_video_ = false;
  std::atomic<bool> host_call_stop_pending_{false};
  std::string host_call_status_text_;
  std::string host_call_peer_id_;
  std::string host_call_room_;
  std::mutex host_wallpaper_mutex_;
  std::unordered_map<std::string, int> wallpaper_override_mode_controllers_;
  std::string remote_support_wallpaper_path_;
  int synced_wallpaper_mode_ = 0;  // 0=normal, 1=black, 2=custom image
  std::string synced_wallpaper_name_;
  std::string synced_wallpaper_b64_;
  // Server-managed global video quality & fluidity policy
  int server_video_quality_ = 2;          // 0=low, 1=medium, 2=high
  int server_video_fps_ = 30;             // 30 or 60
  int server_video_degradation_ = 1;      // 0=framerate, 1=resolution(sharp), 2=balanced
  int server_video_max_bitrate_mbps_ = 18;
  std::unordered_map<std::string, bool> wallpaper_override_controllers_;
  std::unordered_set<std::string> input_blocked_controllers_;
  std::atomic<bool> host_input_currently_blocked_{false};
  std::atomic<bool> remote_update_requested_{false};
  struct HostChatMessage {
    std::string sender;
    std::string text;
    std::string timestamp;
    bool from_local = false;
    int64_t server_id = 0;
    int64_t created_at = 0;
  };
  std::mutex host_chat_mutex_;
  std::vector<HostChatMessage> host_chat_messages_;
  std::string host_chat_peer_id_;
  std::string host_chat_peer_name_;
  bool host_chat_open_requested_ = false;
  uint64_t host_chat_revision_ = 0;
  int64_t chat_relay_last_id_ = 0;
  bool chat_relay_seeded_ = false;
  std::atomic<bool> chat_relay_polling_{false};
  std::chrono::steady_clock::time_point last_chat_relay_poll_{};

  // Soporte Rápido portable auto-linking + Permitir/Rechazar approval gate
  mutable std::mutex sr_mutex_;
  account::SoporteRapidoRuntimeConfig sr_config_;
  std::unordered_set<std::string> sr_approved_controllers_;
  std::string sr_pending_controller_id_;
  std::string sr_last_checkin_pw_;
  std::string sr_status_text_;
  std::string sr_client_name_;
  std::string sr_client_description_;
  std::string sr_folder_name_;
  std::string sr_logo_file_path_;
  bool sr_logo_dirty_ = false;
  bool sr_force_recheckin_ = false;
  std::atomic<bool> sr_checkin_in_flight_{false};
  bool IsSoporteRapidoControllerApproved(const std::string& remote_id) const;

  // Direct passwordless access approval (Permitir / Rechazar before entering password)
  struct IncomingAccessRequest {
    bool active = false;
    std::string from_id;
    std::string request_id;
    std::string requester_name;
    std::chrono::steady_clock::time_point received_at{};
    bool presented = false;
  };
  struct PendingAccessResponse {
    bool ready = false;
    std::string request_id;
    std::string from_id;
    bool accepted = false;
    std::string password;
  };
  mutable std::mutex access_request_mutex_;
  IncomingAccessRequest incoming_access_request_;
  std::function<void()> on_urgent_ui_wakeup_;
  PendingAccessResponse pending_access_response_;
  DesktopAutomation desktop_automation_;
  std::mutex automation_mutex_;
  std::deque<std::function<void()>> automation_tasks_;
  bool automation_closing_ = false;
  InputOutcome InjectRemoteMouse(const std::string& remote_id, RemoteAction action, int display);
  std::string gallery_group_control_id_;
  uint64_t pointer_sequence_ = 0;  // UI thread, shared by group-control recipients.

  void ResetRemoteServiceStatus(RemoteSession& props);
  void ApplyRemoteServiceStatus(RemoteSession& props,
                                const ServiceStatus& status);
  RemoteUnlockState GetRemoteUnlockState(const RemoteSession& props) const;
#if _WIN32
  void ResetLocalWindowsServiceState(bool clear_pending_sas);
  std::string WindowsInputStage() const {
    std::lock_guard lock(windows_input_stage_mutex_);
    return windows_input_stage_;
  }
  void PublishWindowsInputStage() {
    std::lock_guard lock(windows_input_stage_mutex_);
    windows_input_stage_ = local_service_status_received_
                               ? local_interactive_stage_ : std::string{};
  }
#endif

#ifdef __APPLE__
  void StartMacPermissionMigration(bool retry);
  std::future<MacPermissionMigrationResult> mac_permission_migration_task_;
  bool mac_permission_migration_failed_ = false;
  bool mac_permission_dialog_dismissed_ = false;
  bool mac_permission_dialog_requested_ = false;
  enum class MacMicrophoneState { missing, restart_required, ready };
  MacMicrophoneState mac_microphone_state_ = MacMicrophoneState::missing;
  bool mac_microphone_installer_available_ = false;
  void OpenMacMicrophoneInstaller();
  bool CheckScreenRecordingPermission();
  bool CheckAccessibilityPermission();
  void OpenScreenRecordingPreferences();
  void OpenAccessibilityPreferences();
  void RefreshMacPermissionStatus(bool force);
  bool EnsureMacScreenRecordingPermission();
  bool EnsureMacAccessibilityPermission();
#endif

  PrivacyController privacy_;
  // Set before initializing callbacks; immutable for the process lifetime.
  bool unattended_host_ = false;
  bool managed_host_frontend_ = false;
  std::string BuildHostInformation(bool advertise_trust = false,
      const std::vector<DisplayResolutionPreference>& preferences = {});
  void AnnounceHostCapabilities(const std::string& id);
#ifdef _WIN32
  bool WaitingForPrivacyDisplay();
  bool DeferDisplayPublication();
  std::atomic<bool> display_publication_pending_{false};
  std::atomic<bool> frontend_auto_display_off_{false};
  std::atomic<bool> frontend_preparing_display_off_{false};
  std::optional<bool> local_display_off_pending_sent_;
  // Accessed only by the serialized remote input worker.
  std::unordered_map<std::string, LockedMouseMotion> locked_mouse_motion_;
  std::shared_ptr<LocalHostChannel> local_host_;
  std::atomic<bool> local_gui_ready_{false};
  std::mutex local_host_state_mutex_;
  std::map<std::string, nlohmann::json> local_controller_info_;
  std::map<std::string, uint64_t> mirrored_controllers_;
  std::map<std::string, std::pair<uint64_t, IncomingHistory>> detached_mirror_history_;
  uint64_t next_controller_epoch_ = 0;
  uint64_t next_local_host_status_ = 0;
  uint64_t next_host_telemetry_poll_ = 0;
  std::atomic<bool> host_telemetry_in_flight_{false};
  std::atomic<bool> host_cmd_longpoll_started_{false};
  uint64_t local_reconnect_request_ = 0;
  uint64_t local_reconnect_deadline_ = 0;
  bool local_reconnect_on_attach_ = false;
  uint64_t local_status_deadline_ = 0;
  LocalHostStatus local_host_status_;
  std::atomic<bool> local_host_profile_dirty_{true};
  nlohmann::json pending_local_config_;
  HostIpPolicy host_ip_policy_;
  bool reconcile_host_lan_policy_ = false;
  uint64_t host_ip_policy_deadline_ = 0;
  uint64_t next_local_config_request_ = 0;
  bool local_config_sent_ = false;
  std::optional<bool> local_cursor_hidden_sent_;
  std::optional<bool> local_cursor_request_sent_;
  bool local_cursor_policy_ready_ = false;
  bool host_cursor_default_ = true, host_cursor_preference_ = true;
  std::atomic<uint64_t> host_capture_tick_{0};
  bool ForwardUserSessionData(const std::string& id, const std::string& stream,
                              const char* data, size_t size, bool trusted);
  void PublishLocalHostStatus();
  bool SendLocalHostCommand(nlohmann::json message);
#endif
  bool UserSessionFeaturesAvailable() const {
#ifdef _WIN32
    return !unattended_host_ || local_gui_ready_.load();
#else
    return !unattended_host_;
#endif
  }
  AnnouncementInbox announcements_;
  PrivacySessionPolicy privacy_sessions_;
  DisconnectLockPolicy disconnect_lock_;
  std::mutex privacy_commands_mutex_;
  std::deque<std::pair<std::string, PrivacyCommand>> privacy_commands_;
  struct PendingDisplayResolution {
    std::string remote_id;
    std::weak_ptr<PeerEventHandler> source;
    DisplayResolutionChange change;
    uint64_t epoch;
  };
  std::mutex display_resolution_commands_mutex_;
  std::deque<PendingDisplayResolution> display_resolution_commands_;
  struct InitialDisplayResolutions {
    std::weak_ptr<PeerEventHandler> source;
    DisplayResolutionStartup state;
    uint64_t generation = 0;
  };
  std::map<std::string, InitialDisplayResolutions> initial_display_resolutions_;
  uint64_t next_display_resolution_startup_ = 0;
  std::vector<DisplayResolutionInfo> last_display_resolutions_;
  uint64_t next_display_resolution_poll_ = 0;
#if defined(__linux__) && !defined(__OHOS__)
  uint64_t last_randr_generation_ = 0;
#endif
  // Incremented when the last incoming controller disconnects. Keep the
  // boundary even if a new connection arrives before the application tick.
  std::atomic<uint64_t> display_resolution_epoch_{0};
  uint64_t handled_display_resolution_epoch_ = 0;
  uint64_t next_display_resolution_restore_ = 0;
  DisplayResolutionRestoration display_resolution_restoration_;
  bool privacy_settings_changed_ = false;
  uint32_t last_privacy_revision_ = 0;
  uint64_t last_privacy_status_tick_ = 0;
  ClipboardController clipboard_;
  SessionDeviceManager devices_;
  FileTransferManager transfers_;
  SettingsManager settings_;
  RemoteResolutionStore remote_resolutions_;
  KeyboardController keyboard_;
  RemoteInputDispatcher remote_input_;
  std::shared_ptr<PeerEventHandler> peer_events_;
  // Wakes the UI thread so a decoded frame is presented immediately instead of
  // waiting for the next fallback timer tick. Set once by the application shell
  // (macOS uses its display scheduler, other platforms post to the Slint event
  // loop) and cleared during shutdown.
  std::shared_ptr<const std::function<void()>> video_frame_wakeup_;
  void NotifyVideoFrameReady(RemoteSession& session) {
    session.frame_dirty_ = true;
    if (auto wake = std::atomic_load_explicit(&video_frame_wakeup_,
                                              std::memory_order_acquire))
      (*wake)();
  }

 private:
  friend class ClipboardController;
  friend class SessionDeviceManager;
  friend class FileTransferManager;
  friend class SettingsManager;
  friend class KeyboardController;
  friend class PeerEventHandler;
};

}  // namespace crossdesk

#endif
