import SwiftUI
import UIKit

struct TorobyteDevicesView: View {
    @ObservedObject var session: RemoteSessionModel
    @ObservedObject var account: TorobyteAccountStore

    @State private var username = ""
    @State private var password = ""
    @State private var totpCode = ""
    @State private var searchQuery = ""
    @State private var selectedFilter: DeviceFilter = .all
    @State private var onlineOnly = false
    @State private var promptDevice: TorobyteSavedDevice?
    @State private var promptPassword = ""
    @State private var promptViewOnly = false

    private enum DeviceFilter: Hashable {
        case all
        case favorites
        case folder(Int64)
    }

    private let brandBlue = Color(red: 0.01, green: 0.52, blue: 0.78)
    private let brandNavy = Color(red: 0.04, green: 0.13, blue: 0.29)

    private struct FlattenedDevice: Identifiable {
        let device: TorobyteSavedDevice
        let folderName: String
        var id: Int64 { device.id }
    }

    private var allDevices: [FlattenedDevice] {
        var list: [FlattenedDevice] = []
        for f in account.folders {
            for d in f.devices {
                list.append(FlattenedDevice(device: d, folderName: f.name))
            }
        }
        return list
    }

    private var filteredDevices: [FlattenedDevice] {
        let q = searchQuery.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return allDevices
            .filter { item in
                switch selectedFilter {
                case .all: break
                case .favorites: if !item.device.isFavorite { return false }
                case .folder(let fid): if item.device.folderId != fid { return false }
                }
                if onlineOnly && !item.device.online { return false }
                if !q.isEmpty {
                    let hay = "\(item.device.name) \(item.device.deviceId) \(item.folderName) \(item.device.notes)".lowercased()
                    if !hay.contains(q) { return false }
                }
                return true
            }
            .sorted { lhs, rhs in
                if lhs.device.isFavorite != rhs.device.isFavorite { return lhs.device.isFavorite }
                if lhs.device.online != rhs.device.online { return lhs.device.online }
                return lhs.device.name.localizedCaseInsensitiveCompare(rhs.device.name) == .orderedAscending
            }
    }

    var body: some View {
        NavigationStack {
            Group {
                if account.isLoggedIn {
                    devicesWorkspace
                } else {
                    loginView
                }
            }
            .background(Color(.systemGroupedBackground).ignoresSafeArea())
            .navigationTitle(account.isLoggedIn ? "Equipos" : "Torobyte Remoto")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .navigationBarLeading) {
                    Image("TorobyteIcon")
                        .resizable()
                        .scaledToFit()
                        .frame(width: 28, height: 28)
                }
                if account.isLoggedIn {
                    ToolbarItem(placement: .navigationBarTrailing) {
                        HStack(spacing: 12) {
                            Button {
                                Task { await account.refreshAddressBook() }
                            } label: {
                                Image(systemName: "arrow.clockwise")
                            }
                            .disabled(account.isBusy)

                            Menu {
                                if let u = account.user {
                                    Text("\(u.displayName) (@\(u.username))")
                                    Text("Plan \(u.planName) · \(u.roleDisplayName)")
                                }
                                Divider()
                                Button("Cerrar sesión", role: .destructive) {
                                    account.logout()
                                }
                            } label: {
                                Image(systemName: "person.crop.circle.fill")
                                    .foregroundStyle(brandBlue)
                            }
                        }
                    }
                }
            }
            .sheet(item: $promptDevice) { dev in
                NavigationStack {
                    Form {
                        Section {
                            Text(dev.name).font(.headline)
                            Text("ID: \(dev.formattedId)").font(.caption).foregroundStyle(.secondary)
                        }
                        Section("Contraseña del equipo remoto") {
                            SecureField("Ingresa la contraseña", text: $promptPassword)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                        }
                        Section {
                            Button(promptViewOnly ? "Conectar (Solo ver)" : "Conectar ahora") {
                                let pw = promptPassword
                                let vo = promptViewOnly
                                promptDevice = nil
                                promptPassword = ""
                                session.connectFromAccount(deviceID: dev.deviceId, password: pw, forceViewOnly: vo)
                            }
                            .disabled(promptPassword.isEmpty)
                        }
                    }
                    .navigationTitle("Acceso remoto")
                    .navigationBarTitleDisplayMode(.inline)
                    .toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button("Cancelar") { promptDevice = nil }
                        }
                    }
                }
                .presentationDetents([.medium])
            }
        }
    }

    private var loginView: some View {
        ScrollView {
            VStack(spacing: 18) {
                Image("TorobyteLogo")
                    .resizable()
                    .scaledToFit()
                    .frame(maxWidth: 230, maxHeight: 74)
                    .padding(.top, 18)

                VStack(spacing: 6) {
                    Text("Cuenta de Técnico")
                        .font(.title2.bold())
                        .foregroundStyle(brandNavy)
                    Text("Inicia sesión para sincronizar tus empresas, equipos y favoritos desde iPhone o iPad.")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.center)
                }

                VStack(spacing: 12) {
                    TextField("Usuario (ej: juan.perez)", text: $username)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .padding(12)
                        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 10))

                    SecureField("Contraseña", text: $password)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .padding(12)
                        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 10))

                    if account.requires2FA {
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Código de verificación 2FA (Authenticator)")
                                .font(.caption.bold())
                                .foregroundStyle(brandBlue)
                            TextField("6 dígitos (ej: 482910)", text: $totpCode)
                                .keyboardType(.numberPad)
                                .padding(12)
                                .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 10))
                        }
                    }

                    if let err = account.errorMessage, !err.isEmpty {
                        Text(err)
                            .font(.footnote)
                            .foregroundStyle(.red)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }

                    Button {
                        Task { await account.login(username: username, password: password, totpCode: totpCode) }
                    } label: {
                        HStack {
                            if account.isBusy { ProgressView().tint(.white) }
                            Text(account.isBusy ? "Iniciando sesión..." : "Iniciar sesión")
                                .font(.headline)
                        }
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 13)
                        .background(LinearGradient(colors: [brandBlue, brandNavy], startPoint: .leading, endPoint: .trailing),
                                    in: RoundedRectangle(cornerRadius: 12))
                        .foregroundStyle(Color.white)
                    }
                    .disabled(account.isBusy || username.trimmingCharacters(in: .whitespaces).isEmpty || password.isEmpty)
                }
                .padding(18)
                .background(Color(.systemBackground), in: RoundedRectangle(cornerRadius: 16))
                .shadow(color: .black.opacity(0.05), radius: 8, y: 3)
            }
            .frame(maxWidth: 460)
            .padding(.horizontal, 20)
            .frame(maxWidth: .infinity)
        }
    }

    private var devicesWorkspace: some View {
        ScrollView {
            VStack(spacing: 14) {
                if let u = account.user {
                    HStack {
                        VStack(alignment: .leading, spacing: 3) {
                            Text(u.displayName)
                                .font(.headline)
                                .foregroundStyle(Color.white)
                            Text("Plan \(u.planName) · \(u.roleDisplayName)")
                                .font(.caption)
                                .foregroundStyle(Color.white.opacity(0.85))
                        }
                        Spacer()
                        let onlineCnt = allDevices.filter(\.device.online).count
                        VStack(alignment: .trailing, spacing: 2) {
                            Text("\(onlineCnt) en línea")
                                .font(.caption.bold())
                                .foregroundStyle(Color.green)
                            Text("\(allDevices.count) equipos")
                                .font(.caption2)
                                .foregroundStyle(Color.white.opacity(0.8))
                        }
                    }
                    .padding(14)
                    .background(LinearGradient(colors: [brandNavy, brandBlue], startPoint: .leading, endPoint: .trailing),
                                in: RoundedRectangle(cornerRadius: 14))
                }

                // Search bar + Online filter
                HStack(spacing: 8) {
                    HStack {
                        Image(systemName: "magnifyingglass").foregroundStyle(.secondary)
                        TextField("Buscar por nombre, ID o empresa...", text: $searchQuery)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                    }
                    .padding(10)
                    .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 10))

                    Button {
                        onlineOnly.toggle()
                    } label: {
                        Text(onlineOnly ? "● En línea" : "Todos")
                            .font(.caption.bold())
                            .padding(.horizontal, 10)
                            .padding(.vertical, 10)
                            .background(onlineOnly ? Color.green.opacity(0.18) : Color(.secondarySystemGroupedBackground),
                                        in: RoundedRectangle(cornerRadius: 10))
                            .foregroundStyle(onlineOnly ? Color.green : Color.primary)
                    }
                }

                // Horizontal Folder / Favorites pills
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        filterChip("Todos (\(allDevices.count))", active: selectedFilter == .all) {
                            selectedFilter = .all
                        }
                        let favCnt = allDevices.filter(\.device.isFavorite).count
                        filterChip("★ Favoritos (\(favCnt))", active: selectedFilter == .favorites, tint: .orange) {
                            selectedFilter = .favorites
                        }
                        ForEach(account.folders) { folder in
                            let label = folder.name == "Soporte Rápido" ? "⚡ \(folder.name)" : folder.name
                            filterChip("\(label) (\(folder.devices.count))", active: selectedFilter == .folder(folder.id)) {
                                selectedFilter = .folder(folder.id)
                            }
                        }
                    }
                }

                // Devices grid/list (responsive for iPhone & iPad)
                if filteredDevices.isEmpty {
                    VStack(spacing: 10) {
                        Image(systemName: "desktopcomputer")
                            .font(.system(size: 36))
                            .foregroundStyle(.secondary)
                        Text("No hay equipos en esta vista.")
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                    }
                    .padding(.vertical, 40)
                } else {
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: 320), spacing: 12)], spacing: 12) {
                        ForEach(filteredDevices) { item in
                            deviceCard(item)
                        }
                    }
                }
            }
            .padding(16)
            .frame(maxWidth: MobileLayout.homeMaximumWidth)
            .frame(maxWidth: .infinity)
        }
        .refreshable {
            await account.refreshAddressBook()
        }
    }

    private func filterChip(_ title: String, active: Bool, tint: Color? = nil, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.caption.weight(.semibold))
                .padding(.horizontal, 12)
                .padding(.vertical, 7)
                .background(active ? (tint ?? brandBlue) : Color(.secondarySystemGroupedBackground),
                            in: Capsule())
                .foregroundStyle(active ? Color.white : Color.primary)
        }
    }

    private func deviceCard(_ item: FlattenedDevice) -> some View {
        let d = item.device
        let isViewer = account.user?.role == "viewer"
        return VStack(alignment: .leading, spacing: 10) {
            HStack(alignment: .top, spacing: 10) {
                Button {
                    Task { await account.toggleFavorite(device: d) }
                } label: {
                    Image(systemName: d.isFavorite ? "star.fill" : "star")
                        .foregroundStyle(d.isFavorite ? Color.orange : Color.secondary)
                        .font(.system(size: 18))
                }
                .buttonStyle(.plain)

                VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 6) {
                        Circle()
                            .fill(d.online ? Color.green : Color.gray.opacity(0.45))
                            .frame(width: 8, height: 8)
                        Text(d.name)
                            .font(.subheadline.bold())
                            .lineLimit(1)
                        if d.isCritical {
                            Text("🔔")
                                .font(.caption2)
                        }
                    }
                    HStack(spacing: 8) {
                        Text("ID: \(d.formattedId)")
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(.secondary)
                        Text(item.folderName)
                            .font(.caption2.weight(.semibold))
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(brandBlue.opacity(0.12), in: Capsule())
                            .foregroundStyle(brandBlue)
                    }
                }
                Spacer()
            }

            if let tel = d.telemetry {
                HStack(spacing: 6) {
                    if let os = tel.osName, !os.isEmpty {
                        telemetryPill(os)
                    }
                    if let ver = tel.appVersion, !ver.isEmpty {
                        telemetryPill("v\(ver)")
                    }
                    if let cpu = tel.cpuPercent {
                        telemetryPill("CPU \(Int(cpu.rounded()))%")
                    }
                    if let ru = tel.ramUsedMb, let rt = tel.ramTotalMb, rt > 0 {
                        telemetryPill("RAM \(Int((Double(ru) / Double(rt)) * 100.0))%")
                    }
                }
            }

            HStack(spacing: 8) {
                Button {
                    triggerConnect(d, viewOnly: isViewer)
                } label: {
                    Label(isViewer ? "Solo ver" : "Conectar", systemImage: isViewer ? "eye.fill" : "link")
                        .font(.caption.bold())
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 9)
                        .background(brandBlue, in: RoundedRectangle(cornerRadius: 9))
                        .foregroundStyle(Color.white)
                }

                if !isViewer {
                    Button {
                        triggerConnect(d, viewOnly: true)
                    } label: {
                        Image(systemName: "eye")
                            .font(.caption.bold())
                            .padding(.horizontal, 12)
                            .padding(.vertical, 9)
                            .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 9))
                            .foregroundStyle(.primary)
                    }
                    .accessibilityLabel("Conectar en modo Solo ver")
                }
            }
        }
        .padding(13)
        .background(Color(.systemBackground), in: RoundedRectangle(cornerRadius: 14))
        .shadow(color: .black.opacity(0.04), radius: 5, y: 2)
    }

    private func telemetryPill(_ text: String) -> some View {
        Text(text)
            .font(.system(size: 10, weight: .semibold))
            .padding(.horizontal, 6)
            .padding(.vertical, 2)
            .background(Color(.secondarySystemGroupedBackground), in: Capsule())
            .foregroundStyle(.secondary)
    }

    private func triggerConnect(_ device: TorobyteSavedDevice, viewOnly: Bool) {
        if !device.password.isEmpty {
            session.connectFromAccount(deviceID: device.deviceId, password: device.password, forceViewOnly: viewOnly)
        } else {
            promptPassword = ""
            promptViewOnly = viewOnly
            promptDevice = device
        }
    }
}

struct TorobyteAccountTabView: View {
    @ObservedObject var account: TorobyteAccountStore
    @State private var copiedLink = false

    private let brandBlue = Color(red: 0.01, green: 0.52, blue: 0.78)
    private let brandNavy = Color(red: 0.04, green: 0.12, blue: 0.27)

    var body: some View {
        NavigationStack {
            List {
                Section {
                    HStack(spacing: 14) {
                        Image("TorobyteIcon")
                            .resizable()
                            .scaledToFit()
                            .frame(width: 48, height: 48)
                            .clipShape(RoundedRectangle(cornerRadius: 12))
                        VStack(alignment: .leading, spacing: 4) {
                            if let u = account.user, account.isLoggedIn {
                                Text(u.displayName.isEmpty ? u.username : u.displayName)
                                    .font(.headline)
                                Text("@\(u.username) · \(u.roleDisplayName)")
                                    .font(.caption)
                                    .foregroundStyle(Color.secondary)
                                Text("Plan \(u.planName)")
                                    .font(.caption2.bold())
                                    .padding(.horizontal, 8)
                                    .padding(.vertical, 3)
                                    .background(brandBlue.opacity(0.15), in: Capsule())
                                    .foregroundStyle(brandBlue)
                            } else {
                                Text("Torobyte Remoto")
                                    .font(.headline)
                                    .foregroundStyle(brandNavy)
                                Text("Inicia sesión en la pestaña Dispositivos")
                                    .font(.caption)
                                    .foregroundStyle(Color.secondary)
                            }
                        }
                    }
                    .padding(.vertical, 4)
                }

                if let u = account.user, account.isLoggedIn {
                    Section("Soporte Rápido") {
                        Button {
                            let url = "https://remoto.torobyte.com/soporte/\(u.username)"
                            UIPasteboard.general.string = url
                            copiedLink = true
                        } label: {
                            Label(copiedLink ? "Enlace copiado ✓" : "Copiar enlace de Soporte Rápido",
                                  systemImage: "doc.on.doc")
                        }
                        Button {
                            Task { await account.refreshAddressBook() }
                        } label: {
                            Label("Sincronizar equipos ahora", systemImage: "arrow.clockwise")
                        }
                    }

                    Section {
                        Button("Cerrar sesión", role: .destructive) {
                            account.logout()
                        }
                    }
                }
            }
            .navigationTitle("Mi Cuenta")
            .navigationBarTitleDisplayMode(.inline)
        }
    }
}
