#!/bin/bash
# =============================================================================
# P865A02 可选 Weston 启动器（pixman 裁剪闭包 /opt/gui）
# 闭包布局：/opt/gui/usr/...、/opt/gui/etc/...
# weston 13 的 pixman 渲染器内建于 libweston-13.so.0；DRM backend 走 pixman 软件合成。
# =============================================================================
set -u
G=/opt/gui
WESTON_BIN="$G/usr/bin/weston"
LIB="$G/usr/lib/aarch64-linux-gnu"
MODDIR="$LIB/libweston-13"

if [ ! -x "$WESTON_BIN" ]; then
  echo "[p865] 未找到 $WESTON_BIN。"
  echo "[p865] 请先从 p865-weston-trimmed.tar.gz 解包闭包到 /opt/gui。"
  read -r -p "回车返回菜单..." _
  exit 1
fi

# 1) 动态库搜索路径：闭包库 + weston 模块目录
export LD_LIBRARY_PATH="$LIB:$MODDIR:$G/usr/lib/aarch64-linux-gnu/weston:$G/lib/aarch64-linux-gnu:${LD_LIBRARY_PATH:-}"

# 2) 运行时目录与配置/数据目录
export XDG_RUNTIME_DIR="/run/user/0"
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR" 2>/dev/null || true
ls -ld "$XDG_RUNTIME_DIR" >&2 || true
export WESTON_CONFIG_FILE="/opt/p865-gui/weston.ini"
export WESTON_DATA_DIR="$G/usr/share/weston"
# xkb 数据在裁剪闭包内，但 libxkbcommon 编译期默认路径是 /usr/share/X11/xkb
export XKB_CONFIG_ROOT="$G/usr/share/X11/xkb"
if [ -d "$G/usr/share/X11/xkb" ] && [ ! -e /usr/share/X11/xkb ]; then
  mkdir -p /usr/share/X11 2>/dev/null || true
  ln -sfn "$G/usr/share/X11/xkb" /usr/share/X11/xkb 2>/dev/null || true
fi

# 3) 编译期绝对路径下的 backend 模块与 desktop-shell（root 运行，可逆软链）
if [ -d "$MODDIR" ] && [ ! -e /usr/lib/aarch64-linux-gnu/libweston-13 ]; then
  mkdir -p /usr/lib/aarch64-linux-gnu 2>/dev/null
  ln -sfn "$MODDIR" /usr/lib/aarch64-linux-gnu/libweston-13 2>/dev/null || true
fi
SHELLMOD="$LIB/weston"
if [ -d "$SHELLMOD" ] && [ ! -e /usr/lib/aarch64-linux-gnu/weston ]; then
  mkdir -p /usr/lib/aarch64-linux-gnu 2>/dev/null
  ln -sfn "$SHELLMOD" /usr/lib/aarch64-linux-gnu/weston 2>/dev/null || true
fi
if [ -d "$G/usr/share/fonts" ] && [ ! -e /usr/share/fonts ]; then
  mkdir -p /usr/share 2>/dev/null || true
  ln -sfn "$G/usr/share/fonts" /usr/share/fonts 2>/dev/null || true
fi
if [ -f "$G/etc/fonts/fonts.conf" ]; then
  export FONTCONFIG_FILE="$G/etc/fonts/fonts.conf"
  export FONTCONFIG_PATH="$G/etc/fonts"
fi
export XDG_DATA_DIRS="$G/usr/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
if [ -x "$G/usr/libexec/weston-desktop-shell" ] && [ ! -e /usr/libexec/weston-desktop-shell ]; then
  mkdir -p /usr/libexec 2>/dev/null
  ln -sfn "$G/usr/libexec/weston-desktop-shell" /usr/libexec/weston-desktop-shell 2>/dev/null || true
fi
if [ -x "$G/usr/libexec/weston-keyboard" ] && [ ! -e /usr/libexec/weston-keyboard ]; then
  mkdir -p /usr/libexec 2>/dev/null
  ln -sfn "$G/usr/libexec/weston-keyboard" /usr/libexec/weston-keyboard 2>/dev/null || true
fi
if [ -x "$G/usr/bin/weston-terminal" ] && [ ! -e /usr/bin/weston-terminal ]; then
  mkdir -p /usr/bin 2>/dev/null
  ln -sfn "$G/usr/bin/weston-terminal" /usr/bin/weston-terminal 2>/dev/null || true
fi
export PATH="$G/usr/libexec:$G/usr/bin:$PATH"

# 4) 启动：DRM backend + pixman（ini 内 renderer=pixman）
exec "$WESTON_BIN" --backend=drm --config="$WESTON_CONFIG_FILE" --socket=wayland-0 "$@"
