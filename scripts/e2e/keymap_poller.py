#!/usr/bin/env python3
"""keymap_poller.py - Server-level keyboard keymap poller for the E2E harness.

Purpose:
    Emulates the input data source Wine's GetAsyncKeyState polling relies on:
    XQueryKeymap returns the X server's physical key map, which no client-side
    grab or in-process filter can change. This poller logs every key
    transition with a timestamp so the harness can count transitions inside
    the "overlay open" time window.

Data & Logic Flow:
    XOpenDisplay(argv[1]) -> XQueryKeymap every POLL_INTERVAL seconds ->
    diff against previous snapshot -> append "<epoch> KEYMAP kc=<n> <down|up>"
    to argv[2].

Key Components:
    - ctypes bindings to libX11 (no python-xlib dependency).
    - Single polling thread; exits cleanly on SIGINT/SIGTERM.
"""

import ctypes
import ctypes.util
import signal
import sys
import time

POLL_INTERVAL = 0.05


def main() -> int:
    if len(sys.argv) < 3:
        print(f"usage: {sys.argv[0]} <display> <logfile>", file=sys.stderr)
        return 1

    display_name, log_path = sys.argv[1], sys.argv[2]
    x11 = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XQueryKeymap.argtypes = [ctypes.c_void_p, ctypes.c_char * 32]
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]

    display = x11.XOpenDisplay(display_name.encode())
    if not display:
        print(f"cannot open display {display_name}", file=sys.stderr)
        return 1

    running = True

    def stop(_sig, _frame):
        nonlocal running
        running = False

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    keys = (ctypes.c_char * 32)()
    prev = bytearray(32)
    have_prev = False

    with open(log_path, "a", buffering=1) as log:
        x11.XQueryKeymap(display, keys)
        while running:
            x11.XQueryKeymap(display, keys)
            now = bytearray(keys)
            if have_prev:
                for kc in range(1, 256):
                    was = (prev[kc >> 3] >> (kc & 7)) & 1
                    cur = (now[kc >> 3] >> (kc & 7)) & 1
                    if was != cur:
                        state = "down" if cur else "up"
                        log.write(f"{time.time():.3f} KEYMAP kc={kc} {state}\n")
            prev = now
            have_prev = True
            time.sleep(POLL_INTERVAL)

    x11.XCloseDisplay(display)
    return 0


if __name__ == "__main__":
    sys.exit(main())
