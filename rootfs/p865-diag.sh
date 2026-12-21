#!/bin/sh
# P865A02 touch capture diagnostic (legacy early bring-up helper)
exec > /run/p865diag 2>&1
echo "=== P865 DIAG ==="
uname -a
echo "-- tty --"
ls -l /dev/tty0 /dev/tty1 /dev/console /dev/kmsg 2>&1
cat /sys/class/tty/tty0/active 2>&1
echo "-- inputs --"
for d in /sys/class/input/event*; do echo "$d: $(cat $d/device/name 2>/dev/null)"; done
ls -l /dev/input/event0
echo "-- irq before --"
grep -i syna /proc/interrupts
(
  i=75
  while [ "$i" -gt 0 ]; do
    printf '\033[2J\033[H\033[7m  P865: TOUCH THE SCREEN NOW (%ss left)  \033[0m\n' "$i" > /dev/tty0
    sleep 1
    i=$((i - 1))
  done
) >/dev/null 2>&1 &
PROMPT_PID=$!
timeout 75 cat /dev/input/event0 > /run/p865ev 2>&1
kill "$PROMPT_PID" 2>/dev/null
echo "-- irq after --"
grep -i syna /proc/interrupts
echo "-- TOUCH EVENTS (bytes=$(wc -c < /run/p865ev 2>/dev/null)) --"
od -An -tx1 /run/p865ev | head -80
echo "-- synaptics log --"
dmesg | grep -iE "synaptics|input:" | tail -80
echo "=== END ==="
dd if=/run/p865diag of=/dev/sda14 bs=1M conv=fsync 2>&1
sync
sleep 1
/sbin/reboot -f
