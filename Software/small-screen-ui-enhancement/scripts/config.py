#!/usr/bin/env python3
"""Configuration tool for small-screen-ui-enhancement.

Reads config/ui-config.yaml, validates it, and generates the runtime files
(~/.config/small-screen-ui-enhancement/runtime.json + .css) that the GNOME
Shell extension consumes.  The extension contains no user-tunable values of
its own: this file is the single source of truth.

Commands:
  get <dotted.key>         print one effective value
  effective-json           print the effective configuration as JSON
  validate                 validate the configuration (exit 1 on errors)
  write-runtime <dir>      write runtime.json and the scoped stylesheet
  css <file>               write only the stylesheet
  summary                  print key=value lines used by the shell scripts
"""

import json
import os
import sys
import time

try:
    import yaml
except ImportError:
    sys.stderr.write(
        "error: PyYAML is required (python3-yaml). Install it with:\n"
        "  sudo apt install python3-yaml\n")
    sys.exit(2)

PKG_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.environ.get("SSUI_CONFIG",
                        os.path.join(PKG_DIR, "config", "ui-config.yaml"))
VERSION = "1.0.0"

DEFAULTS = {
    "ui": {"enabled": True},
    "display": {
        "respect_system_scale": True,
        "system_scale": "auto",
    },
    "launcher": {
        "columns": 4,
        "rows": 2,
        "apps_per_page": 8,
        "icon_scaling": True,
        "icon_ratio": 0.95,
        "preserve_aspect_ratio": True,
        "chrome_on_first_page": True,
        "chrome_app_id": "google-chrome.desktop",
        "label_max_lines": 1,
        "page_padding": 6,
        "tile_padding": 2,
        "column_spacing": 6,
        "row_spacing": 6,
        "min_icon_size": 16,
        "max_icon_size": 64,
    },
    "keyboard": {
        "fit_available_height": True,
        "prevent_bottom_clipping": True,
        "preserve_touch_targets": True,
        "max_height_fraction": 0.60,
    },
    "appearance": {
        "theme": "dark",
        "compact_spacing": True,
        "proportional_labels": True,
    },
    "safety": {
        "backup_before_apply": True,
        "auto_rollback_on_failure": True,
        "modify_global_scale": False,
    },
}

# Theme defaults for GNOME Shell 48's .icon-grid; used when compact_spacing
# is disabled.  These are the values shipped in /usr/share/gnome-shell/
# gnome-shell.css and are only used for the runtime size calculation.
THEME_METRICS = {
    "page_padding": 18,
    "page_padding_y": 24,
    "column_spacing": 12,
    "row_spacing": 12,
    "tile_padding": 12,
    "icon_padding": 6,
    "label_spacing": 6,
}


def _deep_merge(base, override):
    out = dict(base)
    for key, value in (override or {}).items():
        if isinstance(value, dict) and isinstance(out.get(key), dict):
            out[key] = _deep_merge(out[key], value)
        else:
            out[key] = value
    return out


def load():
    if not os.path.isfile(CONFIG):
        raise SystemExit(f"error: config not found: {CONFIG}")
    with open(CONFIG, encoding="utf-8") as handle:
        data = yaml.safe_load(handle) or {}
    if not isinstance(data, dict):
        raise SystemExit(f"error: {CONFIG} must contain a YAML mapping")
    return _deep_merge(DEFAULTS, data)


def get_dotted(cfg, dotted):
    node = cfg
    for part in dotted.split("."):
        if not isinstance(node, dict) or part not in node:
            raise KeyError(dotted)
        node = node[part]
    return node


def metrics(cfg):
    launcher = cfg["launcher"]
    if cfg["appearance"].get("compact_spacing", True):
        return {
            "page_padding": int(launcher["page_padding"]),
            "page_padding_y": int(launcher["page_padding"]),
            "column_spacing": int(launcher["column_spacing"]),
            "row_spacing": int(launcher["row_spacing"]),
            "tile_padding": int(launcher["tile_padding"]),
            "icon_padding": 0,
            "label_spacing": 1,
        }
    return dict(THEME_METRICS)


def validate(cfg):
    errors = []
    warnings = []
    launcher = cfg["launcher"]
    display = cfg["display"]
    keyboard = cfg["keyboard"]
    appearance = cfg["appearance"]
    safety = cfg["safety"]

    def is_int(value):
        return isinstance(value, int) and not isinstance(value, bool)

    if not isinstance(cfg["ui"].get("enabled"), bool):
        errors.append("ui.enabled must be true or false")

    if display.get("respect_system_scale") is not True:
        errors.append("display.respect_system_scale must be true; this package "
                      "never changes the system scale")
    scale = display.get("system_scale", "auto")
    if scale != "auto" and not (isinstance(scale, (int, float)) and scale > 0):
        errors.append("display.system_scale must be 'auto' or a positive number")

    if safety.get("modify_global_scale") is not False:
        errors.append("safety.modify_global_scale must be false; changing the "
                      "global scale is out of scope and unsafe here")

    if not is_int(launcher.get("columns")) or not 1 <= launcher["columns"] <= 12:
        errors.append("launcher.columns must be an integer in 1..12")
    if not is_int(launcher.get("rows")) or not 1 <= launcher["rows"] <= 12:
        errors.append("launcher.rows must be an integer in 1..12")
    if not is_int(launcher.get("apps_per_page")):
        errors.append("launcher.apps_per_page must be an integer")
    elif (is_int(launcher.get("columns")) and is_int(launcher.get("rows"))
          and launcher["apps_per_page"] != launcher["columns"] * launcher["rows"]):
        errors.append("launcher.apps_per_page must equal columns * rows "
                      f"({launcher['columns']} * {launcher['rows']} = "
                      f"{launcher['columns'] * launcher['rows']})")

    ratio = launcher.get("icon_ratio")
    if not isinstance(ratio, (int, float)) or not 0.5 <= ratio <= 1.0:
        errors.append("launcher.icon_ratio must be a number in 0.5..1.0")

    for key in ("page_padding", "tile_padding", "column_spacing", "row_spacing",
                "min_icon_size", "max_icon_size"):
        if not is_int(launcher.get(key)) or launcher[key] < 0:
            errors.append(f"launcher.{key} must be a non-negative integer")
    if (is_int(launcher.get("min_icon_size"))
            and is_int(launcher.get("max_icon_size"))
            and launcher["min_icon_size"] > launcher["max_icon_size"]):
        errors.append("launcher.min_icon_size must not exceed max_icon_size")

    if launcher.get("label_max_lines") not in (1, 2, 3):
        errors.append("launcher.label_max_lines must be 1, 2 or 3")

    if launcher.get("chrome_on_first_page") and not launcher.get("chrome_app_id"):
        errors.append("launcher.chrome_app_id is required when "
                      "chrome_on_first_page is true")
    if not isinstance(launcher.get("chrome_on_first_page"), bool):
        errors.append("launcher.chrome_on_first_page must be true or false")

    for key in ("fit_available_height", "prevent_bottom_clipping",
                "preserve_touch_targets"):
        if not isinstance(keyboard.get(key), bool):
            errors.append(f"keyboard.{key} must be true or false")
    fraction = keyboard.get("max_height_fraction")
    if not isinstance(fraction, (int, float)) or not 0.30 <= fraction <= 0.75:
        errors.append("keyboard.max_height_fraction must be in 0.30..0.75")

    if appearance.get("theme") not in ("dark", "light", "follow"):
        errors.append("appearance.theme must be dark, light or follow")
    for key in ("compact_spacing", "proportional_labels"):
        if not isinstance(appearance.get(key), bool):
            errors.append(f"appearance.{key} must be true or false")

    for key in ("backup_before_apply", "auto_rollback_on_failure"):
        if not isinstance(safety.get(key), bool):
            errors.append(f"safety.{key} must be true or false")

    # Advisory only, using the app-grid viewport measured with AT-SPI on this
    # panel at 175% (621x358 logical).  The extension measures the real
    # allocation at runtime; this check just catches impossible layouts.
    if (is_int(launcher.get("columns")) and is_int(launcher.get("rows"))
            and launcher.get("page_padding") is not None):
        measured_w, measured_h = 621, 358
        m = metrics(cfg)
        cell_width = (measured_w - 2 * m["page_padding"]
                      - (launcher["columns"] - 1) * m["column_spacing"]) \
            / launcher["columns"]
        cell_height = (measured_h - 2 * m["page_padding_y"]
                       - (launcher["rows"] - 1) * m["row_spacing"]) \
            / launcher["rows"]
        vertical_room = (cell_height - 2 * m["tile_padding"]
                         - 2 * m["icon_padding"] - m["label_spacing"] - 24)
        icon_guess = min(cell_width - 2 * m["tile_padding"],
                         vertical_room)
        if icon_guess < launcher["min_icon_size"]:
            warnings.append(
                f"layout {launcher['columns']}x{launcher['rows']} is "
                f"physically too tight at this screen size "
                f"(estimated icon {icon_guess:.0f}px < min "
                f"{launcher['min_icon_size']}px)")
    return errors, warnings


def runtime_payload(cfg):
    return {
        "version": VERSION,
        "generated": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "enabled": cfg["ui"]["enabled"],
        "display": cfg["display"],
        "launcher": cfg["launcher"],
        "metrics": metrics(cfg),
        "keyboard": cfg["keyboard"],
        "appearance": cfg["appearance"],
        "safety": cfg["safety"],
    }


def stylesheet(cfg):
    m = metrics(cfg)
    compact = cfg["appearance"].get("compact_spacing", True)
    lines = [
        "/* Small Screen UI Enhancement - generated from ui-config.yaml",
        " * Scoped to .icon-grid only; loaded at runtime via St.Theme. */",
        ".icon-grid {",
        f"  column-spacing: {m['column_spacing']}px;",
        f"  row-spacing: {m['row_spacing']}px;",
        "  max-column-spacing: 36px;",
        "  max-row-spacing: 36px;",
        f"  page-padding-top: {m['page_padding_y']}px;",
        f"  page-padding-bottom: {m['page_padding_y']}px;",
        f"  page-padding-left: {m['page_padding']}px;",
        f"  page-padding-right: {m['page_padding']}px;",
        "}",
    ]
    if compact:
        lines += [
            ".icon-grid .overview-tile {",
            f"  padding: {m['tile_padding']}px;",
            "}",
            ".icon-grid .overview-icon {",
            "  padding: 0;",
            "}",
            ".icon-grid .overview-icon-with-label > StBoxLayout {",
            f"  spacing: {m['label_spacing']}px;",
            "}",
            ".icon-grid .overview-icon-with-label StLabel {",
            "  text-align: center;",
            "}",
        ]
    return "\n".join(lines) + "\n"


def write_runtime(directory):
    cfg = load()
    os.makedirs(directory, exist_ok=True)
    runtime = os.path.join(directory, "runtime.json")
    css = os.path.join(directory, "small-screen-ui.css")
    with open(runtime, "w", encoding="utf-8") as handle:
        json.dump(runtime_payload(cfg), handle, indent=2, sort_keys=True)
        handle.write("\n")
    with open(css, "w", encoding="utf-8") as handle:
        handle.write(stylesheet(cfg))
    print(runtime)
    print(css)


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    cmd = argv[1]
    cfg = load()

    if cmd == "get":
        if len(argv) != 3:
            sys.stderr.write("usage: config.py get <dotted.key>\n")
            return 2
        try:
            value = get_dotted(cfg, argv[2])
        except KeyError:
            sys.stderr.write(f"error: unknown key: {argv[2]}\n")
            return 2
        if isinstance(value, bool):
            print("true" if value else "false")
        elif isinstance(value, (dict, list)):
            print(json.dumps(value, ensure_ascii=False))
        else:
            print(value)
        return 0

    if cmd == "effective-json":
        print(json.dumps(runtime_payload(cfg), indent=2, sort_keys=True))
        return 0

    if cmd == "validate":
        errors, warnings = validate(cfg)
        for warning in warnings:
            print(f"WARN: {warning}")
        for error in errors:
            print(f"ERROR: {error}")
        if errors:
            return 1
        print("OK: config is valid")
        return 0

    if cmd == "write-runtime":
        if len(argv) != 3:
            sys.stderr.write("usage: config.py write-runtime <dir>\n")
            return 2
        write_runtime(argv[2])
        return 0

    if cmd == "css":
        if len(argv) != 3:
            sys.stderr.write("usage: config.py css <file>\n")
            return 2
        with open(argv[2], "w", encoding="utf-8") as handle:
            handle.write(stylesheet(cfg))
        print(argv[2])
        return 0

    if cmd == "estimate":
        if len(argv) != 5:
            sys.stderr.write("usage: config.py estimate <grid_w> <grid_h> "
                             "<label_height>\n")
            return 2
        width, height, label_height = (float(value) for value in argv[2:5])
        m = metrics(cfg)
        launcher = cfg["launcher"]

        def icon_for(columns, rows):
            cell_w = (width - 2 * m["page_padding"]
                      - (columns - 1) * m["column_spacing"]) / columns
            cell_h = (height - 2 * m["page_padding_y"]
                      - (rows - 1) * m["row_spacing"]) / rows
            budget_w = cell_w - 2 * m["tile_padding"] - 2 * m["icon_padding"]
            budget_h = (cell_h - 2 * m["tile_padding"]
                        - 2 * m["icon_padding"] - m["label_spacing"]
                        - label_height)
            raw = min(budget_w, budget_h) * launcher["icon_ratio"]
            size = max(launcher["min_icon_size"],
                       min(launcher["max_icon_size"], int(raw)))
            return max(0, size), cell_w, cell_h

        cols, rows = launcher["columns"], launcher["rows"]
        size, cell_w, cell_h = icon_for(cols, rows)
        print(f"configured={cols}x{rows} cell={cell_w:.1f}x{cell_h:.1f} "
              f"icon={size}")
        for alt_cols, alt_rows in ((6, 4), (4, 6), (5, 5)):
            if (alt_cols, alt_rows) == (cols, rows):
                continue
            alt_size, alt_w, alt_h = icon_for(alt_cols, alt_rows)
            print(f"alternative={alt_cols}x{alt_rows} "
                  f"cell={alt_w:.1f}x{alt_h:.1f} icon={alt_size}")
        return 0

    if cmd == "summary":
        payload = runtime_payload(cfg)
        launcher = payload["launcher"]
        keyboard = payload["keyboard"]
        print(f"COLUMNS={launcher['columns']}")
        print(f"ROWS={launcher['rows']}")
        print(f"APPS_PER_PAGE={launcher['apps_per_page']}")
        print(f"ICON_RATIO={launcher['icon_ratio']}")
        print(f"ICON_SCALING={'true' if launcher['icon_scaling'] else 'false'}")
        print(f"CHROME_ON_FIRST_PAGE="
              f"{'true' if launcher['chrome_on_first_page'] else 'false'}")
        print(f"KEYBOARD_FIT="
              f"{'true' if keyboard['fit_available_height'] else 'false'}")
        print(f"COMPACT_SPACING="
              f"{'true' if payload['appearance']['compact_spacing'] else 'false'}")
        print(f"THEME={payload['appearance']['theme']}")
        print(f"AUTO_ROLLBACK="
              f"{'true' if payload['safety']['auto_rollback_on_failure'] else 'false'}")
        return 0

    sys.stderr.write(f"error: unknown command: {cmd}\n")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
