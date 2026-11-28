# Small Screen UI Enhancement

面向 **LG Wing 小屏（Orange Pi Zero 3W + 1080×1240 DSI 竖屏）** 的可逆、用户级
桌面增强包。解决三件事：

1. **应用菜单**：采用 **4 列 × 2 行 = 8 个/页**（用户指定），按网格单元尺寸
   **等比计算**图标大小，统一图标/文字间距，App 名称不过度截断；Chrome 回到
   第一页第一个，其余应用自动分页。
2. **屏幕键盘**：修复竖屏下键盘只占 `monitor.height / 4` 导致**最下面一行被画到
   屏幕外**的问题，所有按键行完整可见，按键尺寸不被缩小。
3. **轻量美化**：保持深色主题，统一网格间距、压缩无意义留白；不做大改版、不加
   动画/模糊/阴影。

> **不改**：系统缩放（175%）、Wayland/Xorg、Mutter、GPU/Mesa、内核/DT/DSI 驱动、
> 全局主题。所有改动都在 **用户级 GNOME Shell 扩展 + 用户 dconf** 内完成。

---

## 目录

- [适用环境](#适用环境)
- [它到底改了什么](#它到底改了什么)
- [快速开始](#快速开始)
- [命令说明](#命令说明)
- [配置项](#配置项)
- [为什么是 4 列 × 2 行（每页 8 个）](#为什么是-4-列--2-行每页-8-个)
- [Chrome 与收藏应用](#chrome-与收藏应用)
- [键盘修复原理](#键盘修复原理)
- [备份、回滚与安全](#备份回滚与安全)
- [与旧版 2×4 临时扩展的关系](#与旧版-24-临时扩展的关系)
- [故障排查](#故障排查)
- [文件与位置](#文件与位置)

---

## 适用环境

在本机（Orange Pi Zero 3W，LG Wing 小屏）上实测并验证：

| 项目 | 值 |
|---|---|
| 系统 | Orange Pi 1.0.2 Trixie（Debian 13） |
| 内核 | 6.6.98-sun60iw2 |
| 桌面 | GNOME Shell 48.7，Wayland，GDM |
| 显示器 | DSI-1，1080×1240 @ 60.041Hz，单屏 |
| 系统缩放 | `1.7391303777694702`（GNOME 显示为 **175%**），逻辑 **621×713** |
| 文字缩放 | `1.5`（用户设置，本包不修改） |
| 主题 | Adwaita / 深色，图标 Adwaita |

启用脚本会做环境检查；`doctor.sh` 会指出不匹配项。GNOME Shell 45–47 未验证
（扩展的 `shell-version` 只声明 48）。

依赖（Orange Pi Trixie 自带）：

- `python3`、`python3-yaml`（PyYAML）、`python3-gi`（PyGObject）
- `gsettings`、`gdbus`、`gnome-shell`、`gnome-extensions`
- 无需 root，无需编译。

---

## 它到底改了什么

**写入的文件（都在用户目录）：**

- `~/.local/share/gnome-shell/extensions/small-screen-ui-enhancement@orangepi.local/`
  （`metadata.json` + `extension.js`）
- `~/.config/small-screen-ui-enhancement/runtime.json`
- `~/.config/small-screen-ui-enhancement/small-screen-ui.css`

**写入的 dconf 键（仅两个）：**

- `org.gnome.shell enabled-extensions`：加入本扩展；移除旧的
  `appgrid-2rows@orangepi.local`（如果启用着）。
- `org.gnome.shell app-picker-layout`：把 `google-chrome.desktop` 放到
  **第 1 页第 1 个**，其余应用的相对顺序不变（官方支持的布局键）。

**不写入**：`text-scaling-factor`、`scaling-factor`、`favorite-apps`、
`monitors.xml`、Mutter/DisplayConfig、主题、图标主题、任何系统文件、内核/DT/DSI/GPU。
运行时样式表只加载在 GNOME Shell 主题栈里，`disable.sh` 会卸载。

---

## 快速开始

```bash
cd ~/a733/small-screen-ui-enhancement     # 或你放置本包的目录

./install.sh        # 只安装，不启用，桌面外观不变
./enable.sh         # 备份 → 应用 → 校验；失败自动回滚
```

然后**在设备上注销并重新登录**（或重启）一次。GNOME Shell 只在登录时扫描扩展；
本包**不会**远程注销/重启你的会话。

登录后：

```bash
./status.sh         # 一屏状态
./doctor.sh         # 只诊断，不修改
```

改配置后重新 `./enable.sh` 即可（幂等，不会产生第二份配置）。

---

## 命令说明

| 命令 | 作用 |
|---|---|
| `./install.sh` | 依赖/环境检查、写运行时配置、安装扩展文件。**不启用、不改布局**。 |
| `./enable.sh` | 校验 → 备份 → 应用 → 校验；失败时按配置自动回滚。幂等。 |
| `./disable.sh` | 移除本扩展并恢复启用前的 `app-picker-layout`（若你没有手动改过布局）；保留文件。 |
| `./disable.sh --from <备份目录>` | 从指定备份恢复布局。 |
| `./disable.sh --keep-layout` | 只停用扩展，不动应用布局。 |
| `./uninstall.sh` | 停用、删除扩展与运行时文件；保留备份和日志。 |
| `./restore.sh` | 应急恢复：默认用启用前的最新备份恢复布局并停用本扩展。 |
| `./restore.sh --from <目录>` | 指定备份。 |
| `./restore.sh --full` | 额外恢复 `favorite-apps` 与缩放键（启用时也从未改过它们）。 |
| `./restore.sh --enable-previous-extension` | 连备份里的 `enabled-extensions` 一起恢复（可能重新启用旧 2×4 扩展）。 |
| `./status.sh` | 状态块：System Scale、App Grid、Apps Per Page、Keyboard、Backup 等。 |
| `./doctor.sh` | 诊断依赖、会话、扩展、缩放、布局、Chrome、键盘、可行性。 |

所有脚本都会把过程写入 `logs/<动作>-<时间戳>-<pid>.log`。

---

## 配置项

唯一配置源：`config/ui-config.yaml`。脚本和扩展都只读它（`enable.sh` 会生成
`runtime.json` 和 `small-screen-ui.css`）。

| 键 | 默认 | 说明 |
|---|---|---|
| `ui.enabled` | `true` | `false` 时 `enable.sh` 拒绝启用。 |
| `display.respect_system_scale` | `true` | 必须为 `true`；本包永不改系统缩放。 |
| `display.system_scale` | `auto` | `auto` 或数字（只校验，不设置）。 |
| `launcher.columns` | `4` | 列数。 |
| `launcher.rows` | `2` | 行数。 |
| `launcher.apps_per_page` | `8` | 必须等于 columns × rows。 |
| `launcher.icon_scaling` | `true` | 启用运行时图标尺寸计算。 |
| `launcher.icon_ratio` | `0.95` | 图标占可用单元格边长的比例。 |
| `launcher.preserve_aspect_ratio` | `true` | 图标保持正方形（St.Icon 本身是方形的）。 |
| `launcher.chrome_on_first_page` | `true` | 通过 `app-picker-layout` 把 Chrome 放第一页第一个。 |
| `launcher.chrome_app_id` | `google-chrome.desktop` | Chrome 的 desktop id。 |
| `launcher.label_max_lines` | `1` | 名称单行省略；完整名称可悬停查看。 |
| `launcher.page_padding` | `6` | 网格页内边距（仅紧凑模式）。 |
| `launcher.tile_padding` | `2` | 每个应用格内边距。 |
| `launcher.column_spacing` / `row_spacing` | `6` | 网格间距。 |
| `launcher.min_icon_size` / `max_icon_size` | `16` / `64` | 图标尺寸钳制。 |
| `keyboard.fit_available_height` | `true` | 键盘高度按首选高度计算。 |
| `keyboard.prevent_bottom_clipping` | `true` | 不裁切底行。 |
| `keyboard.preserve_touch_targets` | `true` | 不缩小按键。 |
| `keyboard.max_height_fraction` | `0.60` | 键盘最多占屏幕高度的比例。 |
| `appearance.theme` | `dark` | 只用于校验/提示，不修改主题。 |
| `appearance.compact_spacing` | `true` | 加载紧凑网格样式。 |
| `appearance.proportional_labels` | `true` | 单行按比例显示。 |
| `safety.backup_before_apply` | `true` | 启用前备份。 |
| `safety.auto_rollback_on_failure` | `true` | 校验失败自动回滚。 |
| `safety.modify_global_scale` | `false` | 必须为 `false`。 |

示例：想改成 8 列 × 3 行（24 个/页，横向更宽）：

```yaml
launcher:
  columns: 8
  rows: 3
  apps_per_page: 24
```

然后 `./enable.sh` 并重新登录。

---

## 为什么是 4 列 × 2 行（每页 8 个）

当前默认按需求设为 **4 列 × 2 行 = 8 个/页**。在 621×358 逻辑像素的应用网格区
（175% 缩放）里：

- 单元格约 **148 × 170 px**，方形图标约 **64px**（`max_icon_size` 上限）；
- 图标和文字都足够大，触控目标明确；
- 18 个应用自动分成 **3 页**（8 + 8 + 2），分页/搜索行为与 GNOME 原生一致；
- Chrome 仍在第 1 页第 1 位。

> GNOME 的 `IconGrid.setGridModes()` 只修改每页行列数，**不会重新分页**已经
> 加入的图标（`_relocateSurplusItems()` 只在添加/移动图标时运行），而
> `app-picker-layout` 通常只有 1 页。所以扩展在每次应用配置时还会按当前顺序
> 主动重排成每页 `columns × rows`，日志会打印
> `[ssui] app grid re-paginated: ...`。之前看到的“4×3、底部被裁掉”就是缺少
> 这一步造成的。

作为对比：6 列 × 4 行每页 24 个，图标只有约 50px；4 列 × 6 行虽然也能放下
24 个，但图标只有约 22px，可读性差。想改回更密集的布局，只需修改
`config/ui-config.yaml` 的 `columns` / `rows` / `apps_per_page`（三者必须满足
`apps_per_page = columns × rows`），再执行 `./enable.sh` 并重新登录。

`doctor.sh` 会根据当前逻辑分辨率计算几种组合的估计图标大小。

---

## Chrome 与收藏应用

GNOME Shell 的 **应用菜单不显示“收藏(favorites)”应用**（收藏在底部 Dash）。
本包恢复的原始收藏列表里没有 `google-chrome.desktop`（原来那条
`chromium.desktop` 已失效），所以 Chrome 会出现在应用网格里，并被放到第一页
第一个。

如果你后来把 Chrome 固定到 Dash（加入 favorites），网格里就看不到它了；
`status.sh`/`doctor.sh` 会给出提示。把 Chrome 从收藏里移除即可。

`/usr/share/applications/com.google.Chrome.desktop` 存在但带 `NoDisplay=true`，
不会产生第二个 Chrome 图标。

---

## 键盘修复原理

GNOME Shell 48 的 `keyboard.js`：

```js
_relayout() {
    ...
    this.height = monitor.width > monitor.height
        ? monitor.height / 3
        : monitor.height / 4;     // 竖屏：621×713 -> 178 逻辑像素
}
```

而键盘内容的首选高度（建议栏 + 4 行按键，全宽 621）约 **280–310px**。演员只有
178px 高，按键网格超出演员底部，又不被裁剪，于是最下面一行画到屏幕外。

本扩展在运行时包装 `Keyboard.prototype._relayout`（通过
`Main.keyboard.keyboardActor` 拿原型）：

- 先执行原方法（保持宽度和基础高度）；
- 需要的高度取两者较大值：`get_preferred_height(width)` 的首选高度，以及
  `width / (当前键面列数/行数) + 建议栏高度`（后者不依赖 St 在竖屏下可能
  只返回最小值的传递行为）；
- 取 `min(max(基础高度, 需要的高度), 屏幕高度 × 0.60)` 作为演员高度；
- 若键盘已经显示，同时把 `translation_y` 设为 `-height`，保证底边不出屏。

没有替换输入法，没有改按键尺寸，键盘出现/布局切换/显示器变化都会重新计算。
`disable.sh`/扩展的 `disable()` 会把原型方法还原（若期间有别的扩展又包装了一层，
则只把自己的钩子置空，不破坏别人的包装）。

---

## 备份、回滚与安全

`enable.sh` 在应用前创建 `backups/<时间戳>-enable/`，包含：

- `enabled-extensions.txt`、`app-picker-layout.txt`、`favorite-apps.txt`、
  `text-scaling-factor.txt`、`scaling-factor.txt`（带 GVariant 类型）
- `display.txt`（Mutter 当前状态）、`environment.txt`（环境审计）
- `meta.txt`（时间、版本、缩放、旧扩展状态）
- `extensions/`（旧扩展与本扩展当时文件的副本）
- `app-picker-layout.after.txt` / `enabled-extensions.after.txt`（应用后的快照）
- `SHA256SUMS`

回滚策略：

- 应用或校验失败 → 自动用该备份恢复（`safety.auto_rollback_on_failure`）。
- 已在启用状态时再次运行 `enable.sh`，备份会标为 `-reapply`，不会覆盖真正的
  启用前基线；`disable.sh` 会自动跳过这类备份。
- `disable.sh`：使用**启用前**的最新备份（其中 `enabled-extensions` 不含本扩展），
  并且只有当当前布局**等于** `app-picker-layout.after.txt` 时才恢复旧布局；你要是
  自己又调整过应用顺序，它不会覆盖你的改动。
- `restore.sh`：应急恢复，默认同样选择启用前的备份，恢复布局并停用扩展。
- 所有动作都写日志；`status.sh` 显示最近一次启用/停用的日志。

**我们不会**通过 `Gio` 或 `gsettings` 写任何显示缩放键；`verify-ui.sh` 会把当前
缩放与启用时的基线对比，确认仍是 175%。

---

## 与旧版 2×4 临时扩展的关系

之前的临时扩展 `appgrid-2rows@orangepi.local` 强制 2×4 + 96px 图标。它有两个
副作用（详见 `docs/ENVIRONMENT-AUDIT.md`）：

1. 每页只有 8 个应用，翻页变多，看起来像“应用/Chrome 不见了”；
2. 它触发了 GNOME 重新保存 `app-picker-layout`，把原来的 1 页 17 项改写成
   5 页 × 8 项，**改变了用户的应用排列**。

本包启用时会：

- 备份旧扩展文件和当时的 `enabled-extensions`；
- 从 `enabled-extensions` 移除旧扩展（文件保留，不删除）；
- 写入新的布局并把 Chrome 放第一页。

`disable.sh` **不会**重新启用旧扩展——旧临时方案正是这次要撤销的改动。如需
找回旧方案：`./restore.sh --from <备份> --enable-previous-extension`，旧扩展
文件仍在原目录。

---

## 故障排查

先运行：

```bash
./doctor.sh
./status.sh
tail -n 100 logs/verify-*.log logs/enable-*.log
```

常见情况：

- **启用后外观没变**：GNOME 只在登录时扫描扩展。注销/重新登录一次。
- **应用菜单显示 4×3、底下一行被裁掉、没有第二页**：运行的是修复前的扩展
  代码。执行 `./enable.sh` 后注销/重新登录，让新代码加载；新日志里应出现
  `[ssui] app grid re-paginated: 18 apps into 3 pages of 8 (4x2)`。
- **应用菜单还是很多页**：`app-picker-layout` 被 GNOME 重新分页了。执行
  `./enable.sh` 再登录；`status.sh` 会显示 Chrome 是否在第一页第一个。
- **Chrome 不在网格里**：它被收藏了（见上节），或以 `--keep-layout` 卸载过。
- **键盘仍然缺底行**：确认 `screen-keyboard-enabled=true`，并且已经重新登录；
  `doctor.sh` 会显示扩展是否 ACTIVE。检查日志里是否有 `exceeds cap`。
- **扩展 State: ERROR**：`gnome-extensions info small-screen-ui-enhancement@orangepi.local`
  会列出错误；通常是 GNOME 版本不匹配（本包只验证 48）。
- **想完全恢复**：`./restore.sh`；如需恢复启用前的收藏/文字缩放，
  `./restore.sh --full`。

---

## 文件与位置

```
small-screen-ui-enhancement/
├── install.sh  enable.sh  disable.sh  uninstall.sh  restore.sh
├── status.sh   doctor.sh
├── VERSION
├── config/ui-config.yaml          # 唯一配置源
├── scripts/
│   ├── common.sh                  # 路径/日志/公共函数
│   ├── config.py                  # 读 YAML、校验、生成 runtime.json/css
│   ├── settings.py                # GVariant 备份/恢复、布局、缩放读取
│   ├── detect-environment.sh      # 只读环境审计
│   ├── backup-config.sh           # 备份/快照
│   ├── apply-ui.sh                # 安装扩展 + 启用 + Chrome 布局
│   ├── verify-ui.sh               # 校验
│   └── restore-ui.sh              # （兼容入口，见 restore.sh）
├── templates/extension/           # metadata.json + extension.js
├── backups/                       # 启用前备份
├── logs/                          # 每次操作的日志
├── state/                         # 安装/缩放基线
└── docs/                          # 环境审计、测试报告
```

`scripts/restore-ui.sh` 是 `restore.sh` 的入口别名（`enable.sh` 自动回滚也会调用
它）。

---

## 卸载

```bash
./disable.sh        # 先停用并恢复布局
./uninstall.sh      # 删除扩展与运行时文件（保留 backups/logs）
```

删除扩展文件后重新登录，桌面回到系统默认。备份目录可随时手动删除。
