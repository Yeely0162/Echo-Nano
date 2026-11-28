#!/usr/bin/env bash
# restore.sh - emergency restore to a backup taken by this package.
#
# Restores app-picker-layout and removes this extension from enabled-extensions.
# With --full it also restores favorite-apps and the scaling keys captured in
# the backup (only use it when you really want that snapshot back).
#
#   ./restore.sh                       restore the pre-enable backup
#   ./restore.sh --from <dir>          restore a specific backup
#   ./restore.sh --full                also restore favorites / text scaling
#   ./restore.sh --enable-previous-extension
#                                      also restore the backup's enabled list
#                                      (which may re-enable the old tweak)

set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SELF_DIR/scripts/common.sh"
SSUI_ACTION=restore

FROM=""
FULL=0
WITH_PREVIOUS=0
while [ $# -gt 0 ]; do
    case "$1" in
        --from)
            [ $# -ge 2 ] || die "--from needs a value"
            FROM="$2"
            shift 2
            ;;
        --force)
            # This script always restores the requested snapshot; --force is
            # accepted for enable.sh's automatic rollback.
            shift
            ;;
        --full)
            FULL=1
            shift
            ;;
        --enable-previous-extension)
            WITH_PREVIOUS=1
            shift
            ;;
        *)
            die "unknown argument: $1"
            ;;
    esac
done

print_header
section "Emergency restore"

if [ -n "$FROM" ]; then
    BACKUP_DIR="$(backup_dir_for "$FROM")" || die "backup not found: $FROM"
else
    # Prefer the newest backup from before this package was enabled, so the
    # emergency path really returns to the original desktop state.
    BACKUP_DIR="$(pre_enable_backup_dir 2>/dev/null)" || true
    if [ -z "$BACKUP_DIR" ]; then
        latest="$(latest_backup_dir)" || true
        [ -n "$latest" ] || die "no backups found in $BACKUP_ROOT"
        BACKUP_DIR="$BACKUP_ROOT/$latest"
    fi
fi
log "using backup: $BACKUP_DIR"

if extension_enabled; then
    settings_py enabled-remove "$EXT_UUID" >/dev/null \
        && log "disabled $EXT_UUID"
fi

if [ -f "$BACKUP_DIR/app-picker-layout.txt" ]; then
    settings_py restore org.gnome.shell app-picker-layout \
        "$BACKUP_DIR/app-picker-layout.txt" \
        || die "failed to restore app-picker-layout"
    log "restored app-picker-layout"
else
    log "${C_YELLOW}WARN:${C_RESET} backup has no app-picker-layout.txt"
fi

if [ "$FULL" -eq 1 ]; then
    for entry in \
        "org.gnome.shell favorite-apps favorite-apps.txt" \
        "org.gnome.desktop.interface text-scaling-factor text-scaling-factor.txt" \
        "org.gnome.desktop.interface scaling-factor scaling-factor.txt"; do
        set -- $entry
        if [ -f "$BACKUP_DIR/$3" ]; then
            settings_py restore "$1" "$2" "$BACKUP_DIR/$3" \
                && log "restored $1 $2"
        fi
    done
fi

if [ "$WITH_PREVIOUS" -eq 1 ] && [ -f "$BACKUP_DIR/enabled-extensions.txt" ]; then
    settings_py restore org.gnome.shell enabled-extensions \
        "$BACKUP_DIR/enabled-extensions.txt" \
        && log "restored the enabled-extensions list from the backup"
fi

section "Verification"
settings_py layout-summary 2>/dev/null || true
if extension_enabled; then
    log "${C_RED}ERROR:${C_RESET} $EXT_UUID is still enabled"
    exit 1
fi
log "${C_GREEN}restore complete${C_RESET}"
relogin_notice
printf '\n日志：%s\n' "$SSUI_LOG"
