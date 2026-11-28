#!/usr/bin/env bash
# verify-ui.sh - check that the installed/enabled state is consistent.
# Reads only; prints PASS / WARN / FAIL lines and exits 1 on hard failures.
#
#   verify-ui.sh [--post-apply]
#
# --post-apply: the shell has not re-scanned extensions yet, so the extension
# is not expected to be loaded.

set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=scripts/common.sh
. "$SCRIPT_DIR/common.sh"
SSUI_ACTION=verify

POST_APPLY=0
[ "${1:-}" = "--post-apply" ] && POST_APPLY=1

FAILURES=0
WARNINGS=0

pass() { printf 'PASS  %s\n' "$*"; }
warn() { WARNINGS=$((WARNINGS + 1)); printf 'WARN  %s\n' "$*"; }
fail() { FAILURES=$((FAILURES + 1)); printf 'FAIL  %s\n' "$*"; }
info() { printf 'INFO  %s\n' "$*"; }

section "Verification"

# 1. configuration ----------------------------------------------------------
if config_validate >/dev/null 2>&1; then
    pass "configuration valid ($CONFIG_FILE)"
else
    fail "configuration invalid; run scripts/config.py validate"
fi

# 2. runtime files ----------------------------------------------------------
if [ -f "$RUNTIME_JSON" ]; then
    if "$PYTHON_BIN" -c 'import json,sys; json.load(open(sys.argv[1]))' \
        "$RUNTIME_JSON" 2>/dev/null; then
        pass "runtime.json valid"
    else
        fail "runtime.json is not valid JSON"
    fi
else
    fail "runtime.json missing ($RUNTIME_JSON)"
fi

if [ -f "$RUNTIME_CSS" ]; then
    pass "stylesheet present"
else
    warn "stylesheet missing ($RUNTIME_CSS)"
fi

# 3. extension files --------------------------------------------------------
if extension_installed; then
    pass "extension installed ($EXT_DIR)"
    metadata_uuid="$("$PYTHON_BIN" - "$EXT_DIR/metadata.json" <<'PY'
import json, sys
try:
    print(json.load(open(sys.argv[1])).get("uuid", ""))
except Exception:
    print("")
PY
)"
    if [ "$metadata_uuid" = "$EXT_UUID" ]; then
        pass "metadata uuid matches"
    else
        fail "metadata uuid mismatch: '$metadata_uuid' (expected $EXT_UUID)"
    fi
else
    fail "extension files missing; run ./install.sh"
fi

# 4. enabled list -----------------------------------------------------------
enabled_count="$(settings_py enabled-list 2>/dev/null | grep -Fxc "$EXT_UUID" || true)"
case "$enabled_count" in
    1) pass "$EXT_UUID is enabled" ;;
    0) fail "$EXT_UUID is not in enabled-extensions" ;;
    *) fail "$EXT_UUID appears $enabled_count times in enabled-extensions" ;;
esac

# 5. app-picker-layout / Chrome --------------------------------------------
if is_true "$(config_get launcher.chrome_on_first_page 2>/dev/null)"; then
    chrome_id="$(config_get launcher.chrome_app_id 2>/dev/null)"
    if settings_py layout-check-chrome "$chrome_id" >/tmp/ssui-chrome.$$ 2>/dev/null; then
        pass "$chrome_id is page 1, position 1"
    else
        fail "$chrome_id is not on the first page, first slot"
        sed 's/^/      /' /tmp/ssui-chrome.$$ 2>/dev/null || true
    fi
    rm -f /tmp/ssui-chrome.$$
    if gsettings get org.gnome.shell favorite-apps 2>/dev/null | grep -q "$chrome_id"; then
        warn "$chrome_id is a favorite; GNOME Shell hides favorites from the app grid"
    fi
else
    info "chrome_on_first_page disabled"
fi

# 6. display scale protection ----------------------------------------------
current_scale="$(current_scale)"
baseline_scale="$(scale_from_file "$STATE_DIR/display-baseline.txt" 2>/dev/null || true)"
configured_scale="$(config_get display.system_scale)"
if [ -z "$current_scale" ]; then
    warn "could not read the current display scale"
elif [ "$configured_scale" != "auto" ]; then
    if "$PYTHON_BIN" - "$current_scale" "$configured_scale" <<'PY'
import sys
a, b = float(sys.argv[1]), float(sys.argv[2])
sys.exit(0 if abs(a - b) < 1e-6 else 1)
PY
    then
        pass "display scale still $current_scale (as configured)"
    else
        fail "display scale is $current_scale, configured $configured_scale"
    fi
elif [ -n "$baseline_scale" ]; then
    if "$PYTHON_BIN" - "$current_scale" "$baseline_scale" <<'PY'
import sys
a, b = float(sys.argv[1]), float(sys.argv[2])
sys.exit(0 if abs(a - b) < 1e-6 else 1)
PY
    then
        pass "display scale unchanged ($current_scale)"
    else
        warn "display scale changed since the baseline ($baseline_scale -> $current_scale); " \
            "this package never writes it"
    fi
else
    info "no scale baseline recorded yet (enable.sh records it)"
fi

# 7. screen keyboard setting ------------------------------------------------
if is_true "$(gsettings get org.gnome.desktop.a11y.applications screen-keyboard-enabled 2>/dev/null)"; then
    pass "screen keyboard is enabled"
else
    warn "screen keyboard is disabled; the keyboard fit fix has no visible effect"
fi

# 8. extension session state ------------------------------------------------
if have gnome-extensions; then
    state="$(gnome-extensions info "$EXT_UUID" 2>/dev/null \
        | sed -n 's/^[[:space:]]*State: //p' | head -n 1)"
    case "$state" in
        ACTIVE)
            pass "extension loaded in this session (ACTIVE)"
            ;;
        ERROR)
            fail "extension failed to load (State: ERROR)"
            gnome-extensions info "$EXT_UUID" 2>/dev/null \
                | sed -n '/Error/,+4p' | sed 's/^/      /' || true
            ;;
        INACTIVE|"")
            if [ "$POST_APPLY" -eq 1 ]; then
                info "extension not loaded yet (normal: GNOME scans extensions at login)"
            else
                warn "extension is enabled but not loaded; log out/in once"
            fi
            ;;
        *)
            info "extension state: $state"
            ;;
    esac
fi

# 9. duplicate entries ------------------------------------------------------
dup_chrome="$(settings_py layout-summary 2>/dev/null | grep -c 'chrome-at-0' || true)"
if [ "${dup_chrome:-0}" -gt 1 ]; then
    warn "Chrome appears at position 0 on more than one page"
fi

section "Result"
if [ "$FAILURES" -gt 0 ]; then
    printf '%sFAILED%s: %d failure(s), %d warning(s)\n' \
        "$C_RED" "$C_RESET" "$FAILURES" "$WARNINGS"
    exit 1
fi
printf '%sPASSED%s: 0 failures, %d warning(s)\n' \
    "$C_GREEN" "$C_RESET" "$WARNINGS"
exit 0
