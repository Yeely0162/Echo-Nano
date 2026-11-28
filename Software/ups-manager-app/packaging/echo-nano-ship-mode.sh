#!/bin/sh
# systemd-shutdown hook (installed in /usr/lib/systemd/system-shutdown/).
#
# systemd passes the shutdown verb as $1.  Battery ship mode is only for a
# real power-down: "reboot" and "kexec" must leave the BATFET alone, because
# the device is expected to come back up.  The helper re-checks the persisted
# "ship on shutdown" setting itself, so a disabled setting is a no-op, and
# every outcome is recorded in /var/lib/echo-nano/battery.state.
set -u

case "${1:-}" in
    poweroff|halt) ;;
    *) exit 0 ;;
esac

[ -x /usr/lib/echo-nano/echobattery-helper ] || exit 0
exec /usr/lib/echo-nano/echobattery-helper shutdown-hook
