#ifndef CROSSDESK_GUI_FEATURES_ACCOUNT_CLIENT_H_
#define CROSSDESK_GUI_FEATURES_ACCOUNT_CLIENT_H_

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace crossdesk::account {

struct UserInfo {
  int64_t id = 0;
  std::string username;
  std::string display_name;
  std::string role = "technician";
  bool totp_enabled = false;
  std::string company_name;
  std::string plan_name = "Pro";
  int64_t max_devices = 0;
  int64_t expires_at = 0;
};

struct PublicBranding {
  std::string brand_name = "Torobyte Remoto";
  std::string tagline;
  std::string primary_color = "#0284c7";
  std::string accent_color = "#0b224b";
  std::string logo_url;
  std::string app_icon_url;
  std::string mascot_url;
  bool show_mascot = true;
  std::string mascot_sprite_url;
  int mascot_sprite_frames = 0;
  int mascot_sprite_fps = 15;
  std::string local_logo_path;
  std::string local_app_icon_path;
  std::string local_mascot_path;
  std::string local_mascot_sprite_path;
  int64_t updated_at = 0;
  int guest_session_limit_seconds = 60;  // 0 = ilimitado
  // Server-managed remote video quality & fluidity policy
  std::string video_profile = "ultra";
  std::string video_codec = "h265";
  int video_quality = 2;             // 0=low, 1=medium, 2=high
  int video_fps = 30;                // 30 or 60
  int video_degradation = 1;         // 0=framerate, 1=resolution(sharp), 2=balanced
  int video_direct_start_mbps = 8;   // 1..20 Mbps
  int video_relay_start_mbps = 5;    // 1..15 Mbps
  int video_max_bitrate_mbps = 18;   // 0=unlimited, or 2..30 Mbps
  int video_encoding_mode = 1;       // 0=LowLoad, 1=EncoderDefault(sharp)
};

struct ShareInfo {
  int64_t user_id = 0;
  std::string username;
  std::string display_name;
  std::string permission;  // "view" or "edit"
};

struct DeviceInfo {
  int64_t id = 0;
  int64_t folder_id = 0;
  std::string name;
  std::string device_id;
  std::string password;
  bool has_password = false;
  std::string win_username;
  std::string win_password;
  bool has_win_password = false;
  bool win_auto_unlock = false;
  std::string notes;
  bool is_favorite = false;
  bool online = false;
  // Telemetry / resources
  bool has_telemetry = false;
  std::string os_name;
  std::string app_version;
  std::string ip_local;
  std::string mac_address;
  std::string hostname;
  std::string logged_user;
  double cpu_percent = 0.0;
  int ram_percent = 0;
  int disk_percent = 0;
  int64_t ram_used_mb = 0;
  int64_t ram_total_mb = 0;
  double disk_used_gb = 0.0;
  double disk_total_gb = 0.0;
};

struct FolderInfo {
  int64_t id = 0;
  int64_t parent_id = 0;
  std::string name;
  std::string color;
  bool owned = false;
  std::string permission;  // "owner", "edit", "view"
  std::string owner_username;
  std::string owner_display_name;
  std::vector<ShareInfo> shares;
  std::vector<DeviceInfo> devices;
};

struct SavedScriptInfo {
  int64_t id = 0;
  std::string name;
  std::string description;
  std::string category = "Personalizado";
  std::string os_target = "all";
  std::string command_type;
  std::string command_text;
  bool is_builtin = false;
  bool enabled = true;
  int icon_kind = 0;
  std::string color_hex = "#0ea5e9";
  bool warn_confirm = false;
  int sort_order = 100;
  std::string preset_key;
};

struct RemoteCommandResultInfo {
  int64_t id = 0;
  std::string command_type;
  std::string command_arg;
  std::string status;  // pending, running, completed, failed
  std::string output;
  int exit_code = 0;
  int64_t created_at = 0;
};

struct WolResult {
  bool ok = false;
  std::string message;
  std::string error_code;
};

struct SavedSession {
  std::string server_host;
  int server_port = 9099;
  std::string token;
  UserInfo user;
};

struct ApiError {
  int http_status = 0;
  std::string code;
  std::string message;
};

struct LoginResponse {
  bool ok = false;
  bool requires_2fa = false;
  SavedSession session;
  ApiError error;
};

struct AddressBookResponse {
  bool ok = false;
  UserInfo user;
  std::vector<FolderInfo> folders;
  bool show_wol = true;
  ApiError error;
};

struct UserPreferences {
  bool ok = false;
  bool show_wol = true;
  bool has_app_settings = false;
  int theme_mode = 0;
  int language = 0;
  bool notify_device_status = false;
  bool save_remote_previews = true;
  bool show_recent_connections = true;
  bool ip_direct_enabled = false;
  bool deskhub_enabled = false;
  int video_codec = 1;
  bool desktop_realtime_rate_control = false;
  bool force_relay = false;
  bool clipboard_sync = true;
  bool use_remote_cursor = true;
  bool pause_video_when_minimized = true;
  bool swap_macos_ctrl_cmd = false;
  bool mute_local_audio = false;
  bool auto_record_sessions = false;
  bool auto_virtual_display = true;
  bool macos_immersive_fullscreen = true;
  bool trusted_devices_only = false;
  bool has_privacy_flags = false;
  bool privacy_on_connect = false;
  int privacy_mode = 0;
  int privacy_theme = 0;
  bool privacy_show_text = true;
  bool privacy_show_image = true;
  bool privacy_show_timer = true;
  bool privacy_show_technician = true;
  int privacy_image_opacity = 100;
  bool privacy_local_unlock = true;
  bool lock_on_disconnect = false;
  std::string privacy_custom_text;
  std::string privacy_custom_image_name;
  std::string privacy_custom_image_b64;
  int call_bg_mode = 0;
  std::string call_bg_image_name;
  std::string call_bg_image_b64;
  int wallpaper_mode = 0;  // 0 = normal, 1 = solid black, 2 = custom image
  std::string wallpaper_custom_image_name;
  std::string wallpaper_custom_image_b64;
};

struct TechniciansResponse {
  bool ok = false;
  std::vector<UserInfo> users;
  ApiError error;
};

struct MutationResponse {
  bool ok = false;
  int64_t created_id = 0;
  ApiError error;
};

struct RelayChatMessage {
  int64_t id = 0;
  std::string sender_id;
  std::string recipient_id;
  std::string sender_name;
  std::string text;
  int64_t created_at = 0;
};

struct ChatPollResponse {
  bool ok = false;
  std::vector<RelayChatMessage> messages;
  ApiError error;
};

std::optional<RelayChatMessage> SendChatRelay(
    const std::string& host, int port, const std::string& sender_id,
    const std::string& recipient_id, const std::string& sender_name,
    const std::string& text);
ChatPollResponse PollChatRelay(const std::string& host, int port,
                               const std::string& my_id,
                               const std::string& peer_id, int64_t since_id);

// Local 15-day chat history storage (auto-prunes entries older than 15 days).
std::vector<RelayChatMessage> LoadLocalChatHistory(
    const std::string& cache_path, const std::string& peer_id);
void SaveLocalChatHistory(const std::string& cache_path,
                          const std::string& peer_id,
                          const std::vector<RelayChatMessage>& messages);
void PruneAllExpiredChatHistory(const std::string& cache_path);

std::optional<SavedSession> LoadSession(const std::string& cache_path);
bool SaveSession(const std::string& cache_path, const SavedSession& session);
void ClearSession(const std::string& cache_path);

LoginResponse Login(const std::string& host, int port,
                    const std::string& username, const std::string& password,
                    const std::string& totp_code = "");
void Logout(const std::string& host, int port, const std::string& token);
std::optional<PublicBranding> FetchPublicBranding(const std::string& host, int port);
std::optional<PublicBranding> LoadCachedBranding(const std::string& cache_dir);
void SaveCachedBranding(const std::string& cache_dir, PublicBranding* b);

AddressBookResponse FetchAddressBook(const std::string& host, int port,
                                     const std::string& token);
TechniciansResponse FetchTechnicians(const std::string& host, int port,
                                     const std::string& token);

MutationResponse CreateFolder(const std::string& host, int port,
                              const std::string& token,
                              const std::string& name,
                              int64_t parent_id = 0);
MutationResponse RenameFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name);
MutationResponse UpdateFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name,
                              const std::string& color);
UserPreferences FetchUserPreferences(const std::string& host, int port,
                                     const std::string& token);
bool SaveUserPreferences(const std::string& host, int port,
                         const std::string& token,
                         const nlohmann::json& patch);

// Native standalone audio/video call signaling over /api/account/call/room/<room>
struct CallRoomEvent {
  int64_t seq = 0;
  std::string from_peer;
  std::string kind;
  nlohmann::json payload;
};
bool PostCallRoomSignal(const std::string& host, int port,
                        const std::string& room_id,
                        const std::string& peer_id,
                        const std::string& kind,
                        const nlohmann::json& payload);
std::vector<CallRoomEvent> PollCallRoomEvents(const std::string& host, int port,
                                              const std::string& room_id,
                                              const std::string& peer_id,
                                              int64_t since_seq,
                                              int64_t* out_seq);
MutationResponse DeleteFolder(const std::string& host, int port,
                              const std::string& token, int64_t folder_id);

std::vector<SavedScriptInfo> FetchSavedScripts(const std::string& host, int port,
                                               const std::string& token);
MutationResponse EnqueueRemoteCommand(const std::string& host, int port,
                                      const std::string& token,
                                      const std::string& device_id,
                                      const std::string& command_type,
                                      const std::string& command_arg);
std::vector<RemoteCommandResultInfo> FetchDeviceCommands(
    const std::string& host, int port, const std::string& token,
    const std::string& device_id);
WolResult TriggerWakeOnLan(const std::string& host, int port,
                           const std::string& token,
                           const std::string& device_id);

MutationResponse ShareFolder(const std::string& host, int port,
                             const std::string& token, int64_t folder_id,
                             const std::string& target_username,
                             const std::string& permission);
MutationResponse UnshareFolder(const std::string& host, int port,
                               const std::string& token, int64_t folder_id,
                               int64_t target_user_id);

MutationResponse CreateDevice(const std::string& host, int port,
                              const std::string& token, int64_t folder_id,
                              const std::string& name,
                              const std::string& device_id,
                              const std::string& password,
                              const std::string& notes,
                              const std::string& win_username = "",
                              const std::string& win_password = "",
                              bool win_auto_unlock = false);
MutationResponse UpdateDevice(const std::string& host, int port,
                              const std::string& token, int64_t device_row_id,
                              int64_t folder_id, const std::string& name,
                              const std::string& device_id,
                              const std::string& password, bool keep_password,
                              const std::string& notes,
                              const std::string& win_username = "",
                              const std::string& win_password = "",
                              bool keep_win_password = true,
                              bool win_auto_unlock = false,
                              bool send_win_fields = false);
MutationResponse DeleteDevice(const std::string& host, int port,
                              const std::string& token, int64_t device_row_id);
MutationResponse SetDeviceFavorite(const std::string& host, int port,
                                   const std::string& token,
                                   int64_t device_row_id, bool is_favorite);

std::string TranslateErrorSpanish(const ApiError& error);

struct SoporteRapidoRuntimeConfig {
  bool active = false;
  std::string token;
  std::string slug;
  std::string module_name;
  std::string window_title = "Mi QuickSupport";
  std::string title;
  std::string welcome;
  std::string accent_color = "#0284c7";
  std::string bg_color = "#ffffff";
  std::string text_color = "#1e293b";
  std::string logo_url;
  std::string website_url = "https://remoto.torobyte.com";
  bool allow_description = false;
  bool allow_chat = true;
  bool show_csat = false;
  bool disclaimer_enabled = false;
  std::string disclaimer_text;
  std::string technician;
};

SoporteRapidoRuntimeConfig LoadSoporteRapidoConfig(const std::string& exe_path);
bool LoadSavedSrLink(const std::string& cache_dir, SoporteRapidoRuntimeConfig* out);
void SaveSrLink(const std::string& cache_dir, const SoporteRapidoRuntimeConfig& cfg);
bool FetchSoporteRapidoPublicProfile(const std::string& host, int port,
                                     const std::string& slug,
                                     SoporteRapidoRuntimeConfig* out);
bool FetchSoporteRapidoPublicProfileByCode(const std::string& host, int port,
                                           const std::string& code,
                                           SoporteRapidoRuntimeConfig* out);
bool CheckinSoporteRapido(const std::string& host, int port,
                          const std::string& token,
                          const std::string& device_id,
                          const std::string& device_name,
                          const std::string& password,
                          const std::string& platform,
                          const std::string& description = "",
                          std::string* technician_name_out = nullptr,
                          std::string* folder_name_out = nullptr);

// Automatic Session Reports (billing & SLA audit)
std::string ReportSessionStart(const std::string& host, int port,
                               const std::string& token,
                               const std::string& device_id,
                               const std::string& device_name,
                               const std::string& folder_name,
                               bool view_only);
bool ReportSessionEnd(const std::string& host, int port,
                      const std::string& token,
                      const std::string& session_uid,
                      int64_t duration_seconds,
                      const std::string& notes = "");

// Lightweight Agent Telemetry & Headless Remote Commands
struct TelemetryPayload {
  std::string device_id;
  std::string hostname;
  std::string os_name;
  std::string os_version;
  std::string app_version;
  double cpu_percent = 0.0;
  int64_t ram_used_mb = 0;
  int64_t ram_total_mb = 0;
  double disk_used_gb = 0.0;
  double disk_total_gb = 0.0;
  int64_t uptime_seconds = 0;
  std::string logged_user;
  std::string ip_local;
  std::string mac_address;
  std::string subnet_broadcast;
};

struct PendingRemoteCommand {
  int64_t id = 0;
  std::string command_type;
  std::string command_arg;
  std::string requested_by;
};

std::vector<PendingRemoteCommand> SendTelemetryHeartbeat(
    const std::string& host, int port, const TelemetryPayload& payload);
std::vector<PendingRemoteCommand> WaitForPendingCommands(
    const std::string& host, int port, const std::string& device_id, int timeout_sec = 20);
bool ReportCommandResult(const std::string& host, int port,
                         int64_t command_id, const std::string& device_id,
                         const std::string& status, const std::string& output,
                         int exit_code);

// Non-blocking TCP reachability probe (used for automatic same-LAN IP detection).
bool ProbeTcpPort(const std::string& ip, int port, int timeout_ms = 180);

}  // namespace crossdesk::account

#endif  // CROSSDESK_GUI_FEATURES_ACCOUNT_CLIENT_H_
