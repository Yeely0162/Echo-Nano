# Environment Audit — Orange Pi Zero 3W / LG Wing small screen

Date: 2026-11-22
Auditor: automated read-only inspection over SSH (no changes during this phase)
Package: small-screen-ui-enhancement 1.0.0

The task book requires an environment audit **before** any change. This
document records what was measured, where each value came from, and the real
root causes of the three problems (app grid, keyboard, "disappearing" apps).
No kernel, GPU, Mesa, device-tree, DSI, Xorg, Wayland, Mutter, or display-scale
change is part of this work.

---

## 1. System and desktop

| Item | Value | Source |
|---|---|---|
| Board | Orange Pi Zero 3W | `/proc/device-tree/model` |
| OS | Orange Pi 1.0.2 Trixie (Debian 13) | `/etc/os-release` |
| Kernel | 6.6.98-sun60iw2 | `uname -r` |
| Session | **Wayland** | `XDG_SESSION_TYPE` |
| Desktop | GNOME | `XDG_CURRENT_DESKTOP` |
| Shell | GNOME Shell **48.7-0+deb13u2** | `gnome-shell --version` |
| Display manager | gdm | `loginctl` / `ps` |
| Compositor | Mutter (Wayland) | session type + D-Bus DisplayConfig |
| Shell JS source | `/usr/lib/gnome-shell/libshell-16.so` (`gresource`) | extracted with `gresource` |

The shell sources used for the analysis were extracted read-only to
`/tmp/gsrc/` with:

```bash
gresource extract /usr/lib/gnome-shell/libshell-16.so \
    /org/gnome/shell/ui/appDisplay.js > /tmp/gsrc/appDisplay.js
# likewise iconGrid.js, overview.js, overviewControls.js, layout.js,
# keyboard.js, shell.css
```

---

## 2. Display and scaling

`org.gnome.Mutter.DisplayConfig.GetCurrentState`:

```
connector=DSI-1 mode=1080x1240@60.041 scale=1.7391303777694702
logical=621x713 supported=[1, 1.25, 1.4814814329147339, 1.7391303777694702]
```

- The scale is **1.7391303777694702**, which GNOME's UI rounds/labels as
  **175%**. The logical desktop is **621 × 713**.
- `org.gnome.desktop.interface text-scaling-factor = 1.5` (user set; the
  package never writes it).
- Font `Sans 10`, icon theme `Adwaita`, GTK theme `Adwaita`, color scheme
  default (dark shell).
- `scaling-factor` (integer GTK scale) is unset/1; it is **not** the 175%.

### Scaling layers (kept separate)

| Layer | Where | Touched? |
|---|---|---|
| System/compositor scale | Mutter logical monitor (1.7391) | **Never** |
| GTK integer scale | `org.gnome.desktop.interface scaling-factor` | Never |
| Text scale | `text-scaling-factor = 1.5` | Never |
| Per-app scale | Chrome/Qt/GTK app settings | Never |
| Icon resource size | Adwaita icon theme | Never |
| **Grid layout / icon allocation** | GNOME Shell `IconGrid` | **This package** |
| **OSK actor height** | GNOME Shell `Keyboard` | **This package** |

The last two are the only things the package changes, and both are shell-side
user-level changes, not display configuration.

---

## 3. App menu: implementation, geometry, original state

### Implementation

The app menu is GNOME Shell's `AppDisplay` over an `IconGrid`
(`/usr/lib/gnome-shell/libshell-16.so` resources). It is not a third-party
launcher. Icon bitmaps come from `St.Icon`/the icon theme; **cell size** comes
from `IconGridLayout`.

### Measured geometry (AT-SPI, at 175%)

While the overview is open, the accessibility tree reports:

```
app grid viewport   [0,230  621x358]   logical px
search entry        [61,44   498x60]
page indicator      [225,588 170x16]
dash                [0,617   621x96]
workspace previews  [0,117   621x100]
OSK                 [0,534   621x178]
```

The usable page area is **621 × 358 logical** (0.502 of the screen height).
The extension recomputes from the allocated grid size at runtime; the number
above is only used by `doctor.sh` for feasibility estimates.

### Original grid mode

```js
// iconGrid.js (GNOME 48)
const defaultGridModes = [
    {rows: 3, columns: 8},
    {rows: 4, columns: 6},
    {rows: 6, columns: 4},
    {rows: 8, columns: 3},
];
```

`IconGrid._findBestModeForSize` picks the closest `width/height` ratio. At
621×358 the app area (minus page padding) has ratio ≈ 1.89, and 6/4 = 1.5 is
closest, so the original mode was **6 columns × 4 rows = 24 apps/page**.
The live AT-SPI dump before any tweak showed 24 tiles and a single page dot.

The task book's “4 列 × 6 行” is the same numbers in `rows × columns` order;
GNOME's own default is 6 columns × 4 rows.

### Icon size with the theme's default spacing

With the stock spacing (page padding 18/24, column/row spacing 12, tile
padding 12, icon padding 6, label gap 6), `_findBestIconSize` falls to a
**24 px logical icon** — tiny on a 621-wide screen. That is the real reason the
original grid looked bad.

### Feasibility of 24 apps/page at 175%

Formula used by the package (all values logical px, computed at runtime):

```
cellW = (gridW − 2·padX − (cols−1)·colSpacing) / cols
cellH = (gridH − 2·padY − (rows−1)·rowSpacing) / rows
icon  = min(cellW − 2·tilePad − 2·iconPad,
            cellH − 2·tilePad − 2·iconPad − labelGap − labelH) × ratio
```

With the compact metrics in `ui-config.yaml` (6 px page padding, 6 px spacing,
2 px tile padding, label height ≈ 24 px at text scale 1.5):

| Mode | Cell (W×H) | icon @ 0.95 | Verdict |
|---|---|---|---|
| **4 × 2** | 147.8 × 170 | **64 px** (cap) | chosen: 8/page, user-set icon size |
| 6 × 4 | 96.5 × 82 | ≈ 50 px | denser: 24/page, smaller icons |
| 4 × 6 | 147.8 × 52.7 | ≈ 22 px | 24/page but icons half-size; rejected |
| 8 × 3 | ≈ 71 × 107 | ≈ 40 px | horizontal option |

The user asked for **4 columns × 2 rows = 8 apps/page**, which gives the largest
readable icons on this panel; remaining apps paginate normally. The package
keeps `columns`/`rows` configurable for this reason.

The icon itself is a `St.Icon` texture whose size is set by `BaseIcon.setIconSize`;
`IconGridLayout.fixedIconSize` (GObject property `fixed-icon-size`,
`-1` = automatic) is the supported override used by the
extension. `BaseIcon` is a `Shell.SquareBin` around a vertical box (icon +
label), so the package reserves the label height and tile padding in the
calculation to avoid the bottom-row clipping seen with the old 2×4 tweak.

---

## 4. The old 2×4 advisory extension and the “disappearing apps”

The previous ad-hoc extension `appgrid-2rows@orangepi.local`:

- forced `grid.setGridModes([{rows: 2, columns: 4}])` (8 apps/page);
- set a fixed **96 px** icon size (`fixedIconSize` / direct `setIconSize`).

Effects found:

1. **Pagination, not deletion.** 24 apps in 8/page = 3+ pages, so apps moved to
   later pages. GNOME also omits **favorites** and folder-contained apps from
   the grid. Chrome was a favorite at that time, which is why it was not in the
   grid at all.
2. **The app layout was silently rewritten.** `AppDisplay._loadApps` filters
   favorites; `_savePages` persists visible items per page as
   `app-picker-layout` (`aa{sv}`) when the page composition changes. Enabling
   the 2×4 extension caused GNOME to rewrite the user's original
   **1 page / 17 items** layout into **5 pages × 8 items**. That changed the
   user's app arrangement, independent of the visual grid.
   The original layout was captured before the rewrite:

   ```
   1 page, positions 0..16:
   Geary, Contacts, Weather, Clocks, Maps, Music, Simple Scan, Settings,
   Boxes, Totem, Snapshot, Characters, Utilities, System, Console, Tour, Help
   ```

   It was restored verbatim during the undo, and the package backs it up and
   only writes Chrome's position (page 0, slot 0) while preserving the relative
   order of everything else.
3. **Live disable is not a visual restore.** The layout manager only recomputes
   icon sizes when the page size changes (`adaptToSize` early-returns when the
   page width/height are unchanged). Disabling the old extension live left the
   96 px textures in the restored default mode, overlapping in one row. The new
   extension's `disable()` resets the cached page size and `fixedIconSize`,
   so the shell recalculates.
4. **New extensions cannot be loaded live.** The shell scans extension
   directories at login. `ReloadExtension` is not implemented, and
   disable/enable does not reload changed ESM code. Visual verification needs a
   user-initiated logout/login; this package never restarts or logs out the
   session.

### Unexplained tiles (“Orange pi”, duplicate Chrome)

- The two square “Orange pi” tiles in the screenshot are **small workspace
  previews** (`overviewControls.js`, `SMALL_WORKSPACE_RATIO = 0.15`, ~90–107 px)
  showing the wallpaper because the workspaces are empty. They are not apps
  and cannot be "duplicated apps".
- `/usr/share/applications/com.google.Chrome.desktop` has **NoDisplay=true`
  and is the same Chrome; it does not produce a second tile. Only
  `google-chrome.desktop` is user-visible. The old "Chrome ×2" impression came
  from the dock + workspace previews, not duplicate app entries.

### Favorites

The original `favorite-apps` list included a stale `chromium.desktop` (the
binary is not installed). It was restored during the undo, and
`google-chrome.desktop` is **not** a favorite, so Chrome can appear in the
grid. If a user later favorites Chrome, GNOME hides it from the grid again;
`status.sh` and `doctor.sh` report that.

---

## 5. On-screen keyboard

Source (`keyboard.js`, GNOME 48.7):

```js
_relayout() {
    let monitor = Main.layoutManager.keyboardMonitor;
    if (!monitor)
        return;
    this.width = monitor.width;
    if (monitor.width > monitor.height)
        this.height = monitor.height / 3;
    else
        this.height = monitor.height / 4;   // portrait
}
```

At 621×713 this makes the keyboard actor **178 logical px** tall
(AT-SPI measured the OSK at `[0,534 621x178]`).

The keyboard is a vertical `St.BoxLayout`: a fixed-height suggestions row plus
an `AspectContainer` holding the key grid. `AspectContainer` derives its
preferred height from the width and the page ratio (`width / (cols/rows)`), and
its `vfunc_allocate` only constrains width — never height. At full 621 px width
the 4-row key grid needs roughly:

```
suggestions ~37 px + 621 / (10/4) ≈ 248 px  ≈ 285 px
```

The actor is 178 px, so the key grid is allocated less height than its natural
height and its rows are drawn past the actor's bottom edge (St does not clip
children by default). The last rows therefore land **off-screen**, matching the
screenshot where the bottom ~1/3 of the keyboard is missing.

Root cause: **portrait `monitor.height / 4` is smaller than the keyboard's
preferred height; the actor is never grown to fit.**

Fix implemented (no input-method replacement, no key-size change): wrap the
`Keyboard.prototype._relayout` method (reachable via
`Main.keyboard.keyboardActor`) so it calls the original, then sets

```
needed = max(ceil(get_preferred_height(width)),
             width / currentKeyGridRatio + suggestionBarHeight)
height = min(max(original portrait/landscape base, needed),
             monitor.height × max_height_fraction)      // default 0.60
```

The expected-height fallback matters because St's preferred-height propagation
through `AspectContainer` can report only its minimum in this layout; the
key-grid ratio (`KeyContainer.getRatio()`) is always available. When the actor
is already visible, `translation_y` is kept at `-height` so the grown keyboard
does not push its bottom row off-screen; during opening, `_animateShow()`
reads the new height itself.

At 621×713 the result is ≈285 px (40% of the screen), all four rows visible,
keys ≈62 px tall (≈108 physical px) — touch targets preserved. The cap is
configurable; a warning is logged if the natural height ever exceeds it.
`disable()` restores the prototype method (and defuses its hook if another
extension wrapped on top).

---

## 6. Configuration locations

| What | Path |
|---|---|
| This package | `~/a733/small-screen-ui-enhancement` (deployment location) |
| New extension | `~/.local/share/gnome-shell/extensions/small-screen-ui-enhancement@orangepi.local/` |
| Old extension (kept, disabled) | `~/.local/share/gnome-shell/extensions/appgrid-2rows@orangepi.local/` |
| Runtime config | `~/.config/small-screen-ui-enhancement/runtime.json` |
| Scoped stylesheet | `~/.config/small-screen-ui-enhancement/small-screen-ui.css` |
| Shell settings | `dconf` user DB (`org.gnome.shell`) |
| Monitor scale | `~/.config/monitors.xml` + Mutter DisplayConfig |
| Backups / logs / state | `backups/`, `logs/`, `state/` inside the package |

### Update-overwrite risk

- Extension and runtime files are user-level; apt/OS updates do not overwrite
  them.
- The package writes no file under `/usr`, `/etc`, `/boot`, or the kernel/DT
  trees.
- Only two dconf keys are written: `org.gnome.shell enabled-extensions` and
  `org.gnome.shell app-picker-layout`. Both are backed up before use.
- GNOME Shell upgrades could change the private `IconGrid`/`Keyboard` APIs;
  `metadata.json` restricts the extension to shell version 48, and
  `doctor.sh` warns on other versions.

---

## 7. Undo performed before building this package

The ad-hoc changes were reverted before the package was applied:

- `app-picker-layout` restored to the captured original 1 page / 17 items
  (removing the 5-page rewrite).
- `favorite-apps` restored to the original list (including
  `chromium.desktop`; Chrome is not a favorite).
- Display scale never modified (still 1.7391303777694702).
- Text scaling never modified (still 1.5).
- The old extension remains installed but disabled by `enable.sh`; its files
  and its original enabled-state are preserved in the backup directory.

The old extension is **not** re-enabled by `disable.sh`, because it is one of
the changes the user asked to undo. `restore.sh
--enable-previous-extension` can bring it back from a backup if ever needed.

---

## 8. Constraints respected

- No GPU / Mesa / kernel / device-tree / DSI driver change.
- No Xorg / Wayland / compositor / display-server change.
- No global display-scale change (verified against a baseline at enable time).
- No theme replacement; the compact stylesheet is scoped to `.icon-grid` and
  unloaded on disable.
- No app deletion; no folder or favorite rewriting beyond the explicit Chrome
  first-page placement (and only via `app-picker-layout`).
- No root required for the extension, apply, or restore paths.
