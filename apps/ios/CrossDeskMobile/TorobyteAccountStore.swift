import Foundation
import Combine
import UIKit

struct TorobyteUser: Codable, Equatable {
    let id: Int64
    let username: String
    let displayName: String
    let role: String
    let totpEnabled: Bool
    let companyName: String
    let planName: String
    let maxDevices: Int64
    let expiresAt: Int64

    enum CodingKeys: String, CodingKey {
        case id, username, role
        case displayName = "display_name"
        case totpEnabled = "totp_enabled"
        case companyName = "company_name"
        case planName = "plan_name"
        case maxDevices = "max_devices"
        case expiresAt = "expires_at"
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decodeIfPresent(Int64.self, forKey: .id) ?? 0
        username = try c.decodeIfPresent(String.self, forKey: .username) ?? ""
        displayName = try c.decodeIfPresent(String.self, forKey: .displayName) ?? username
        role = try c.decodeIfPresent(String.self, forKey: .role) ?? "technician"
        totpEnabled = try c.decodeIfPresent(Bool.self, forKey: .totpEnabled) ?? false
        companyName = try c.decodeIfPresent(String.self, forKey: .companyName) ?? ""
        let rawPlan = try c.decodeIfPresent(String.self, forKey: .planName) ?? "Pro"
        planName = rawPlan.isEmpty ? "Pro" : rawPlan
        maxDevices = try c.decodeIfPresent(Int64.self, forKey: .maxDevices) ?? 0
        expiresAt = try c.decodeIfPresent(Int64.self, forKey: .expiresAt) ?? 0
    }

    var roleDisplayName: String {
        switch role {
        case "super_admin": return "Super Admin"
        case "company_admin": return "Admin Empresa"
        case "viewer": return "Solo ver"
        default: return "Técnico"
        }
    }
}

struct TorobyteDeviceTelemetry: Codable, Equatable {
    let osName: String?
    let osVersion: String?
    let appVersion: String?
    let ipLocal: String?
    let macAddress: String?
    let cpuPercent: Double?
    let ramUsedMb: Int64?
    let ramTotalMb: Int64?
    let diskUsedGb: Double?
    let diskTotalGb: Double?

    enum CodingKeys: String, CodingKey {
        case osName = "os_name"
        case osVersion = "os_version"
        case appVersion = "app_version"
        case ipLocal = "ip_local"
        case macAddress = "mac_address"
        case cpuPercent = "cpu_percent"
        case ramUsedMb = "ram_used_mb"
        case ramTotalMb = "ram_total_mb"
        case diskUsedGb = "disk_used_gb"
        case diskTotalGb = "disk_total_gb"
    }
}

struct TorobyteSavedScript: Codable, Identifiable, Equatable {
    let id: Int64
    let name: String
    let commandType: String
    let commandText: String

    enum CodingKeys: String, CodingKey {
        case id, name
        case commandType = "command_type"
        case commandText = "command_text"
    }
}

struct TorobyteRemoteFileEntry: Codable, Identifiable, Equatable {
    let name: String
    let fullPath: String
    let isDir: Bool
    let size: Int64
    var id: String { fullPath }

    enum CodingKeys: String, CodingKey {
        case name, size
        case fullPath = "full_path"
        case isDir = "is_dir"
    }
}

struct TorobyteSavedDevice: Codable, Identifiable, Equatable {
    let id: Int64
    let folderId: Int64
    let name: String
    let deviceId: String
    let password: String
    let hasPassword: Bool
    let notes: String
    var isFavorite: Bool
    let isCritical: Bool
    let alertOfflineMinutes: Int
    let online: Bool
    let telemetry: TorobyteDeviceTelemetry?

    enum CodingKeys: String, CodingKey {
        case id, name, password, notes, online, telemetry
        case folderId = "folder_id"
        case deviceId = "device_id"
        case hasPassword = "has_password"
        case isFavorite = "is_favorite"
        case isCritical = "is_critical"
        case alertOfflineMinutes = "alert_offline_minutes"
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decodeIfPresent(Int64.self, forKey: .id) ?? 0
        folderId = try c.decodeIfPresent(Int64.self, forKey: .folderId) ?? 0
        name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
        deviceId = try c.decodeIfPresent(String.self, forKey: .deviceId) ?? ""
        password = try c.decodeIfPresent(String.self, forKey: .password) ?? ""
        hasPassword = try c.decodeIfPresent(Bool.self, forKey: .hasPassword) ?? !password.isEmpty
        notes = try c.decodeIfPresent(String.self, forKey: .notes) ?? ""
        isFavorite = try c.decodeIfPresent(Bool.self, forKey: .isFavorite) ?? false
        isCritical = try c.decodeIfPresent(Bool.self, forKey: .isCritical) ?? false
        alertOfflineMinutes = try c.decodeIfPresent(Int.self, forKey: .alertOfflineMinutes) ?? 5
        online = try c.decodeIfPresent(Bool.self, forKey: .online) ?? false
        telemetry = try c.decodeIfPresent(TorobyteDeviceTelemetry.self, forKey: .telemetry)
    }

    var formattedId: String {
        let d = deviceId.filter(\.isNumber)
        guard d.count == 9 else { return deviceId }
        let a = d.prefix(3)
        let b = d.dropFirst(3).prefix(3)
        let c = d.suffix(3)
        return "\(a) \(b) \(c)"
    }
}

struct TorobyteFolder: Codable, Identifiable, Equatable {
    let id: Int64
    let parentId: Int64
    let name: String
    let owned: Bool
    let permission: String
    let ownerUsername: String
    let ownerDisplayName: String
    var devices: [TorobyteSavedDevice]

    enum CodingKeys: String, CodingKey {
        case id, name, owned, permission, devices
        case parentId = "parent_id"
        case ownerUsername = "owner_username"
        case ownerDisplayName = "owner_display_name"
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decodeIfPresent(Int64.self, forKey: .id) ?? 0
        parentId = try c.decodeIfPresent(Int64.self, forKey: .parentId) ?? 0
        name = try c.decodeIfPresent(String.self, forKey: .name) ?? ""
        owned = try c.decodeIfPresent(Bool.self, forKey: .owned) ?? false
        permission = try c.decodeIfPresent(String.self, forKey: .permission) ?? "view"
        ownerUsername = try c.decodeIfPresent(String.self, forKey: .ownerUsername) ?? ""
        ownerDisplayName = try c.decodeIfPresent(String.self, forKey: .ownerDisplayName) ?? ""
        devices = try c.decodeIfPresent([TorobyteSavedDevice].self, forKey: .devices) ?? []
    }
}

private struct StoredAccountSession: Codable {
    let token: String
    let user: TorobyteUser
}

private struct LoginApiResponse: Codable {
    let token: String?
    let user: TorobyteUser?
    let error: String?
    let requires2fa: Bool?

    enum CodingKeys: String, CodingKey {
        case token, user, error
        case requires2fa = "requires_2fa"
    }
}

private struct AddressBookApiResponse: Codable {
    let user: TorobyteUser?
    let folders: [TorobyteFolder]?
    let error: String?
}

private final class RoleBox: @unchecked Sendable {
    private let lock = NSLock()
    private var value: String = "technician"

    func set(_ role: String) {
        lock.lock()
        value = role
        lock.unlock()
    }

    func get() -> String {
        lock.lock()
        defer { lock.unlock() }
        return value
    }
}

@MainActor
final class TorobyteAccountStore: ObservableObject {
    private static let storageKey = "torobyte.ios.account.session.v1"
    private let baseURL = "https://remoto.torobyte.com:9099"

    @Published private(set) var token: String = ""
    @Published private(set) var user: TorobyteUser? {
        didSet {
            roleBox.set(user?.role ?? "technician")
        }
    }
    @Published private(set) var folders: [TorobyteFolder] = []
    @Published var isBusy = false
    @Published var errorMessage: String?
    @Published var requires2FA = false
    @Published var brandLogoImage: UIImage?
    @Published var brandMascotImage: UIImage?
    @Published var brandPrimaryHex: String = "#0284c7"
    @Published var brandAccentHex: String = "#0b224b"

    private let roleBox = RoleBox()

    nonisolated var isViewerRole: Bool {
        roleBox.get() == "viewer"
    }

    var isLoggedIn: Bool { !token.isEmpty && user != nil }

    init() {
        loadSavedSession()
        loadCachedBranding()
        Task { await refreshBrandingFromServer() }
    }

    private var brandingDirURL: URL? {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first?
            .appendingPathComponent("branding", isDirectory: true)
    }

    private func loadCachedBranding() {
        if let p = UserDefaults.standard.string(forKey: "torobyte_brand_primary"), !p.isEmpty {
            brandPrimaryHex = p
        }
        if let a = UserDefaults.standard.string(forKey: "torobyte_brand_accent"), !a.isEmpty {
            brandAccentHex = a
        }
        if let dir = brandingDirURL {
            if let data = try? Data(contentsOf: dir.appendingPathComponent("brand_logo.png")),
               let img = UIImage(data: data) {
                brandLogoImage = img
            }
            if let data = try? Data(contentsOf: dir.appendingPathComponent("brand_mascot.png")),
               let img = UIImage(data: data) {
                brandMascotImage = img
            }
        }
    }

    func refreshBrandingFromServer() async {
        guard let url = URL(string: baseURL + "/api/account/branding") else { return }
        var req = URLRequest(url: url)
        req.timeoutInterval = 12
        guard let (data, resp) = try? await URLSession.shared.data(for: req),
              let http = resp as? HTTPURLResponse, http.statusCode == 200,
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return
        }
        if let primary = json["primary_color"] as? String, !primary.isEmpty {
            UserDefaults.standard.set(primary, forKey: "torobyte_brand_primary")
            brandPrimaryHex = primary
        }
        if let accent = json["accent_color"] as? String, !accent.isEmpty {
            UserDefaults.standard.set(accent, forKey: "torobyte_brand_accent")
            brandAccentHex = accent
        }
        let decodeDataUri: (String?) -> Data? = { raw in
            guard let raw, raw.hasPrefix("data:image/"),
                  let range = raw.range(of: ";base64,") else { return nil }
            return Data(base64Encoded: String(raw[range.upperBound...]), options: .ignoreUnknownCharacters)
        }
        if let dir = brandingDirURL {
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let logoUrl = dir.appendingPathComponent("brand_logo.png")
            if let logoData = decodeDataUri(json["logo_url"] as? String), let img = UIImage(data: logoData) {
                try? logoData.write(to: logoUrl)
                brandLogoImage = img
            } else {
                try? FileManager.default.removeItem(at: logoUrl)
                brandLogoImage = nil
            }
            let mascotUrl = dir.appendingPathComponent("brand_mascot.png")
            if let mascotData = decodeDataUri(json["mascot_url"] as? String), let img = UIImage(data: mascotData) {
                try? mascotData.write(to: mascotUrl)
                brandMascotImage = img
            } else {
                try? FileManager.default.removeItem(at: mascotUrl)
                brandMascotImage = nil
            }
        }
    }

    private func loadSavedSession() {
        guard let data = UserDefaults.standard.data(forKey: Self.storageKey),
              let saved = try? JSONDecoder().decode(StoredAccountSession.self, from: data),
              !saved.token.isEmpty else {
            return
        }
        token = saved.token
        user = saved.user
        Task { await refreshAddressBook() }
    }

    private func persistSession() {
        if let user, !token.isEmpty,
           let data = try? JSONEncoder().encode(StoredAccountSession(token: token, user: user)) {
            UserDefaults.standard.set(data, forKey: Self.storageKey)
        } else {
            UserDefaults.standard.removeObject(forKey: Self.storageKey)
        }
    }

    private func makeRequest(_ path: String, method: String = "GET", body: [String: Any]? = nil) -> URLRequest? {
        guard let url = URL(string: baseURL + path) else { return nil }
        var req = URLRequest(url: url)
        req.httpMethod = method
        req.timeoutInterval = 15
        req.setValue("application/json; charset=utf-8", forHTTPHeaderField: "Content-Type")
        if !token.isEmpty {
            req.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        }
        if let body {
            req.httpBody = try? JSONSerialization.data(withJSONObject: body)
        }
        return req
    }

    static func translateError(_ code: String?) -> String {
        switch code ?? "" {
        case "invalid_credentials": return "Usuario o contraseña incorrectos."
        case "2fa_required": return "Ingresa el código de 6 dígitos de tu app Authenticator (2FA)."
        case "invalid_2fa_code": return "Código 2FA incorrecto o vencido."
        case "account_disabled": return "Esta cuenta está deshabilitada."
        case "plan_expired": return "Tu licencia venció. Contacta al administrador."
        case "too_many_attempts": return "Demasiados intentos. Espera unos minutos."
        case "unauthorized": return "Tu sesión expiró. Vuelve a iniciar sesión."
        default: return "No se pudo conectar con el servidor de Torobyte."
        }
    }

    func login(username: String, password: String, totpCode: String = "") async {
        let u = username.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !u.isEmpty, !password.isEmpty else { return }
        isBusy = true
        errorMessage = nil
        defer { isBusy = false }

        var payload: [String: Any] = ["username": u, "password": password]
        let t = totpCode.trimmingCharacters(in: .whitespacesAndNewlines)
        if !t.isEmpty { payload["totp_code"] = t }

        guard let req = makeRequest("/api/account/login", method: "POST", body: payload) else {
            errorMessage = "Error interno de URL."
            return
        }
        do {
            let (data, response) = try await URLSession.shared.data(for: req)
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            let decoded = try? JSONDecoder().decode(LoginApiResponse.self, from: data)
            if status == 200, let tok = decoded?.token, let usr = decoded?.user {
                token = tok
                user = usr
                requires2FA = false
                errorMessage = nil
                persistSession()
                await refreshAddressBook()
            } else {
                let code = decoded?.error
                if decoded?.requires2fa == true || code == "2fa_required" || code == "invalid_2fa_code" {
                    requires2FA = true
                }
                errorMessage = Self.translateError(code)
            }
        } catch {
            errorMessage = "No se pudo conectar con el servidor de Torobyte."
        }
    }

    func logout() {
        let oldToken = token
        token = ""
        user = nil
        folders = []
        requires2FA = false
        errorMessage = nil
        persistSession()
        if !oldToken.isEmpty, let url = URL(string: baseURL + "/api/account/logout") {
            var req = URLRequest(url: url)
            req.httpMethod = "POST"
            req.setValue("Bearer \(oldToken)", forHTTPHeaderField: "Authorization")
            req.httpBody = Data("{}".utf8)
            URLSession.shared.dataTask(with: req).resume()
        }
    }

    func refreshAddressBook() async {
        guard !token.isEmpty else { return }
        isBusy = true
        defer { isBusy = false }
        guard let req = makeRequest("/api/account/addressbook", method: "GET") else { return }
        do {
            let (data, response) = try await URLSession.shared.data(for: req)
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            if status == 401 {
                logout()
                errorMessage = Self.translateError("unauthorized")
                return
            }
            if status == 200, let decoded = try? JSONDecoder().decode(AddressBookApiResponse.self, from: data) {
                if let u = decoded.user {
                    user = u
                    persistSession()
                }
                folders = decoded.folders ?? []
                errorMessage = nil
            }
        } catch {
            // Keep cached folders on temporary network hiccup
        }
    }

    func toggleFavorite(device: TorobyteSavedDevice) async {
        let nextFav = !device.isFavorite
        for fi in folders.indices {
            for di in folders[fi].devices.indices where folders[fi].devices[di].id == device.id {
                folders[fi].devices[di].isFavorite = nextFav
            }
        }
        guard let req = makeRequest("/api/account/devices/\(device.id)/favorite",
                                    method: "POST",
                                    body: ["is_favorite": nextFav]) else { return }
        _ = try? await URLSession.shared.data(for: req)
    }

    func lookupDeviceMeta(deviceID: String) -> (name: String, folder: String) {
        let d9 = deviceID.filter(\.isNumber)
        for f in folders {
            if let dev = f.devices.first(where: { $0.deviceId.filter(\.isNumber) == d9 }) {
                return (dev.name, f.name)
            }
        }
        return (d9, "")
    }

    func reportSessionStart(deviceID: String, viewOnly: Bool) async -> String? {
        guard !token.isEmpty else { return nil }
        let d9 = deviceID.filter(\.isNumber)
        guard d9.count == 9 else { return nil }
        let meta = lookupDeviceMeta(deviceID: d9)
        guard let req = makeRequest("/api/account/sessions/start", method: "POST", body: [
            "device_id": d9,
            "device_name": meta.name,
            "folder_name": meta.folder,
            "source": "mobile",
            "view_only": viewOnly
        ]) else { return nil }
        guard let (data, response) = try? await URLSession.shared.data(for: req),
              (response as? HTTPURLResponse)?.statusCode == 200,
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let sess = obj["session"] as? [String: Any],
              let uid = sess["session_uid"] as? String else {
            return nil
        }
        return uid
    }

    func reportSessionEnd(uid: String, durationSeconds: Int) {
        guard !token.isEmpty, !uid.isEmpty else { return }
        guard let req = makeRequest("/api/account/sessions/end", method: "POST", body: [
            "session_uid": uid,
            "duration_seconds": max(1, durationSeconds),
            "notes": ""
        ]) else { return }
        URLSession.shared.dataTask(with: req).resume()
    }

    func createFolder(name: String, parentId: Int64 = 0) async -> Bool {
        guard !token.isEmpty else { return false }
        let clean = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else { return false }
        guard let req = makeRequest("/api/account/folders", method: "POST", body: [
            "name": clean,
            "parent_id": parentId
        ]) else { return false }
        guard let (_, resp) = try? await URLSession.shared.data(for: req),
              let code = (resp as? HTTPURLResponse)?.statusCode,
              code == 200 || code == 201 else { return false }
        await refreshAddressBook()
        return true
    }

    func fetchScripts() async -> [TorobyteSavedScript] {
        guard !token.isEmpty, let req = makeRequest("/api/account/scripts", method: "GET") else { return [] }
        guard let (data, resp) = try? await URLSession.shared.data(for: req),
              (resp as? HTTPURLResponse)?.statusCode == 200,
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let arr = obj["scripts"] as? [[String: Any]] else { return [] }
        return arr.compactMap { s in
            guard let name = s["name"] as? String, !name.isEmpty else { return nil }
            let id = (s["id"] as? NSNumber)?.int64Value ?? 0
            let ct = (s["command_type"] as? String) ?? "powershell"
            let cmd = (s["command_text"] as? String) ?? ""
            return TorobyteSavedScript(id: id, name: name, commandType: ct, commandText: cmd)
        }
    }

    func runRemoteCommandAndWait(deviceId: String, commandType: String, commandArg: String) async -> (ok: Bool, output: String) {
        let d9 = deviceId.filter(\.isNumber)
        guard !token.isEmpty, d9.count == 9 else { return (false, "ID inválido.") }
        guard let enqReq = makeRequest("/api/account/devices/\(d9)/commands", method: "POST", body: [
            "command_type": commandType,
            "command_arg": commandArg
        ]) else { return (false, "No se pudo construir solicitud.") }
        guard let (enqData, enqResp) = try? await URLSession.shared.data(for: enqReq),
              let code = (enqResp as? HTTPURLResponse)?.statusCode, code == 200 || code == 201,
              let enqObj = try? JSONSerialization.jsonObject(with: enqData) as? [String: Any] else {
            return (false, "Error al encolar comando en el servidor.")
        }
        let cmdObj = enqObj["command"] as? [String: Any]
        let cid = (cmdObj?["id"] as? NSNumber)?.int64Value ?? (enqObj["id"] as? NSNumber)?.int64Value ?? 0
        guard cid > 0 else { return (false, "Comando sin identificador.") }

        for _ in 0..<40 {
            try? await Task.sleep(nanoseconds: 800_000_000)
            guard let pollReq = makeRequest("/api/account/devices/\(d9)/commands", method: "GET"),
                  let (pData, pResp) = try? await URLSession.shared.data(for: pollReq),
                  (pResp as? HTTPURLResponse)?.statusCode == 200,
                  let pObj = try? JSONSerialization.jsonObject(with: pData) as? [String: Any],
                  let cmds = pObj["commands"] as? [[String: Any]] else { continue }
            for c in cmds {
                let id = (c["id"] as? NSNumber)?.int64Value ?? 0
                if id != cid { continue }
                let st = (c["status"] as? String) ?? ""
                if st == "completed" || st == "failed" {
                    let out = (c["output"] as? String) ?? ""
                    return (st == "completed", out)
                }
            }
        }
        return (false, "Tiempo de espera agotado: el equipo remoto no respondió.")
    }

    func triggerWakeOnLan(deviceId: String) async -> (ok: Bool, message: String) {
        let d9 = deviceId.filter(\.isNumber)
        guard !token.isEmpty, d9.count == 9,
              let req = makeRequest("/api/account/devices/\(d9)/wol", method: "POST", body: [:]) else {
            return (false, "ID inválido.")
        }
        guard let (data, resp) = try? await URLSession.shared.data(for: req) else {
            return (false, "Error de red.")
        }
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
        let obj = (try? JSONSerialization.jsonObject(with: data) as? [String: Any]) ?? [:]
        if code == 200 {
            let mac = (obj["mac_address"] as? String) ?? ""
            let bridge = (obj["bridge_device_name"] as? String) ?? "puente LAN"
            return (true, "Paquete Wake-on-LAN enviado a \(mac) vía \(bridge).")
        }
        let err = (obj["error"] as? String) ?? "wol_error"
        if err == "no_online_lan_bridge" {
            return (false, "No hay otro equipo en línea en esta empresa para actuar como puente Wake-on-LAN.")
        }
        return (false, "No se pudo enviar Wake-on-LAN (\(err)).")
    }
}
