#!/usr/bin/env bash
# uninstall.sh - remove the extension and its runtime files.
#
# Backups and logs are kept so you can still restore manually.  The package
# directory itself is left untouched (delete it yourself if you want).

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=uninstall

print_header
section "Uninstall"

if extension_enabled; then
    "$SELF_DIR/disable.sh"
else
    settings_py enabled-remove "$EXT_UUID" >/dev/null 2>&1 || true
    log "extension was not enabled"
fi

if [ -d "$EXT_DIR" ]; then
    rm -rf "$EXT_DIR" || die "cannot remove $EXT_DIR"
    log "removed $EXT_DIR"
fi
if [ -d "$RUNTIME_DIR" ]; then
    rm -rf "$RUNTIME_DIR" || die "cannot remove $RUNTIME_DIR"
    log "removed $RUNTIME_DIR"
fi

log "backups kept: $BACKUP_ROOT"
log "logs kept:    $LOG_DIR"
log "package kept: $PKG_DIR"
printf '\n卸载完成。app 布局保持当前状态；备份和日志已保留。\n'
relogin_notice
