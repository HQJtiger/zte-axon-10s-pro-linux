# Hardware notes — P865A02

| Item | Detail |
|---|---|
| Device | ZTE Axon 10S Pro / Axon 10s Pro (`P865A02`, `A2020SP`) |
| SoC | Qualcomm SM8250 (kona) |
| Display | Visionox RM692A4, 1080x2340 AMOLED, MIPI-DSI |
| Touchscreen | Synaptics TouchComm / s3908, I2C bus 13, address 0x22, `/dev/input/event0` |
| Rootfs partition used | `/dev/block/sda12` (ext4) |
| Boot method used | `fastboot boot` temporary boot; bootloader unlocked |

## Display stack

- Panel driver: `panel-visionox-rm692a4.c`, init sequence taken from the vendor DTB overlay `qcom,dsi_visionox_rm692a4_nootp_cmd_display`.
- Vendor init commands use DCS long writes (`0x39`) even for short parameter commands; the driver matches this byte for byte.
- DPU command mode needs the RDPTR/vblank IRQ fix in `dpu_encoder_phys_cmd.c`; without it crtc enable can hit an invalid IRQ and leave DRM vblank state inconsistent.
- The stock Weston top panel was hidden behind the centered camera notch; the g62 `desktop-shell.so` patch moves the panel and work area down by 64 px.

## Touchscreen stack

- `synaptics_tcm_i2c.c` implements TouchComm framing (including `A5 03` continued-read chunks), command/response handling, report configuration parsing and MT-B input reporting.
- Observed platform data: `i2c-13/13-0022`, input name `Synaptics TCM Touchscreen`, event device `event0`.
