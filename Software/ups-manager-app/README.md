# Echo Nano 显示与电源管理程序

Echo Nano 小型计算机的显示与电源管理核心工程。运行在 Orange Pi Zero 3W（Debian 13）
上，驱动一块 2.79 英寸 NV3007 SPI 屏（可见 142×428，控制器 GRAM 168×428，X 偏移 12），
并以原生 C 守护进程 + LVGL 9.3 把仪表盘、传感器和电源信息渲染到屏幕上。

编译产物是一个 arm64 Debian 包：`echo-nano-display_<版本>_arm64.deb`。

## 它有什么

| 组件 | 说明 |
|---|---|
| `echodashd` | 主守护进程。独占 SPI/GPIO，把 LVGL 渲染的 RGB565 直接写入屏幕，负责 TE 同步、0°/180° 旋转、明暗主题、页面切换与轮播 |
| `echodashctl` | 命令行控制（`echodashctl` 是 `echodashd` 的软链接）：`battery`、`imu`、`page`、`lvgl`/`legacy`、`te` 等子命令 |
| Echo Nano Studio | GTK4 桌面编辑器，用同一套 LVGL 内核预览 142×428 界面，支持拖拽/缩放控件、模板、撤销重做，内置电池电源中心页 |
| `echobattery-helper` | setuid 辅助程序，独占 I2C 访问 BQ25895 充电芯片与 BQ27220 电量计；Studio 只调用固定命令，不直接碰 I2C |
| IMU 支持 | 优先读内核 IIO（`mpu6500`），无驱动时回退用户态 `i2c-dev`；含陀螺/加速度计标定与六轴 Madgwick 姿态解算 |
| 页面 | `dashboard`、`imu`、`weather`、`clock`、`calendar`、`todo`、`apps`、`settings`、`system`、`network`、`log`、`font`，以及经典模板布局 `classic` |
| systemd 集成 | `echo-nano-display.service`、电池配置开机应用/关机记录服务、ship mode 关机钩子，以及 SPI3 设备树 overlay |

## 干什么用

- **看**：CPU/内存/温度、BQ27220 电量与健康度、MPU6500 姿态、天气、时钟、日历、待办。
- **调**：`echodashctl` 切换页面/模板/主题/旋转，标定 IMU，读写电池参数。
- **改**：Studio 里拖拽控件、存布局文件，下发到设备的 `/var/lib/echo-nano/templates`。

运行时数据在 `/var/lib/echo-nano/`，配置文件在 `/etc/echo-nano/`，布局/屏幕/示例在
`/usr/share/echo-nano/`。

## 编译

本机（同架构）构建：

```bash
sudo apt install build-essential pkg-config libgtk-4-dev
make NATIVE=1 -j4 all        # 只编守护进程
make NATIVE=1 -j4 studio     # Echo Nano Studio（需要 GTK4）
make NATIVE=1 -j4 battery    # echobattery-helper
```

交叉编译到目标板（默认行为，需 aarch64 工具链与 sysroot，`SYSROOT` 变量可改路径）：

```bash
make -j4 all studio battery
make package                 # 等价于 all + studio + battery，再打 .deb
```

LVGL 9.3 已随仓库提供在 `third_party/lvgl`，无需联网拉取。

## 目录结构

```
ups-manager-app/
├── Makefile                     构建入口：all / studio / battery / package
├── README.md                    本文件
├── .gitignore
│
├── src/                         全部应用源码
│   ├── echodash.c               守护进程主循环：SPI/GPIO/TE/电源生命周期
│   ├── echonano-studio.c        GTK4 编辑器入口
│   ├── lvgl_port.c              LVGL 显示移植层（绘制缓冲、flush 回调、TE 等待）
│   ├── lvgl_ui.c                LVGL 仪表盘实现（卡片式布局）
│   ├── dashboard_data.c         采样线程：IMU 100Hz / 系统 1Hz / 电池 0.5Hz
│   ├── board_data.c             sysfs/procfs 板级数据读取
│   ├── panel_geom.h             逻辑坐标 ↔ GRAM 坐标的唯一映射（142×428，偏移 12，含旋转）
│   ├── nv3007_init.inc          NV3007 厂商寄存器初始化表
│   ├── lv_conf.h                LVGL 配置
│   ├── paths.h                  运行时路径常量
│   ├── battery/                 电池：I2C 传输、配置持久化、后端、helper 入口
│   ├── core/                    数据提供者/模块注册框架
│   ├── providers/               imu / net / weather 数据源
│   ├── modules/                 imu / system 模块
│   ├── studio/                  Studio 的模型、控件、预览、电池页
│   └── ui/                      LVGL 设计系统
│       ├── core/                主题、令牌、页面运行时
│       ├── components/          复用控件
│       ├── pages/               13 个页面
│       ├── screen/              声明式 Screen v2 解析、注册与渲染
│       └── fonts/               内嵌字体声明
│
├── Driver/imu/                  MPU6500 用户态驱动（编译进 echodashd）
│   ├── include/echo_imu.h       公开 API
│   └── src/                     I2C 传输、寄存器配置、标定、Madgwick 解算
│
├── screens/                     声明式屏幕定义（*.screen），打包进 /usr/share/echo-nano/screens
├── packaging/                   Debian 打包与系统集成
│   ├── build-deb.sh             组包脚本 → echo-nano-display_<ver>_arm64.deb
│   ├── debian/                  control / changelog / rules / conffiles
│   ├── *.service                systemd 单元（显示、电池配置、关机记录）
│   ├── echo-nano-ship-mode.sh   ship mode 关机钩子
│   ├── dts/                     SPI3 设备树 overlay（源码 + 预编译 .dtbo）
│   ├── templates/               内置布局文件（power / weather / imu / system …）
│   ├── examples/                示例配置（calendar / todo）
│   └── display.conf, battery.conf, postinst/prerm/postrm
│
├── scripts/                     部署运维脚本（同步、打包部署、验证、电池诊断）
└── third_party/lvgl/            LVGL 9.3.0（已 vendoring，随包编译）
```

## 许可

GPL-3.0，见根目录 [LICENSE](../../LICENSE)。
