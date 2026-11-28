# 测试报告 — small-screen-ui-enhancement 1.0.0

日期：2026-11-22
目标机：Orange Pi Zero 3W（192.168.0.35），LG Wing 小屏 DSI-1 1080×1240@60.041
测试方式：SSH 远程执行脚本 + 只读读取 GNOME/Mutter/D-Bus 状态；视觉与键盘的最终
确认需要用户本人注销再登录（GNOME Shell 只在登录时扫描扩展，本包不会远程注销）。

包位置（目标机）：`/home/orangepi/a733/small-screen-ui-enhancement`
本机来源：`/media/yeely/Linux_Expand/Echo_driver/small-screen-ui-enhancement`

---

## 0. 结论摘要

| 项目 | 结果 |
|---|---|
| install.sh（只安装、启用前外观零变化） | **PASS** |
| enable.sh（备份 → 应用 → 校验，失败自动回滚） | **PASS**（0 failure / 0 warning） |
| status.sh 状态块（含 System Scale 175%） | **PASS** |
| doctor.sh 诊断（无硬错误） | **PASS** |
| 4×2 = 8 个/页 与图标尺寸计算 | **PASS**（估算 64px） |
| Chrome 第一页第一个 | **PASS**（page 1, position 0） |
| 系统缩放保持 175% | **PASS**（前后均为 1.7391303777694702） |
| 文字缩放保持 1.5 | **PASS** |
| 反复启用/停用（幂等、基线不被覆盖） | **PASS** |
| disable.sh / restore.sh / uninstall.sh | **PASS** |
| 键盘修复实际生效 | **PASS**（日志 `178 -> 274`；底行视觉待用户确认） |
| 视觉（4×2 网格、64px 图标） | **待用户打开应用菜单确认** |
| GPU / Mesa / 内核 / DT / DSI / Mutter / Xorg / Wayland 改动 | **NONE** |

---

## 1. 改动前环境（审计快照）

| 项目 | 值 | 来源 |
|---|---|---|
| 系统 | Orange Pi 1.0.2 Trixie (Debian 13) | `/etc/os-release` |
| 内核 | 6.6.98-sun60iw2 | `uname -r` |
| 会话 | Wayland | `loginctl`（SSH 下 `XDG_SESSION_TYPE=tty`，已改用活动会话检测） |
| 桌面 | GNOME | `XDG_CURRENT_DESKTOP` / gnome-shell 检测 |
| Shell | GNOME Shell 48.7-0+deb13u2 | `gnome-shell --version` |
| 显示器 | DSI-1 1080×1240@60.041 | Mutter DisplayConfig |
| 系统缩放 | `1.7391303777694702`（GNOME 标注 **175%**） | DisplayConfig |
| 逻辑分辨率 | 621×713 | DisplayConfig |
| 支持的缩放 | `[1, 1.25, 1.4814814329147339, 1.7391303777694702]` | DisplayConfig |
| 文字缩放 | `1.5` | `text-scaling-factor` |
| 字体 / 主题 | Sans 10 / Adwaita / dark | gsettings |
| 应用网格模式 | 6 列 × 4 行 = 24/页（GNOME 默认模式之一） | `iconGrid.js defaultGridModes` |
| 网格可视区 | 621×358 逻辑像素（AT-SPI） | 打开概览时测量 |
| 应用布局 | 1 页 / 17 个（旧 2×4 扩展曾改写成 5 页×8，已还原） | `app-picker-layout` |
| 屏幕键盘 | 已启用 | `screen-keyboard-enabled` |
| OSK actor 高度 | 178 逻辑像素（竖屏 `monitor.height/4`） | AT-SPI + `keyboard.js` |

根因详见 `docs/ENVIRONMENT-AUDIT.md`：

1. **网格显得空/小**：GNOME 默认 6×4 模式下，主题默认间距（页边距 18/24、间距 12、
   格内边距 12…）把图标压到约 24px；旧 2×4 扩展又强制 8 个/页并触发 GNOME 重写
   应用分页。包内改用紧凑且与图标尺寸联动的间距。
2. **键盘底行缺失**：`Keyboard._relayout()` 在竖屏把高度设为 `monitor.height/4`（178px），
   小于键盘实际需要的自然高度（约 285px），按键行被画到 actor 之外。
3. **Chrome“消失”**：Chrome 当时被收藏，GNOME 不把收藏应用放进网格；另外旧扩展
   把 1 页 17 个重排成 5 页 8 个。现在 Chrome 不在收藏中，并用官方
   `app-picker-layout` 放到第一页第一位。

---

## 2. 本包实际修改了什么

系统文件：**无**（未触碰 `/usr`、`/etc`、`/boot`、内核、DT、DSI 驱动）。

用户级 dconf 键（共 2 个）：

| Schema | Key | 作用 |
|---|---|---|
| `org.gnome.shell` | `enabled-extensions` | 启用 `small-screen-ui-enhancement@orangepi.local`，停用旧 `appgrid-2rows@orangepi.local` |
| `org.gnome.shell` | `app-picker-layout` | 把 `google-chrome.desktop` 放第 1 页第 1 位，其余应用相对顺序不变 |

用户级文件：

| 路径 | 内容 |
|---|---|
| `~/.local/share/gnome-shell/extensions/small-screen-ui-enhancement@orangepi.local/` | `metadata.json`、`extension.js` |
| `~/.config/small-screen-ui-enhancement/runtime.json` | 由 `config/ui-config.yaml` 生成的运行时参数 |
| `~/.config/small-screen-ui-enhancement/small-screen-ui.css` | 仅作用于 `.icon-grid` 的紧凑样式表 |
| 包内 `backups/`、`logs/`、`state/` | 备份、日志、缩放基线 |

未修改：显示缩放、`scaling-factor`、`text-scaling-factor`、主题、输入法、GPU/Mesa、
内核/设备树/DSI、Xorg/Wayland/Mutter。

---

## 3. 备份

真正的启用前基线（disable/restore 默认使用）：
`/home/orangepi/a733/small-screen-ui-enhancement/backups/20261122-124306-enable`

2026-11-22 13:01 已按用户要求把默认布局从 6×4 改为 **4×2（8 个/页）**；因为扩展
已处于启用状态，这次备份标记为 `-reapply`，回滚目标仍是上面的启用前基线。

本次测试期间产生的全部备份：

```
20261122-123851-enable
20261122-124215-enable
20261122-124234-reapply
20261122-124306-enable
20261122-130127-reapply   # 切到 4×2/8 个每页后的重新应用备份
20261122-130406-reapply   # 最终代码（键盘 v2 + 幂等重排保护）重新应用备份
```

每个目录包含带类型的 `enabled-extensions.txt`、`app-picker-layout.txt`、
`favorite-apps.txt`、`text-scaling-factor.txt`、`scaling-factor.txt`、
`display.txt`、`environment.txt`、`meta.txt`、`extensions/`（旧扩展与本扩展副本）、
应用后的 `*.after.txt` 快照、`SHA256SUMS`。

`-reapply` 是“已启用状态下重复运行 enable”的备份，`disable.sh` 会跳过它，
始终恢复到真正的启用前基线。

---

## 4. 测试 A — 只安装、不启用

```bash
./install.sh
./status.sh
```

结果：

```
Installed:          yes (...small-screen-ui-enhancement@orangepi.local)
Enabled:            no
```

安装输出明确提示“没有启用任何东西；桌面外观未改变”。**PASS**

---

## 5. 测试 B — 启用后的视觉布局

脚本层校验（`./enable.sh` 内部调用 `verify-ui.sh --post-apply`）：

```
PASS  configuration valid
PASS  runtime.json valid
PASS  stylesheet present
PASS  extension installed
PASS  metadata uuid matches
PASS  small-screen-ui-enhancement@orangepi.local is enabled
PASS  google-chrome.desktop is page 1, position 1
PASS  display scale unchanged (1.7391303777694702)
PASS  screen keyboard is enabled
INFO  extension not loaded yet (normal: GNOME scans extensions at login)
PASSED: 0 failures, 0 warning(s)
```

布局实测：1 页 / 18 个，Chrome 在第 1 页第 0 位，其余 17 个顺序与原布局一致。
配置为 **4 列 × 2 行 = 8 个/页**；`config.py estimate 621 358 24` 在 621×358
网格区、紧凑间距下得到 **icon=64px**（受 `max_icon_size` 限制，未写死像素，
运行时按实际分配重算）。18 个可见应用应分为 3 页（8 + 8 + 2），分页由 GNOME
原生 PageManager 完成；打开概览后 GNOME 可能按新分页重写
`app-picker-layout`，`disable.sh` 已按“应用顺序相同”识别这种情况并恢复启用前
布局（新增 `settings.py layout-compare`）。

视觉确认（是否 4×2、图标/间距、Chrome 在第一页）：**待用户注销/重新登录后查看**。

---

## 6. 测试 C — 屏幕键盘

- 根因：竖屏 `this.height = monitor.height / 4`（178px）< 自然高度（≈285px）。
- 修复（v2）：包装 `Keyboard.prototype._relayout`，在原始设置之后计算
  `needed = max(get_preferred_height(width), width / 键面比例 + 建议栏)`，
  高度取 `min(max(base, needed), monitor.height × max_height_fraction)`，
  默认上限 60%（≈428px），不缩小任何按键；已显示时同步
  `translation_y = -height`，并在显示动画结束后 600ms 刷新一次。
- 计算验证：`width=621`、键面 10×4 → `621 / 2.5 ≈ 248px`，加建议栏约
  **275–285px**，高于竖屏 base 178px、低于 cap 428px。
- 配置校验：`keyboard.fit_available_height=true`、`prevent_bottom_clipping=true`、
  `preserve_touch_targets=true`、`max_height_fraction=0.60`，`screen-keyboard-enabled=true`。
- `status.sh`：`Keyboard: PASS (configured; loads after re-login)`。
- 复登录后运行时会输出 `[ssui] OSK height ... -> ...` 到用户日志，便于确认
  钩子是否生效。

实际生效记录（用户于 13:43 左右重新登录后，从用户日志读取）：

```
[ssui] OSK relayout hook installed
[ssui] OSK height 178 -> 274 (preferred 179, expected 274, cap 427, width 621)
```

这同时印证了 v1 失效的原因：St 的 `get_preferred_height` 只返回 **179**（几乎就是
竖屏 base 178），而按键面比例计算需要 **274**。v2 取两者较大值，键盘高度已从
178 提升到 274（占屏 38.4%），低于 60% 上限。

14:49 又按用户要求把图标上限从 128px 降到 **64px**（`max_icon_size: 64`）。由于
运行中的扩展只在 `enable()` 时读取 `runtime.json`，已通过一次“停用→重新启用”
（`disable.sh --keep-layout` + `enable.sh`，不注销会话）让新配置生效；扩展状态
仍为 ACTIVE。最终视觉确认：打开应用菜单应为 4×2、图标约 64px、共 3 页。

实际显示（底行是否完整）：**待用户打开键盘后确认**。

---

## 7. 测试 D — 停用与应急恢复

`./disable.sh`：

```
disabled extension: small-screen-ui-enhancement@orangepi.local
restored app-picker-layout from backups/20261122-123851-enable
deprecated extension appgrid-2rows@orangepi.local is intentionally not re-enabled
```

实测恢复为 **1 页 / 17 个**（原顺序，无 Chrome 插入），`enabled-extensions` 为空，
旧 2×4 扩展仍保持停用。**PASS**

`./restore.sh`（应急、未指定 --from）：

```
using backup: backups/20261122-124215-enable
restored app-picker-layout
restore complete
```

恢复为 1 页 / 17 个，本扩展未启用。**PASS**

---

## 8. 测试 E — 反复启用/停用（幂等）

1. 停用后再次 `./enable.sh`：新基线 `20261122-124215-enable`，1 页 / 18 个，
   Chrome 第 1 页第 1 位，校验 0 failure。**PASS**
2. 在已启用状态下再运行一次 `./enable.sh`：备份标记为
   `20261122-124234-reapply`，布局不变，校验 0 failure。**PASS**
3. 随后 `./disable.sh`：自动选择 `20261122-124215-enable`（跳过 reapply），
   恢复为 **1 页 / 17 个**。**PASS**
4. `./uninstall.sh`：删除扩展目录与运行时目录，备份/日志保留；`status.sh`
   显示 Installed no / Enabled no。**PASS**
5. 重新 `./install.sh` + `./enable.sh`：恢复最终启用状态，基线
   `20261122-124306-enable`，校验 0 failure。**PASS**

最终状态：

```
Installed:          yes
Enabled:            yes
Loaded (session):   not loaded (log out/in to load)
System Scale:       175% (1.7391303777694702), logical 621x713 [unchanged since baseline]
App Grid:           4 columns x 2 rows
Apps Per Page:      8
Keyboard:           PASS (configured; loads after re-login)
Chrome First Page:  PASS (page 1, position 1)
```

---

## 9. 测试 F — 图形/系统保护

| 检查 | 结果 |
|---|---|
| 系统缩放（Mutter logical monitor） | 1.7391303777694702 前后一致，并在支持的缩放列表中 |
| 文字缩放 | 1.5 前后一致 |
| `scaling-factor` | 未写入 |
| 内核 / 设备树 / DSI 驱动 | 无任何改动 |
| GPU / Mesa | 无任何改动 |
| Xorg / Wayland / Mutter | 无任何改动；未重启/注销会话 |
| 显示服务器 | 仍为 Wayland |
| 主题文件 | 未修改；紧凑样式只在 Shell 主题栈内加载 `.icon-grid` 作用域，停用时卸载 |
| 应用删除 | 无；布局只插入 Chrome 的位置 |
| 旧扩展 | 仅从启用列表移除，文件与原始状态保留在备份中 |

---

## 10. 4 列 × 2 行的实测结论

按本机 621×358 网格区、紧凑间距计算：

| 模式 | 单元尺寸 | 图标 @0.95 | 结论 |
|---|---|---|---|
| **4×2（当前默认）** | 147.8×170.0 | **64px**（上限） | 8 个/页，图标约 64px |
| 6×4 | 96.5×82.0 | 50px | 24 个/页，图标较小 |
| 4×6 | 147.8×52.7 | 22px | 能放下 24 个，但图标过小 |
| 5×5 | 117.0×64.4 | 33px | 备选 |

18 个可见应用在 4×2 下分成 3 页（8 + 8 + 2）。这属于 GNOME 原生分页；
`disable.sh` 会用启用前基线的 1 页/17 个布局还原。若想改回密集布局，修改
`config/ui-config.yaml` 的 `columns`、`rows`、`apps_per_page`（三者需满足
`apps_per_page = columns × rows`），再执行 `./enable.sh` 并重新登录。

---

## 11. 175% 缩放保持

- 启用前基线：`state/display-baseline.txt` = `scale=1.7391303777694702 ...`
- 启用后与停用后每次校验：`display scale unchanged (1.7391303777694702)`
- `status.sh` 用 GNOME 的标注显示 **175%**，同时显示精确值 `1.7391303777694702`。
- 本包没有任何写显示缩放的代码路径；`doctor.sh` 会明确说明这一点。

---

## 12. 尚未完成的最后一步（需要用户操作）

GNOME Shell 只在登录时扫描扩展，远程无法加载新扩展代码。请在设备上：

1. 注销并重新登录（或重启）；
2. 打开“显示应用程序”，确认：4 列 × 2 行、每页 8 个（共 3 页）、图标明显
   变大、Chrome 在第一页第一个；
3. 打开屏幕键盘，确认所有按键行（含最下面一行）完整可见、可点按；
4. 把看到的结果（或截图）告诉我。

之后运行 `./status.sh` 应显示 `Loaded (session): ACTIVE`；若显示 `ERROR`，
把 `./doctor.sh` 与 `logs/` 中最新日志发我。

在此之前，所有脚本层测试均已通过；视觉/键盘的最终确认标记为待验证。

---

## 13. 关于“注销重新登录后桌面非常卡”的排查（2026-11-22 12:54–13:01）

用户反馈重新登录后桌面“超级无敌卡”，需要判断是否由本包引起。只读诊断结果：

| 检查 | 实测 | 说明 |
|---|---|---|
| 系统负载 | load 0.31–0.77 | 4 核，处于低位 |
| CPU 空闲 | 96%–100%（vmstat 连续 3 秒） | 没有持续 CPU 占用 |
| CPU 频率 | 6 核 1.794 GHz + 2 核 1.404 GHz | 满频，未被降频 |
| 温度 | CPU 33.5–33.8°C，GPU 33.3°C | 无过热/降频 |
| 内存 / Swap | 1.1 GB / 3.8 GB，swap 0 | 无内存压力 |
| gnome-shell | 9.2%–14.6%（进程启动以来的均值） | 含登录初始化，非持续峰值 |
| 本扩展日志 | 无 `[ssui]` 错误、无重排循环 | 概览关闭时扩展不执行任何循环 |
| 后台更新 | packagekitd 13–16%、gnome-software 5–8%，持续 5 分钟以上 | 登录后软件源/更新扫描，I/O 密集 |
| 内核存储 | 12:44:57 `sunxi_mmc_host ... wait dma hold bit clear timeout`，随后 eMMC 重新 tuning | 注销/登录期间的一次存储控制器超时 |
| 图形栈 | zink / PowerVR Vulkan（`MESA: warning: zink ...`） | 该厂商镜像正常路径，开机以来一直存在，非本次引入 |

结论：**没有证据表明卡顿由本扩展引起**。本扩展只在打开概览（应用网格）和屏幕
键盘出现时执行一次性计算，概览关闭时没有定时器或逐帧回调；日志中也没有
`[ssui]` 异常。卡顿时间窗与登录后 packagekit/gnome-software 扫描以及一次 eMMC
DMA 超时重合；此外该板 vendor 内核在会话退出后存在已知的 DE0/IOMMU 异常，
严重时整机冻结、需要断电重启（见项目记忆 `a733-de0-iommu-shutdown-crash`）。

隔离方法（可逆、不会注销会话）：

```bash
cd ~/a733/small-screen-ui-enhancement
./disable.sh        # 立即从 enabled-extensions 移除本扩展，布局恢复启用前基线
# 桌面仍然卡 → 与本扩展无关；然后 ./enable.sh 恢复
```

如果断电重启后仍持续卡顿，再检查 `journalctl -k -b` 中的 mmc/DRM/IOMMU 报错。
本包不会重启、注销或杀 shell。

---

## 14. 修复“第 1 页 4×3、底部被裁、没有第二页”（2026-11-22 14:0x，v1.0.1）

**现象**：应用菜单第 1 页显示 4 列 × 3 行共 12 个图标，最下一行被页面高度裁掉，
其余应用没有进入第 2 页（截图显示只有 2 个页码点）。

**根因**（GNOME Shell 48.7 `/usr/lib/gnome-shell/libshell-16.so` 内
`iconGrid.js`，本地反出源码后核对）：

- `IconGrid.setGridModes(modes)` 只写 `_gridModes` 并请求重新布局；
  `_setGridMode()` 在模式不变时直接返回。
- 真正决定“每个图标在哪一页”的是 `_addItemToPage()` / `_relocateSurplusItems()`，
  它们只在**添加或移动图标**时运行。仅修改每页行列数不会把超出的图标挪到下一页。
- 本机 `org.gnome.shell app-picker-layout` 只有 1 页（18 个应用），
  AppDisplay 在默认 6×4（24/页）下把 18 个全部加进第 0 页；之后扩展改成 4×2，
  页面分配不变，于是第 0 页以 4 列排 12 行并超出页面被 `ScrollView`
  （`clip_to_allocation: true`）裁掉。

**修复**：`extension.js` 的 `_apply()` 在应用行列数后调用新的
`_repaginate(grid, columns, rows)`：按页取全部可见图标，期望位置为
`page = floor(i / (columns×rows))`、`pos = i % (columns×rows)`，不一致时用
`grid.moveItem(item, page, pos)` 逐个归位；拖拽中跳过；`pages-changed`
也触发一次应用；启用时若概览未显示，则在 idle 中执行，保证首次打开即已分页。

**验证**：

- `node --check` 语法检查通过。
- `/tmp/test-repaginate.mjs`：按真实默认 6×4 容量建页，再按 4×2 重排的
  逻辑仿真（含 `_removeItemData` / `_addItemToPage` / `_relocateSurplusItems`）：

  | 初始页分布 | 重排后 | 移动次数 |
  |---|---|---|
  | `[18]`（当前真机） | `[8,8,2]` | 10 |
  | `[12,6]` | `[8,8,2]` | — |
  | `[3,3,12]` | `[8,8,2]` | — |
  | `[8,8,2]`（已正确） | `[8,8,2]` | 0 |
  | `[1,1,1,15]` | `[8,8,2]` | — |
  | `[5,5,8]` | `[8,8,2]` | — |
  | `[17,1]` | `[8,8,2]` | — |

  全部保持应用顺序，第二次执行 0 次移动（幂等）。
- 真机确认需用户注销/重新登录加载新扩展代码后，日志出现
  `[ssui] app grid re-paginated: 18 apps into 3 pages of 8 (4x2)`，
  且概览显示 3 个页码点、第 1 页 8 个图标不裁切。
