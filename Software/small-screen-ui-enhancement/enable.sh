#!/usr/bin/env bash
# enable.sh - apply the small-screen UI enhancement.
#
# Steps: environment check -> validate config -> backup -> apply -> verify.
# On verification failure the pre-enable state is restored automatically when
# safety.auto_rollback_on_failure is true.
#
# The GNOME Shell only scans extensions at login.  This script never logs out
# or restarts your session; do that yourself when it tells you to.

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=enable

print_header
section "Pre-flight checks"

require_tools "$PYTHON_BIN" gsettings gdbus gnome-shell
"$PYTHON_BIN" -c 'import yaml, gi' 2>/dev/null \
    || die "missing Python modules (need python3-yaml and python3-gi)"

if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
    die "no session D-Bus; run enable.sh from the desktop session (or export DBUS_SESSION_BUS_ADDRESS)"
fi
gdbus call --session --dest org.gnome.Shell --object-path /org/gnome/Shell \
    --method org.freedesktop.DBus.Peer.Ping >/dev/null 2>&1 \
    || die "GNOME Shell is not reachable on the session bus"

if [ "$(gsettings writable org.gnome.shell app-picker-layout 2>/dev/null)" != "true" ]; then
    die "org.gnome.shell app-picker-layout is locked by policy; cannot place Chrome"
fi

detect_script --brief
config_validate || die "configuration is invalid; nothing was changed"

if ! is_true "$(config_get ui.enabled)"; then
    die "ui.enabled is false; nothing was changed"
fi

section "Backup"
BACKUP_DIR=""
AUTO_ROLLBACK="$(config_get safety.auto_rollback_on_failure)"
# A re-run while already enabled must not replace the pre-package baseline that
# disable.sh restores; tag it so disable.sh skips it.
BACKUP_TAG=enable
extension_enabled && BACKUP_TAG=reapply
if is_true "$(config_get safety.backup_before_apply)"; then
    BACKUP_DIR="$(make_backup "$BACKUP_TAG" | tail -n 1)"
    [ -n "$BACKUP_DIR" ] && [ -d "$BACKUP_DIR" ] \
        || die "backup failed; refusing to apply without a safety net"
    log "backup: $BACKUP_DIR"
else
    log "${C_YELLOW}WARN:${C_RESET} backup_before_apply is false; continuing without a backup"
fi

if [ ! -f "$STATE_DIR/display-baseline.txt" ]; then
    write_scale_baseline
    log "recorded display-scale baseline: $STATE_DIR/display-baseline.txt"
fi
settings_py display-scale >"$STATE_DIR/display-at-enable.txt" 2>>"$SSUI_LOG" || true

section "Apply"
if ! apply_script --backup-dir "$BACKUP_DIR"; then
    log "${C_RED}apply failed${C_RESET}"
    if [ -n "$BACKUP_DIR" ] && is_true "$AUTO_ROLLBACK"; then
        log "auto-rollback: restoring $BACKUP_DIR"
        restore_script --from "$BACKUP_DIR" --force
    fi
    exit 1
fi

section "Verify"
if ! verify_script --post-apply; then
    log "${C_RED}verification failed${C_RESET}"
    if [ -n "$BACKUP_DIR" ] && is_true "$AUTO_ROLLBACK"; then
        log "auto-rollback: restoring $BACKUP_DIR"
        restore_script --from "$BACKUP_DIR" --force
        log "rolled back; the pre-enable desktop state was restored"
    else
        log "auto-rollback disabled; run ./restore.sh to roll back manually"
    fi
    exit 1
fi

section "Enabled"
log "extension:   $EXT_DIR"
log "enabled as:  $EXT_UUID"
log "backup:      ${BACKUP_DIR:-none}"
if legacy_enabled; then
    log "${C_YELLOW}WARN:${C_RESET} legacy extension is still enabled"
else
    log "legacy extension $LEGACY_UUID: disabled"
fi
if ! is_true "$(gsettings get org.gnome.desktop.a11y.applications screen-keyboard-enabled 2>/dev/null)"; then
    log "${C_YELLOW}WARN:${C_RESET} screen keyboard is disabled; the keyboard fix will not be visible"
fi
printf '\n状态请用 %s./status.sh%s 查看；诊断用 %s./doctor.sh%s。\n' \
    "$C_BOLD" "$C_RESET" "$C_BOLD" "$C_RESET"
relogin_notice
printf '\n日志：%s\n' "$SSUI_LOG"
