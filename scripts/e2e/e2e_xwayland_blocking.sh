#!/usr/bin/env bash
# e2e_xwayland_blocking.sh - E2E on the REAL XWayland session (F-005 round 11).
#
# Host: vkcube --wsi xlib (a Vulkan app with Xlib input, like the game) with
# the layer preloaded. A LD_PRELOAD logger records every key event vkcube's
# XNextEvent receives. While the overlay is open (End), injected keys that
# reach vkcube = leak; only kc=255 events = blocking works.
#
# The vkcube window is activated and receives injected keys for ~12 seconds.
# Do not type during the run.
#
# Usage: scripts/e2e/e2e_xwayland_blocking.sh [hooks.so]
# Since F-006 the X11 blocking hooks live in libvkbasalt-hooks.so (preloaded);
# the Vulkan layer loads through its implicit-layer manifest (ENABLE_VKBASALT).
set -u
HOOKS="${1:-/usr/lib/libvkbasalt-hooks.so}"
[ -f "$HOOKS" ] || { echo "hooks lib not found: $HOOKS"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "DISPLAY not set"; exit 1; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/scripts/e2e/out-xwayland"
mkdir -p "$OUT"
command -v xdotool >/dev/null && command -v vkcube >/dev/null && command -v gcc >/dev/null \
  || { echo "missing tools: xdotool, vkcube, gcc"; exit 1; }

gcc -shared -fPIC -o "$OUT/keylogger.so" "$ROOT/scripts/e2e/xnextevent_logger.c" -ldl \
  || { echo "keylogger build failed"; exit 1; }

LOG="$OUT/run"
mkdir -p "$LOG"; : > "$LOG/key.log"; : > "$LOG/vkbasalt.log"; : > "$LOG/vkbasalt.log.hooks"
export KEYLOG="$LOG/key.log"

env DISPLAY="$DISPLAY" ENABLE_VKBASALT=1 VKBASALT_LOG_LEVEL=debug \
    VKBASALT_LOG_FILE="$LOG/vkbasalt.log" \
    LD_PRELOAD="$HOOKS:$OUT/keylogger.so" \
    vkcube --wsi xlib >"$LOG/vkcube.log" 2>&1 &
HOST=$!
sleep 4

# Focus: activate, then wait for a manual click as fallback (KWin focus
# stealing prevention can block programmatic activation)
WID=$(DISPLAY="$DISPLAY" xdotool search --onlyvisible --pid "$(pgrep -x vkcube | head -1)" | head -1)
[ -n "$WID" ] && DISPLAY="$DISPLAY" xdotool windowactivate --sync "$WID" 2>/dev/null
echo "[*] klik jendela vkcube sekali jika focus belum pindah (5 detik)..."
sleep 5
WID=$(DISPLAY="$DISPLAY" xdotool search --onlyvisible --pid "$(pgrep -x vkcube | head -1)" | head -1)
act=$(DISPLAY="$DISPLAY" xdotool getactivewindow 2>/dev/null || echo none)
[ "$act" = "$WID" ] && echo "[*] focus OK" || echo "[WARN] focus belum di vkcube (act=$act wid=$WID) - hasil mungkin inkonklusif"
sleep 0.5

mark() { echo "$(date +%s.%N) $1" >> "$LOG/key.log"; }
echo "[*] overlay open + keys (~8s, jangan ketik apa pun)"
mark blocking-on
DISPLAY="$DISPLAY" xdotool keydown End; sleep 0.4; DISPLAY="$DISPLAY" xdotool keyup End; sleep 1.2
for _ in 1 2 3; do
  DISPLAY="$DISPLAY" xdotool keydown w; sleep 0.2; DISPLAY="$DISPLAY" xdotool keyup w; sleep 0.3
  DISPLAY="$DISPLAY" xdotool key Down; sleep 0.2
done
# F-007: virtual cursor - inject relative pointer deltas via ydotool (ydotoold
# routes them into a uinput device, which the evdev capture reads like any
# other EV_REL device) and let the overlaycursor trace record the movement.
mark cursor-on
if command -v ydotool >/dev/null; then
  for _ in 1 2 3 4; do
    ydotool mousemove -x 40 -y 25; sleep 0.4
  done
else
  echo "[WARN] ydotool not found - virtual cursor phase skipped (NOT PERFORMED: ydotool)"
fi
mark cursor-off
mark blocking-off
DISPLAY="$DISPLAY" xdotool keydown End; sleep 0.4; DISPLAY="$DISPLAY" xdotool keyup End; sleep 0.9
mark after-close
DISPLAY="$DISPLAY" xdotool keydown w; sleep 0.2; DISPLAY="$DISPLAY" xdotool keyup w
sleep 0.5
kill "$HOST" 2>/dev/null; sleep 0.5; kill -9 "$HOST" 2>/dev/null

echo "--- results (preloaded) ---"
echo "keys received while blocking-on : $(awk '/MARKER blocking-on/,/MARKER blocking-off/' "$LOG/key.log" | grep -c 'KEY ')"
echo "keys received after close       : $(awk '/MARKER after-close/,0' "$LOG/key.log" | grep -c 'KEY ')"
echo "overlay toggles (layer log)     : $(grep -c 'toggle #' "$LOG/vkbasalt.log")"
echo "blocking state flips            : yes=$(grep -c 'blocking=yes' "$LOG/vkbasalt.log.hooks") no=$(grep -c 'blocking=no' "$LOG/vkbasalt.log.hooks")"
DISTINCT_WIN=$(grep -o 'win=([0-9-]*,[0-9-]*)' "$LOG/vkbasalt.log" | sort -u | wc -l)
if [ "$DISTINCT_WIN" -gt 1 ]; then
  echo "virtual cursor moves (F-007)    : PASS ($DISTINCT_WIN distinct win= positions while blocking)"
else
  echo "virtual cursor moves (F-007)    : FAIL/NOT PERFORMED ($DISTINCT_WIN distinct position(s); check focus/ydotool/dev-input permissions)"
fi
echo "artifacts: $LOG/"
