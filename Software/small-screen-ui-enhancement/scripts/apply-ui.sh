#!/usr/bin/env bash
# apply-ui.sh - install the user-level extension files and write the runtime
# configuration.  Called by enable.sh; can also be run directly (it is
# idempotent and does not back up by itself).
#
#   apply-ui.sh [--backup-dir <dir>]

set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SCRIPT_DIR/common.sh"

BACKUP_DIR=""

while [ $# -gt 0 ]; do
    case "$1" in
        --backup-dir)
            [ $# -ge 2 ] || die "--backup-dir needs a value"
            BACKUP_DIR="$2"
            shift 2
            ;;
        *)
            die "unknown argument: $1"
            ;;
    esac
done

section "Applying small-screen UI enhancement"

require_tools "$PYTHON_BIN" gsettings gdbus
"$PYTHON_BIN" -c 'import yaml, gi' 2>/dev/null \
    || die "missing Python modules (need python3-yaml and python3-gi)"

config_validate || die "configuration is invalid; nothing was changed"

if ! is_true "$(config_get ui.enabled)"; then
    die "ui.enabled is false in $CONFIG_FILE; refusing to apply"
fi

# --- runtime configuration (single source of truth) -------------------------
log "writing runtime configuration..."
mkdir -p "$RUNTIME_DIR" || die "cannot create $RUNTIME_DIR"
"$PYTHON_BIN" "$SCRIPT_DIR/config.py" write-runtime "$RUNTIME_DIR" \
    >>"$SSUI_LOG" 2>&1 \
    || die "failed to write runtime configuration"
log "runtime: $RUNTIME_JSON"
log "stylesheet: $RUNTIME_CSS"

# --- user-level GNOME Shell extension --------------------------------------
if [ ! -f "$TEMPLATE_DIR/extension/metadata.json" ] \
    || [ ! -f "$TEMPLATE_DIR/extension/extension.js" ]; then
    die "extension templates are missing (expected $TEMPLATE_DIR/extension)"
fi

log "installing extension to $EXT_DIR"
mkdir -p "$EXT_DIR" || die "cannot create $EXT_DIR"
for file in metadata.json extension.js; do
    if ! cmp -s "$TEMPLATE_DIR/extension/$file" "$EXT_DIR/$file"; then
        cp "$TEMPLATE_DIR/extension/$file" "$EXT_DIR/$file" \
            || die "cannot install $file"
        log "installed $file"
    else
        log_file_only "unchanged: $file"
    fi
done
chmod 0644 "$EXT_DIR/metadata.json" "$EXT_DIR/extension.js" 2>/dev/null || true

# --- remove the deprecated ad-hoc tweak ------------------------------------
if legacy_enabled; then
    settings_py enabled-remove "$LEGACY_UUID" >/dev/null \
        || die "could not disable legacy extension $LEGACY_UUID"
    log "disabled deprecated extension: $LEGACY_UUID"
    if [ -n "$BACKUP_DIR" ] && [ -d "$BACKUP_DIR/extensions/$LEGACY_UUID" ]; then
        log "legacy extension files archived in $BACKUP_DIR/extensions/$LEGACY_UUID"
    fi
else
    log_file_only "legacy extension not enabled"
fi

# --- enable ours (typed, idempotent) --------------------------------------
log "enabling $EXT_UUID"
settings_py enabled-add "$EXT_UUID" >/dev/null || die "could not enable extension"

# --- Chrome on the first app-grid page ------------------------------------
if is_true "$(config_get launcher.chrome_on_first_page)"; then
    chrome_id="$CHROME_APP_ID"
    if have gsettings && gsettings get org.gnome.shell favorite-apps 2>/dev/null \
        | grep -q "$chrome_id"; then
        log "WARN: $chrome_id is in favorite-apps; GNOME omits favorites from the app grid"
    fi
    settings_py layout-insert-chrome "$chrome_id" || die "could not update app-picker-layout"
fi

# --- post-apply snapshot (used by disable.sh to detect user edits) ---------
if [ -n "$BACKUP_DIR" ]; then
    "$SCRIPT_DIR/backup-config.sh" snapshot "$BACKUP_DIR" after 2>>"$SSUI_LOG" \
        || log "WARN: could not write post-apply snapshot"
fi

log "${C_GREEN}apply complete${C_RESET}"
