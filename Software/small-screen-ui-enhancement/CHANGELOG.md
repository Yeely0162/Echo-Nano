# Changelog

All notable changes to this package are documented here.
Format: [Keep a Changelog](https://keepachangelog.com/); versioning: SemVer.

## [1.0.1] - 2026-11-22

### Fixed

- 应用网格在第 1 页堆了 12 个图标（4 列 × 3 行），最下面一行被页面高度裁掉，
  其余应用没有分到第二页。根因（GNOME Shell 48.7 `iconGrid.js`）：
  `IconGrid.setGridModes()` 只改 `rows_per_page` / `columns_per_page`，
  `_relocateSurplusItems()` 只在添加/移动图标时运行；而 `app-picker-layout`
  通常只有 1 页，所以改成 4×2 后页面分配不会跟着变。
- 扩展现在在每次 `_apply()`（启动后 idle、概览显示、网格尺寸变化、
  `pages-changed`）之后，按当前顺序把图标重排为每页 `columns × rows`
  （4×2 = 8 个），保留应用顺序与 Chrome 第一页第一位；拖拽图标期间不重排。
  日志：`[ssui] app grid re-paginated: N apps into M pages of 8 (4x2)`。

### Changed

- 版本号 1.0.1。

## [1.0.0] - 2026-11-22

### Added

- Self-contained, reversible user-level GNOME Shell extension
  `small-screen-ui-enhancement@orangepi.local`:
  - forces a configurable app-grid mode (default **4 columns × 2 rows = 8**
    per page) and computes one icon size from the **runtime-allocated** grid
    area, the measured label height, and the configured metrics;
  - loads a scoped stylesheet that compacts only `.icon-grid` spacing;
  - grows the on-screen keyboard actor to its fitted height in portrait:
    `max(St preferred height, width / key-grid aspect ratio + suggestion bar)`,
    capped at a configurable fraction of the screen, with the visible actor's
    `translation_y` kept in sync and a 600 ms refresh after show; key sizes are
    not changed.
- Single configuration source `config/ui-config.yaml` (validated; runtime
  `runtime.json` + CSS generated from it).
- Entry points: `install.sh`, `enable.sh`, `disable.sh`, `uninstall.sh`,
  `restore.sh`, `status.sh`, `doctor.sh`.
- Scripts: environment audit, timestamped typed backups, apply, verify,
  restore, typed settings manipulation (`settings.py`).
- Chrome first-page placement through `org.gnome.shell app-picker-layout`
  (relative order of every other app preserved).
- Automatic rollback when apply/verify fails; disable refuses to overwrite a
  layout the user changed after enabling.
- `disable.sh` / `restore.sh` select the newest backup taken **before** this
  extension was enabled; repeated `enable.sh` runs are tagged `-reapply` and
  skipped, so the original layout is always the rollback target.
- `status.sh` labels `1.7391303777694702` as GNOME's **175%** and still shows
  the exact value; `status.sh` / `doctor.sh` detect the active graphical
  session via `loginctl` when run over SSH and compare supported scales
  numerically.
- Icon sizing uses the supported `IconGridLayout.fixedIconSize`
  (`fixed-icon-size`) property, verified against GNOME Shell 48.7 sources.
- Restores the app layout that the previous 2×4 advisory extension had
  silently repaginated (1 page / 17 items → 5 pages × 8), and disables that
  advisory extension while archiving its files and state in the backup.
- Documentation: `README.md`, `docs/ENVIRONMENT-AUDIT.md`,
  `docs/TEST-REPORT.md`, this changelog, `SHA256SUMS`.

### Changed

- Nothing on the system side. No kernel, DT, DSI, GPU/Mesa, Mutter, Xorg,
  Wayland, theme, or display-scale change. Only two user dconf keys are
  written (`enabled-extensions`, `app-picker-layout`).

### Known limitations

- GNOME Shell loads new/changed extensions only at login. `enable.sh` cannot
  and will not log the user out; the layout change appears after a
  user-initiated re-login.
- Validated on GNOME Shell 48.7 (Wayland) only; `metadata.json` declares 48.
- GNOME hides favorite apps from the app grid; a favorited Chrome is reported
  but cannot be forced into the grid by a supported mechanism.
- 8 apps/page means 18 visible apps paginate into 3 pages (8 + 8 + 2). Long
  names are ellipsized on one line and can be read on hover. Denser modes
  (6×4, 4×6) remain configurable but render smaller icons.
- `disable.sh` does not re-enable the deprecated 2×4 extension (the change
  being undone); use `restore.sh --enable-previous-extension` if needed.
