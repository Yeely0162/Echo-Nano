#!/usr/bin/env bash
# backup-config.sh - create/read backups of the desktop state this package
# may touch.  Read-only with respect to the live desktop.
#
#   backup-config.sh create [tag]        create a timestamped backup dir
#   backup-config.sh snapshot <dir> <tag>  record the post-apply state
#   backup-config.sh list                list backups, newest last
#   backup-config.sh show <dir>          show the files in a backup

set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SCRIPT_DIR/common.sh"

KEY_SCHEMAS=(
    "org.gnome.shell|enabled-extensions|enabled-extensions.txt"
    "org.gnome.shell|app-picker-layout|app-picker-layout.txt"
    "org.gnome.shell|favorite-apps|favorite-apps.txt"
    "org.gnome.desktop.interface|text-scaling-factor|text-scaling-factor.txt"
    "org.gnome.desktop.interface|scaling-factor|scaling-factor.txt"
)

create_backup() {
    local tag="${1:-manual}"
    local stamp dir
    stamp="$(date +%Y%m%d-%H%M%S)"
    dir="$BACKUP_ROOT/$stamp-$tag"
    # Never reuse an existing directory (same-second double invocation).
    local suffix=1
    while [ -e "$dir" ]; do
        dir="$BACKUP_ROOT/$stamp-$tag-$suffix"
        suffix=$((suffix + 1))
    done
    mkdir -p "$dir" || die "cannot create backup dir: $dir"

    log "creating backup: $dir"
    local entry schema key file
    for entry in "${KEY_SCHEMAS[@]}"; do
        IFS='|' read -r schema key file <<<"$entry"
        if ! settings_py dump "$schema" "$key" "$dir/$file" 2>>"$SSUI_LOG"; then
            log "WARN: could not dump $schema $key"
        fi
    done

    settings_py display-scale >"$dir/display.txt" 2>>"$SSUI_LOG" || true
    detect_script >"$dir/environment.txt" 2>>"$SSUI_LOG" || true

    {
        printf 'timestamp=%s\n' "$(date -Is)"
        printf 'package_version=%s\n' "$(package_version)"
        printf 'action=%s\n' "${SSUI_ACTION:-unknown}"
        printf 'tag=%s\n' "$tag"
        printf 'hostname=%s\n' "$(hostname 2>/dev/null || echo unknown)"
        printf 'user=%s\n' "${USER:-$(id -un)}"
        printf 'session_type=%s\n' "$(detect_session_type)"
        printf 'desktop=%s\n' "$(detect_desktop_name)"
        printf 'package_dir=%s\n' "$PKG_DIR"
        printf 'scale=%s\n' "$(scale_from_file "$dir/display.txt" 2>/dev/null || echo unknown)"
        printf 'legacy_enabled=%s\n' "$(legacy_enabled && echo yes || echo no)"
        printf 'extension_enabled=%s\n' "$(extension_enabled && echo yes || echo no)"
    } >"$dir/meta.txt"

    if [ -d "$XDG_DATA_HOME/gnome-shell/extensions/$LEGACY_UUID" ]; then
        mkdir -p "$dir/extensions"
        cp -a "$XDG_DATA_HOME/gnome-shell/extensions/$LEGACY_UUID" \
            "$dir/extensions/$LEGACY_UUID"
    fi
    if [ -d "$EXT_DIR" ]; then
        mkdir -p "$dir/extensions"
        cp -a "$EXT_DIR" "$dir/extensions/$EXT_UUID"
    fi

    snapshot_backup "$dir" "$tag"

    if have sha256sum; then
        ( cd "$dir" && find . -type f ! -name SHA256SUMS -print0 \
            | sort -z | xargs -0 sha256sum >SHA256SUMS ) 2>>"$SSUI_LOG" || true
    fi

    printf '%s\n' "$dir" >"$BACKUP_ROOT/last"
    log "backup done: $dir"
    printf '%s\n' "$dir"
}

snapshot_backup() {
    local dir="${1:-}" tag="${2:-snapshot}"
    dir="$(backup_dir_for "$dir")" || die "backup dir not found: ${1:-}"
    settings_py dump org.gnome.shell enabled-extensions \
        "$dir/enabled-extensions.$tag.txt" 2>>"$SSUI_LOG" || true
    settings_py dump org.gnome.shell app-picker-layout \
        "$dir/app-picker-layout.$tag.txt" 2>>"$SSUI_LOG" || true
    settings_py display-scale >"$dir/display.$tag.txt" 2>>"$SSUI_LOG" || true
    printf 'snapshot=%s at %s\n' "$tag" "$(date -Is)" >>"$dir/meta.txt"
}

list_backups() {
    [ -d "$BACKUP_ROOT" ] || { echo "no backups"; return 0; }
    find "$BACKUP_ROOT" -mindepth 1 -maxdepth 1 -type d -name '20*' \
        -printf '%f\n' 2>/dev/null | sort
}

main() {
    local cmd="${1:-}"
    case "$cmd" in
        create)
            create_backup "${2:-manual}"
            ;;
        snapshot)
            [ $# -ge 2 ] || die "usage: backup-config.sh snapshot <dir> [tag]"
            snapshot_backup "$2" "${3:-after}"
            ;;
        list)
            list_backups
            ;;
        show)
            [ -n "${2:-}" ] || die "usage: backup-config.sh show <dir>"
            dir="$(backup_dir_for "$2")" || die "backup not found: $2"
            find "$dir" -maxdepth 2 -type f -printf '%P\n' | sort
            ;;
        *)
            sed -n '3,8p' "$0"
            exit 2
            ;;
    esac
}

main "$@"
