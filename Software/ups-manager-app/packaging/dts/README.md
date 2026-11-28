# Enable the Echo Nano SPI3 display

The active display is the 2.79-inch NV3007 panel configured for 142 × 428
pixels. The NV3007 controller has 168 × 428 GRAM; the known-good ESP32/LovyanGFX
configuration places the visible 142-column window at X=12..153. The Linux
driver uses that offset and the working example's vendor initialization list.

The UPS schematic routes LCD MOSI/SCLK/CS0 to Orange Pi header pins 19/23/24
(PE2/PE1/PE0), D/C to pin 18 (PL3), reset to pin 22 (PD0), backlight control
to pin 16 (PL2), and the named TE signal to pin 31 (PE13). Linux GPIO chip
numbers, offsets, active pinmux, and SPI bus numbering are runtime-specific;
they were verified on the user's Debian 13 / Linux 6.6.98-sun60iw2 image. The
new panel's TE electrical connection and edge cadence should still be verified
on the actual module. Software only requests PE13 as an input and falls back
to unsynchronized refresh if it receives no edge.

The official `orange-pi-6.6-sun60iw2` Zero 3W DTS defines SPI3 and its pinctrl
group, but sets `&spi3` to `status = "disabled"`; it contains `spidev@0` with a
500 kHz limit. The included overlay enables SPI3, chip select 0, and raises the
declared maximum to 16 MHz. It does not replace the boot DTB. On the supported
Orange Pi board, the package's post-install script backs up
`/boot/orangepiEnv.txt`, installs the DTBO under `/boot/overlay-user/`, and adds
it to `user_overlays`; it does not reboot.

## Overlay source

`echo-nano-spi3-overlay.dts` and its compiled `.dtbo` enable the existing SPI3
node. Do not enable SPI0: the UPS display signals use SPI3. Enabling SPI3 claims
PE0–PE4; review any other peripheral using those pins. If the installed image
does not load user overlays, use its documented overlay mechanism or build the
matching Zero 3W DTB with SPI3 enabled, keeping a bootable recovery path.

## After boot

Run `echodashctl status` and `gpioinfo`. If this image exposes different GPIO
names or offsets, update `/etc/echo-nano/display.conf`; set `spi_device` to the
intended `/dev/spidevB.C` if multiple CS0 devices exist. The daemon's `auto`
selection requires exactly one CS0 device. Then check:

    sudo udevadm trigger
    sudo systemctl enable --now echo-nano-display.service
    journalctl -u echo-nano-display -b
