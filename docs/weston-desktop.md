# Weston 13 desktop bring-up notes

## Runtime layout

- `/opt/gui`: trimmed Weston 13 + pixman closure (`usr/bin/weston`, modules, fonts, xkb data, `weston-desktop-shell`, `weston-keyboard`).
- `/opt/p865-gui`: `weston.ini`, `p865-autostart.sh`, `p865-weston-launch.sh`.
- `/run/user/0`: Wayland runtime directory (must be mode 700).
- Logs: `/p865-weston.log` (Weston/client stderr), `/p865-diag.log` (snapshot ~15 s after boot).

## Stable baseline

The g61 kernel + g62 `desktop-shell.so` (top panel at y=64) + **stock** `weston-desktop-shell` produced a visible 1080x2340 desktop with water-wave background and top panel below the camera notch.

Important environment compat shims in `p865-weston-launch.sh`:

- `LD_LIBRARY_PATH` includes `/opt/gui/usr/lib/aarch64-linux-gnu` and the Weston module dir.
- Symlinks under `/usr/lib/aarch64-linux-gnu` and `/usr/libexec` point to the trimmed closure when not already present.
- `XKB_CONFIG_ROOT` and `FONTCONFIG_FILE` point into `/opt/gui`.

## Top-panel offset patch (`desktop-shell.so`)

The top panel is created by the plugin `desktop-shell.so` (`desktop-shell/shell.c`):

- `panel_committed()` places the TOP panel at y=0.
- `get_output_work_area()` reports the whole output for the TOP case.

The binary patch changes the TOP branch to use 64 px:

- `0x6af4`: `mov w0, #0x40` (panel offset y=64)
- `0x6af8`: branch to trampoline at `0x4924` (`scvtf d1, w0; b 0x6a40`)
- `0xa2a0`: branch to trampoline at `0x5354` (`ldr w1, [x1, #0x8c]; add w1, w1, #0x40; b 0xa2a4`)

The trampolines occupy unused NOP slots in `.plt`. Script: `tools/patch-desktop-shell-so.py`.

## Clock font experiment (current issue)

`clients/desktop-shell.c` has:

- `panel_configure()`: horizontal panel height forced to 32.
- `panel_resize_handler()`: clock widget width 150 (170 for seconds format).
- `panel_clock_redraw_handler()`: `cairo_set_font_size(cr, 14)`.

Binary offsets in stock `weston-desktop-shell`:

- `0xad00` / `0xad04`: vertical-panel clock widths (150/170); not used for top panel.
- `0xad2c`: `mov w20, #32` in `panel_configure()`.
- `0xb138`: `fmov d0, #14.0` before `cairo_set_font_size()`.

A trial with font 24 + panel height 64 + clocks 240/256 produced a black screen; a conservative font-only 20 build made the wallpaper flash briefly and then disappear. The stock font-size binary remains the safe fallback while this is being diagnosed. See `tools/patch-weston-desktop-shell.py` for the exact tested bytes.

## Diagnostics

`rootfs/opt/p865-gui/p865-autostart.sh` starts Weston through `tee /p865-weston.log`, and a background job snapshots dmesg, DRM KMS/state, regulators and Weston processes into `/p865-diag.log`.

When Android is booted and rooted, logs can be read by mounting `sda12` read-only. Keep a backup of `weston-desktop-shell` and `desktop-shell.so` before replacing them.
