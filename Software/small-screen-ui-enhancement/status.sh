#!/usr/bin/env bash
# status.sh - one-screen status block for the enhancement.

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=status

print_header
printf '%s\n' "================================================================"

# Installed / enabled / loaded
if extension_installed; then
    printf 'Installed:          yes (%s)\n' "$EXT_DIR"
else
    printf 'Installed:          no\n'
fi
if extension_enabled; then
    printf 'Enabled:            yes\n'
else
    printf 'Enabled:            no\n'
fi

state="unknown"
if have gnome-extensions; then
    state="$(gnome-extensions info "$EXT_UUID" 2>/dev/null \
        | sed -n 's/^[[:space:]]*State: //p' | head -n 1)"
    [ -n "$state" ] || state="not loaded (log out/in to load)"
fi
printf 'Loaded (session):   %s\n' "$state"

# Display scale
display_line="$(settings_py display-scale 2>/dev/null || true)"
scale="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^scale=//p')"
logical="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^logical=//p')"
if [ -n "$scale" ]; then
    percent="$("$PYTHON_BIN" - "$scale" <<'PY'
import sys
value = float(sys.argv[1])
# GNOME's scale presets and the labels its UI shows for them.
presets = (
    (1.0, "100%"),
    (1.25, "125%"),
    (1.4814814329147339, "150%"),
    (1.7391303777694702, "175%"),
    (2.0, "200%"),
)
for preset, label in presets:
    if abs(value - preset) < 1e-4:
        print(label)
        break
else:
    print(f"{value * 100:.1f}%")
PY
)"
    baseline="$(scale_from_file "$STATE_DIR/display-baseline.txt" 2>/dev/null || true)"
    note="unchanged since baseline"
    if [ -n "$baseline" ] && ! "$PYTHON_BIN" - "$scale" "$baseline" <<'PY'
import sys
sys.exit(0 if abs(float(sys.argv[1]) - float(sys.argv[2])) < 1e-6 else 1)
PY
    then
        note="CHANGED since baseline $baseline (not by this package)"
    fi
    printf 'System Scale:       %s (%s), logical %s [%s]\n' \
        "$percent" "$scale" "${logical:-unknown}" "$note"
else
    printf 'System Scale:       unknown\n'
fi

# Grid
columns="$(config_get launcher.columns 2>/dev/null || echo '?')"
rows="$(config_get launcher.rows 2>/dev/null || echo '?')"
apps="$(config_get launcher.apps_per_page 2>/dev/null || echo '?')"
ratio="$(config_get launcher.icon_ratio 2>/dev/null || echo '?')"
printf 'App Grid:           %s columns x %s rows\n' "$columns" "$rows"
printf 'Apps Per Page:      %s\n' "$apps"
printf 'Icon Size:          computed at runtime (ratio %s, not hard-coded)\n' "$ratio"

# Keyboard
kb_setting="$(gsettings get org.gnome.desktop.a11y.applications screen-keyboard-enabled 2>/dev/null || echo unknown)"
kb_fit="$(config_get keyboard.fit_available_height 2>/dev/null || echo false)"
if is_true "$kb_fit" && is_true "$kb_setting"; then
    if [ "$state" = "ACTIVE" ]; then
        # The shell imports extension.js once per session.  If the installed
        # file is newer than the running gnome-shell, the ACTIVE code is the
        # previous version and the keyboard fix only applies after re-login.
        shell_pid="$(pgrep -x gnome-shell 2>/dev/null | head -n1)"
        code_mtime="$(stat -c %Y "$EXT_DIR/extension.js" 2>/dev/null || echo 0)"
        shell_elapsed="$(ps -o etimes= -p "$shell_pid" 2>/dev/null | tr -d ' ')"
        shell_epoch=0
        if [ -n "$shell_elapsed" ]; then
            shell_epoch=$(( $(date +%s) - shell_elapsed ))
        fi
        if [ "$code_mtime" -gt 0 ] && [ "$shell_epoch" -gt 0 ] \
            && [ "$code_mtime" -gt "$shell_epoch" ]; then
            printf 'Keyboard:           PASS (fit configured; updated code loads after re-login)\n'
        else
            printf 'Keyboard:           PASS (fit active, OSK enabled)\n'
        fi
    else
        printf 'Keyboard:           PASS (configured; loads after re-login)\n'
    fi
elif is_true "$kb_fit"; then
    printf 'Keyboard:           FAIL (OSK disabled in system settings)\n'
else
    printf 'Keyboard:           DISABLED in config\n'
fi

# Chrome
chrome_id="$(config_get launcher.chrome_app_id 2>/dev/null || echo google-chrome.desktop)"
if is_true "$(config_get launcher.chrome_on_first_page 2>/dev/null || echo false)"; then
    if settings_py layout-check-chrome "$chrome_id" >/dev/null 2>&1; then
        printf 'Chrome First Page:  PASS (page 1, position 1)\n'
    else
        printf 'Chrome First Page:  FAIL (layout check; run ./doctor.sh)\n'
    fi
    if gsettings get org.gnome.shell favorite-apps 2>/dev/null | grep -q "$chrome_id"; then
        printf '                    WARN Chrome is a favorite, so GNOME hides it from the grid\n'
    fi
else
    printf 'Chrome First Page:  disabled in config\n'
fi

# Backup / logs
latest="$(latest_backup_dir 2>/dev/null || true)"
if [ -n "$latest" ]; then
    printf 'Backup:             %s\n' "$BACKUP_ROOT/$latest"
else
    printf 'Backup:             none yet\n'
fi
last_log="$(find "$LOG_DIR" -maxdepth 1 -type f \
    \( -name 'enable-*.log' -o -name 'disable-*.log' -o -name 'apply-*.log' \
       -o -name 'restore-*.log' -o -name 'uninstall-*.log' \) \
    -printf '%T@ %p\n' 2>/dev/null | sort -n | tail -n 1 | cut -d' ' -f2-)"
if [ -n "$last_log" ]; then
    printf 'Last Change:        %s (%s)\n' \
        "$(date -r "$last_log" '+%Y-%m-%d %H:%M:%S' 2>/dev/null)" "$last_log"
fi
printf 'Config:             %s\n' "$CONFIG_FILE"
printf 'Log:                %s\n' "$SSUI_LOG"
printf '%s\n' "================================================================"
