#!/bin/bash
# P865A02 g60: 自动启动 Weston，同时后台保存完整 dmesg 与 DRM 状态供黑屏诊断。
export TERM="${TERM:-linux}"
LOG=/p865-weston.log
DIAG=/p865-diag.log
: > "$DIAG"
(
  sleep 15
  {
    echo "== uptime =="; cat /proc/uptime
    echo "== date =="; date
    echo "== cmdline =="; cat /proc/cmdline
    echo "== dmesg =="; dmesg
    echo "== backlight =="; ls -l /sys/class/backlight 2>&1
    for f in /sys/class/backlight/*/brightness /sys/class/backlight/*/max_brightness /sys/class/backlight/*/actual_brightness /sys/class/backlight/*/power/control; do [ -f "$f" ] && echo "$f: $(cat "$f" 2>&1)"; done
    echo "== graphics =="; cat /proc/fb 2>&1; ls -l /sys/class/graphics 2>&1
    echo "== mipi-dsi devices =="; ls -l /sys/bus/mipi-dsi/devices 2>&1
    echo "== processes =="; ps -ef 2>&1 | head -80
    echo "== weston procs =="; for p in /proc/[0-9]*; do c=$(tr '\0' ' ' < "$p/cmdline" 2>/dev/null); case "$c" in *weston*) echo "$p: $c"; sed -n '1,6p' "$p/status" 2>/dev/null;; esac; done
    echo "== runtime dir =="; ls -la /run/user/0 2>&1
    mount -t debugfs none /sys/kernel/debug 2>/dev/null
    echo "== dri debugfs list =="; ls -l /sys/kernel/debug/dri/0 2>&1
    echo "== dri kms =="; head -c 160000 /sys/kernel/debug/dri/0/kms 2>&1
    echo
    echo "== dri state =="; head -c 120000 /sys/kernel/debug/dri/0/state 2>&1
    echo
    echo "== dri summary =="; head -c 60000 /sys/kernel/debug/dri/0/summary 2>&1
    echo
    echo "== regulators =="; grep -E 'ldo11|ldo14|ldo9|ldo5' /sys/kernel/debug/regulator/regulator_summary 2>&1 | head -30
    echo "== done =="
  } > "$DIAG" 2>&1
) &
printf '\033[2J\033[H'
echo "[p865] g60 自动启动 Weston（无需键盘）..."
echo "[p865] 日志: $LOG  诊断: $DIAG"
echo
/opt/p865-gui/p865-weston-launch.sh "$@" 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}
echo
echo "[p865] Weston 已退出，退出码=$rc"
echo "--- 日志尾部 ---"
tail -30 "$LOG" 2>/dev/null
echo "--- dmesg 尾部 ---"
dmesg 2>/dev/null | tail -40
echo
echo "[p865] 可长按电源键强制重启；或插入 USB OTG 键盘后在此 shell 操作。"
exec /bin/bash -i
