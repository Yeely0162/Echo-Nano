#!/usr/bin/env bash
# restore-ui.sh - implementation entry point used by enable.sh (auto-rollback)
# and by ./restore.sh.  The logic lives in ../restore.sh.
set -u
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "$SELF_DIR/../restore.sh" "$@"
