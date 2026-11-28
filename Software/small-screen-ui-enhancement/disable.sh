#!/usr/bin/env bash
# disable.sh - restore the desktop to its pre-enable state.
#
# Removes this extension from enabled-extensions, restores app-picker-layout
# from the newest backup taken before this extension was enabled (when the
# current layout is exactly the one enable.sh wrote), and keeps the installed
# files in place for a later re-enable.  It never re-enables the deprecated
# ad-hoc extension: that tweak is one of the changes this package was created
# to undo.
#
#   ./disable.sh [--from <backup-dir>] [--keep-layout]

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=disable

FROM=""
KEEP_LAYOUT=0
while [ $# -gt 0 ]; do
    case "$1" in
        --from)
            [ $# -ge 2 ] || die "--from needs a value"
            FROM="$2"
            shift 2
            ;;
        --keep-layout)
            KEEP_LAYOUT=1
            shift
            ;;
        *)
            die "unknown argument: $1"
            ;;
    esac
done

print_header
section "Disabling"

if extension_enabled; then
    settings_py enabled-remove "$EXT_UUID" >/dev/null \
        || die "could not remove $EXT_UUID from enabled-extensions"
    log "disabled extension: $EXT_UUID"
else
    log "extension was not enabled"
fi

if [ "$KEEP_LAYOUT" -eq 1 ]; then
    log "keeping the current app-picker-layout (--keep-layout)"
    exit 0
fi

BACKUP_DIR=""
if [ -n "$FROM" ]; then
    BACKUP_DIR="$(backup_dir_for "$FROM")" || die "backup not found: $FROM"
else
    # Use the newest backup taken while this extension was NOT yet enabled:
    # that is the real pre-package state.
    BACKUP_DIR="$(pre_enable_backup_dir 2>/dev/null)" || true
fi

if [ -z "$BACKUP_DIR" ] || [ ! -f "$BACKUP_DIR/app-picker-layout.txt" ]; then
    log "${C_YELLOW}WARN:${C_RESET} no backup with app-picker-layout found; layout left unchanged"
    log "run ./restore.sh --from <backup> if you have a known-good backup"
    relogin_notice
    exit 0
fi

tmp_current="$(mktemp)"
tmp_after="$(mktemp)"
trap 'rm -f "$tmp_current" "$tmp_after"' EXIT

settings_py dump org.gnome.shell app-picker-layout "$tmp_current" 2>>"$SSUI_LOG" \
    || die "cannot read the current app-picker-layout"

restore_layout=0
if [ -f "$BACKUP_DIR/app-picker-layout.after.txt" ]; then
    cp "$BACKUP_DIR/app-picker-layout.after.txt" "$tmp_after"
    if cmp -s "$tmp_current" "$tmp_after"; then
        restore_layout=1
    elif settings_py layout-compare "$tmp_after" >/dev/null 2>>"$SSUI_LOG"; then
        # GNOME re-saves app-picker-layout when the grid reflows (the package
        # intentionally uses 8 apps/page, so pagination differs from the
        # post-apply snapshot).  Same ordered app list = still our change.
        log "app layout was repaginated by GNOME; restoring the pre-enable layout"
        restore_layout=1
    else
        log "${C_YELLOW}NOTE:${C_RESET} app layout changed since enable.sh; " \
            "keeping it (not overwriting your edits)"
        log "      to force the old layout: ./restore.sh --from $BACKUP_DIR --force"
    fi
else
    log "${C_YELLOW}NOTE:${C_RESET} no post-apply layout snapshot; layout left unchanged"
    log "      to force restore: ./restore.sh --from $BACKUP_DIR --force"
fi

if [ "$restore_layout" -eq 1 ]; then
    settings_py restore org.gnome.shell app-picker-layout \
        "$BACKUP_DIR/app-picker-layout.txt" \
        || die "failed to restore app-picker-layout"
    log "restored app-picker-layout from $BACKUP_DIR"
fi

log "deprecated extension $LEGACY_UUID is intentionally not re-enabled"
relogin_notice
printf '\n日志：%s\n' "$SSUI_LOG"
