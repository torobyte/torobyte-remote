package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONObject;

/** HTTPS client for Torobyte Remote synced technician address book (/api/account/*). */
final class AddressBookClient {
    static final class User {
        final long id;
        final String username;
        final String displayName;
        final String planName;
        final String role;
        User(long id, String username, String displayName) {
            this(id, username, displayName, "Pro", "technician");
        }
        User(long id, String username, String displayName, String planName) {
            this(id, username, displayName, planName, "technician");
        }
        User(long id, String username, String displayName, String planName, String role) {
            this.id = id;
            this.username = username == null ? "" : username;
            this.displayName = displayName == null ? "" : displayName;
            this.planName = (planName == null || planName.trim().isEmpty()) ? "Pro" : planName.trim();
            this.role = (role == null || role.trim().isEmpty()) ? "technician" : role.trim();
        }
        String label() {
            return displayName.isEmpty() ? username : displayName + " (@" + username + ")";
        }
        String planLabel() {
            boolean lifetime = planName.equalsIgnoreCase("De por vida");
            return (lifetime ? "★ Plan " : "Plan ") + planName;
        }
        String roleLabel() {
            switch (role) {
                case "super_admin": return "Super Admin";
                case "company_admin": return "Admin Empresa";
                case "viewer": return "Solo ver";
                default: return "Técnico";
            }
        }
    }

    static final class Share {
        final long userId;
        final String username;
        final String displayName;
        final String permission;
        Share(long userId, String username, String displayName, String permission) {
            this.userId = userId;
            this.username = username == null ? "" : username;
            this.displayName = displayName == null ? "" : displayName;
            this.permission = permission == null ? "view" : permission;
        }
    }

    static final class ChatMessage {
        final long id;
        final String senderName;
        final String text;
        final boolean fromTech;
        final long createdAt;
        ChatMessage(long id, String senderName, String text, boolean fromTech, long createdAt) {
            this.id = id;
            this.senderName = senderName == null ? "" : senderName;
            this.text = text == null ? "" : text;
            this.fromTech = fromTech;
            this.createdAt = createdAt;
        }
    }

    static final class SavedScript {
        final long id;
        final String name;
        final String commandType;
        final String commandText;
        SavedScript(long id, String name, String commandType, String commandText) {
            this.id = id;
            this.name = name == null ? "" : name;
            this.commandType = commandType == null ? "powershell" : commandType;
            this.commandText = commandText == null ? "" : commandText;
        }
    }

    static final class CommandResult {
        final boolean ok;
        final String status;
        final String output;
        CommandResult(boolean ok, String status, String output) {
            this.ok = ok;
            this.status = status == null ? "" : status;
            this.output = output == null ? "" : output;
        }
    }

    static final class Device {
        final long id;
        final long folderId;
        final String folderName;
        final String name;
        final String deviceId;
        final String password;
        final boolean hasPassword;
        final boolean online;
        boolean isFavorite;
        final String notes;
        final boolean canEdit;
        final String osName;
        final String appVersion;
        final String macAddress;
        final String ipLocal;
        final int cpuPercent;
        final int ramPercent;
        final int diskPercent;
        Device(long id, long folderId, String folderName, String name, String deviceId,
               String password, boolean hasPassword, boolean online, boolean isFavorite,
               String notes, boolean canEdit) {
            this(id, folderId, folderName, name, deviceId, password, hasPassword, online,
                    isFavorite, notes, canEdit, "", "", "", "", -1, -1, -1);
        }
        Device(long id, long folderId, String folderName, String name, String deviceId,
               String password, boolean hasPassword, boolean online, boolean isFavorite,
               String notes, boolean canEdit, String osName, String appVersion,
               String macAddress, String ipLocal, int cpuPercent, int ramPercent, int diskPercent) {
            this.id = id;
            this.folderId = folderId;
            this.folderName = folderName == null ? "" : folderName;
            this.name = name == null ? "" : name;
            this.deviceId = deviceId == null ? "" : deviceId;
            this.password = password == null ? "" : password;
            this.hasPassword = hasPassword;
            this.online = online;
            this.isFavorite = isFavorite;
            this.notes = notes == null ? "" : notes;
            this.canEdit = canEdit;
            this.osName = osName == null ? "" : osName;
            this.appVersion = appVersion == null ? "" : appVersion;
            this.macAddress = macAddress == null ? "" : macAddress;
            this.ipLocal = ipLocal == null ? "" : ipLocal;
            this.cpuPercent = cpuPercent;
            this.ramPercent = ramPercent;
            this.diskPercent = diskPercent;
        }
    }

    static final class Folder {
        final long id;
        final long parentId;
        final String name;
        final boolean owned;
        final String permission;
        final String ownerUsername;
        final String ownerDisplayName;
        final List<Device> devices;
        final List<Share> shares;
        Folder(long id, long parentId, String name, boolean owned, String permission,
               String ownerUsername, String ownerDisplayName,
               List<Device> devices, List<Share> shares) {
            this.id = id;
            this.parentId = parentId;
            this.name = name == null ? "" : name;
            this.owned = owned;
            this.permission = permission == null ? "view" : permission;
            this.ownerUsername = ownerUsername == null ? "" : ownerUsername;
            this.ownerDisplayName = ownerDisplayName == null ? "" : ownerDisplayName;
            this.devices = devices;
            this.shares = shares;
        }
        boolean canEdit() { return owned || "edit".equals(permission); }
        int onlineCount() {
            int count = 0;
            for (Device d : devices) if (d.online) count++;
            return count;
        }
    }

    static final class Snapshot {
        final User user;
        final List<Folder> folders;
        final List<User> technicians;
        Snapshot(User user, List<Folder> folders, List<User> technicians) {
            this.user = user;
            this.folders = folders;
            this.technicians = technicians;
        }
    }

    interface Callback<T> {
        void onSuccess(T result);
        void onError(String message, boolean unauthorized);
    }

    private final SecretStore secrets;
    private final SharedPreferences prefs;
    private final ExecutorService executor = Executors.newSingleThreadExecutor();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private volatile String host;
    private volatile int port;
    private volatile String token = "";
    private volatile User currentUser;
    private volatile List<Folder> cachedFolders = new ArrayList<>();
    private volatile boolean lastLoginRequired2FA = false;

    boolean lastLoginRequired2FA() { return lastLoginRequired2FA; }
    List<Folder> getCachedFolders() { return cachedFolders; }
    List<Device> getFavoriteDevices() {
        List<Device> favs = new ArrayList<>();
        for (Folder f : cachedFolders) {
            for (Device d : f.devices) {
                if (d.isFavorite) favs.add(d);
            }
        }
        return favs;
    }

    AddressBookClient(Context context, String host, int port) {
        this.secrets = new SecretStore(context);
        this.prefs = context.getSharedPreferences("addressbook", Context.MODE_PRIVATE);
        setServer(host, port);
    }

    void setServer(String host, int port) {
        this.host = (host == null || host.trim().isEmpty()) ? "remoto.torobyte.com" : host.trim();
        this.port = port > 0 ? port : 9099;
        loadSession();
    }

    private String serverScope() { return host + ":" + port; }
    private String tokenKey() { return "account_token:" + serverScope(); }

    private void loadSession() {
        String savedToken = "";
        try {
            savedToken = secrets.get(tokenKey());
        } catch (Exception ignored) {
            secrets.remove(tokenKey());
        }
        this.token = savedToken == null ? "" : savedToken;
        if (this.token.isEmpty()) {
            this.currentUser = null;
        } else {
            String username = prefs.getString("user:" + serverScope(), "");
            String display = prefs.getString("display:" + serverScope(), "");
            String plan = prefs.getString("plan:" + serverScope(), "Pro");
            String role = prefs.getString("role:" + serverScope(), "technician");
            long uid = prefs.getLong("uid:" + serverScope(), 0);
            this.currentUser = username.isEmpty() ? null : new User(uid, username, display, plan, role);
        }
    }

    private void saveSession(String newToken, User user) {
        this.token = newToken == null ? "" : newToken;
        this.currentUser = user;
        if (this.token.isEmpty()) {
            this.cachedFolders = new ArrayList<>();
            secrets.remove(tokenKey());
            prefs.edit()
                    .remove("user:" + serverScope())
                    .remove("display:" + serverScope())
                    .remove("plan:" + serverScope())
                    .remove("role:" + serverScope())
                    .remove("uid:" + serverScope())
                    .apply();
            return;
        }
        try {
            secrets.put(tokenKey(), this.token);
        } catch (Exception ignored) {}
        if (user != null) {
            prefs.edit()
                    .putString("user:" + serverScope(), user.username)
                    .putString("display:" + serverScope(), user.displayName)
                    .putString("plan:" + serverScope(), user.planName)
                    .putString("role:" + serverScope(), user.role)
                    .putLong("uid:" + serverScope(), user.id)
                    .apply();
        }
    }

    boolean isLoggedIn() { return token != null && !token.isEmpty(); }
    User getCurrentUser() { return currentUser; }
    String getHost() { return host; }

    void login(String username, String password, Callback<User> cb) {
        login(username, password, "", cb);
    }

    void login(String username, String password, String totpCode, Callback<User> cb) {
        lastLoginRequired2FA = false;
        executor.execute(() -> {
            try {
                JSONObject body = new JSONObject();
                body.put("username", username.trim());
                body.put("password", password);
                if (totpCode != null && !totpCode.trim().isEmpty()) {
                    body.put("totp_code", totpCode.trim());
                }
                ApiResult res = request("POST", "/api/account/login", body.toString(), false);
                if (!res.ok) {
                    if (res.json.optBoolean("requires_2fa", false)
                            || "2fa_required".equals(res.errorCode)
                            || "invalid_2fa_code".equals(res.errorCode)) {
                        lastLoginRequired2FA = true;
                    }
                    postError(cb, translateError(res.errorCode), false);
                    return;
                }
                String tok = res.json.optString("token", "");
                JSONObject u = res.json.optJSONObject("user");
                User user = u == null ? new User(0, username.trim(), "", "Pro", "technician")
                        : new User(u.optLong("id", 0), u.optString("username", username.trim()),
                                u.optString("display_name", ""), u.optString("plan_name", "Pro"),
                                u.optString("role", "technician"));
                if (tok.isEmpty()) {
                    postError(cb, translateError("invalid_credentials"), false);
                    return;
                }
                saveSession(tok, user);
                mainHandler.post(() -> cb.onSuccess(user));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    void logout(Runnable done) {
        final String currentToken = this.token;
        saveSession("", null);
        executor.execute(() -> {
            if (currentToken != null && !currentToken.isEmpty()) {
                try {
                    requestWithToken("POST", "/api/account/logout", "{}", currentToken);
                } catch (Exception ignored) {}
            }
            if (done != null) mainHandler.post(done);
        });
    }

    void fetchAll(Callback<Snapshot> cb) {
        executor.execute(() -> {
            try {
                ApiResult ab = request("GET", "/api/account/addressbook", null, true);
                if (!ab.ok) {
                    boolean revoked = (ab.status == 401 && "unauthorized".equals(ab.errorCode))
                            || (ab.status == 403 && ("account_disabled".equals(ab.errorCode) || "plan_expired".equals(ab.errorCode)));
                    if (revoked) saveSession("", null);
                    postError(cb, translateError(ab.errorCode), revoked);
                    return;
                }
                User user = currentUser;
                JSONObject u = ab.json.optJSONObject("user");
                if (u != null) {
                    user = new User(u.optLong("id", 0), u.optString("username", ""),
                            u.optString("display_name", ""), u.optString("plan_name", "Pro"),
                            u.optString("role", "technician"));
                    saveSession(this.token, user);
                }
                List<Folder> folders = parseFolders(ab.json.optJSONArray("folders"));
                cachedFolders = folders;

                List<User> techs = new ArrayList<>();
                try {
                    ApiResult usersRes = request("GET", "/api/account/users", null, true);
                    if (usersRes.ok) {
                        JSONArray arr = usersRes.json.optJSONArray("users");
                        if (arr != null) {
                            for (int i = 0; i < arr.length(); i++) {
                                JSONObject item = arr.optJSONObject(i);
                                if (item == null) continue;
                                techs.add(new User(item.optLong("id", 0),
                                        item.optString("username", ""),
                                        item.optString("display_name", "")));
                            }
                        }
                    }
                } catch (Exception ignored) {}

                final Snapshot snapshot = new Snapshot(user, folders, techs);
                mainHandler.post(() -> cb.onSuccess(snapshot));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    void createFolder(String name, Callback<Long> cb) {
        createFolder(name, 0L, cb);
    }

    void createFolder(String name, long parentId, Callback<Long> cb) {
        executor.execute(() -> {
            try {
                JSONObject body = new JSONObject();
                body.put("name", name.trim());
                if (parentId > 0) body.put("parent_id", parentId);
                ApiResult res = request("POST", "/api/account/folders", body.toString(), true);
                if (!res.ok) {
                    if (res.status == 401) saveSession("", null);
                    postError(cb, translateError(res.errorCode), res.status == 401);
                    return;
                }
                long id = res.json.optLong("id", 0);
                mainHandler.post(() -> cb.onSuccess(id));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    String getHost() { return host; }

    void fetchScripts(Callback<List<SavedScript>> cb) {
        executor.execute(() -> {
            try {
                ApiResult res = request("GET", "/api/account/scripts", null, true);
                if (!res.ok) { postError(cb, translateError(res.errorCode), res.status == 401); return; }
                List<SavedScript> list = new ArrayList<>();
                JSONArray arr = res.json.optJSONArray("scripts");
                if (arr != null) {
                    for (int i = 0; i < arr.length(); i++) {
                        JSONObject s = arr.optJSONObject(i);
                        if (s == null) continue;
                        list.add(new SavedScript(s.optLong("id", 0), s.optString("name", ""),
                                s.optString("command_type", "powershell"), s.optString("command_text", "")));
                    }
                }
                mainHandler.post(() -> cb.onSuccess(list));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    void runRemoteCommandAndWait(String deviceId, String commandType, String commandArg, Callback<CommandResult> cb) {
        new Thread(() -> {
            try {
                String dev9 = deviceId == null ? "" : deviceId.replaceAll("[^0-9]", "");
                JSONObject body = new JSONObject();
                body.put("command_type", commandType);
                body.put("command_arg", commandArg == null ? "" : commandArg);
                ApiResult enq = request("POST", "/api/account/devices/" + dev9 + "/commands", body.toString(), true);
                if (!enq.ok) {
                    postError(cb, translateError(enq.errorCode), enq.status == 401);
                    return;
                }
                long cid = enq.json.optJSONObject("command") != null
                        ? enq.json.optJSONObject("command").optLong("id", 0)
                        : enq.json.optLong("id", 0);
                for (int attempt = 0; attempt < 40; attempt++) {
                    Thread.sleep(800);
                    ApiResult poll = request("GET", "/api/account/devices/" + dev9 + "/commands", null, true);
                    if (!poll.ok) continue;
                    JSONArray cmds = poll.json.optJSONArray("commands");
                    if (cmds == null) continue;
                    for (int i = 0; i < cmds.length(); i++) {
                        JSONObject c = cmds.optJSONObject(i);
                        if (c == null || c.optLong("id", 0) != cid) continue;
                        String st = c.optString("status", "");
                        if ("completed".equals(st) || "failed".equals(st)) {
                            CommandResult r = new CommandResult("completed".equals(st), st, c.optString("output", ""));
                            mainHandler.post(() -> cb.onSuccess(r));
                            return;
                        }
                    }
                }
                postError(cb, "Tiempo de espera agotado: el equipo remoto no respondió.", false);
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        }, "TorobyteRemoteCmd").start();
    }

    void triggerWakeOnLan(String deviceId, Callback<String> cb) {
        executor.execute(() -> {
            try {
                String dev9 = deviceId == null ? "" : deviceId.replaceAll("[^0-9]", "");
                ApiResult res = request("POST", "/api/account/devices/" + dev9 + "/wol", "{}", true);
                if (!res.ok) {
                    String msg = "no_online_lan_bridge".equals(res.errorCode)
                            ? "No hay otro equipo en línea en esta empresa para actuar como puente Wake-on-LAN."
                            : translateError(res.errorCode);
                    postError(cb, msg, res.status == 401);
                    return;
                }
                String msg = "Paquete Wake-on-LAN enviado a " + res.json.optString("mac_address", "")
                        + " vía " + res.json.optString("bridge_device_name", "puente LAN") + ".";
                mainHandler.post(() -> cb.onSuccess(msg));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    void renameFolder(long folderId, String name, Callback<Boolean> cb) {
        postJson("/api/account/folders/" + folderId + "/rename", jsonOf("name", name.trim()), cb);
    }

    void deleteFolder(long folderId, Callback<Boolean> cb) {
        postJson("/api/account/folders/" + folderId + "/delete", "{}", cb);
    }

    void addShare(long folderId, String username, String permission, Callback<Boolean> cb) {
        try {
            JSONObject body = new JSONObject();
            body.put("username", username.trim());
            body.put("permission", permission);
            postJson("/api/account/folders/" + folderId + "/shares", body.toString(), cb);
        } catch (Exception e) {
            postError(cb, translateError("error"), false);
        }
    }

    void removeShare(long folderId, long userId, Callback<Boolean> cb) {
        postJson("/api/account/folders/" + folderId + "/shares/" + userId + "/delete", "{}", cb);
    }

    void saveDevice(long rowId, long folderId, String name, String deviceId,
                    String password, boolean keepPassword, String notes, Callback<Boolean> cb) {
        try {
            JSONObject body = new JSONObject();
            body.put("folder_id", folderId);
            body.put("name", name.trim());
            body.put("device_id", deviceId.replaceAll("[^0-9]", ""));
            body.put("password", password == null ? "" : password);
            body.put("keep_password", keepPassword);
            body.put("notes", notes == null ? "" : notes.trim());
            String path = rowId > 0 ? "/api/account/devices/" + rowId + "/update" : "/api/account/devices";
            postJson(path, body.toString(), cb);
        } catch (Exception e) {
            postError(cb, translateError("error"), false);
        }
    }

    void deleteDevice(long rowId, Callback<Boolean> cb) {
        postJson("/api/account/devices/" + rowId + "/delete", "{}", cb);
    }

    void setDeviceFavorite(long rowId, String deviceId, boolean favorite, Callback<Boolean> cb) {
        if (deviceId != null && !deviceId.isEmpty()) {
            prefs.edit().putBoolean("fav:" + deviceId, favorite).apply();
        }
        try {
            JSONObject body = new JSONObject();
            body.put("is_favorite", favorite);
            postJson("/api/account/devices/" + rowId + "/favorite", body.toString(), cb);
        } catch (Exception e) {
            postError(cb, translateError("error"), false);
        }
    }

    void fetchChatHistory(String deviceId, Callback<List<ChatMessage>> cb) {
        final String d9 = deviceId == null ? "" : deviceId.replaceAll("[^0-9]", "");
        executor.execute(() -> {
            try {
                ApiResult res = request("GET", "/api/account/chat/" + d9, null, true);
                if (!res.ok) {
                    postError(cb, translateError(res.errorCode), res.status == 401);
                    return;
                }
                List<ChatMessage> list = new ArrayList<>();
                JSONArray arr = res.json.optJSONArray("messages");
                if (arr != null) {
                    for (int i = 0; i < arr.length(); i++) {
                        JSONObject m = arr.optJSONObject(i);
                        if (m == null) continue;
                        list.add(new ChatMessage(
                                m.optLong("id", 0),
                                m.optString("sender_name", ""),
                                m.optString("text", m.optString("message", "")),
                                "technician".equals(m.optString("sender_role", ""))
                                        || m.optBoolean("from_tech", false),
                                m.optLong("created_at", 0)));
                    }
                }
                mainHandler.post(() -> cb.onSuccess(list));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    void sendChatMessage(String deviceId, String text, Callback<Boolean> cb) {
        final String d9 = deviceId == null ? "" : deviceId.replaceAll("[^0-9]", "");
        try {
            JSONObject body = new JSONObject();
            body.put("text", text);
            body.put("message", text);
            body.put("sender_role", "technician");
            if (currentUser != null) {
                body.put("sender_name", currentUser.displayName.isEmpty()
                        ? currentUser.username : currentUser.displayName);
            }
            postJson("/api/account/chat/" + d9 + "/send", body.toString(), cb);
        } catch (Exception e) {
            postError(cb, translateError("error"), false);
        }
    }

    private void postJson(String path, String jsonBody, Callback<Boolean> cb) {
        executor.execute(() -> {
            try {
                ApiResult res = request("POST", path, jsonBody, true);
                if (!res.ok) {
                    if (res.status == 401) saveSession("", null);
                    postError(cb, translateError(res.errorCode), res.status == 401);
                    return;
                }
                mainHandler.post(() -> cb.onSuccess(true));
            } catch (Exception e) {
                postError(cb, networkErrorMessage(), false);
            }
        });
    }

    private static String jsonOf(String key, String value) {
        try {
            return new JSONObject().put(key, value).toString();
        } catch (Exception e) {
            return "{}";
        }
    }

    private <T> void postError(Callback<T> cb, String message, boolean unauthorized) {
        mainHandler.post(() -> cb.onError(message, unauthorized));
    }

    private List<Folder> parseFolders(JSONArray arr) {
        List<Folder> folders = new ArrayList<>();
        if (arr == null) return folders;
        for (int i = 0; i < arr.length(); i++) {
            JSONObject f = arr.optJSONObject(i);
            if (f == null) continue;
            long fid = f.optLong("id", 0);
            String fname = f.optString("name", "");
            boolean owned = f.optBoolean("owned", false);
            String perm = f.optString("permission", owned ? "edit" : "view");
            boolean canEdit = owned || "edit".equals(perm);
            List<Device> devices = new ArrayList<>();
            JSONArray dArr = f.optJSONArray("devices");
            if (dArr != null) {
                for (int j = 0; j < dArr.length(); j++) {
                    JSONObject d = dArr.optJSONObject(j);
                    if (d == null) continue;
                    String devId = d.optString("device_id", "");
                    boolean fav = d.optBoolean("is_favorite", false)
                            || prefs.getBoolean("fav:" + devId, false);
                    JSONObject tel = d.optJSONObject("telemetry");
                    String osName = tel != null ? tel.optString("os_name", "") : "";
                    String appVer = tel != null ? tel.optString("app_version", "").replaceFirst("^[vV]+", "") : "";
                    String macAddr = tel != null ? tel.optString("mac_address", "") : "";
                    String ipLoc = tel != null ? tel.optString("ip_local", "") : "";
                    int cpuPct = tel != null ? (int) Math.round(tel.optDouble("cpu_percent", -1)) : -1;
                    int ramPct = -1;
                    int diskPct = -1;
                    if (tel != null) {
                        long rt = tel.optLong("ram_total_mb", 0);
                        long ru = tel.optLong("ram_used_mb", 0);
                        if (rt > 0) ramPct = (int) Math.round((ru * 100.0) / rt);
                        double dt = tel.optDouble("disk_total_gb", 0);
                        double du = tel.optDouble("disk_used_gb", 0);
                        if (dt > 0) diskPct = (int) Math.round((du * 100.0) / dt);
                    }
                    devices.add(new Device(
                            d.optLong("id", 0),
                            d.optLong("folder_id", fid),
                            fname,
                            d.optString("name", ""),
                            devId,
                            d.optString("password", ""),
                            d.optBoolean("has_password", false),
                            d.optBoolean("online", false),
                            fav,
                            d.optString("notes", ""),
                            canEdit,
                            osName,
                            appVer,
                            macAddr,
                            ipLoc,
                            cpuPct,
                            ramPct,
                            diskPct));
                }
            }
            List<Share> shares = new ArrayList<>();
            JSONArray sArr = f.optJSONArray("shares");
            if (sArr != null) {
                for (int j = 0; j < sArr.length(); j++) {
                    JSONObject s = sArr.optJSONObject(j);
                    if (s == null) continue;
                    shares.add(new Share(
                            s.optLong("user_id", 0),
                            s.optString("username", ""),
                            s.optString("display_name", ""),
                            s.optString("permission", "view")));
                }
            }
            folders.add(new Folder(fid, f.optLong("parent_id", 0), fname, owned, perm,
                    f.optString("owner_username", ""),
                    f.optString("owner_display_name", ""),
                    devices, shares));
        }
        return folders;
    }

    private static final class ApiResult {
        final boolean ok;
        final int status;
        final JSONObject json;
        final String errorCode;
        ApiResult(boolean ok, int status, JSONObject json, String errorCode) {
            this.ok = ok;
            this.status = status;
            this.json = json;
            this.errorCode = errorCode;
        }
    }

    private ApiResult request(String method, String path, String body, boolean auth) throws Exception {
        return requestWithToken(method, path, body, auth ? this.token : "");
    }

    private ApiResult requestWithToken(String method, String path, String body, String authToken) throws Exception {
        String primaryUrl = "https://" + host + path;
        try {
            return executeHttp(primaryUrl, method, body, authToken);
        } catch (Exception primaryError) {
            if (port > 0 && port != 443) {
                String fallbackUrl = "https://" + host + ":" + port + path;
                return executeHttp(fallbackUrl, method, body, authToken);
            }
            throw primaryError;
        }
    }

    private ApiResult executeHttp(String urlStr, String method, String body, String authToken) throws Exception {
        HttpURLConnection conn = (HttpURLConnection) new URL(urlStr).openConnection();
        conn.setRequestMethod(method);
        conn.setConnectTimeout(10000);
        conn.setReadTimeout(15000);
        conn.setUseCaches(false);
        conn.setRequestProperty("Accept", "application/json");
        if (authToken != null && !authToken.isEmpty()) {
            conn.setRequestProperty("Authorization", "Bearer " + authToken);
        }
        if (body != null) {
            conn.setDoOutput(true);
            conn.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            byte[] bytes = body.getBytes(StandardCharsets.UTF_8);
            try (OutputStream out = conn.getOutputStream()) {
                out.write(bytes);
            }
        }
        int status = conn.getResponseCode();
        InputStream stream = status >= 200 && status < 300 ? conn.getInputStream() : conn.getErrorStream();
        StringBuilder sb = new StringBuilder();
        if (stream != null) {
            try (BufferedReader reader = new BufferedReader(new InputStreamReader(stream, StandardCharsets.UTF_8))) {
                String line;
                while ((line = reader.readLine()) != null) sb.append(line);
            }
        }
        conn.disconnect();
        JSONObject json = new JSONObject();
        try {
            if (sb.length() > 0) json = new JSONObject(sb.toString());
        } catch (Exception ignored) {}
        boolean ok = status >= 200 && status < 300;
        String err = json.optString("error", status == 401 ? "unauthorized" : "http_" + status);
        return new ApiResult(ok, status, json, err);
    }

    private static String networkErrorMessage() {
        return L10n.isEnglish()
                ? "Could not connect to the server. Check your internet connection."
                : "No se pudo conectar con el servidor. Verifica tu conexión a internet.";
    }

    private static String translateError(String code) {
        if (L10n.isEnglish()) {
            switch (code == null ? "" : code) {
                case "invalid_credentials": return "Invalid username or password.";
                case "2fa_required": return "Enter the 6-digit code from your Authenticator app (2FA).";
                case "invalid_2fa_code": return "Invalid or expired 2FA code.";
                case "plan_expired": return "Your license expired. Contact the administrator.";
                case "account_disabled": return "This account is disabled.";
                case "too_many_attempts": return "Too many failed attempts. Please wait a few minutes.";
                case "unauthorized": return "Your session expired. Please sign in again.";
                case "forbidden": return "You do not have permission to edit this company.";
                case "user_not_found": return "No active technician was found with that username.";
                case "cannot_share_with_self": return "You cannot share a company with yourself.";
                case "invalid_folder_name": return "Enter a valid company name.";
                case "invalid_device_name": return "Enter a valid device name.";
                case "invalid_device_id": return "The device ID must have 9 digits.";
                case "invalid_device_password": return "Password can be up to 32 characters.";
                default: return "Operation failed (" + code + ").";
            }
        }
        switch (code == null ? "" : code) {
            case "invalid_credentials": return "Usuario o contraseña incorrectos.";
            case "2fa_required": return "Ingresa el código de 6 dígitos de tu app Authenticator (2FA).";
            case "invalid_2fa_code": return "Código 2FA incorrecto o vencido.";
            case "plan_expired": return "Tu licencia venció. Contacta al administrador.";
            case "account_disabled": return "Esta cuenta está deshabilitada.";
            case "too_many_attempts": return "Demasiados intentos fallidos. Espera unos minutos.";
            case "unauthorized": return "Tu sesión expiró. Vuelve a iniciar sesión.";
            case "forbidden": return "No tienes permisos para modificar esta empresa.";
            case "user_not_found": return "No se encontró un técnico activo con ese usuario.";
            case "cannot_share_with_self": return "No puedes compartir una empresa contigo mismo.";
            case "invalid_folder_name": return "Ingresa un nombre válido para la empresa.";
            case "invalid_device_name": return "Ingresa un nombre válido para el equipo.";
            case "invalid_device_id": return "El ID del equipo debe tener 9 dígitos.";
            case "invalid_device_password": return "La contraseña del equipo puede tener hasta 32 caracteres.";
            default: return "No se pudo completar la operación (" + code + ").";
        }
    }
}
