#!/usr/bin/env python3
"""Desktop settings helper for small-screen-ui-enhancement.

Uses Gio/GLib so that typed GVariant values (notably org.gnome.shell
app-picker-layout, an aa{sv}) round-trip without lossy text munging.
Everything here is user-level: no root, no dconf system database.
"""

import sys

import gi

gi.require_version("GLib", "2.0")
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib  # noqa: E402

SHELL_SCHEMA = "org.gnome.shell"


def shell_settings():
    return Gio.Settings.new(SHELL_SCHEMA)


# ---------------------------------------------------------------------------
# Typed key dump / restore (used for backups and rollback)
# ---------------------------------------------------------------------------

def cmd_dump(schema, key, path):
    settings = Gio.Settings.new(schema)
    value = settings.get_value(key)
    text = value.print_(True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text + "\n")


def cmd_restore(schema, key, path):
    with open(path, encoding="utf-8") as handle:
        text = handle.read().strip()
    parsed = GLib.Variant.parse(None, text, None, None)
    settings = Gio.Settings.new(schema)
    settings.set_value(key, parsed)
    current = settings.get_value(key)
    if current.print_(True) != parsed.print_(True):
        sys.stderr.write(f"error: restore verification failed for {schema} {key}\n")
        return 1
    return 0


# ---------------------------------------------------------------------------
# Display configuration (read-only; this package never changes the scale)
# ---------------------------------------------------------------------------

def display_state():
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    reply = bus.call_sync(
        "org.gnome.Mutter.DisplayConfig",
        "/org/gnome/Mutter/DisplayConfig",
        "org.gnome.Mutter.DisplayConfig",
        "GetCurrentState",
        None,
        None,
        Gio.DBusCallFlags.NONE,
        -1,
        None,
    )
    return reply.unpack()


def cmd_display_scale():
    try:
        _serial, monitors, logical_monitors, _props = display_state()
    except GLib.Error as error:
        print(f"scale=none logical=0x0 error={error.message}")
        return 1

    if not logical_monitors:
        print("scale=none logical=0x0 monitors=0")
        return 0

    # Prefer the primary logical monitor; otherwise the first one.
    chosen = None
    for lm in logical_monitors:
        if lm[4]:
            chosen = lm
            break
    if chosen is None:
        chosen = logical_monitors[0]

    _x, _y, scale, transform, primary, lm_monitors, _lm_props = chosen
    connector = lm_monitors[0][0] if lm_monitors else "unknown"

    mode_w = mode_h = 0
    refresh = 0.0
    supported = []
    for monitor in monitors:
        (m_connector, _vendor, _product, _serial) = monitor[0]
        if m_connector != connector:
            continue
        for mode in monitor[1]:
            _mode_id, width, height, rate, _pref_scale, scales, mode_props = mode
            if mode_props.get("is-current"):
                mode_w, mode_h, refresh = width, height, rate
                supported = list(scales)
                break

    if transform in (1, 3, 5, 7):
        logical_w, logical_h = mode_h / scale, mode_w / scale
    else:
        logical_w, logical_h = mode_w / scale, mode_h / scale
    logical_w, logical_h = round(logical_w), round(logical_h)
    supported_text = ",".join(repr(float(value)) for value in supported)
    print(f"connector={connector} mode={mode_w}x{mode_h}@{refresh:g} "
          f"scale={scale!r} logical={logical_w}x{logical_h} "
          f"primary={'yes' if primary else 'no'} supported={supported_text}")
    return 0


# ---------------------------------------------------------------------------
# Extension enable/disable (typed, idempotent)
# ---------------------------------------------------------------------------

def cmd_enabled_list():
    for uuid in shell_settings().get_strv("enabled-extensions"):
        print(uuid)


def cmd_enabled_add(uuid):
    settings = shell_settings()
    enabled = settings.get_strv("enabled-extensions")
    if uuid in enabled:
        print("already-enabled")
        return 0
    settings.set_strv("enabled-extensions", enabled + [uuid])
    print("enabled")
    return 0


def cmd_enabled_remove(uuid):
    settings = shell_settings()
    enabled = settings.get_strv("enabled-extensions")
    filtered = [item for item in enabled if item != uuid]
    if len(filtered) == len(enabled):
        print("already-disabled")
        return 0
    settings.set_strv("enabled-extensions", filtered)
    print("disabled")
    return 0


# ---------------------------------------------------------------------------
# app-picker-layout manipulation (official GNOME mechanism)
# ---------------------------------------------------------------------------

def _deep_unpack(value):
    """Recursively unpack GVariant containers (recursiveUnpack is not
    available in every PyGObject release)."""
    if isinstance(value, GLib.Variant):
        return _deep_unpack(value.unpack())
    if isinstance(value, dict):
        return {key: _deep_unpack(item) for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [_deep_unpack(item) for item in value]
    return value


def _unpack_layout(settings):
    return _deep_unpack(settings.get_value("app-picker-layout"))


def _to_variant(value):
    """Wrap a plain Python value in the variant expected inside a{sv}."""
    if isinstance(value, bool):
        return GLib.Variant("b", value)
    if isinstance(value, int):
        return GLib.Variant("i", value)
    if isinstance(value, float):
        return GLib.Variant("d", value)
    if isinstance(value, str):
        return GLib.Variant("s", value)
    if isinstance(value, (list, tuple)):
        return GLib.Variant("av", [_to_variant(item) for item in value])
    if isinstance(value, dict):
        return GLib.Variant(
            "a{sv}", {key: _to_variant(item) for key, item in value.items()})
    return GLib.Variant("s", str(value))


def _pack_layout(pages):
    packed = []
    for page in pages:
        packed_page = {}
        for app_id, props in page.items():
            if not isinstance(props, dict):
                props = {}
            packed_page[app_id] = GLib.Variant(
                "a{sv}", {key: _to_variant(item)
                          for key, item in props.items()})
        packed.append(packed_page)
    return GLib.Variant("aa{sv}", packed)


def _normalized_pages(settings):
    raw = _unpack_layout(settings)
    if raw is None:
        return []
    pages = []
    for page in raw:
        normalized = {}
        for app_id, props in page.items():
            normalized[app_id] = dict(props) if isinstance(props, dict) else {}
        pages.append(normalized)
    return pages


def cmd_layout_insert(app_id):
    settings = shell_settings()
    pages = _normalized_pages(settings)
    if not pages:
        pages = [{}]

    for page in pages:
        page.pop(app_id, None)

    def position_of(item):
        props = item[1]
        value = props.get("position", 1 << 30)
        return value if isinstance(value, int) else (1 << 30)

    existing = sorted(pages[0].items(), key=position_of)
    new_page = {app_id: {"position": 0}}
    for index, (existing_id, props) in enumerate(existing, start=1):
        props = dict(props)
        props["position"] = index
        new_page[existing_id] = props
    pages[0] = new_page

    settings.set_value("app-picker-layout", _pack_layout(pages))
    print(f"app-picker-layout: {app_id} -> page 0 position 0")
    return 0


def _find_app(pages, app_id):
    for page_index, page in enumerate(pages):
        if app_id in page:
            props = page[app_id]
            position = props.get("position") if isinstance(props, dict) else None
            return page_index, position
    return None, None


def cmd_layout_check(app_id):
    pages = _normalized_pages(shell_settings())
    page, position = _find_app(pages, app_id)
    if page is None:
        print(f"chrome=missing app={app_id}")
        return 1
    print(f"chrome=page{page + 1} position={position} app={app_id}")
    return 0 if page == 0 and position == 0 else 1


def cmd_layout_summary():
    pages = _normalized_pages(shell_settings())
    print(f"pages={len(pages)}")
    for index, page in enumerate(pages):
        chrome = " chrome-at-0" if page.get(
            "google-chrome.desktop", {}).get("position") == 0 else ""
        print(f"page{index + 1}: {len(page)} apps{chrome}")
    return 0


def _flatten_order(pages):
    """Ordered app ids, page by page and position by position.

    GNOME re-saves app-picker-layout when the grid reflows (e.g. after this
    package changes the page size).  That keeps the same app order but
    redistributes page/position values, so an exact GVariant comparison is
    too strict for deciding whether the user edited the layout.
    """
    ordered = []
    for page in pages:
        def position_of(item):
            value = item[1].get("position", 1 << 30)
            return value if isinstance(value, int) else (1 << 30)
        for app_id, _props in sorted(page.items(), key=position_of):
            ordered.append(app_id)
    return ordered


def _pages_from_file(path):
    with open(path, encoding="utf-8") as handle:
        text = handle.read().strip()
    parsed = _deep_unpack(GLib.Variant.parse(None, text, None, None))
    pages = []
    for page in parsed or []:
        pages.append({app_id: dict(props) if isinstance(props, dict) else {}
                      for app_id, props in page.items()})
    return pages


def cmd_layout_compare(path):
    """Exit 0 when the current layout has the same ordered app list as path.

    Used by disable.sh: GNOME rewriting pages/positions is not a user edit, so
    it must not block restoring the pre-enable layout.  Adding, removing or
    reordering apps is a user edit and returns 1.
    """
    current = _flatten_order(_normalized_pages(shell_settings()))
    try:
        reference = _flatten_order(_pages_from_file(path))
    except (OSError, GLib.Error) as error:
        sys.stderr.write(f"error: cannot read {path}: {error}\n")
        return 2
    if current == reference:
        print("layout-order=same")
        return 0
    print("layout-order=changed")
    return 1


# ---------------------------------------------------------------------------

def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    command = argv[1]

    if command == "dump" and len(argv) == 5:
        return cmd_dump(argv[2], argv[3], argv[4]) or 0
    if command == "restore" and len(argv) == 5:
        return cmd_restore(argv[2], argv[3], argv[4])
    if command == "display-scale" and len(argv) == 2:
        return cmd_display_scale()
    if command == "enabled-list" and len(argv) == 2:
        return cmd_enabled_list() or 0
    if command == "enabled-add" and len(argv) == 3:
        return cmd_enabled_add(argv[2])
    if command == "enabled-remove" and len(argv) == 3:
        return cmd_enabled_remove(argv[2])
    if command == "layout-insert-chrome":
        app_id = argv[2] if len(argv) == 3 else "google-chrome.desktop"
        return cmd_layout_insert(app_id)
    if command == "layout-check-chrome":
        app_id = argv[2] if len(argv) == 3 else "google-chrome.desktop"
        return cmd_layout_check(app_id)
    if command == "layout-summary" and len(argv) == 2:
        return cmd_layout_summary()
    if command == "layout-compare" and len(argv) == 3:
        return cmd_layout_compare(argv[2])

    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
