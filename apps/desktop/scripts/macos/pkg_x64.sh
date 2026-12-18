#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../../../.." && pwd)"
if [[ "${TOROBYTE_HOST_ONLY:-false}" == "true" || "${TOROBYTE_HOST_ONLY:-0}" == "1" ]]; then
    APP_NAME="torobyte-remote-host"
    APP_DISPLAY_NAME="Torobyte Remoto Host"
    IDENTIFIER="com.torobyte.remoto.host"
else
    APP_NAME="torobyte-remote"
    APP_DISPLAY_NAME="Torobyte Remoto"
    IDENTIFIER="com.torobyte.remoto"
fi
EXECUTABLE_NAME="TorobyteRemote"
EXECUTABLE_PATH="${PROJECT_ROOT}/build/macosx/x86_64/release/crossdesk"
PLATFORM="macos"
ARCH="x64"
BINARY_ARCH="x86_64"
ICON_PATH="${PROJECT_ROOT}/apps/desktop/resources/macos/crossdesk.icns"
MACOS_MIN_VERSION="10.15"

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <version>" >&2
    exit 2
fi

# For distribution, configure both full Developer ID certificate names.
# Setting CROSSDESK_MACOS_NOTARY_PROFILE also notarizes and staples the pkg.
PRODUCT_SIGN_ARGS=()
if [[ -n "${CROSSDESK_MACOS_INSTALLER_IDENTITY:-}" || -n "${CROSSDESK_MACOS_NOTARY_PROFILE:-}" ||
      "${CROSSDESK_MACOS_SIGN_IDENTITY:--}" != "-" ]]; then
    if [[ "${CROSSDESK_MACOS_SIGN_IDENTITY:-}" != "Developer ID Application: "* ||
          "${CROSSDESK_MACOS_INSTALLER_IDENTITY:-}" != "Developer ID Installer: "* ]]; then
        echo "Signed packaging requires CROSSDESK_MACOS_SIGN_IDENTITY and CROSSDESK_MACOS_INSTALLER_IDENTITY." >&2
        exit 1
    fi
    if [[ "${CROSSDESK_MACOS_SIGN_IDENTITY##* (}" != "${CROSSDESK_MACOS_INSTALLER_IDENTITY##* (}" ]]; then
        echo "Application and installer certificates must belong to the same team." >&2
        exit 1
    fi
    PRODUCT_SIGN_ARGS+=(--sign "$CROSSDESK_MACOS_INSTALLER_IDENTITY" --timestamp)
    if [[ -n "${CROSSDESK_MACOS_KEYCHAIN:-}" ]]; then
        PRODUCT_SIGN_ARGS+=(--keychain "$CROSSDESK_MACOS_KEYCHAIN")
    fi
fi

cd "$PROJECT_ROOT"

normalize_app_version() {
    local input="$1"
    local prefix=""
    local body="$input"

    if [[ "$body" == v* ]]; then
        prefix="v"
        body="${body#v}"
    fi

    if [[ "$body" =~ ^([0-9]+(\.[0-9]+){1,3})-([0-9]{8})-([0-9]+)$ ]]; then
        echo "${prefix}${BASH_REMATCH[1]}-${BASH_REMATCH[4]}-${BASH_REMATCH[3]}"
    else
        echo "$input"
    fi
}

APP_VERSION="$(normalize_app_version "$1")"

APP_BUNDLE="${APP_DISPLAY_NAME}.app"
CONTENTS_DIR="${APP_BUNDLE}/Contents"
MACOS_DIR="${CONTENTS_DIR}/MacOS"
RESOURCES_DIR="${CONTENTS_DIR}/Resources"
INSTALLER_TITLE="${APP_DISPLAY_NAME} ${APP_VERSION}"

PKG_NAME="${APP_NAME}-${PLATFORM}-${ARCH}-${APP_VERSION}.pkg"
DMG_NAME="${APP_NAME}-${PLATFORM}-${ARCH}-${APP_VERSION}.dmg"
VOL_NAME="Install ${APP_DISPLAY_NAME}"

echo "delete old files"
rm -rf "${APP_BUNDLE}" "${PKG_NAME}" "${DMG_NAME}" build_pkg_temp build_pkg_scripts CrossDesk_dmg_temp

mkdir -p build_pkg_temp
mkdir -p "${MACOS_DIR}" "${RESOURCES_DIR}"

cp "${EXECUTABLE_PATH}" "${MACOS_DIR}/${EXECUTABLE_NAME}"
cp "$(dirname "${EXECUTABLE_PATH}")/crossdesk_updater" "${MACOS_DIR}/crossdesk_updater"
chmod +x "${MACOS_DIR}/crossdesk_updater"
chmod +x "${MACOS_DIR}/${EXECUTABLE_NAME}"
if [[ "${TOROBYTE_HOST_ONLY:-false}" == "true" || "${TOROBYTE_HOST_ONLY:-0}" == "1" ]]; then
    touch "${RESOURCES_DIR}/torobyte_host_only.flag"
fi

if [ -f "${ICON_PATH}" ]; then
    cp "${ICON_PATH}" "${RESOURCES_DIR}/crossedesk.icns"
    ICON_KEY="<key>CFBundleIconFile</key><string>crossedesk.icns</string>"
else
    ICON_KEY=""
fi

echo "generate Info.plist"
cat > "${CONTENTS_DIR}/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>
    <string>${APP_DISPLAY_NAME}</string>
    <key>CFBundleDisplayName</key>
    <string>${APP_DISPLAY_NAME}</string>
    <key>CFBundleIdentifier</key>
    <string>${IDENTIFIER}</string>
    <key>CFBundleVersion</key>
    <string>${APP_VERSION}</string>
    <key>CFBundleShortVersionString</key>
    <string>${APP_VERSION}</string>
    <key>CFBundleExecutable</key>
    <string>${EXECUTABLE_NAME}</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    ${ICON_KEY}
    <key>LSMinimumSystemVersion</key>
    <string>${MACOS_MIN_VERSION}</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSScreenCaptureUsageDescription</key>
    <string>Torobyte Remote necesita permiso de grabación de pantalla para compartir el contenido de este Mac.</string>
    <key>NSCameraUsageDescription</key>
    <string>Torobyte Remote necesita acceso a la cámara para las videollamadas de asistencia técnica.</string>
</dict>
</plist>
EOF
/usr/libexec/PlistBuddy -c "Merge '${PROJECT_ROOT}/apps/desktop/resources/macos/microphone_usage.plist'" "${CONTENTS_DIR}/Info.plist"

xattr -cr "${APP_BUNDLE}" 2>/dev/null || true
find "${APP_BUNDLE}" -name '._*' -delete

"${SCRIPT_DIR}/bundle_app.sh" "${APP_BUNDLE}" "${BINARY_ARCH}" "$(dirname "${EXECUTABLE_PATH}")/libslint_cpp.dylib"
"${SCRIPT_DIR}/verify_app.sh" "${APP_BUNDLE}" "${BINARY_ARCH}"

echo ".app created successfully."

mkdir -p build_pkg_scripts
install -m 0755 "${SCRIPT_DIR}/autostart_postinstall.sh" build_pkg_scripts/postinstall
if [[ "${CROSSDESK_MACOS_SIGN_IDENTITY:--}" != "-" ]]; then
    install -m 0755 "${SCRIPT_DIR}/tcc_migration_preinstall.sh" build_pkg_scripts/preinstall
fi

mkdir -p build_pkg_resources
cat > build_pkg_resources/welcome.html <<EOF
<!doctype html>
<html>
<head>
    <meta charset="utf-8">
    <style>
        body {
            font-family: -apple-system, BlinkMacSystemFont, "Helvetica Neue", sans-serif;
            font-size: 13px;
            line-height: 1.5;
            color: #222;
            margin: 0;
            padding: 0;
        }
        h1 {
            font-size: 20px;
            font-weight: 600;
            margin: 0 0 12px;
        }
        p {
            margin: 0 0 10px;
        }
    </style>
</head>
<body>
    <h1>Bienvenido a la instalación de ${INSTALLER_TITLE}</h1>
    <p>${APP_DISPLAY_NAME} requiere macOS ${MACOS_MIN_VERSION} o posterior y se instalará en la carpeta Aplicaciones.</p>
    <p>El instalador incluye un micrófono virtual integrado para llamadas y audio remoto en este Mac.</p>
    <p>Al abrirlo por primera vez, ${APP_DISPLAY_NAME} te guiará para conceder los permisos necesarios en Ajustes del Sistema (Accesibilidad, Grabación de pantalla y Audio del sistema).</p>
    <p>Al finalizar la instalación, abre ${APP_DISPLAY_NAME} desde la carpeta Aplicaciones.</p>
</body>
</html>
EOF

echo "creating macOS uninstaller app..."
UNINSTALLER_BUNDLE="Desinstalar Torobyte Remoto.app"
rm -rf "${UNINSTALLER_BUNDLE}"
mkdir -p "${UNINSTALLER_BUNDLE}/Contents/MacOS" "${UNINSTALLER_BUNDLE}/Contents/Resources"
cp "${SCRIPT_DIR}/uninstall_torobyte.sh" "${UNINSTALLER_BUNDLE}/Contents/Resources/uninstall_torobyte.sh"
chmod +x "${UNINSTALLER_BUNDLE}/Contents/Resources/uninstall_torobyte.sh"
if [ -f "${ICON_PATH}" ]; then
    cp "${ICON_PATH}" "${UNINSTALLER_BUNDLE}/Contents/Resources/crossedesk.icns"
fi
cat > "${UNINSTALLER_BUNDLE}/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>
    <string>Desinstalar Torobyte Remoto</string>
    <key>CFBundleDisplayName</key>
    <string>Desinstalar Torobyte Remoto</string>
    <key>CFBundleIdentifier</key>
    <string>com.torobyte.remoto.uninstaller</string>
    <key>CFBundleVersion</key>
    <string>${APP_VERSION}</string>
    <key>CFBundleShortVersionString</key>
    <string>${APP_VERSION}</string>
    <key>CFBundleExecutable</key>
    <string>uninstall_launcher</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    ${ICON_KEY}
    <key>LSMinimumSystemVersion</key>
    <string>${MACOS_MIN_VERSION}</string>
    <key>NSHighResolutionCapable</key>
    <true/>
</dict>
</plist>
EOF
cat > "${UNINSTALLER_BUNDLE}/Contents/MacOS/uninstall_launcher" <<'LAUNCHER_EOF'
#!/usr/bin/env bash
set -euo pipefail
SCRIPT_PATH="$(cd "$(dirname "$0")/../Resources" && pwd)/uninstall_torobyte.sh"
TMP_SCRIPT="/tmp/torobyte_remote_uninstall_$$.sh"
cp "${SCRIPT_PATH}" "${TMP_SCRIPT}"
chmod +x "${TMP_SCRIPT}"
if osascript -e 'display dialog "¿Deseas desinstalar Torobyte Remote y eliminar todas sus configuraciones, caché, registros, impresora virtual y contraseñas guardadas?" with title "Desinstalar Torobyte Remote" buttons {"Cancelar", "Desinstalar todo"} default button "Cancelar" with icon caution' >/dev/null 2>&1; then
    osascript -e "do shell script \"/bin/bash '${TMP_SCRIPT}'\" with administrator privileges" && \
    osascript -e 'display dialog "Torobyte Remote y todas sus configuraciones fueron eliminados correctamente. Ya puedes volver a instalarlo desde cero." with title "Desinstalación completada" buttons {"Aceptar"} default button "Aceptar"' || true
fi
rm -f "${TMP_SCRIPT}"
LAUNCHER_EOF
chmod +x "${UNINSTALLER_BUNDLE}/Contents/MacOS/uninstall_launcher"

echo "building pkg..."
pkgbuild \
  --identifier "${IDENTIFIER}" \
  --version "${APP_VERSION}" \
  --install-location "/Applications" \
  --component "${APP_BUNDLE}" \
  --scripts build_pkg_scripts \
  build_pkg_temp/${APP_NAME}-component.pkg

pkgbuild \
  --identifier "com.torobyte.remote.uninstaller" \
  --version "${APP_VERSION}" \
  --install-location "/Applications" \
  --component "${UNINSTALLER_BUNDLE}" \
  build_pkg_temp/torobyte-uninstaller.pkg

cp "${RESOURCES_DIR}/CrossDeskMicrophone.pkg" build_pkg_temp/CrossDeskMicrophone.pkg
cat > build_pkg_temp/Distribution <<EOF
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>${INSTALLER_TITLE}</title>
    <welcome file="welcome.html" mime-type="text/html"/>
    <options customize="never" require-scripts="false" hostArchitectures="x86_64"/>
    <volume-check>
        <allowed-os-versions>
            <os-version min="${MACOS_MIN_VERSION}"/>
        </allowed-os-versions>
    </volume-check>
    <choices-outline>
        <line choice="default">
            <line choice="${IDENTIFIER}"/>
            <line choice="com.torobyte.remote.uninstaller"/>
            <line choice="cn.crossdesk.microphone.driver"/>
        </line>
    </choices-outline>
    <choice id="default" title="${INSTALLER_TITLE}"/>
    <choice id="${IDENTIFIER}" title="${INSTALLER_TITLE}" visible="false">
        <pkg-ref id="${IDENTIFIER}"/>
    </choice>
    <choice id="com.torobyte.remote.uninstaller" visible="false">
        <pkg-ref id="com.torobyte.remote.uninstaller"/>
    </choice>
    <choice id="cn.crossdesk.microphone.driver" visible="false">
        <pkg-ref id="cn.crossdesk.microphone.driver"/>
    </choice>
    <pkg-ref id="cn.crossdesk.microphone.driver" version="1">CrossDeskMicrophone.pkg</pkg-ref>
    <pkg-ref id="com.torobyte.remote.uninstaller" version="${APP_VERSION}" onConclusion="none">torobyte-uninstaller.pkg</pkg-ref>
    <pkg-ref id="${IDENTIFIER}" version="${APP_VERSION}" onConclusion="none">${APP_NAME}-component.pkg</pkg-ref>
</installer-gui-script>
EOF

productbuild \
  ${PRODUCT_SIGN_ARGS[@]+"${PRODUCT_SIGN_ARGS[@]}"} \
  --distribution build_pkg_temp/Distribution \
  --package-path build_pkg_temp \
  --resources build_pkg_resources \
  "${PKG_NAME}"

echo "PKG package created: ${PKG_NAME}"

if [[ -n "${CROSSDESK_MACOS_INSTALLER_IDENTITY:-}" ]]; then
    pkgutil --check-signature "${PKG_NAME}"
fi
if [[ -n "${CROSSDESK_MACOS_NOTARY_PROFILE:-}" ]]; then
    bash "${SCRIPT_DIR}/notarize_pkg.sh" "${PKG_NAME}"
elif [[ -n "${CROSSDESK_MACOS_INSTALLER_IDENTITY:-}" ]]; then
    echo "Package is signed but not notarized. Set CROSSDESK_MACOS_NOTARY_PROFILE before public distribution."
fi

# Set custom icon for PKG file
if [ -f "${ICON_PATH}" ]; then
    echo "Setting custom icon for PKG file..."
    # Create a temporary iconset from icns
    TEMP_ICON_DIR=$(mktemp -d)
    cp "${ICON_PATH}" "${TEMP_ICON_DIR}/icon.icns"
    
    # Use sips to create a png from icns for the icon
    sips -s format png "${TEMP_ICON_DIR}/icon.icns" --out "${TEMP_ICON_DIR}/icon.png" 2>/dev/null || true
    
    # Method: Use osascript to set file icon (works on macOS)
    osascript <<APPLESCRIPT
use framework "Foundation"
use framework "AppKit"

set iconPath to POSIX file "${TEMP_ICON_DIR}/icon.icns"
set targetPath to POSIX file "$(pwd)/${PKG_NAME}"

set iconImage to current application's NSImage's alloc()'s initWithContentsOfFile:(POSIX path of iconPath)
set workspace to current application's NSWorkspace's sharedWorkspace()
workspace's setIcon:iconImage forFile:(POSIX path of targetPath) options:0
APPLESCRIPT

    if [ $? -eq 0 ]; then
        echo "Custom icon set successfully for ${PKG_NAME}"
    else
        echo "Warning: Failed to set custom icon (this is optional)"
    fi
    
    rm -rf "${TEMP_ICON_DIR}"
fi
echo "Set icon finished"

rm -rf build_pkg_temp build_pkg_scripts build_pkg_resources "${APP_BUNDLE}"

echo "PKG package created successfully."
echo "installer ${PKG_NAME}"
