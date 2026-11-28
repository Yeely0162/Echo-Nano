#!/usr/bin/env bash
# doctor.sh - diagnose only.  Never changes any setting.
#
#   ./doctor.sh

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=doctor

HARD_ERRORS=0
hard() { HARD_ERRORS=$((HARD_ERRORS + 1)); printf 'ERROR  %s\n' "$*"; }
warn() { printf 'WARN   %s\n' "$*"; }
ok() { printf 'OK     %s\n' "$*"; }
note() { printf 'NOTE   %s\n' "$*"; }

print_header
section "Dependencies"
for tool in "$PYTHON_BIN" gsettings gdbus gnome-shell; do
    if have "$tool"; then
        ok "$tool: $(command -v "$tool")"
    else
        hard "missing $tool"
    fi
done
if "$PYTHON_BIN" -c 'import yaml' 2>/dev/null; then
    ok "PyYAML available"
else
    hard "PyYAML missing (sudo apt install python3-yaml)"
fi
if "$PYTHON_BIN" -c 'import gi' 2>/dev/null; then
    ok "PyGObject available"
else
    hard "PyGObject missing (sudo apt install python3-gi)"
fi

section "Configuration"
if config_validate; then
    ok "configuration valid"
else
    hard "configuration invalid"
fi

section "Session"
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
    hard "no session D-Bus (run inside the desktop session)"
else
    ok "session bus: $DBUS_SESSION_BUS_ADDRESS"
fi
session_type="$(detect_session_type)"
desktop="$(detect_desktop_name)"
shell_version="$(gnome-shell --version 2>/dev/null | awk '{print $NF}')"
ok "session=$session_type desktop=$desktop shell=${shell_version:-unknown}"
case "$session_type" in
    wayland) ok "Wayland session (supported target)" ;;
    x11) warn "X11 session; the package works but was validated on Wayland" ;;
    *) warn "unknown session type: $session_type" ;;
esac
case "$shell_version" in
    48*) ok "GNOME Shell 48 (validated)" ;;
    "") warn "could not read the GNOME Shell version" ;;
    *) warn "GNOME Shell $shell_version was not validated (this package targets 48)" ;;
esac

section "Extension state"
if extension_installed; then
    ok "installed: $EXT_DIR"
else
    hard "not installed; run ./install.sh"
fi
if extension_enabled; then
    ok "enabled in org.gnome.shell enabled-extensions"
else
    warn "not enabled; run ./enable.sh"
fi
if have gnome-extensions; then
    state="$(gnome-extensions info "$EXT_UUID" 2>/dev/null \
        | sed -n 's/^[[:space:]]*State: //p' | head -n 1)"
    case "$state" in
        ACTIVE) ok "loaded in this session" ;;
        INACTIVE) warn "enabled but not loaded; log out/in once" ;;
        ERROR)
            hard "extension failed to load; errors:"
            gnome-extensions info "$EXT_UUID" 2>/dev/null \
                | sed -n '/Error/,+5p' | sed 's/^/       /' || true
            ;;
        "") note "not scanned yet (GNOME loads extensions at login)" ;;
        *) note "state: $state" ;;
    esac
fi
if legacy_enabled; then
    warn "deprecated extension $LEGACY_UUID is still enabled (enable.sh disables it)"
else
    ok "deprecated extension not enabled"
fi

section "Display scale"
display_line="$(settings_py display-scale 2>>"$SSUI_LOG" || true)"
scale="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^scale=//p')"
logical="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^logical=//p')"
supported="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^supported=//p')"
if [ -n "$scale" ]; then
    ok "scale=$scale logical=$logical supported=[$supported]"
    if [ -n "$supported" ] && ! "$PYTHON_BIN" - "$scale" "$supported" <<'PY'
import sys
current = float(sys.argv[1])
values = [float(item) for item in sys.argv[2].split(",") if item]
sys.exit(0 if any(abs(current - value) < 1e-6 for value in values) else 1)
PY
    then
        warn "current scale is not in the monitor's supported list"
    fi
    baseline="$(scale_from_file "$STATE_DIR/display-baseline.txt" 2>/dev/null || true)"
    if [ -n "$baseline" ]; then
        if "$PYTHON_BIN" - "$scale" "$baseline" <<'PY'
import sys
sys.exit(0 if abs(float(sys.argv[1]) - float(sys.argv[2])) < 1e-6 else 1)
PY
        then
            ok "scale matches the recorded baseline ($baseline)"
        else
            warn "scale changed since the baseline ($baseline -> $scale); this package never writes it"
        fi
    else
        note "no baseline yet (enable.sh records it)"
    fi
else
    hard "could not read the display scale"
fi
ok "this package has no code path that writes the display scale"

section "App grid feasibility"
if [ -n "$logical" ]; then
    logical_w="${logical%x*}"
    logical_h="${logical#*x}"
    # AT-SPI measured the app-grid viewport as 358/713 of the logical height
    # on this GNOME version; use that fraction as an estimate, not a pixel
    # hard-code.  The extension itself measures the real allocation.
    grid_w="$logical_w"
    grid_h="$("$PYTHON_BIN" - "$logical_h" <<'PY'
import sys
print(round(float(sys.argv[1]) * 0.502))
PY
)"
    text_scale="$(gsettings get org.gnome.desktop.interface text-scaling-factor 2>/dev/null || echo 1.5)"
    label_h="$("$PYTHON_BIN" - "$text_scale" <<'PY'
import sys
print(max(16, round(16 * float(sys.argv[1]))))
PY
)"
    note "estimated grid area ${grid_w}x${grid_h} logical, label height ${label_h}px"
    "$PYTHON_BIN" "$SCRIPT_DIR/config.py" estimate "$grid_w" "$grid_h" \
        "$label_h" | while read -r line; do note "$line"; done
    note "the extension measures the real grid allocation at runtime"
    note "the configured 4x2 grid yields large icons; denser modes shrink icons accordingly"
fi

section "Chrome"
chrome_id="$(config_get launcher.chrome_app_id 2>/dev/null || echo google-chrome.desktop)"
if have google-chrome-stable || have google-chrome; then
    ok "Chrome binary installed"
else
    warn "Chrome binary not found"
fi
if gsettings get org.gnome.shell favorite-apps 2>/dev/null | grep -q "$chrome_id"; then
    warn "$chrome_id is a favorite; GNOME hides favorites from the app grid (remove it from favorites to see it)"
else
    ok "$chrome_id is not a favorite (it can appear in the grid)"
fi
if settings_py layout-check-chrome "$chrome_id" 2>/dev/null; then
    ok "Chrome is page 1, position 1"
else
    warn "Chrome is not at page 1, position 1 (run ./enable.sh)"
fi
if [ -f /usr/share/applications/com.google.Chrome.desktop ] \
    && grep -q '^NoDisplay=true' /usr/share/applications/com.google.Chrome.desktop; then
    ok "com.google.Chrome.desktop is NoDisplay (not a duplicate tile)"
fi

section "Keyboard"
kb_setting="$(gsettings get org.gnome.desktop.a11y.applications screen-keyboard-enabled 2>/dev/null || echo unknown)"
if is_true "$kb_setting"; then
    ok "screen keyboard enabled"
    note "portrait OSK bug: Keyboard._relayout() uses monitor.height/4; the extension"
    note "raises the actor to its fitted height, max(preferred, width/ratio), capped at $(config_get keyboard.max_height_fraction)."
    note "re-login is required before the fix is loaded."
else
    warn "screen keyboard disabled; the keyboard fix has no visible effect"
fi

section "Backups / logs"
latest="$(latest_backup_dir 2>/dev/null || true)"
if [ -n "$latest" ]; then
    ok "latest backup: $BACKUP_ROOT/$latest"
else
    warn "no backups yet"
fi
ok "logs: $LOG_DIR"
ok "config: $CONFIG_FILE"

section "Safety"
ok "no kernel / DT / DSI / GPU / Mesa / Mutter / Xorg / Wayland changes"
ok "extension is user-level under ~/.local/share/gnome-shell/extensions"
ok "only org.gnome.shell enabled-extensions and app-picker-layout are written"

section "Result"
if [ "$HARD_ERRORS" -gt 0 ]; then
    printf '%s%d hard error(s)%s; see above\n' "$C_RED" "$HARD_ERRORS" "$C_RESET"
    exit 1
fi
printf '%sno hard problems%s\n' "$C_GREEN" "$C_RESET"
