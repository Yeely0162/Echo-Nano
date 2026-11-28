# Echo-Nano

Echo Nano 小型计算机的硬件资料与软件工程集合。

## 硬件平台

| 项目 | 规格 |
|---|---|
| 主控 | Orange Pi Zero 3W（Debian 13 Trixie，Linux 6.6.98-sun60iw2） |
| 主屏 | 2.79" NV3007 SPI 屏，可见 142×428（控制器 GRAM 168×428，X 偏移 12） |
| 副屏 | LG Wing 小屏，3.92" DSI 1080×1240 |
| UPS 子板 | BQ25895 充电、BQ27220 电量计、TPS61022 升压、TPS25925 eFuse |
| 传感器 | MPU6500 六轴 IMU（`/dev/i2c-0`，地址 0x68） |

## 目录结构

```
Echo-Nano/
├── Hardware/
│   ├── PDF/                 数据手册与图纸：NV3007、BQ25895、TPS61022、
│   │                        Orange Pi Zero 3W 原理图/位号图/DXF/用户手册，
│   │                        Panel/ 下的屏幕规格（NV3007、LG 3.92"）
│   └── images/              板卡实物图：显示屏板、SSD PCIe 3.0 板、UPS 子板
│
├── UPS/                     UPS 子板资料
│   ├── Document/            BQ25895 / TPS25925 / TPS61022 手册与参考代码
│   └── Test/                电源实测波形截图（纹波、SW 节点、劣质充电头振铃）
│
├── Software/
│   ├── ups-manager-app/     主程序：屏幕守护进程、GTK4 编辑器、电池与 IMU
│   └── small-screen-ui-enhancement/  小屏 GNOME 桌面增强包
│
├── README.md
└── LICENSE                  GPL-3.0
```

## Software/ups-manager-app — 主程序

Echo Nano 的显示与电源管理核心，产出 arm64 Debian 包 `echo-nano-display`：

- **echodashd** — 原生 C 守护进程，LVGL 9.3 渲染 RGB565 直写 SPI，带 TE 同步、
  0°/180° 旋转、明暗主题、页面切换与轮播；`echodashctl` 提供命令行控制。
- **Echo Nano Studio** — GTK4 桌面编辑器，用同一套 LVGL 内核预览并拖拽编辑
  142×428 界面，内置电池电源中心页。
- **电池管理** — `echobattery-helper`（setuid）独占 I2C 访问 BQ25895/BQ27220，
  systemd 服务开机应用配置、关机记录，支持 ship mode。
- **IMU** — 优先读内核 IIO，回退用户态 `i2c-dev`，含标定与 Madgwick 姿态解算。

构建（Debian 13 arm64）：

```bash
sudo apt install build-essential pkg-config libgtk-4-dev
make NATIVE=1 -j4 all studio battery
make package     # 生成 echo-nano-display_<版本>_arm64.deb
```

详见 [Software/ups-manager-app/README.md](Software/ups-manager-app/README.md)。

## Software/small-screen-ui-enhancement — 小屏桌面增强

面向 LG Wing 小屏（GNOME Shell 48 / Wayland）的可逆、用户级增强包：应用菜单
4×2 分页、屏幕键盘竖屏溢出修复、轻度美化。仅改动用户级扩展与 dconf，不改系统
缩放与驱动；`install.sh` 安装、`status.sh` 检查、`uninstall.sh` 卸载。

## 许可

GPL-3.0，见 [LICENSE](LICENSE)。
