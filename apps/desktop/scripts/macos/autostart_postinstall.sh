#!/bin/bash
# Only run the installed binary on the live system volume. Use each user's
# identity to read their settings and update their own LaunchAgent.
[[ "${3:-}" == / ]] || exit 0

# Install Torobyte Remote Printer virtual CUPS backend for remote printing.
SPOOL_DIR="/Users/Shared/TorobyteRemotePrintSpool"
BACKEND="/usr/libexec/cups/backend/torobyte-print"
/bin/mkdir -p "$SPOOL_DIR" && /bin/chmod 1777 "$SPOOL_DIR" || true
/bin/cat << 'EOF' > "$BACKEND"
#!/bin/sh
if [ $# -eq 0 ]; then
    echo 'direct torobyte-print "Torobyte Remote" "Torobyte Remote Printer"'
    exit 0
fi
JOB_ID="${1:-0}"
TITLE="${3:-documento}"
INPUT_FILE="$6"
SPOOL_DIR="/Users/Shared/TorobyteRemotePrintSpool"
/bin/mkdir -p "$SPOOL_DIR" 2>/dev/null || true
SAFE_TITLE="$(printf '%s' "$TITLE" | /usr/bin/tr -cd 'A-Za-z0-9._-' | /usr/bin/cut -c1-48)"
[ -n "$SAFE_TITLE" ] || SAFE_TITLE="documento"
TS="$(/bin/date +%s)"
TMP_IN="${SPOOL_DIR}/.in_${JOB_ID}_${TS}.tmp"
TMP_PDF="${SPOOL_DIR}/.out_${JOB_ID}_${TS}.tmp"
OUT_PDF="${SPOOL_DIR}/job_${JOB_ID}_${TS}_${SAFE_TITLE}.pdf"
if [ -n "$INPUT_FILE" ] && [ -f "$INPUT_FILE" ]; then
    /bin/cp "$INPUT_FILE" "$TMP_IN" || exit 1
else
    /bin/cat > "$TMP_IN" || exit 1
fi
HEADER="$(/usr/bin/head -c 5 "$TMP_IN" 2>/dev/null)"
if [ "$HEADER" = "%PDF-" ]; then
    /bin/mv "$TMP_IN" "$TMP_PDF" || exit 1
else
    /usr/sbin/cupsfilter -m application/pdf "$TMP_IN" > "$TMP_PDF" 2>/dev/null || {
        /bin/rm -f "$TMP_IN" "$TMP_PDF"
        exit 1
    }
    /bin/rm -f "$TMP_IN"
fi
/bin/chmod 0666 "$TMP_PDF" 2>/dev/null || true
/bin/mv "$TMP_PDF" "$OUT_PDF" || exit 1
exit 0
EOF
/usr/sbin/chown root:wheel "$BACKEND" 2>/dev/null || true
/bin/chmod 0700 "$BACKEND" 2>/dev/null || true
/usr/sbin/lpadmin -p Torobyte_Remote_Printer -E \
    -D "Torobyte Remote Printer" \
    -L "Impresión remota Torobyte" \
    -v "torobyte-print:/" \
    -m "drv:///sample.drv/generic.ppd" 2>/dev/null || true

# Clean legacy app bundles when upgrading from earlier naming
if [[ -d "${2%/}/Torobyte Remoto.app" ]]; then
    /bin/rm -rf "${2%/}/Torobyte Remote.app" "${2%/}/Desinstalar Torobyte Remote.app" 2>/dev/null || true
fi

executable=""
for candidate in \
    "${2%/}/Torobyte Remoto Host.app/Contents/MacOS/TorobyteRemote" \
    "${2%/}/Torobyte Remoto.app/Contents/MacOS/TorobyteRemote" \
    "${2%/}/Torobyte Remote Host.app/Contents/MacOS/CrossDesk" \
    "${2%/}/Torobyte Remote.app/Contents/MacOS/CrossDesk"; do
    if [[ -x "$candidate" ]]; then
        executable="$candidate"
        break
    fi
done
[[ -x "$executable" ]] || exit 0
while read -r account uid; do
    [[ "$uid" =~ ^[0-9]+$ && "$uid" -ge 500 && "$account" != nobody ]] || continue
    /usr/bin/sudo -n -H -u "#$uid" -- /bin/sh -c '
        if [ -f "$HOME/.cache/CrossDesk/config.ini" ] ||
           [ -f "$HOME/Library/LaunchAgents/CrossDesk.plist" ]; then
            exec "$1" --autostart-migrate
        fi' sh "$executable" ||
        echo "Torobyte Remoto will retry startup migration on the next launch for $account." >&2
done < <(/usr/bin/dscl . -list /Users UniqueID)

# Launch the installed app immediately for the active GUI console user.
app_bundle="$(dirname "$(dirname "$(dirname "$executable")")")"
if [[ -d "$app_bundle" ]]; then
    # Remove any inherited quarantine flag from the installed bundle so macOS
    # does not show a second Gatekeeper block after the user approved the .pkg.
    /usr/bin/xattr -dr com.apple.quarantine "$app_bundle" 2>/dev/null || true
fi
console_user="$(/usr/bin/stat -f '%Su' /dev/console 2>/dev/null || true)"
if [[ -n "$console_user" && "$console_user" != "root" && "$console_user" != "loginwindow" && -d "$app_bundle" ]]; then
    console_uid="$(/usr/bin/id -u "$console_user" 2>/dev/null || true)"
    if [[ -n "$console_uid" ]]; then
        /usr/bin/pkill -x "CrossDesk" 2>/dev/null || true
        /usr/bin/pkill -x "TorobyteRemote" 2>/dev/null || true
        /bin/sleep 0.4
        /bin/launchctl asuser "$console_uid" /usr/bin/open -a "$app_bundle" 2>/dev/null || \
            /usr/bin/sudo -n -u "$console_user" /usr/bin/open -a "$app_bundle" 2>/dev/null || true
    fi
fi
exit 0
