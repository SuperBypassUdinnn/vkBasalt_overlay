# vkBasalt_overlay Architecture & System Design

## 1. Overview

vkBasalt_overlay is a **Vulkan implicit layer** (shared library loaded by the Vulkan loader)
that intercepts Vulkan API calls to apply post-processing effects to game graphics, plus an
in-game ImGui overlay for real-time effect configuration. There is no server, database, or
network surface; the "runtime" is the host application (a game) inside the Vulkan driver stack.

- **Mode**: `standalone`
- **Active Stacks**: `cpp` (C11 / C++20, Meson + Ninja)
- **Upstream chain**: [DadSchoorse/vkBasalt](https://github.com/DadSchoorse/vkBasalt)
  -> [Boux/vkBasalt_overlay](https://github.com/Boux/vkBasalt_overlay) -> this fork

## 2. High-Level Component Topology

```text
[ Game (DXVK / native Vulkan) ]
        |  vkCreateInstance / vkCreateDevice / vkCreateSwapchainKHR / vkQueuePresentKHR
        v
[ Layer entry points (src/basalt.cpp) ]
        |  dispatch tables per instance/device (vkdispatch.hpp)
        v
+--------------------+     +--------------------------+     +----------------------+
| EffectRegistry     | <-- | ImGui Overlay            | --> | Session Detector     |
| (single source of  |     | (src/overlay/, End key)  |     | (src/session_detector|
|  truth for params) |     +--------------------------+     |  + surface intercept)|
+---------+----------+                                      +----------+-----------+
          |                                                            |
          v                                                            v
[ Effect pipeline (src/effects/) ]                          [ Input backends (X11) ]
  CAS/FXAA/SMAA/Deband/LUT/ReShade FX                        keyboard_input_x11, mouse_input, evdev_cursor
          |
          v
[ Fake swapchain images -> presented frame ]
```

## 3. Layer Contract (src/basalt.cpp)

Intercepted Vulkan functions and their responsibilities:

| Function | Responsibility |
| :--- | :--- |
| `vkCreateInstance` / `vkDestroyInstance` | Layer bootstrap, instance dispatch tables |
| `vkCreateDevice` / `vkDestroyDevice` | `LogicalDevice` setup, overlay/input lifecycle |
| `vkCreateSwapchainKHR` / `vkDestroySwapchainKHR` | Create intermediate "fake" images for effect processing |
| `vkGetSwapchainImagesKHR` | Return wrapped image views |
| `vkQueuePresentKHR` | Main entry point: apply effects chain before presentation |
| `vkCreateWaylandSurfaceKHR` / `vkCreateXlibSurfaceKHR` / `vkCreateXcbSurfaceKHR` | Session detection only; call is forwarded untouched |
| `XNextEvent` / `XPeekEvent` / `XIfEvent` / `XCheckIfEvent` / `XWindowEvent` / `XCheckWindowEvent` / `XMaskEvent` / `XCheckMaskEvent` (Xlib interpositions) | Input blocking: neutralize game-visible events while the overlay is active. The event-fetch family (XIfEvent et al.) is required because this wine build reads its queue through `XIfEvent`, not `XNextEvent` (F-005 round 3). |
| `XQueryKeymap` / `XQueryPointer` / `XGetEventData` | Fake key state / freeze pointer / zero XI2 raw details for the game |
| `xcb_wait_for_event` / `xcb_poll_for_event` / `xcb_wait_for_special_event` / `xcb_poll_for_special_event` / `xcb_poll_for_reply` / `xcb_wait_for_reply` (XCB interpositions) | Same blocking semantics applied inside the xcb buffers themselves: wine 11 can read the shared xcb connection directly, bypassing the Xlib family (F-005 round 14). Core presses neutralized, motion frozen, XI2 raw payloads zeroed, QueryPointer replies frozen. |
| `dlsym` (interposition) | Wine resolves the raw-event accessor with a SCOPED lookup (`dlsym(libx11, "XGetEventData")`, x11drv_main.c) that never consults global-scope interposition. This hook returns the layer's `XGetEventData`/`XFreeEventData` for those two names on scoped lookups and passes everything else through untouched (F-005 round 15). |

Surface creation interceptors record **which surface type the game actually created**
(`SurfaceKind`) into `session_detector`. The first call wins; the environment
(`WAYLAND_DISPLAY` / `DISPLAY` / `XDG_SESSION_TYPE`) is only a fallback used before any
surface exists. Rationale: Wine/Proton create X11 surfaces even when `WAYLAND_DISPLAY` is
set (XWayland), so env-only detection misreports the session.

## 3.1 Quality gates

The verification pipeline gates every commit: documentation drift,
backlog parity, and a cppcheck dead-code scan (vendored imgui/reshade/stb
trees and hook-interposed unusedFunction findings are suppressed in
`.cppcheck-suppressions` with rationale; blocking in CI, warning locally).

## 4. EffectRegistry — Single Source of Truth (CRITICAL)

`EffectRegistry` (`src/effects/effect_registry.hpp`) is the **only** authoritative source of
effect parameter values at runtime.

```
Config file --(parsed ONCE at startup)--> EffectRegistry <---> UI (reads/writes in place)
                                               |
                                               v
                                    Effects read from Registry
                                               |
                                               v
                                          Rendering
```

Rules that must never be violated:

1. Config is parsed once at startup; afterwards the config file is NOT the source of truth.
2. The UI reads/writes `EffectRegistry` directly; no intermediate copies.
3. Effects read parameter values from `EffectRegistry->getParameter()`, never from `pConfig`.
4. Never sync Registry -> Config overrides for rendering.
5. Saving serializes values FROM `EffectRegistry` to the config file.

ReShade effects use specialization constants and read spec values from the registry
(`FloatParam`, `FloatVecParam` with `componentCount`, etc. — see `src/effects/params/`).

## 5. Key Structures

| Structure | File | Role |
| :--- | :--- | :--- |
| `LogicalDevice` | `src/logical_device.hpp` | Wraps `VkDevice` with dispatch tables and queue info |
| `LogicalSwapchain` | `src/logical_swapchain.hpp` | Per-swapchain effect state, command buffers, semaphores |
| `EffectRegistry` / `EffectConfig` | `src/effects/` | Authoritative effect + parameter storage |
| `Effect` (base) | `src/effects/effect.hpp` | `applyEffect(imageIndex, commandBuffer)` + `updateEffect()` |
| `SessionType` / `SurfaceKind` | `src/session_detector.hpp` | Authoritative session detection for input backends |

## 6. Input Handling

X11-based keyboard/mouse input (`keyboard_input_x11.cpp`, `mouse_input.cpp`) is compiled as
separate static libraries to avoid symbol conflicts with X11 headers. Input decisions consult
`session_detector` (`isWaylandSession()` / `isXWaylandSession()`) instead of raw environment
variables. Pure Wayland sessions without X11 are unsupported (see README "Wayland
Troubleshooting").

**Self-polling bypass contract**: every overlay-side Xlib call that consumes events
(`XNextEvent` drains, `XQueryKeymap`, `XQueryPointer`, `XGetEventData`) MUST be wrapped in
`beginOverlayPolling()` / `endOverlayPolling()` (thread-local flag in `x11_hook.cpp`).
Without the bypass, an active blocking state neutralizes the overlay's own events
(keycode 0, zeroed raw detail, frozen pointer) — the overlay goes deaf to keyboard and
mouse. Blocking is implemented by these interpositions, which since F-006 live in a
separate preload library, `libvkbasalt-hooks.so` (no Vulkan exports), so they can be
merged into Steam's `LD_PRELOAD` next to `gameoverlayrenderer.so` — Steam only
activates controller feeding for apps carrying its overlay injection (issue #26).
The hooks library is consumed by the layer through the weak C boundary in
`hooks_api.hpp` (`vkbasalt_hooks_*`); without the hooks library preloaded the
shims degrade to no-ops and blocking stays inert (the layer still renders via the
Vulkan loader). The blocking gate is the `input_blocker` state alone (`isInputBlocked()`: overlay visible via
`setInputBlocked` + `overlayBlockInput` config) — NOT ImGui's `WantCapture*` flags
(hover/text-focus only, F-005 defect D3) and NOT a per-call `isOverlayActive()`
iteration, which flickered when called from wine's threads (F-005 round 10). The library is built with
`gnu_symbol_visibility: 'hidden'`, so every interposition hook MUST carry
`XHOOK_EXPORT` (`visibility("default")` in `src/x11_hook.cpp`) — an unexported hook
compiles fine and self-binds for the layer's own calls but is invisible to the game
(F-005 defect D4). Blocking semantics (shared in `postProcessFetchedEvent`, called by
every event hook): key/button PRESSES are neutralized; ALL releases pass through
with their real keycode so the game's key state clears even for keys held at
overlay-open (the racy at-open keymap snapshot was removed - F-005 round 11);
`XI_RawMotion` valuators are zeroed in the `XGetEventData` hook so relative-delta
cameras stop while the overlay is open (XIRawEvent offsets verified against the
system header in F-005 rounds 14-15: detail @56, XIValuatorState @64 with mask
@72 and values @80, raw_values @88 - wine 11's X11DRV_RawMotion reads
`event->valuators.values` (@80), so BOTH value arrays are zeroed; the previous
hand-written structs shifted every field by 8 bytes and were inert). Wine fetches
that cookie data through a scoped `dlsym(libx11, "XGetEventData")` that bypasses
global-scope interposition, so the `dlsym` hook returns the layer's functions for
that name pair (F-005 round 15). The ImGui overlay enables
`NavEnableKeyboard` and captures Up/Down arrows so the GUI is keyboard-navigable.
Neutralized key events remap to keycode 255 (unmapped) — keycode 0 is unsafe because
wine's XkbKeycodeToKeysym(0) reads out of bounds and produced real keysyms (F-005
round 8). XCB-level interposition applies the same semantics inside the xcb buffers:
round-13 proved Xlib-level blocking complete (29/29 motion events frozen) while the
camera still rotated, so deltas can flow through direct xcb reads below the Xlib
family. Core presses are neutralized (keycode 255 / button 0), core motion is frozen
to the overlay-open snapshot, XI2 raw payloads (evtype 13/15/16/17/18) have detail,
flags and valuator values zeroed in the wire buffer (total wire size = 32 + length*4),
and QueryPointer replies (response_type 38) have their pointer position frozen. The
per-hook `HOOK_TRACE` counters prove whether the game actually uses this path. The
blocking state is SHARED across layer instances: wine's desktop thread
(explorer.exe) pumps root-window/raw events in a separate process whose own
overlay state is always false, so the overlay instance publishes the state (plus
the frozen cursor snapshot) to `$XDG_RUNTIME_DIR/vkbasalt-block` from the
XQueryKeymap hook and every instance gates on the local OR shared state
(`inputBlockedNow()`; 50 ms reader TTL, 3 s mtime staleness). While blocking
in gameplay the X server cursor sprite is pinned under the game's relative-mouse
lock, so every X-side position source is static (F-005 round 19g); the overlay
cursor therefore comes from kernel evdev capture (`src/evdev_cursor.cpp`, F-007):
a reader thread (joined at shutdown, atexit backstop) drains `REL_X`/`REL_Y`
deltas from every `EVIOCGBIT(EV_REL)`-capable `/dev/input/event*` (virtual
devices included, deltas summed) on a 4 ms poll budget - decoupled from the
overlay's frame cadence, so no deltas are lost on frame hitches - and
integrates them 1:1 into a window-relative virtual cursor seeded at the last
position observed before blocking, clamped to the focused window, feeding
`REL_WHEEL` into `scrollDelta` while blocking (XI2 raw buttons stay the
unblocked scroll path).
Movement gain is a velocity-based adaptive acceleration (`cursorAccel` in
`vkBasalt.conf`, read at device creation, 0 disables, default 1.0): below
~250 units/s the cursor stays 1:1, ramping linearly to (1 + cursorAccel) at
~1800 units/s, time-normalized so the gain is frame-rate independent.
The capture never calls `EVIOCGRAB`, handles `SYN_DROPPED` by discarding until
the next `SYN_REPORT`, and degrades to the pre-F-007 pinned-cursor behavior with
one warning when no device can be opened (input-group membership required).
The `overlaycursor` trace in `getMouseState` logs the final cursor position per
frame while blocking; the E2E harness asserts virtual-cursor movement through it.
Hook traces carry the pid and the XGetEventData hook
keeps a per-instance GenericEvent evtype census (multiple wine processes
interleave into one log; F-005 round 19e). Type-35
GenericEvents in the Xlib path are neutralized the same way inside the XEvent shell
wire body (this wine reads the raw payload directly from the shell - XGetEventData is
bypassed for raw motion; F-005 round 18). Leak
diagnostics (F-005 round 16): `XGetEventData` logs per-type counters for the payload
fetches (rawmotion/rawkey/other), raw-motion events log EVERY occurrence with pre-
and post-neutralization values, and `XQueryPointer` (single-source gate, like every
other hook) logs its returned coordinates against the frozen snapshot - any mismatch
in the session log pinpoints the still-leaking path. Round 17 added open64/openat64
hooks that log any process open of `/dev/input/*` or `/dev/hidraw*` (glibc asm-renames
open/openat to the 64-bit names, so wine's LFS callers bind to those symbols). The overlay GUI supports keyboard tab switching (F1 Effects, F2 Settings,
F3 Shaders, F4 Diagnostics) and Esc to re-focus the current tab (resets nav and
exits a focused list). The `input_blocker` state (`shouldBlock`) persists across
settings re-initialization — resetting it there silently disengaged blocking while
the overlay stayed open (F-005 round 9).
Pointer behavior while the overlay is open: `XWarpPointer` from the game is a no-op
(the game re-centers the cursor every frame), `XQueryPointer` and core `MotionNotify`
report the frozen overlay-open snapshot (relative-delta cameras stop), and raw
key/button PRESSES are zeroed while their RELEASES pass through so the game's
raw-input key state clears (key-stuck prevention). Core `MotionNotify` events are
neutralized (coordinates frozen to the overlay-open snapshot) and their post-filter
coordinates are traced for the camera-leak diagnosis (F-005 rounds 11-13). While blocking is active every
fetched key event is traced to the log (type, keycode, fetching hook, pass-through vs
neutralized), including XI2 GenericEvents with their post-filter raw detail; the
overlay's one-shot key flags (including Up/Down) are reset every frame after being fed
to ImGui. Throttled per-hook call counters
(`HOOK_TRACE` in `src/x11_hook.cpp`) log invocation counts + blocking state for
diagnosing whether the game's Xlib calls actually flow through the interpositions,
together with the overlay-visible (`vis`) and blocking (`blk`) states at fetch time.
The XWayland E2E harness (`scripts/e2e/e2e_xwayland_blocking.sh`) runs `vkcube --use_xlib`
as the host with a key-event logger on the real display, measuring the post-blocking
stream the way the game would receive it. KWin focus stealing prevention can block
programmatic activation, so the harness verifies focus and pauses for a manual click.
F-007 adds a virtual-cursor phase: while the overlay is open the harness injects
relative pointer deltas through `ydotool` (routed by `ydotoold` into a uinput device,
which the evdev capture sees like any other `EV_REL` device) and asserts that the
`overlaycursor` `win=` coordinates move while blocking.

## 7. Build & Packaging

- Meson + Ninja; shaders compiled to SPIR-V by `glslangValidator` at build time
  (`src/shader/meson.build`) and embedded as C headers.
- Dependencies: `glslang`, Vulkan headers, SPIR-V headers, `libx11`, `libxi`, `libxfixes`.
- Outputs: `libvkbasalt-overlay.so` (library) and `vkBasalt-overlay.json` (implicit layer
  manifest, generated by `config/`). Names deliberately differ from upstream vkBasalt
  (`libvkbasalt.so` / `vkBasalt.json`) to avoid file conflicts while sharing the
  `ENABLE_VKBASALT` enable variable (gamescope filters known layer env vars).

## 8. Cross-Cutting Invariants

1. **Thread safety**: the global mutex `globalLock` protects all handle maps
   (`instanceDispatchMap`, `deviceMap`, `swapchainMap`).
2. **Memory management**: `std::shared_ptr` for `LogicalDevice` / `LogicalSwapchain`.
3. **Format handling**: always consider SRGB vs UNORM variants (`src/format.cpp`).
4. **Logging**: use `Logger::debug/info/warn/err`; never `std::cerr` directly.
5. **Error containment**: a failed effect must degrade to an error entry in the overlay
   debug window, never terminate the host game.
