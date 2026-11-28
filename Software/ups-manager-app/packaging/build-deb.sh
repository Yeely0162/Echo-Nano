#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT="$ROOT/build/pkg"
VERSION=$(sed -n 's/^Version:[[:space:]]*//p' "$ROOT/packaging/debian/control" | head -n 1)
ARCH=$(sed -n 's/^Architecture:[[:space:]]*//p' "$ROOT/packaging/debian/control" | head -n 1)
[ -n "$VERSION" ] && [ -n "$ARCH" ] || { echo "Cannot read version/arch from packaging/debian/control" >&2; exit 1; }
DEB="$ROOT/echo-nano-display_${VERSION}_${ARCH}.deb"
rm -rf "$OUT"
mkdir -p "$OUT/DEBIAN" "$OUT/usr/bin" "$OUT/usr/lib/systemd/system" \
  "$OUT/usr/lib/systemd/system-shutdown" \
  "$OUT/usr/share/echo-nano/templates" "$OUT/usr/share/echo-nano/dts" \
  "$OUT/usr/share/echo-nano/screens" "$OUT/usr/share/echo-nano/examples" \
  "$OUT/usr/share/doc/echo-nano-display" "$OUT/etc/echo-nano" \
  "$OUT/usr/share/applications" "$OUT/usr/lib/echo-nano"
install -m 0755 "$ROOT/build/echodashd" "$OUT/usr/bin/echodashd"
install -m 0755 "$ROOT/build/echonano-studio" "$OUT/usr/bin/echonano-studio"
install -m 0644 "$ROOT/packaging/echo-nano-studio.desktop" "$OUT/usr/share/applications/"
ln -s echodashd "$OUT/usr/bin/echodashctl"
install -m 0644 "$ROOT/packaging/echo-nano-display.service" "$OUT/usr/lib/systemd/system/"
# The battery helper is the only program that touches the BQ27220/BQ25895.
# postinst makes it setuid root, executable by echo-nano-display only.
install -m 0755 "$ROOT/build/echobattery-helper" "$OUT/usr/lib/echo-nano/echobattery-helper"
install -m 0644 "$ROOT/packaging/echo-nano-battery-apply.service" "$OUT/usr/lib/systemd/system/"
install -m 0644 "$ROOT/packaging/echo-nano-battery-shutdown-record.service" "$OUT/usr/lib/systemd/system/"
install -m 0755 "$ROOT/packaging/echo-nano-ship-mode.sh" "$OUT/usr/lib/systemd/system-shutdown/echo-nano-ship-mode.sh"
install -m 0640 "$ROOT/packaging/battery.conf" "$OUT/etc/echo-nano/battery.conf"
install -m 0644 "$ROOT/packaging/display.conf" "$OUT/etc/echo-nano/display.conf"
install -m 0644 "$ROOT/packaging/templates/"*.layout "$OUT/usr/share/echo-nano/templates/"
install -m 0644 "$ROOT/screens/"*.screen "$OUT/usr/share/echo-nano/screens/"
install -m 0644 "$ROOT/packaging/examples/"*.conf "$OUT/usr/share/echo-nano/examples/"
install -m 0644 "$ROOT/packaging/dts/"* "$OUT/usr/share/echo-nano/dts/"
install -m 0644 "$ROOT/README.md" "$OUT/usr/share/doc/echo-nano-display/README"
install -m 0644 "$ROOT/third_party/lvgl/LICENCE.txt" "$OUT/usr/share/doc/echo-nano-display/LVGL-LICENCE"
install -m 0644 "$ROOT/packaging/debian/control" "$OUT/DEBIAN/control"
install -m 0644 "$ROOT/packaging/debian/conffiles" "$OUT/DEBIAN/conffiles"
install -m 0755 "$ROOT/packaging/postinst" "$OUT/DEBIAN/postinst"
install -m 0755 "$ROOT/packaging/prerm" "$OUT/DEBIAN/prerm"
install -m 0755 "$ROOT/packaging/postrm" "$OUT/DEBIAN/postrm"
dpkg-deb --build --root-owner-group "$OUT" "$DEB"
printf 'Created %s\n' "$DEB"
