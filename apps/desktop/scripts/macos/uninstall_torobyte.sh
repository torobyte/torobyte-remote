#!/usr/bin/env bash
# Desinstalador completo de Torobyte Remote para macOS.
# Elimina la aplicación, configuraciones, caché, registros, inicio automático,
# impresora virtual CUPS, controlador de audio virtual y entradas del Llavero.
set -euo pipefail

TARGET_USER="${SUDO_USER:-${USER:-$(stat -f '%Su' /dev/console 2>/dev/null || echo "")}}"
if [[ -n "${TARGET_USER}" && "${TARGET_USER}" != "root" ]]; then
    TARGET_HOME="$(eval echo "~${TARGET_USER}")"
else
    TARGET_HOME="${HOME:-/Users/Shared}"
fi

echo "Cerrando Torobyte Remoto..."
pkill -x "TorobyteRemote" 2>/dev/null || true
pkill -x "CrossDesk" 2>/dev/null || true
pkill -x "Torobyte Remoto" 2>/dev/null || true
pkill -x "Torobyte Remote" 2>/dev/null || true
pkill -x "Torobyte Remoto Host" 2>/dev/null || true
pkill -x "Torobyte Remote Host" 2>/dev/null || true
sleep 0.5

echo "Eliminando aplicaciones..."
rm -rf "/Applications/Torobyte Remoto.app"
rm -rf "/Applications/Torobyte Remoto Host.app"
rm -rf "/Applications/Desinstalar Torobyte Remoto.app"
rm -rf "/Applications/Torobyte Remote.app"
rm -rf "/Applications/Torobyte Remote Host.app"
rm -rf "/Applications/Desinstalar Torobyte Remote.app"

echo "Eliminando inicio automático, configuraciones, caché y registros..."
rm -f "${TARGET_HOME}/Library/LaunchAgents/CrossDesk.plist"
rm -f "${TARGET_HOME}/Library/LaunchAgents/com.torobyte.remote.plist"
rm -rf "${TARGET_HOME}/.config/CrossDesk"
rm -rf "${TARGET_HOME}/.cache/CrossDesk"
rm -rf "${TARGET_HOME}/Library/Logs/CrossDesk"
rm -rf "${TARGET_HOME}/Library/Application Support/CrossDesk"
rm -rf "${TARGET_HOME}/Library/Application Support/Torobyte Remote"
rm -rf "${TARGET_HOME}/Library/Preferences/com.torobyte.remote.plist"
rm -rf "${TARGET_HOME}/Library/Preferences/com.torobyte.remote.host.plist"

echo "Eliminando contraseñas guardadas del Llavero..."
if [[ -n "${TARGET_USER}" && "${TARGET_USER}" != "root" && "$(id -u)" == "0" ]]; then
    for svc in "CrossDesk Saved Passwords" "CrossDesk Connection" "CrossDesk Windows Unlock"; do
        sudo -u "${TARGET_USER}" security delete-generic-password -s "${svc}" 2>/dev/null || true
    done
else
    for svc in "CrossDesk Saved Passwords" "CrossDesk Connection" "CrossDesk Windows Unlock"; do
        security delete-generic-password -s "${svc}" 2>/dev/null || true
    done
fi

echo "Eliminando impresora virtual y controlador de audio..."
lpadmin -x "Torobyte_Remote_Printer" 2>/dev/null || true
rm -f "/usr/libexec/cups/backend/torobyte-print"
rm -rf "/Users/Shared/TorobyteRemotePrintSpool"
rm -rf "/Library/Audio/Plug-Ins/HAL/CrossDeskMicrophone.driver"

echo "Limpiando recibos de instalación..."
pkgutil --forget "com.torobyte.remote" 2>/dev/null || true
pkgutil --forget "com.torobyte.remote.host" 2>/dev/null || true
pkgutil --forget "com.torobyte.remote.uninstaller" 2>/dev/null || true
pkgutil --forget "cn.crossdesk.microphone.driver" 2>/dev/null || true

echo "Torobyte Remote ha sido desinstalado por completo."
