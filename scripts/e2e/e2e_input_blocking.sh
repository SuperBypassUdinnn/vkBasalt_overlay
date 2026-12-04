#!/usr/bin/env bash
# e2e_input_blocking.sh - Headless E2E for overlay input blocking (issue #6).
#
# Measures what a game-like input reader inside the host process sees while the
# overlay is open, under two layer load modes:
#   layer-only : ENABLE_VKBASALT=1 (Steam-like; layer via Vulkan loader)  -> hooks expected DEAD
#   preloaded  : LD_PRELOAD=<layer> (vkbasalt-wrapper-like)               -> hooks expected LIVE
#
# Requirements: xorg-server-xvfb, xdotool, vulkan-tools, a software Vulkan ICD
# (vulkan-swrast), gcc, and a built layer (.so).
# Usage: scripts/e2e/e2e_input_blocking.sh /path/to/libvkbasalt-overlay.so
set -u

LAYER="${1:-/usr/lib/libvkbasalt-overlay.so}"
[ -f "$LAYER" ] || { echo "layer not found: $LAYER"; exit 1; }

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/scripts/e2e/out"
mkdir -p "$OUT"
DISP=":87"

command -v Xvfb >/dev/null && command -v xdotool >/dev/null && command -v vkcube >/dev/null \
  || { echo "missing tools: need Xvfb, xdotool, vkcube"; exit 1; }
ls /usr/share/vulkan/icd.d/ 2>/dev/null | grep -qiE 'swrast|lvp' \
  || echo "[WARN] no software Vulkan ICD (vulkan-swrast); vkcube may fail on Xvfb"

# Build the in-process probe shim
SHIM="$OUT/xlib_probe_shim.so"
gcc -shared -fPIC -o "$SHIM" "$ROOT/scripts/e2e/xlib_probe_shim.c" -ldl \
  || { echo "shim build failed"; exit 1; }

run_mode() {
  local mode="$1" preload="$2"
  local log="$OUT/$mode"
  mkdir -p "$log"
  : > "$log/probe.log"; : > "$log/lddebug.log"; : > "$log/vkbasalt.log"

  Xvfb "$DISP" -screen 0 640x480x24 >/dev/null 2>&1 &
  local xvfb_pid=$!
  sleep 1.5

  # Host app stands in for the game. LD_DEBUG shows which object actually
  # satisfies the Xlib symbols (interposition proof, metric M1).
  env DISPLAY="$DISP" ENABLE_VKBASALT=1 VKBASALT_LOG_LEVEL=debug \
      XPROBE_LOG="$log/probe.log" LD_DEBUG=bindings \
      LD_PRELOAD="$preload" \
      vkcube -w 320 -h 240 >"$log/vkbasalt.log" 2>&1 &
  local host_pid=$!
  sleep 3

  echo "MARKER overlay-open" >> "$log/probe.log"
  DISPLAY="$DISP" xdotool key End                 # open overlay GUI
  sleep 1.5
  echo "MARKER overlay-input-keys" >> "$log/probe.log"
  for _ in 1 2 3; do DISPLAY="$DISP" xdotool keydown a; sleep 0.25; DISPLAY="$DISP" xdotool keyup a; sleep 0.25; done
  echo "MARKER overlay-close" >> "$log/probe.log"
  DISPLAY="$DISP" xdotool key End                 # close overlay GUI
  sleep 1
  echo "MARKER after-close" >> "$log/probe.log"
  DISPLAY="$DISP" xdotool keydown a; sleep 0.25; DISPLAY="$DISP" xdotool keyup a
  sleep 0.5

  kill "$host_pid" 2>/dev/null; sleep 0.5; kill -9 "$host_pid" 2>/dev/null
  kill "$xvfb_pid" 2>/dev/null; wait 2>/dev/null

  # --- Metrics ---
  local hooks_bound="no"
  grep -E "normal symbol .(XNextEvent|XQueryKeymap)" "$log/lddebug.log" \
    | grep -q "libvkbasalt-overlay.so" && hooks_bound="yes"

  local open_block after_block
  open_block=$(sed -n '/MARKER overlay-open/,/MARKER overlay-close/p' "$log/probe.log")
  after_block=$(sed -n '/MARKER after-close/,$p' "$log/probe.log")

  local leak_keymap_open leak_events_open keymap_after
  leak_keymap_open=$(grep -c '^KEYMAP' <<<"$open_block" || true)
  leak_events_open=$(grep -c '^EVENT Key' <<<"$open_block" || true)
  keymap_after=$(grep -c '^KEYMAP' <<<"$after_block" || true)

  local overlay_opened="no"
  grep -q "Input blocking active" "$log/vkbasalt.log" && overlay_opened="yes"

  {
    echo "mode=$mode"
    echo "  overlay_opened(blocking-active) : $overlay_opened"
    echo "  hooks_interposed (LD_DEBUG)     : $hooks_bound"
    echo "  keymap transitions while open   : $leak_keymap_open   (leak if >0 while overlay open)"
    echo "  key events to host while open   : $leak_events_open   (leak if >0 while overlay open)"
    echo "  keymap transitions after close  : $keymap_after   (sanity: input returns)"
  } | tee "$log/summary.txt"
  echo
}

echo "=== E2E input blocking: layer-only (Steam-like) ==="
run_mode layer-only "$SHIM"

echo "=== E2E input blocking: preloaded (wrapper-like) ==="
run_mode preloaded "$LAYER:$SHIM"

echo "Artifacts: $OUT/{layer-only,preloaded}/{probe.log,lddebug.log,vkbasalt.log,summary.txt}"
