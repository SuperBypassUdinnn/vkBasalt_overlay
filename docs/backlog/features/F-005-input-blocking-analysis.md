# Feature Log: F-005 Input Blocking Analysis + E2E Harness

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Issue**: #6
- **Status**: In Progress
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

With the overlay open in Genshin (Steam/Proton), input intended for the overlay also
triggers actions in the game, even though `overlayBlockInput = true`. This log documents
the root-cause analysis and ships an E2E harness that measures, with accurate evidence,
what a game-like input reader sees while the overlay is open.

## 2. Root-Cause Analysis (code-verified)

### 2.1 How blocking is designed today

| Piece | File | What it actually does |
| :--- | :--- | :--- |
| "Grab" | `src/keyboard_input_x11.cpp` `grabInputX11()` | **No X11 grab at all** (deliberate: Wine already holds pointer grabs; GrabModeSync freezes queues). Only hides the cursor (XFixes/invisible cursor) and sets `inputGrabbed`. |
| Real blocking | `src/x11_hook.cpp` | Exported interpositions of `XNextEvent`, `XPeekEvent`, `XQueryKeymap`, `XQueryPointer`, `XGetEventData`, `XGrabPointer/Keyboard` that neutralize/fake game-visible input while overlay is active. |
| State | `src/input_blocker.cpp` | `setInputBlocked()` only records state; comment claims ImGui `WantCapture*` handles blocking, but no code outside the overlay consumes those flags. |

### 2.2 Why it does not work under Steam (primary cause)

The `x11_hook.cpp` interpositions only take effect if the layer library is in the
process' **global symbol scope ahead of libX11** (i.e. `LD_PRELOAD`, like the `vkbasalt`
wrapper does). Under Steam the layer loads as a **Vulkan implicit layer**
(`ENABLE_VKBASALT=1`); Vulkan loaders (`winevulkan` included) `dlopen` layers with
`RTLD_LOCAL`, so the hook symbols never participate in the game's symbol resolution.
`mangohud` in the launch options preloads only `libMangoHud.so`. Result: every blocking
path (`XNextEvent` neutralize, `XQueryKeymap` fake, `XQueryPointer` freeze,
`XGetEventData` raw filter) is **inert** - the game's Xlib calls go straight to libX11.

### 2.3 Why a grab-based approach would not have worked either (secondary finding)

- The overlay itself reads keyboard via **XInput2 raw events** (`XI_RawKeyPress` selected
  on the root window), which the XI2 spec delivers to every selecting client **regardless
  of grabs**.
- Wine feeds its Raw Input API from XI2 events selected on the root window
  (`winex11.drv/mouse.c`: `XISelectEvents(DefaultRootWindow, ...)` feeding
  `NtUserSendHardwareInput(..., SEND_HWMSG_RAWINPUT, ...)`), and key state via server-wide
  key map queries - both grab-independent. The in-process hook design in `x11_hook.cpp`
  (filtering `XQueryKeymap`/`XNextEvent`/`XGetEventData` inside the host) is the only
  mechanism that can reach those paths - but only when actually interposed.

### 2.4 Conclusion

Blocking is sound **as a design** but dead **as loaded**: under Steam nothing interposes
the game's Xlib calls, so overlay keystrokes reach the game through
`XQueryKeymap`/`XNextEvent`/XI2 paths. Candidate fix directions (to be decided after E2E
results): (a) preload the layer for games (wrapper/launch-options), (b) have the layer
itself force the game process to preload it (e.g. from `vkCreateInstance` via
`setenv` + re-exec is not viable; documented as a constraint), or (c) accept and document
that blocking requires preload.

## 3. E2E Harness

`scripts/e2e/e2e_input_blocking.sh` + `scripts/e2e/xlib_probe_shim.c` measure, headlessly
(Xvfb + `vkcube`):

| Metric | How | Meaning |
| :--- | :--- | :--- |
| M1 hook activity | `LD_DEBUG=bindings` -> does any object bind `XNextEvent`/`XQueryKeymap` to `libvkbasalt-overlay.so`? | Proves hooks are (in)active exactly as analyzed. |
| M2 keymap leak | In-process LD_PRELOAD shim logs what the **host's** `XQueryKeymap` returns (game-like `GetAsyncKeyState` path) during overlay-open. | Direct measurement of the leak the game experiences. |
| M3 raw/core leak | Shim also logs the host's `XNextEvent` payloads (core + XI2 generic). | Covers Wine's event-stream paths. |
| M4 overlay state | `VKBASALT_LOG_LEVEL=debug` log lines (`Input blocking active (hook-based...)`). | Confirms overlay toggle/blocking state actually flipped. |

Two load modes per run: `layer-only` (Steam-like, expected: hooks dead, leaks visible) and
`preloaded` (expected: hooks live, keymap neutralized while overlay open). The comparison
between modes is the acceptance data for any future fix.

Requires: `xorg-server-xvfb`, `xdotool`, `xorg-xinput`, `vulkan-tools`, and a software
Vulkan ICD (`vulkan-swrast`) because Xvfb has no GPU.

## 4. Results (measured, Xvfb + vkcube + lavapipe)

Harness v2 (`scripts/e2e/`, `LD_DEBUG=bindings` + server-level `XQueryKeymap` poller +
XI2 raw observer). Note: `vkcube` is an XCB application, so in-process Xlib filtering is
not observable from outside; the server-level view is exactly what the game consumes when
no interposition is active (the Steam case).

| Metric | layer-only (Steam-like) | preloaded (wrapper-like) |
| :--- | :--- | :--- |
| overlay opened (blocking state active) | yes (first run) / flaky across runs | yes |
| layer's own `XNextEvent` binds to | `libX11.so.6` (RTLD_LOCAL scope - **hooks dead**) | (self-binding not visible to LD_DEBUG; inconclusive with xcb host) |
| keymap transitions while overlay open | **8 (leak confirmed)** | 8 (server-level; in-process filtering not observable externally) |
| XI2 raw events while overlay open | 0 (Xvfb XTEST emits no raw events; informational) | 0 |
| keymap transitions after close | 2 (sanity: input returns) | 2 |

Interpretation:

- **Steam-like load confirmed broken**: the layer's Xlib calls resolve to `libX11`
  (no interposition, `RTLD_LOCAL`), and every keystroke pressed while the overlay was
  open is present in the server key map - the data source Wine's `GetAsyncKeyState`
  polling reads. This is the leak the user experiences in Genshin.
- **The leak is not fixable with grabs** (raw XI2 + keymap are grab-independent); the
  in-process hook design remains the only mechanism that covers Wine's paths, but it
  requires the layer to be **preloaded** (`LD_PRELOAD=libvkbasalt-overlay.so`), which
  the `vkbasalt` wrapper does and plain Steam launch options do not.
- Behavioral verification of the preloaded path needs an Xlib host (Wine/Genshin
  itself) - recommended manual test: run the game via the `vkbasalt` wrapper with
  `VKBASALT_LOG_LEVEL=debug` and repeat the overlay/key injection.

## 5. Fix Directions (for the follow-up PR)

1. Document + ship preload: extend the `vkbasalt` wrapper story - Steam launch options
   become `ENABLE_VKBASALT=1 LD_PRELOAD=/usr/lib/libvkbasalt-overlay.so %command%`
   (combined with `mangohud`: chain both in `LD_PRELOAD`).
2. Keep hooks as-is (they are the right mechanism once preloaded); consider logging a
   prominent warning when the layer detects it was loaded as a Vulkan layer only
   (`isOverlayActive` works, hooks cannot) so the user knows blocking is inactive.
3. Optional hardening: also neutralize XI2 `XGetEventData` raw payloads (already hooked)
   and verify key-stuck drain with a Wine host.
