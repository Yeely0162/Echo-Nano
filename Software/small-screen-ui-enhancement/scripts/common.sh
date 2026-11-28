#!/usr/bin/env bash
# Shared helpers for small-screen-ui-enhancement.
# This file is sourced by the entry-point scripts, never executed directly.

set -u

COMMON_SH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ "$(basename "$COMMON_SH_DIR")" = "scripts" ]; then
    PKG_DIR="$(cd "$COMMON_SH_DIR/.." && pwd)"
else
    PKG_DIR="$COMMON_SH_DIR"
fi

CONFIG_FILE="${SSUI_CONFIG:-$PKG_DIR/config/ui-config.yaml}"
PYTHON_BIN="${PYTHON_BIN:-python3}"
SCRIPT_DIR="$PKG_DIR/scripts"
TEMPLATE_DIR="$PKG_DIR/templates"
BACKUP_ROOT="$PKG_DIR/backups"
LOG_DIR="$PKG_DIR/logs"
STATE_DIR="$PKG_DIR/state"

EXT_UUID="small-screen-ui-enhancement@orangepi.local"
LEGACY_UUID="appgrid-2rows@orangepi.local"
XDG_DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
XDG_CONFIG_HOME="${XDG_CONFIG_HOME:-$HOME/.config}"
EXT_DIR="$XDG_DATA_HOME/gnome-shell/extensions/$EXT_UUID"
RUNTIME_DIR="$XDG_CONFIG_HOME/small-screen-ui-enhancement"
RUNTIME_JSON="$RUNTIME_DIR/runtime.json"
RUNTIME_CSS="$RUNTIME_DIR/small-screen-ui.css"
CHROME_APP_ID="google-chrome.desktop"
SHELL_SCHEMA="org.gnome.shell"

# Session bus for non-interactive shells (ssh cron, etc.)
if [ -z "${XDG_RUNTIME_DIR:-}" ] && [ -d "/run/user/$(id -u)" ]; then
    export XDG_RUNTIME_DIR="/run/user/$(id -u)"
fi
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] \
    && [ -n "${XDG_RUNTIME_DIR:-}" ] \
    && [ -S "$XDG_RUNTIME_DIR/bus" ]; then
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/bus"
fi

mkdir -p "$LOG_DIR" "$STATE_DIR" 2>/dev/null || true
# Each invocation gets its own log (no inherited log: sub-scripts must never
# truncate the parent's log).
SSUI_ACTION="$(basename "${0:-ssui}" .sh)"
SSUI_LOG="${SSUI_LOG_OVERRIDE:-$LOG_DIR/${SSUI_ACTION}-$(date +%Y%m%d-%H%M%S)-$$.log}"
export SSUI_ACTION SSUI_LOG
mkdir -p "$LOG_DIR" 2>/dev/null || true
: >>"$SSUI_LOG" 2>/dev/null || SSUI_LOG=/dev/null

if [ -t 1 ]; then
    C_RESET=$'\033[0m'
    C_BOLD=$'\033[1m'
    C_RED=$'\033[31m'
    C_GREEN=$'\033[32m'
    C_YELLOW=$'\033[33m'
    C_BLUE=$'\033[34m'
else
    C_RESET= C_BOLD= C_RED= C_GREEN= C_YELLOW= C_BLUE=
fi

log() {
    local line
    line="[$(date +%H:%M:%S)] $*"
    printf '%s\n' "$line" >>"$SSUI_LOG" 2>/dev/null || true
    printf '%s\n' "$line"
}

log_file_only() {
    printf '[%s] %s\n' "$(date +%H:%M:%S)" "$*" >>"$SSUI_LOG" 2>/dev/null || true
}

die() {
    log "${C_RED}ERROR:${C_RESET} $*"
    exit 1
}

section() {
    printf '\n%s== %s ==%s\n' "$C_BOLD" "$*" "$C_RESET"
}

have() {
    command -v "$1" >/dev/null 2>&1
}

require_tools() {
    local missing=() tool
    for tool in "$@"; do
        have "$tool" || missing+=("$tool")
    done
    if [ "${#missing[@]}" -gt 0 ]; then
        die "missing required tools: ${missing[*]}"
    fi
}

config_get() {
    "$PYTHON_BIN" "$SCRIPT_DIR/config.py" get "$1"
}

config_validate() {
    "$PYTHON_BIN" "$SCRIPT_DIR/config.py" validate
}

settings_py() {
    "$PYTHON_BIN" "$SCRIPT_DIR/settings.py" "$@"
}

backup_script() {
    "$PKG_DIR/scripts/backup-config.sh" "$@"
}

restore_script() {
    "$PKG_DIR/scripts/restore-ui.sh" "$@"
}

verify_script() {
    "$PKG_DIR/scripts/verify-ui.sh" "$@"
}

detect_script() {
    "$PKG_DIR/scripts/detect-environment.sh" "$@"
}

apply_script() {
    "$PKG_DIR/scripts/apply-ui.sh" "$@"
}

is_true() {
    [ "${1:-false}" = "true" ]
}

# Over SSH, XDG_SESSION_TYPE is "tty"; find the active graphical session.
detect_session_type() {
    if [ "${XDG_SESSION_TYPE:-}" = "wayland" ] \
        || [ "${XDG_SESSION_TYPE:-}" = "x11" ]; then
        printf '%s\n' "$XDG_SESSION_TYPE"
        return 0
    fi
    if have loginctl; then
        local sid type active
        for sid in $(loginctl list-sessions --no-legend 2>/dev/null \
            | awk '{print $1}'); do
            type="$(loginctl show-session "$sid" -p Type --value 2>/dev/null)"
            active="$(loginctl show-session "$sid" -p Active --value 2>/dev/null)"
            if [ "$active" = "yes" ]; then
                case "$type" in
                    wayland|x11)
                        printf '%s\n' "$type"
                        return 0
                        ;;
                esac
            fi
        done
    fi
    printf '%s\n' "${XDG_SESSION_TYPE:-unknown}"
}

detect_desktop_name() {
    if [ -n "${XDG_CURRENT_DESKTOP:-}" ]; then
        printf '%s\n' "$XDG_CURRENT_DESKTOP"
    elif have gnome-shell; then
        printf 'GNOME\n'
    else
        printf 'unknown\n'
    fi
}

extension_installed() {
    [ -f "$EXT_DIR/metadata.json" ] && [ -f "$EXT_DIR/extension.js" ]
}

extension_enabled() {
    settings_py enabled-list 2>/dev/null | grep -Fxq "$EXT_UUID"
}

legacy_enabled() {
    settings_py enabled-list 2>/dev/null | grep -Fxq "$LEGACY_UUID"
}

latest_backup_dir() {
    [ -d "$BACKUP_ROOT" ] || return 1
    find "$BACKUP_ROOT" -mindepth 1 -maxdepth 1 -type d \
        -name '20*' -printf '%f\n' 2>/dev/null | sort | tail -n 1
}

# Newest backup taken while this extension was NOT enabled: the real
# pre-package state.  "reapply" backups (a second enable while already
# enabled) contain our UUID and are skipped.
pre_enable_backup_dir() {
    [ -d "$BACKUP_ROOT" ] || return 1
    local dir candidate
    for dir in $(find "$BACKUP_ROOT" -mindepth 1 -maxdepth 1 -type d \
        -name '20*' -printf '%f\n' 2>/dev/null | sort -r); do
        candidate="$BACKUP_ROOT/$dir"
        [ -f "$candidate/app-picker-layout.txt" ] || continue
        [ -f "$candidate/enabled-extensions.txt" ] || continue
        if ! grep -q "$EXT_UUID" "$candidate/enabled-extensions.txt"; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

backup_dir_for() {
    [ -n "${1:-}" ] || return 1
    if [ -d "$1" ]; then
        printf '%s\n' "$1"
    elif [ -d "$BACKUP_ROOT/$1" ]; then
        printf '%s\n' "$BACKUP_ROOT/$1"
    else
        return 1
    fi
}

make_backup() {
    local tag="${1:-apply}"
    backup_script create "$tag"
}

write_scale_baseline() {
    settings_py display-scale >"$STATE_DIR/display-baseline.txt" 2>/dev/null || true
}

current_scale() {
    settings_py display-scale 2>/dev/null | tr ' ' '\n' \
        | sed -n 's/^scale=//p' | head -n 1
}

scale_from_file() {
    [ -f "$1" ] || return 1
    tr ' ' '\n' <"$1" | sed -n 's/^scale=//p' | head -n 1
}

print_header() {
    printf '%s%s%s\n' "$C_BOLD" "Small Screen UI Enhancement v$(package_version)" "$C_RESET"
    printf 'package: %s\n' "$PKG_DIR"
}

package_version() {
    cat "$PKG_DIR/VERSION" 2>/dev/null || printf '1.0.0'
}

relogin_notice() {
    printf '\n%s注意：%s GNOME Shell 只在登录时扫描扩展。\n' "$C_YELLOW" "$C_RESET"
    printf '请在设备上 %s注销并重新登录%s（或重启）一次，新布局才会显示。\n' "$C_BOLD" "$C_RESET"
    printf '本包不会远程注销/重启你的会话。\n'
}
