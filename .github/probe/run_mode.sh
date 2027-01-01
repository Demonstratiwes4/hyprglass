#!/usr/bin/env bash
# Usage: run_mode.sh <on|off> <outdir>
# Starts headless Hyprland (with or without hyprglass), opens a foot window over a
# striped background, takes a screenshot of Virtual-1 and stops Hyprland.
# Environment (set by the workflow): HL, MESA, FOOT, SWAYBG, GRIM, BG, PLUGIN_SO
set -u
MODE="$1"
# The reference run has an opaque window, so its white text is a clean text mask.
WIN_OPACITY=0.6
if [ "$MODE" = "ref" ]; then WIN_OPACITY=1.0; fi
OUT="$2"
mkdir -p "$OUT"

export XDG_RUNTIME_DIR="/tmp/hx"
rm -rf "$XDG_RUNTIME_DIR"
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"

BIN="$HL/bin/Hyprland"
if [ -x "$HL/bin/.Hyprland-wrapped" ]; then BIN="$HL/bin/.Hyprland-wrapped"; fi

CFG="$OUT/hypr-$MODE.lua"
{
  echo 'hl.monitor({ output = "", mode = "1024x768@60", position = "0x0", scale = 1 })'
  # The window must be translucent, otherwise the opaque window hides the glass drawn under it.
  echo 'hl.config({ general = { gaps_out = 200, gaps_in = 0 }, decoration = { active_opacity = $WIN_OPACITY, inactive_opacity = $WIN_OPACITY }, debug = { damage_tracking = 0 } })'
  if [ "$MODE" = "on" ]; then
    echo "hl.plugin.load(\"$PLUGIN_SO\")"
  fi
  echo "hl.on(\"hyprland.start\", function() hl.exec_cmd(\"$SWAYBG -i $BG -m fill\") hl.exec_cmd(\"$FOOT/bin/foot -o colors.background=000000 -o colors.foreground=ffffff -o colors.alpha=0.5 sh -c 'for i in 1 2 3 4 5 6; do echo HELLO WORLD TEST \$i; done; sleep 900'\") end)"
} > "$CFG"

# Pin the render device: EGL init aborts on some of the virtual DRM nodes, so use the real
# (hyperv) card and skip vkms/vgem.
PIN=""
for c in /dev/dri/card*; do
  drv="$(basename "$(readlink -f "/sys/class/drm/$(basename "$c")/device/driver" 2>/dev/null)" 2>/dev/null)"
  if [ -n "$drv" ] && [ "$drv" != "vkms" ] && [ "$drv" != "vgem" ] && [ -z "$PIN" ]; then PIN="$c"; fi
done
echo "pinned render card: ${PIN:-none}" > "$OUT/pin-$MODE.txt"
if [ -n "$PIN" ]; then export AQ_DRM_DEVICES="$PIN"; fi
if [ "$MODE" = "magenta" ] || [ "$MODE" = "post" ]; then export HG_PROBE_MAGENTA=1; fi
if [ "$MODE" = "post" ]; then export HG_PROBE_POST=1; fi
export HYPRLAND_HEADLESS_ONLY=1
export WLR_BACKENDS=headless
export WLR_LIBINPUT_NO_DEVICES=1
export WLR_RENDERER=pixman
export LIBSEAT_BACKEND=noop
export GBM_BACKENDS_PATH="$MESA/lib/gbm"
export LIBGL_DRIVERS_PATH="$MESA/lib/dri"
export __EGL_VENDOR_LIBRARY_DIRS="$MESA/share/glvnd/egl_vendor.d"

if [ -n "${GDB:-}" ] && [ -x "${GDB:-/nonexistent}" ]; then
  "$GDB" -batch -ex "set pagination off" -ex run -ex "thread apply all bt 30" --args "$BIN" -c "$CFG" > "$OUT/hypr-$MODE.out" 2>&1 < /dev/null 3>&- 4>&- &
else
  "$BIN" -c "$CFG" > "$OUT/hypr-$MODE.out" 2>&1 < /dev/null 3>&- 4>&- &
fi
PID=$!

# Wait until the compositor answers on its socket (start-up can take a while on this runner).
READY=0
for i in $(seq 1 60); do
  SIG="$(ls /tmp/hx/hypr 2>/dev/null | head -1)"
  if [ -n "$SIG" ] && HYPRLAND_INSTANCE_SIGNATURE="$SIG" "$HL/bin/hyprctl" version >/dev/null 2>&1; then READY=1; break; fi
  if ! kill -0 "$PID" 2>/dev/null; then break; fi
  sleep 2
done
echo "ready=$READY after ${i} polls" > "$OUT/ready-$MODE.txt"

export HYPRLAND_INSTANCE_SIGNATURE="$(ls /tmp/hx/hypr 2>/dev/null | head -1)"
WL="$(ls /tmp/hx | grep -E '^wayland-[0-9]+$' | head -1)"
"$HL/bin/hyprctl" clients > "$OUT/clients-$MODE.txt" 2>&1 || true
"$HL/bin/hyprctl" plugin list > "$OUT/plugins-$MODE.txt" 2>&1 || true
"$HL/bin/hyprctl" dispatch "hl.dsp.force_renderer_reload()" > "$OUT/reload-$MODE.txt" 2>&1 || true
sleep 2
"$HL/bin/hyprctl" dispatch "hl.dsp.force_renderer_reload()" >> "$OUT/reload-$MODE.txt" 2>&1 || true
sleep 1
WAYLAND_DISPLAY="$WL" "$GRIM/bin/grim" -o Virtual-1 "$OUT/shot-$MODE.png" > "$OUT/grim-$MODE.txt" 2>&1 \
  || WAYLAND_DISPLAY="$WL" "$GRIM/bin/grim" "$OUT/shot-$MODE.png" >> "$OUT/grim-$MODE.txt" 2>&1 || true

cp /tmp/hyprglass.log "$OUT/glass-$MODE.log" 2>/dev/null || true

kill "$PID" 2>/dev/null || true
sleep 3
pkill -9 -f "Hyprland-wrapped" 2>/dev/null || true
pkill -9 -f "$SWAYBG" 2>/dev/null || true
pkill -9 -f "foot -o colors" 2>/dev/null || true
sleep 2
rm -f /tmp/hyprglass.log
exit 0
