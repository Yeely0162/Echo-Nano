// Small Screen UI Enhancement - user-level GNOME Shell extension.
//
// What it does:
//   1. Forces a single app-grid mode (columns x rows from runtime.json) and
//      computes one proportional icon size from the *allocated* grid size.
//   2. Loads a small scoped stylesheet that compacts the grid spacing only.
//   3. Grows the on-screen keyboard actor to its preferred height so the
//      bottom row is not drawn off-screen (portrait monitor.height/4 bug).
//
// It never changes the display scale, the display server, the theme, or any
// system file.  Everything is restored in disable().

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import St from 'gi://St';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

const RUNTIME_DIR = GLib.build_filenamev([
    GLib.get_user_config_dir(), 'small-screen-ui-enhancement',
]);
const RUNTIME_JSON = GLib.build_filenamev([RUNTIME_DIR, 'runtime.json']);
const RUNTIME_CSS = GLib.build_filenamev([RUNTIME_DIR, 'small-screen-ui.css']);
const A11Y_SCHEMA = 'org.gnome.desktop.a11y.applications';

// Fallback only: used if no app tile exists yet (e.g. an empty grid).  Tiles
// normally provide a real label height measured at the current text scale.
const FALLBACK_LABEL_HEIGHT = 24;

const DEFAULT_CONFIG = {
    launcher: {
        columns: 4,
        rows: 2,
        icon_scaling: true,
        icon_ratio: 0.95,
        min_icon_size: 16,
        max_icon_size: 128,
    },
    metrics: {
        page_padding: 6,
        page_padding_y: 6,
        column_spacing: 6,
        row_spacing: 6,
        tile_padding: 2,
        icon_padding: 0,
        label_spacing: 1,
    },
    keyboard: {
        fit_available_height: true,
        prevent_bottom_clipping: true,
        max_height_fraction: 0.6,
    },
};

function readJSON(path) {
    try {
        const file = Gio.File.new_for_path(path);
        const [, contents] = file.load_contents(null);
        return JSON.parse(new TextDecoder('utf-8').decode(contents));
    } catch (error) {
        console.error(`[ssui] cannot read ${path}: ${error.message}`);
        return null;
    }
}

function clamp(value, min, max) {
    return Math.max(min, Math.min(max, value));
}

function preferredHeight(actor, width) {
    try {
        const [, natural] = actor.get_preferred_height(width);
        return natural > 0 ? Math.ceil(natural) : 0;
    } catch (error) {
        return 0;
    }
}

// Height the keyboard actually needs: the key grid keeps a fixed aspect ratio
// (columns/rows of the current page), and the suggestion bar sits above it.
// Computing this from the width is more reliable than St's preferred-height
// propagation through AspectContainer (which can report only the minimum).
function expectedKeyboardHeight(keyboard, width) {
    let ratio = 0;
    try {
        const [columns, rows] = keyboard._currentPage?.getRatio?.() ?? [];
        if (columns > 0 && rows > 0)
            ratio = columns / rows;
    } catch (error) {
        // fall through
    }
    if (!(ratio > 0))
        ratio = keyboard._aspectContainer?._ratio;
    if (!(ratio > 0))
        ratio = 10 / 4;

    let height = width / ratio;

    const suggestions = keyboard._suggestions;
    if (suggestions?.visible) {
        let extra = preferredHeight(suggestions, width);
        if (extra <= 0)
            extra = 28;
        height += extra;
    }
    return Math.ceil(height);
}

export default class SmallScreenUIEnhancement extends Extension {
    enable() {
        this._config = this._loadConfig();
        this._grid = null;
        this._appDisplay = null;
        this._signals = [];
        this._applyTimeoutId = 0;
        this._keyboardProto = null;
        this._keyboardSettings = null;
        this._keyboardSettingsId = 0;
        this._keyboardManagerId = 0;
        this._keyboardRefreshId = 0;
        this._keyboardHookWarned = false;
        this._stylesheet = null;
        this._loadedTheme = null;
        this._appliedModesKey = null;
        this._appliedIconSize = -1;

        this._loadStylesheet();
        this._connectOverview();
        this._connectKeyboardSetting();
        this._hookKeyboard();

        // Apply now if the overview is already showing; otherwise do it once
        // on idle after startup so the first overview open is already
        // paginated (the app display may not exist yet at enable()).
        if (Main.overview?.visible)
            this._queueApply(0);
        else
            GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
                this._apply();
                return GLib.SOURCE_REMOVE;
            });
    }

    disable() {
        this._removeTimeout();
        for (const [object, id] of this._signals) {
            try {
                object.disconnect(id);
            } catch (error) {
                // object already destroyed
            }
        }
        this._signals = [];

        this._restoreKeyboard();
        // Unload the scoped CSS first so the grid recalculates against the
        // stock theme metrics instead of the compact ones.
        this._unloadStylesheet();
        this._restoreGrid();

        this._grid = null;
        this._appDisplay = null;
        this._config = null;
    }

    // ------------------------------------------------------------------
    // configuration / stylesheet
    // ------------------------------------------------------------------

    _loadConfig() {
        const loaded = readJSON(RUNTIME_JSON) ?? {};
        const merged = {
            ...DEFAULT_CONFIG,
            ...loaded,
            launcher: {...DEFAULT_CONFIG.launcher, ...(loaded.launcher ?? {})},
            metrics: {...DEFAULT_CONFIG.metrics, ...(loaded.metrics ?? {})},
            keyboard: {...DEFAULT_CONFIG.keyboard, ...(loaded.keyboard ?? {})},
        };
        if (!loaded.launcher)
            console.warn('[ssui] runtime.json missing; using defaults');
        return merged;
    }

    _loadStylesheet() {
        try {
            const theme = St.ThemeContext.get_for_stage(global.stage).get_theme();
            const file = Gio.File.new_for_path(RUNTIME_CSS);
            if (file.query_exists(null)) {
                theme.load_stylesheet(file);
                this._stylesheet = file;
                this._loadedTheme = theme;
            }
        } catch (error) {
            console.error(`[ssui] stylesheet: ${error.message}`);
        }
    }

    _unloadStylesheet() {
        if (this._stylesheet && this._loadedTheme) {
            try {
                this._loadedTheme.unload_stylesheet(this._stylesheet);
            } catch (error) {
                console.error(`[ssui] unload stylesheet: ${error.message}`);
            }
        }
        this._stylesheet = null;
        this._loadedTheme = null;
    }

    _addSignal(object, id) {
        this._signals.push([object, id]);
    }

    _connectOverview() {
        if (!Main.overview)
            return;
        this._addSignal(Main.overview, Main.overview.connect('showing', () => {
            this._queueApply(0);
            this._queueApply(150);
            this._hookKeyboard();
        }));
        this._addSignal(Main.overview, Main.overview.connect('shown', () => {
            this._queueApply(0);
        }));
    }

    _queueApply(delayMs) {
        if (this._applyTimeoutId) {
            if (delayMs !== 0)
                return;
            GLib.source_remove(this._applyTimeoutId);
            this._applyTimeoutId = 0;
        }
        if (delayMs === 0) {
            this._apply();
            return;
        }
        this._applyTimeoutId = GLib.timeout_add(
            GLib.PRIORITY_DEFAULT, delayMs, () => {
                this._applyTimeoutId = 0;
                this._apply();
                return GLib.SOURCE_REMOVE;
            });
    }

    _removeTimeout() {
        if (this._applyTimeoutId) {
            GLib.source_remove(this._applyTimeoutId);
            this._applyTimeoutId = 0;
        }
    }

    _apply() {
        if (!this._config)
            return;

        const appDisplay = Main.overview?._overview?.controls?.appDisplay;
        if (!appDisplay || !appDisplay._grid)
            return;

        if (this._appDisplay !== appDisplay) {
            this._appDisplay = appDisplay;
            this._connectGrid(appDisplay._grid);
        }
        const grid = appDisplay._grid;
        this._grid = grid;

        const {columns, rows} = this._config.launcher;
        const modeRows = Math.max(1, Math.round(rows));
        const modeColumns = Math.max(1, Math.round(columns));
        const modesKey = `${modeColumns}x${modeRows}`;
        const modes = grid._gridModes ?? [];
        const modesMatch = modes.length === 1
            && modes[0].rows === modeRows
            && modes[0].columns === modeColumns;
        if (this._appliedModesKey !== modesKey || !modesMatch) {
            try {
                grid.setGridModes([{rows: modeRows, columns: modeColumns}]);
                this._appliedModesKey = modesKey;
            } catch (error) {
                console.error(`[ssui] setGridModes: ${error.message}`);
                return;
            }
        }

        // GNOME only repaginates when icons are added or moved: changing the
        // grid mode leaves every existing icon on the page it was on.  The
        // stored app-picker-layout is usually a single page, so without this
        // the page keeps all apps and the rows below the page height clip.
        this._repaginate(grid, modeColumns, modeRows);

        if (this._config.launcher.icon_scaling)
            this._updateIconSize(grid);
        else if (grid.layout_manager)
            grid.layout_manager.fixedIconSize = -1;
    }

    _repaginate(grid, columns, rows) {
        const layoutManager = grid.layout_manager;
        if (!layoutManager)
            return;

        // IconGrid._setGridMode() skips assigning rows/columns when the mode
        // index did not change, so make the layout manager agree explicitly.
        try {
            if (layoutManager.rows_per_page !== rows)
                layoutManager.rows_per_page = rows;
            if (layoutManager.columns_per_page !== columns)
                layoutManager.columns_per_page = columns;
        } catch (error) {
            console.error(`[ssui] grid mode: ${error.message}`);
            return;
        }

        // Never reshuffle icons while the user is dragging one.
        if (this._appDisplay?._dragMonitor || this._appDisplay?._placeholder)
            return;

        const capacity = columns * rows;
        const items = [];
        for (let page = 0; page < grid.nPages; page++) {
            for (const item of grid.getItemsAtPage(page)) {
                if (item.visible)
                    items.push(item);
            }
        }

        let needsFix = false;
        for (let index = 0; index < items.length; index++) {
            const [page, position] = grid.getItemPosition(items[index]);
            if (page !== Math.floor(index / capacity)
                || position !== index % capacity) {
                needsFix = true;
                break;
            }
        }
        if (!needsFix)
            return;

        try {
            // Walk the current order and move items into capacity-sized
            // pages.  moveItem() keeps the grid's item/page bookkeeping
            // consistent and relocates any surplus as it goes.
            for (let index = 0; index < items.length; index++) {
                const item = items[index];
                const targetPage = Math.floor(index / capacity);
                const targetPosition = index % capacity;
                const [page, position] = grid.getItemPosition(item);
                if (page !== targetPage || position !== targetPosition)
                    grid.moveItem(item, targetPage, targetPosition);
            }
            grid.queue_relayout();
            console.log(`[ssui] app grid re-paginated: ${items.length} apps `
                + `into ${Math.ceil(items.length / capacity)} pages of `
                + `${capacity} (${columns}x${rows})`);
        } catch (error) {
            console.error(`[ssui] repaginate: ${error.message}`);
        }
    }

    _connectGrid(grid) {
        // The grid is allocated when the overview is shown; re-apply when its
        // size changes (rotation, overview layout changes, keyboard).
        this._addSignal(grid, grid.connect('notify::width',
            () => this._queueApply(50)));
        this._addSignal(grid, grid.connect('notify::height',
            () => this._queueApply(50)));
        // AppDisplay._redisplay() re-adds icons from the stored layout (for
        // example after a favorite or app change), which can reset pages.
        this._addSignal(grid, grid.connect('pages-changed',
            () => this._queueApply(50)));
    }

    _labelHeight(grid) {
        for (const item of grid.get_children()) {
            const label = item?.icon?.label;
            if (!label)
                continue;
            try {
                const [, natural] = label.get_preferred_height(-1);
                if (natural > 0)
                    return natural;
            } catch (error) {
                // fall through to the next item
            }
        }
        return FALLBACK_LABEL_HEIGHT;
    }

    _computeIconSize(grid) {
        const width = grid.width;
        const height = grid.height;
        if (!(width > 0 && height > 0))
            return 0;

        const launcher = this._config.launcher;
        const metrics = this._config.metrics;
        const columns = Math.max(1, Math.round(launcher.columns));
        const rows = Math.max(1, Math.round(launcher.rows));

        const padX = Number(metrics.page_padding ?? 6);
        const padY = Number(metrics.page_padding_y ?? padX);
        const columnSpacing = Number(metrics.column_spacing ?? 6);
        const rowSpacing = Number(metrics.row_spacing ?? 6);
        const tilePadding = Number(metrics.tile_padding ?? 2);
        const iconPadding = Number(metrics.icon_padding ?? 0);
        const labelSpacing = Number(metrics.label_spacing ?? 1);

        const cellWidth = (width - 2 * padX
            - (columns - 1) * columnSpacing) / columns;
        const cellHeight = (height - 2 * padY
            - (rows - 1) * rowSpacing) / rows;

        const labelHeight = this._labelHeight(grid);
        const widthBudget = cellWidth - 2 * tilePadding - 2 * iconPadding;
        const heightBudget = cellHeight - 2 * tilePadding
            - 2 * iconPadding - labelSpacing - labelHeight;

        // Square icons: use the smaller budget so width and height fit.
        let size = Math.min(widthBudget, heightBudget)
            * Number(launcher.icon_ratio ?? 0.95);
        size = Math.floor(size);
        size = clamp(size,
            Number(launcher.min_icon_size ?? 16),
            Number(launcher.max_icon_size ?? 128));
        return size;
    }

    _updateIconSize(grid) {
        const layoutManager = grid.layout_manager;
        if (!layoutManager)
            return;
        const size = this._computeIconSize(grid);
        if (!(size > 0))
            return;
        // Idempotent: re-applying the same size would relayout every tile for
        // no reason (the overview re-applies on several size notifications).
        if (size === this._appliedIconSize && layoutManager.fixedIconSize === size)
            return;

        try {
            // GObject property fixed-icon-size (fixedIconSize in GJS).
            layoutManager.fixedIconSize = size;
        } catch (error) {
            console.error(`[ssui] fixedIconSize: ${error.message}`);
            return;
        }

        for (const item of grid.get_children()) {
            if (!item?.icon || typeof item.icon.setIconSize !== 'function')
                continue;
            try {
                item.icon.setIconSize(size);
            } catch (error) {
                // Items without setSizeManually cannot change size; harmless.
            }
        }

        try {
            layoutManager._iconSize = size;
        } catch (error) {
            // private, best effort only
        }
        this._appliedIconSize = size;
        grid.queue_relayout();
    }

    _restoreGrid() {
        const grid = this._grid;
        if (!grid)
            return;

        try {
            grid.setGridModes(null);
        } catch (error) {
            console.error(`[ssui] restore grid modes: ${error.message}`);
        }

        const layoutManager = grid.layout_manager;
        if (!layoutManager)
            return;

        try {
            // Force style resolution now that the scoped CSS is unloaded, so
            // the recalculated icon size uses the stock theme metrics.
            grid.get_theme_node();
        } catch (error) {
            // ignore; the next allocation resolves the style anyway
        }

        this._appliedIconSize = -1;
        this._appliedModesKey = null;
        try {
            layoutManager.fixedIconSize = -1;
            // The layout manager only recalculates icon sizes when the page
            // size changes.  Reset the cached page size so the next
            // allocation runs its normal _findBestIconSize() path again with
            // the restored theme metrics and default grid modes.
            layoutManager._pageWidth = 0;
            layoutManager._pageHeight = 0;
            layoutManager._childrenMaxSize = -1;
        } catch (error) {
            console.error(`[ssui] restore icon size: ${error.message}`);
        }

        grid.queue_relayout();
    }

    // ------------------------------------------------------------------
    // on-screen keyboard
    // ------------------------------------------------------------------

    _connectKeyboardSetting() {
        try {
            this._keyboardSettings = new Gio.Settings({schema_id: A11Y_SCHEMA});
            this._keyboardSettingsId = this._keyboardSettings.connect(
                'changed::screen-keyboard-enabled', () => {
                    // The manager creates/destroys the actor synchronously;
                    // hook on the next idle so the new actor exists.
                    GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
                        this._hookKeyboard();
                        return GLib.SOURCE_REMOVE;
                    });
                });
        } catch (error) {
            console.error(`[ssui] keyboard settings: ${error.message}`);
        }

        if (Main.keyboard) {
            this._keyboardManagerId = Main.keyboard.connect(
                'visibility-changed', () => this._hookKeyboard());
        }
    }

    _hookKeyboard() {
        const config = this._config?.keyboard;
        if (!config || !config.fit_available_height)
            return false;

        const actor = Main.keyboard?.keyboardActor;
        if (!actor) {
            if (!this._keyboardHookWarned) {
                this._keyboardHookWarned = true;
                console.log('[ssui] OSK actor not created yet; will hook on first show');
            }
            return false;
        }

        const proto = Object.getPrototypeOf(actor);
        if (typeof proto._relayout !== 'function')
            return false;

        if (proto._ssuiRelayoutHook) {
            // Already hooked (possibly by a previous instance): update the
            // config this prototype should use.
            proto._ssuiConfig = config;
            this._keyboardProto = proto;
            this._refreshVisibleKeyboard(actor);
            return true;
        }

        proto._ssuiOriginalRelayout = proto._relayout;
        proto._ssuiConfig = config;
        proto._ssuiRelayoutHook = function (...args) {
            const previous = this.height;
            proto._ssuiOriginalRelayout.apply(this, args);

            const current = proto._ssuiConfig;
            if (!current || !current.fit_available_height
                || current.prevent_bottom_clipping === false)
                return;

            const monitor = Main.layoutManager.keyboardMonitor;
            if (!monitor)
                return;

            const width = this.width > 0 ? this.width : monitor.width;
            const preferred = preferredHeight(this, width);
            const expected = expectedKeyboardHeight(this, width);
            const natural = Math.max(preferred, expected);
            if (!(natural > 0))
                return;

            const base = monitor.width > monitor.height
                ? monitor.height / 3
                : monitor.height / 4;
            const cap = Math.floor(monitor.height
                * Number(current.max_height_fraction ?? 0.6));
            const wanted = Math.min(Math.max(base, Math.ceil(natural)), cap);

            if (Math.abs(wanted - previous) > 1) {
                console.log(`[ssui] OSK height ${previous} -> ${wanted} `
                    + `(preferred ${preferred}, expected ${expected}, `
                    + `cap ${cap}, width ${width})`);
            }
            this.height = wanted;

            // The keyboard actor is positioned by translation_y = -height.
            // When it is already shown, keep the bottom edge on screen after
            // growing it; while opening, _animateShow() reads the new height.
            if (this._keyboardVisible && this.translation_y !== -wanted)
                this.translation_y = -wanted;

            if (natural > cap) {
                console.warn(`[ssui] OSK natural height ${Math.ceil(natural)} `
                    + `exceeds cap ${cap}; bottom rows may clip`);
            }
        };
        proto._relayout = proto._ssuiRelayoutHook;
        this._keyboardProto = proto;
        console.log('[ssui] OSK relayout hook installed');
        this._refreshVisibleKeyboard(actor);
        return true;
    }

    // If the keyboard was already visible when the hook was installed (or is
    // visible now), run one relayout so the current on-screen keyboard picks
    // up the fitted height.  Delayed slightly so it runs after the show
    // animation, which would otherwise overwrite translation_y.
    _refreshVisibleKeyboard(actor) {
        if (!actor || !Main.keyboard?.visible)
            return;
        if (this._keyboardRefreshId)
            GLib.source_remove(this._keyboardRefreshId);
        this._keyboardRefreshId = GLib.timeout_add(
            GLib.PRIORITY_DEFAULT, 600, () => {
                this._keyboardRefreshId = 0;
                try {
                    if (Main.keyboard?.visible && Main.keyboard.keyboardActor)
                        Main.keyboard.keyboardActor._relayout();
                } catch (error) {
                    console.error(`[ssui] OSK refresh: ${error.message}`);
                }
                return GLib.SOURCE_REMOVE;
            });
    }

    _restoreKeyboard() {
        if (this._keyboardRefreshId) {
            GLib.source_remove(this._keyboardRefreshId);
            this._keyboardRefreshId = 0;
        }
        if (this._keyboardSettingsId && this._keyboardSettings) {
            this._keyboardSettings.disconnect(this._keyboardSettingsId);
            this._keyboardSettingsId = 0;
        }
        this._keyboardSettings = null;

        if (this._keyboardManagerId && Main.keyboard) {
            try {
                Main.keyboard.disconnect(this._keyboardManagerId);
            } catch (error) {
                // manager gone
            }
            this._keyboardManagerId = 0;
        }

        const proto = this._keyboardProto;
        if (!proto)
            return;

        // Neutralize our wrapper even if another extension wrapped on top.
        proto._ssuiConfig = null;
        if (proto._relayout === proto._ssuiRelayoutHook) {
            proto._relayout = proto._ssuiOriginalRelayout;
            delete proto._ssuiRelayoutHook;
            delete proto._ssuiOriginalRelayout;
            delete proto._ssuiConfig;
        }
        this._keyboardProto = null;
    }
}
