# ZTE Axon 10S Pro (P865A02) — SM8250 Mainline Linux Bring-up

Mainline Linux 6.10 bring-up work for the **ZTE Axon 10S Pro / Axon 10s Pro** (`P865A02` / `A2020SP`, Qualcomm SM8250 / kona), including kernel/DPU/DSI patches, device tree, panel and touchscreen drivers, and a minimal Ubuntu 24.04 arm64 + Weston 13 graphical rootfs.

> Status snapshot: **2026-12-21**. This is a work-in-progress hardware bring-up repository, not a finished daily-driver port.

## What works

- **Temporary boot without flashing partitions**: `fastboot boot <boot.img>` with a mainline 6.10 kernel based on `sm8250-mainline/linux` commit `1769dd7d4`.
- **Display**: Visionox RM692A4 1080x2340 AMOLED over MIPI-DSI; DPU command-mode + DSI patches and a panel driver.
- **Touchscreen**: Synaptics TouchComm (s3908 / TCM) at `i2c-13` address `0x22`, exposing `/dev/input/event0`.
- **USB / ADB while Android is booted** for pushing files to the ext4 rootfs on `/dev/block/sda12`; Ubuntu rootfs boots from `sda12` with a tiny initramfs.
- **Weston 13 desktop**: DRM backend + pixman software renderer, water-wave wallpaper and a top panel. The panel was moved down 64 px to clear the centered camera notch.
- **Rootfs**: Ubuntu 24.04.4 arm64 base with a trimmed Weston closure under `/opt/gui`, custom `/opt/p865-gui` launch scripts and diagnostics.

## Repository layout

```text
README.md                         this overview
kernel/                           DTS, new drivers, tracked-change patch and config notes
patches/                          patch/apply notes for the Linux tree
rootfs/                           Weston config and launch/autostart scripts for the Ubuntu rootfs
tools/                            binary patch scripts and helper notes
docs/                             hardware and Weston desktop bring-up notes
```

## Kernel

Base tree: `https://gitlab.com/sm8250-mainline/linux.git`, commit `1769dd7d4` (`of: property: fix remote-endpoint parse`).

Apply `patches/0001-sm8250-p865a02-g61.patch` to the base tree, then copy the new files mirrored under `kernel/` into the corresponding paths of the kernel tree:

- `kernel/arch/arm64/boot/dts/qcom/sm8250-zte-p865a02.dts`
- `kernel/drivers/gpu/drm/panel/panel-visionox-rm692a4.c`
- `kernel/drivers/input/touchscreen/synaptics_tcm_i2c.c`

Required Kconfig symbols include:

```text
CONFIG_ARCH_QCOM=y
CONFIG_DRM_MSM=y
CONFIG_DRM_PANEL_VISIONOX_RM692A4=y
CONFIG_TOUCHSCREEN_SYNAPTICS_TCM=y
CONFIG_DRM_FBDEV_EMULATION=y
CONFIG_DEVTMPFS=y
CONFIG_EXT4_FS=y
CONFIG_VFAT_FS=y
```

Build with the arm64 cross toolchain (`aarch64-linux-gnu-gcc`). The validated g61 `Image` is 12,597,256 bytes (md5 `672a976cadbade0530f038e95db5cae6`) and is packaged into a `boot.img` together with the initramfs, `p865a02-v25.dtb` and kernel command line using the standard Android boot image format.

## Rootfs / desktop

The Ubuntu rootfs lives on `/dev/block/sda12` (ext4). The custom GUI closure lives under `/opt/gui`, while boot/autostart scripts and `weston.ini` live under `/opt/p865-gui`. See `docs/weston-desktop.md` and `rootfs/`.

Weston 13.0.0 (Ubuntu 24.04 `13.0.0-4build3` arm64) is started with:

```sh
/opt/gui/usr/bin/weston --backend=drm --config=/opt/p865-gui/weston.ini --socket=wayland-0
```

`tools/patch-desktop-shell-so.py` applies the verified 64 px top-panel/work-area patch to the stock `desktop-shell.so` (original md5 `ed6dc41ecb20f23924a33cc5fd571e16` → patched md5 `62cbdeab252288b8bbf49c6b9b5ecd14`).

`tools/patch-weston-desktop-shell.py` patches the clock font size in `weston-desktop-shell` (stock md5 `dc288e3a4688ee3462bf7086f092490f`).

## Known issues / TODO

- Enlarging the top-panel clock font currently causes the wallpaper to appear briefly and then disappear to a black screen; the exact trigger is under investigation. The stock font-size binary is the known-stable fallback.
- Wi-Fi, GPU/NPU and modem are not brought up yet.
- Touch works at the input-device level; full desktop interaction still needs verification.
- The rootfs is a minimal hand-assembled closure, not a general-purpose Ubuntu installer.

## Safety notes

- All tests used `fastboot boot` (temporary boot); **no persistent kernel/boot partition was flashed**.
- Do not flash the rootfs onto `sda12` without backing up your own data first. Android personal data should be backed up separately.
- This repository contains no device serial numbers or personal data.
