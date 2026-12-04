#!/usr/bin/env bash
# e2e_input_blocking.sh - Headless E2E for overlay input blocking (issue #6).
#
# v2 design notes:
#   vkcube (the host standing in for a game) is an XCB application, so an
#   in-process Xlib shim cannot observe its input paths. The accurate,
#   server-level measurement is instead:
#     - M1 hook activity  : LD_DEBUG=bindings - does any object satisfy
#                           XNextEvent/XQueryKeymap from libvkbasalt-overlay.so?
#                           (the layer's own Xlib calls bind to itself when
#                           preloaded, and to libX11 when layer-only)
#     - M2 keymap leak    : keymap_poller.py polls XQueryKeymap on the same X
#                           server (the data source of Wine's GetAsyncKeyState
#                           polling). In layer-only mode this equals exactly
#                           what the game sees.
#     - M3 raw event leak : xinput test-xi2 --root logs the XI2 raw stream
#                           (the data source of Wine's Raw Input).
#     - M4 overlay state  : VKBASALT_LOG_LEVEL=debug lines.
#
# Modes: layer-only (ENABLE_VKBASALT=1, Steam-like) vs preloaded (LD_PRELOAD).
# Usage: scripts/e2e/e2e_input_blocking.sh /path/to/libvkbasalt-overlay.so
set -u

LAYER="${1:-/usr/lib/libvkbasalt-overlay.so}"
[ -f "$LAYER" ] || { echo "layer not found: $LAYER"; exit 1; }

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/scripts/e2e/out"
DISP=":87"
mkdir -p "$OUT"

command -v Xvfb >/dev/null && command -v xdotool >/dev/null && command -v vkcube >/dev/null \
  && command -v xinput >/dev/null && command -v python3 >/dev/null \
  || { echo "missing tools: need Xvfb, xdotool, vkcube, xinput, python3"; exit 1; }
ls /usr/share/vulkan/icd.d/ 2>/dev/null | grep -qiE 'swrast|lvp' \
  || echo "[WARN] no software Vulkan ICD (vulkan-swrast); vkcube may fail on Xvfb"

run_mode() {
  local mode="$1" preload="$2"
  local log="$OUT/$mode"
  mkdir -p "$log"
  : > "$log/keymap.log"; : > "$log/raw.log"; : > "$log/marker.log"; : > "$log/vkbasalt.log"

  Xvfb "$DISP" -screen 0 640x480x24 >/dev/null 2>&1 &
  local xvfb_pid=$!
  sleep 1.5

  python3 "$ROOT/scripts/e2e/keymap_poller.py" "$DISP" "$log/keymap.log" &
  local poller_pid=$!
  DISPLAY="$DISP" xinput test-xi2 --root 2>/dev/null \
    | while IFS= read -r line; do printf '%s %s\n' "$(date +%s.%N)" "$line"; done > "$log/raw.log" &
  local raw_pid=$!

  # vkcube has no -w/-h options: plain invocation. LD_DEBUG goes to its own
  # output file (LD_DEBUG_OUTPUT.<pid>) so the VKBASALT log stays readable.
  env DISPLAY="$DISP" ENABLE_VKBASALT=1 VKBASALT_LOG_LEVEL=debug \
      LD_DEBUG=bindings LD_DEBUG_OUTPUT="$log/lddebug" \
      LD_PRELOAD="$preload" \
      vkcube >"$log/vkbasalt.log" 2>&1 &
  local host_pid=$!
  sleep 8

  mark() { echo "$(date +%s.%N) $1" >> "$log/marker.log"; }

  mark overlay-open
  # Retry the End toggle: lavapipe init time varies; the overlay must be open
  # (log line "Input blocking active") for the leak windows to be meaningful.
  opened=no
  for _ in 1 2 3 4 5; do
    DISPLAY="$DISP" xdotool key End
    sleep 2
    if grep -q "Input blocking active" "$log/vkbasalt.log"; then opened=yes; break; fi
  done
  echo "$(date +%s.%N) overlay-open-result $opened" >> "$log/marker.log"
  mark overlay-input-keys
  for _ in 1 2 3; do DISPLAY="$DISP" xdotool keydown a; sleep 0.3; DISPLAY="$DISP" xdotool keyup a; sleep 0.3; done
  mark overlay-close
  DISPLAY="$DISP" xdotool key End
  sleep 1.5
  mark after-close
  DISPLAY="$DISP" xdotool keydown a; sleep 0.3; DISPLAY="$DISP" xdotool keyup a
  sleep 0.5
  mark end

  kill "$host_pid" "$poller_pid" "$raw_pid" 2>/dev/null
  sleep 0.5
  kill -9 "$host_pid" "$poller_pid" "$raw_pid" 2>/dev/null
  kill "$xvfb_pid" 2>/dev/null
  wait 2>/dev/null

  python3 - "$log" "$mode" <<'EOF'
import glob, re, sys
from pathlib import Path

log_dir, mode = Path(sys.argv[1]), sys.argv[2]
markers = {}
for line in (log_dir / "marker.log").read_text().splitlines():
    ts, name = line.split(" ", 1)
    markers[name] = float(ts)

def in_window(ts, a, b):
    return markers.get(a, 0) <= ts < markers.get(b, float("inf"))

keymap_open = keymap_after = raw_open = raw_after = 0
for line in (log_dir / "keymap.log").read_text().splitlines():
    try:
        ts = float(line.split(" ", 1)[0])
    except ValueError:
        continue
    if in_window(ts, "overlay-open", "overlay-close"):
        keymap_open += 1
    elif in_window(ts, "after-close", "end"):
        keymap_after += 1

raw_text = (log_dir / "raw.log").read_text()
for line in raw_text.splitlines():
    m = re.match(r"([\d.]+) EVENT type (17|18) ", line)
    if not m:
        continue
    ts = float(m.group(1))
    if in_window(ts, "overlay-open", "overlay-close"):
        raw_open += 1
    elif in_window(ts, "after-close", "end"):
        raw_after += 1

hooks_bound = "no"
for ld in glob.glob(str(log_dir / "lddebug.*")):
    for line in Path(ld).read_text(errors="replace").splitlines():
        m = re.search(r"binding file (\S+) to (\S+): normal symbol `(XNextEvent|XQueryKeymap)'", line)
        if m and "libvkbasalt-overlay.so" in m.group(2):
            hooks_bound = "yes"

overlay_opened = "yes" if "Input blocking active" in (log_dir / "vkbasalt.log").read_text(errors="replace") else "no"

print(f"mode={mode}")
print(f"  overlay_opened(blocking-active) : {overlay_opened}   (leak windows only valid if yes)")
print(f"  hooks_interposed (LD_DEBUG)     : {hooks_bound}")
print(f"  keymap transitions while open   : {keymap_open}   (server-level leak indicator)")
print(f"  XI2 raw key events while open   : {raw_open}   (informational: Xvfb XTEST emits no raw events)")
print(f"  keymap transitions after close  : {keymap_after}   (sanity: input returns)")
EOF
  echo
}

echo "=== E2E input blocking: layer-only (Steam-like) ==="
run_mode layer-only ""

echo "=== E2E input blocking: preloaded (wrapper-like) ==="
run_mode preloaded "$LAYER"

echo "Artifacts: $OUT/{layer-only,preloaded}/"
