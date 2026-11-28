#!/usr/bin/env bash
# detect-environment.sh - read-only audit of the desktop environment.
# Prints a report; never changes anything.

set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SCRIPT_DIR/common.sh"

BRIEF=0
[ "${1:-}" = "--brief" ] && BRIEF=1

get() {
    gsettings get "$1" "$2" 2>/dev/null | sed "s/^'//;s/'$//" \
        | sed 's/^"//;s/"$//'
}

get_bool() {
    gsettings get "$1" "$2" 2>/dev/null || echo "unknown"
}

unquote() {
    printf '%s' "$1" | sed "s/^'//;s/'$//;s/^\"//;s/\"$//"
}

print_report() {
    local shell_version session_type desktop os board kernel
    shell_version="$(gnome-shell --version 2>/dev/null | awk '{print $NF}')"
    session_type="$(detect_session_type)"
    desktop="$(detect_desktop_name)"
    os="$(. /etc/os-release 2>/dev/null && printf '%s %s' "$NAME" "$VERSION_ID")"
    board="$(tr -d '\0' </proc/device-tree/model 2>/dev/null || echo unknown)"
    kernel="$(uname -r)"

    local display_line
    display_line="$(settings_py display-scale 2>>"$SSUI_LOG")"
    local scale logical connector supported
    scale="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^scale=//p')"
    logical="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^logical=//p')"
    connector="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^connector=//p')"
    supported="$(printf '%s\n' "$display_line" | tr ' ' '\n' | sed -n 's/^supported=//p')"

    local text_scale color_scheme gtk_theme icon_theme font scaling_factor
    text_scale="$(gsettings get org.gnome.desktop.interface text-scaling-factor 2>/dev/null)"
    color_scheme="$(get org.gnome.desktop.interface color-scheme)"
    gtk_theme="$(get org.gnome.desktop.interface gtk-theme)"
    icon_theme="$(get org.gnome.desktop.interface icon-theme)"
    font="$(get org.gnome.desktop.interface font-name)"
    scaling_factor="$(get org.gnome.desktop.interface scaling-factor)"

    local kb_enabled
    kb_enabled="$(get_bool org.gnome.desktop.a11y.applications screen-keyboard-enabled)"

    local layout_summary
    layout_summary="$(settings_py layout-summary 2>>"$SSUI_LOG" | tr '\n' ';')"

    local enabled_list legacy_state ours_state
    enabled_list="$(settings_py enabled-list 2>>"$SSUI_LOG" | tr '\n' ',' )"
    legacy_state="$(legacy_enabled && echo enabled || echo disabled)"
    ours_state="$(extension_enabled && echo enabled || echo disabled)"

    local chrome_bin chrome_dup
    if have google-chrome-stable || have google-chrome; then
        chrome_bin="installed"
    else
        chrome_bin="missing"
    fi
    if [ -f /usr/share/applications/com.google.Chrome.desktop ] \
        && grep -q '^NoDisplay=true' /usr/share/applications/com.google.Chrome.desktop; then
        chrome_dup="com.google.Chrome.desktop is NoDisplay (not a duplicate tile)"
    else
        chrome_dup="no hidden duplicate detected"
    fi

    if [ "$BRIEF" -eq 1 ]; then
        printf 'shell=%s session=%s scale=%s logical=%s\n' \
            "${shell_version:-unknown}" "$session_type" "$scale" "$logical"
        printf 'text_scaling=%s keyboard=%s legacy_extension=%s local_extension=%s\n' \
            "$(unquote "$text_scale")" "$kb_enabled" "$legacy_state" "$ours_state"
        return 0
    fi

    cat <<EOF
# Small Screen UI Enhancement - environment audit
# generated: $(date -Is)
[system]
os=${os:-unknown}
kernel=$kernel
board=${board:-unknown}
hostname=$(hostname 2>/dev/null || echo unknown)
user=${USER:-$(id -un)}

[desktop]
session_type=$session_type
desktop=$desktop
gnome_shell=${shell_version:-unknown}
compositor=$([ "$session_type" = "wayland" ] && echo "mutter/Wayland" || echo "mutter/$session_type")
display_server_note=This package never changes the display server or global scale.

[display]
connector=${connector:-unknown}
mode_logical=$logical
scale=${scale:-unknown}
scale_percent=$("$PYTHON_BIN" - "$scale" <<'PY'
import sys
try:
    value = float(sys.argv[1])
except Exception:
    print("unknown")
else:
    print(f"{value * 100:.1f}% (Mutter labels it as 175% for 1.7391)" if abs(value - 1.7391303777694702) < 1e-6 else f"{value * 100:.1f}%")
PY
)
supported_scales=${supported:-unknown}
scale_source=org.gnome.Mutter.DisplayConfig (monitors.xml + confirmation dialog)
text_scaling_factor=$(unquote "$text_scale")
interface_scaling_factor=${scaling_factor:-unknown}
font=$(unquote "$font")
icon_theme=$(unquote "$icon_theme")
gtk_theme=$(unquote "$gtk_theme")
color_scheme=$(unquote "$color_scheme")

[scaling_layers]
system_scale=Mutter logical monitor scale (never modified by this package)
gtk_scale=org.gnome.desktop.interface scaling-factor (integer; not modified)
text_scale=org.gnome.desktop.interface text-scaling-factor (never modified)
app_scale=individual apps' own settings (not touched)
icon_resources=theme icon sizes (Adwaita; not modified)
grid_layout=GNOME Shell IconGrid icon allocation (this package's target)

[app_menu]
implementation=GNOME Shell AppDisplay + IconGrid (gnome-shell ${shell_version:-unknown})
configured_columns=4
configured_rows=2
configured_apps_per_page=8
measured_grid_area_at_current_scale=621x358 (AT-SPI, 2026-11-22; the extension
  recomputes at runtime from the allocated grid size instead of hard-coding it)
icon_source=St.Icon from the app icon theme (Adwaita)
paging=IconGridLayout pages, driven by org.gnome.shell app-picker-layout
current_layout=$layout_summary
enabled_extensions=${enabled_list:-none}
legacy_extension=$LEGACY_UUID ($legacy_state)
local_extension=$EXT_UUID ($ours_state)

[keyboard]
implementation=GNOME Shell Keyboard (OSK)
screen_keyboard_enabled=$kb_enabled
root_cause=Keyboard._relayout() sets height=monitor.height/4 in portrait; the
  key grid's natural height at full width is larger, so bottom rows overflow
  the actor and are drawn off-screen.  The fix only adjusts the actor height
  to the preferred height (capped), it does not replace the input method.

[chrome]
binary=$chrome_bin
desktop_id=$CHROME_APP_ID
duplicate_check=$chrome_dup
note=GNOME Shell hides favorite apps from the app grid; Chrome must not be in
  favorite-apps to appear in the grid.

[config_locations]
extension=$EXT_DIR
runtime_json=$RUNTIME_JSON
runtime_css=$RUNTIME_CSS
config=$CONFIG_FILE
backups=$BACKUP_ROOT
logs=$LOG_DIR

[update_overwrite_risk]
extension=user-level ~/.local/share; system updates do not overwrite it
package=user-level directory; not managed by apt
dconf=user db; package only writes enabled-extensions, app-picker-layout
system_files=NONE (no kernel/DT/DSI/Mutter/Xorg/Wayland/GPU changes)
EOF
}

print_report
