#!/usr/bin/env bash
# install.sh - install only.  This script makes no visual change:
# it does not enable the extension, does not touch app-picker-layout, and
# does not change any display setting.
#
#   ./install.sh

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=install

print_header
section "Environment check (read-only)"

require_tools "$PYTHON_BIN" gsettings gnome-shell
"$PYTHON_BIN" -c 'import yaml' 2>/dev/null \
    || die "PyYAML missing; install python3-yaml (sudo apt install python3-yaml)"
"$PYTHON_BIN" -c 'import gi' 2>/dev/null \
    || die "PyGObject missing; install python3-gi"

[ "$(id -u)" -eq 0 ] \
    && log "${C_YELLOW}WARN:${C_RESET} running as root is unnecessary; this package is user-level"

if [ ! -S "${XDG_RUNTIME_DIR:-/nonexistent}/bus" ] \
    && [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
    log "${C_YELLOW}WARN:${C_RESET} no session D-Bus found; enable.sh must run in the desktop session"
fi

detect_script --brief

section "Validating configuration"
[ -f "$CONFIG_FILE" ] || die "missing configuration file: $CONFIG_FILE"
config_validate || die "configuration is invalid"

section "Installing files (no visual change)"
mkdir -p "$RUNTIME_DIR" "$LOG_DIR" "$BACKUP_ROOT" "$STATE_DIR" \
    || die "cannot create package directories"
"$PYTHON_BIN" "$SCRIPT_DIR/config.py" write-runtime "$RUNTIME_DIR" \
    >>"$SSUI_LOG" 2>&1 || die "cannot write runtime configuration"

mkdir -p "$EXT_DIR" || die "cannot create $EXT_DIR"
for file in metadata.json extension.js; do
    cp "$TEMPLATE_DIR/extension/$file" "$EXT_DIR/$file" \
        || die "cannot install $file"
done
chmod 0644 "$EXT_DIR/metadata.json" "$EXT_DIR/extension.js" 2>/dev/null || true

chmod +x "$PKG_DIR"/*.sh "$PKG_DIR"/scripts/*.sh "$PKG_DIR"/scripts/*.py \
    2>/dev/null || true

{
    printf 'installed=%s\n' "$(date -Is)"
    printf 'version=%s\n' "$(package_version)"
    printf 'config=%s\n' "$CONFIG_FILE"
    printf 'extension=%s\n' "$EXT_DIR"
} >"$STATE_DIR/install.txt"

section "Installed (not enabled)"
log "extension files: $EXT_DIR"
log "runtime config:  $RUNTIME_JSON"
log "stylesheet:      $RUNTIME_CSS"
log "configuration:   $CONFIG_FILE"
if legacy_enabled; then
    log "${C_YELLOW}NOTE:${C_RESET} deprecated extension $LEGACY_UUID is enabled; " \
        "enable.sh will disable it as part of applying this package."
fi
printf '\n没有启用任何东西；桌面外观未改变。\n'
printf '下一步：编辑 %s 后执行 %s./enable.sh%s。\n' \
    "$CONFIG_FILE" "$C_BOLD" "$C_RESET"
printf '日志：%s\n' "$SSUI_LOG"
