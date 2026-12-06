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

## 5. Manual Verification Results (Genshin via Steam, preloaded)

Manual session with `LD_PRELOAD=libvkbasalt-overlay.so` + `VKBASALT_LOG_LEVEL=debug`
(log snapshot: `~/.local/state/opencode-snapshot/vkbasalt-input-e2e/`):

- **Hooks DO interpose when preloaded** - log shows the full engage sequence:
  `Input blocking requested` -> `Game cursor hidden` -> `Input blocking active
  (hook-based; cursor hidden)`. Session detection also fired:
  `X11/XCB Vulkan surface detected with WAYLAND_DISPLAY set - session: XWayland`
  (corrects the Win32 assumption in section 3: winevulkan surfaces reach the
  `vkCreateXcbSurfaceKHR` intercept).
- **But blocking self-releases instantly**: each single `End` press produces
  `requested -> active -> released -> Cursor restored -> released (cursor shown)`
  in immediate succession (3 cycles for 3 presses in the log). The overlay input
  therefore reaches the game - user confirmed all input leaks while the overlay is
  open (D1).
- **Overlay keyboard navigation is dead** (D2): arrow/enter do not drive ImGui; they
  reach the game. Code-verified cause: the overlay's own event drain
  (`keyboard_input_x11.cpp:212` `XNextEvent(kbDisplay, &ev)` inside
  `getKeyboardStateX11()`) is **not wrapped** in `beginOverlayPolling()/endOverlayPolling()`
  (unlike `isKeyPressedX11`'s `XQueryKeymap` at lines 185-187), so when blocking is
  active the layer neutralizes its own events (`neutralizeEvent` zeroes keycodes;
  `XGetEventData` hook filters raw data).
- Mouse: camera rotates while the visible cursor stays at screen center - consistent
  with Wine's pointer warp plus the (released) freeze state; mouse leak follows from D1.

## 6. Defects and Fix Plan (follow-up PR)

- **D1 - blocking self-release**: one key press yields two toggle transitions. Pin down
  with a counter/origin log inside `ImGuiOverlay::toggle()` and the `End` edge detector
  (`basalt.cpp` `handleKeyPress` reads key state polled from the raw stream, whose flags
  can be corrupted by the self-neutralized events - see D2).
- **D2 - self-neutralization**: wrap every overlay-side Xlib call that consumes events
  (`XNextEvent` drain at `keyboard_input_x11.cpp:212`, plus audit `XGetEventData`,
  `XQueryPointer` call sites) in `beginOverlayPolling()/endOverlayPolling()`.
- After both fixes: re-run the manual protocol (A-E) and the headless harness; then
  decide whether Steam launch options need `LD_PRELOAD` documentation or a wrapper.

### Fix status (this commit)

- D2 fixed: the keyboard event drain (`keyboard_input_x11.cpp`) and the mouse event drain
  (`mouse_input.cpp`) are now wrapped in `begin/endOverlayPolling` (the `XGetEventData`
  call inside both drains is covered by the wrap; `XQueryPointer`/`XQueryKeymap` were
  already wrapped).
- D1 root cause = D2: with the drain bypassed, the instrumented headless run shows
  exactly ONE edge and ONE toggle per `End` press, and blocking **stays active** (no
  instant release):

  ```
  overlay key edge detected (F-005 D1 instrumentation)
  toggle #1 -> visible=true (F-005 D1 instrumentation)
  Input blocking requested
  Input blocking active (hook-based; cursor hidden)
  ```

### Re-verification round 2 (Genshin, preloaded, fixed D2 build)

User report: **no change** - input still leaks while the overlay is open. New snapshot
(`genshin-181359.log`) shows toggles are now clean (one edge per press, blocking engaged
and persisted across 100+ log lines), so D1/D2 were real but NOT the whole story.

- **D3 (found this round)**: the hooks' gate `shouldBlockInput()`
  (`basalt.cpp`) returned `imguiOverlay->shouldBlockInput()` = ImGui's
  `WantCaptureMouse || WantCaptureKeyboard` - hover/text-focus flags, NOT the blocking
  state. With the overlay open but no ImGui hover and no focused text field, the gate is
  false and every hook passes input through (keyboard always leaks; mouse leaks whenever
  the cursor is not over an ImGui window - matches "camera rotates, cursor warps to
  center").
- **D3 fixed**: `shouldBlockInput()` now returns `isInputBlocked()` (the
  `input_blocker` state set by `toggle(visible)` + `overlayBlockInput` config) - the
  documented behavior "grabs all input when overlay is visible".
- Journal evidence also confirmed the preload reaches the game: the only LD_PRELOAD
  error is the 32-bit loader's `wrong ELF class` (expected); the 64-bit wine process
  loaded the layer.

### Round 4 - D4 (final root cause): hooks were never exported

Definitive proof chain from LD_DEBUG inside the real Genshin process
(`/tmp/gameldbg.1271667`):

- The layer IS preloaded into the 64-bit wine process (702 `libvkbasalt` bindings).
- wine's `winex11.so` binds `XWindowEvent`/`XQueryPointer` to
  `/usr/lib/pressure-vessel/overrides/lib/x86_64-linux-gnu/libX11.so.6` — NOT to our
  layer, even though the layer was first in `LD_PRELOAD`.
- Reason: `src/meson.build` sets `gnu_symbol_visibility: 'hidden'`, and none of the Xlib
  hooks carried a visibility attribute — `nm -D` showed zero exported `X*` symbols. The
  hooks only ever ran for the layer's own calls (same-DSO binding), which is why the
  state machine worked in logs while the game's input was never blocked.

**Fix**: `XHOOK_EXPORT` (`visibility("default")`) added to all 14 Xlib hooks;
`nm -D` now exports `XNextEvent`, `XIfEvent`, `XWindowEvent`, `XCheckIfEvent`,
`XCheckWindowEvent`, `XMaskEvent`, `XCheckMaskEvent`, `XQueryKeymap`, `XQueryPointer`,
`XGetEventData`, `XPeekEvent`, `XGrabPointer`, `XGrabKeyboard`, `XFreeEventData`.

Lesson: interposition hooks are ABI surface — any library built with hidden visibility
must explicitly export every interposing symbol.

### Round 5 - post-export fixes (manual re-verification feedback)

With hooks exported, blocking partially worked (cursor + arrows/enter blocked from the
game). Remaining defects and fixes (this commit):

- **Key-stuck (W)**: the key-stuck snapshot/drain logic only existed in the `XNextEvent`
  hook, but this wine reads via `XWindowEvent`/`XIfEvent` — releases of keys held at
  overlay-open were swallowed and wine kept "W down" after close. Fix: the blocking
  semantics moved into a shared `postProcessFetchedEvent()` used by every event hook;
  releases of pre-open-held keys now pass through ONCE while the overlay is open (the
  fragile frame-count drain is gone).
- **Camera still leaking**: the `XGetEventData` hook zeroed raw key/button details but
  not `XI_RawMotion` — Wine Raw Input reads camera deltas from raw motion valuators.
  Fix: valuators zeroed while blocking (ABI-stable offset struct, values array length
  = mask_len*8).
- **Overlay keyboard nav dead**: ImGui had no `NavEnableKeyboard` and `KeyboardState`
  never captured Up/Down. Fix: nav enabled, Up/Down captured and fed as
  `ImGuiKey_UpArrow/DownArrow` (Enter was already fed).

### Round 7 - camera path and cursor re-centering (manual re-verification feedback)

Round-6 feedback: camera still leaks (cursor held at center), and held keys only
cleared after re-pressing them. Root causes + fixes:

- **Cursor held at center**: the game calls `XWarpPointer` every frame to re-center
  the cursor. `XWarpPointer` is now hooked - a no-op while the overlay is open (also
  makes the overlay's own mouse usable).
- **Camera deltas via core `MotionNotify`**: `neutralizeEvent` kept positions (warp-loop
  workaround), so consecutive motion events still produced deltas. Motion events are now
  rewritten to the frozen overlay-open snapshot, and the snapshot is captured ONCE at
  overlay-open (the `XQueryPointer` bypass no longer refreshes it).
- **Raw-input key state (W stuck)**: zeroing ALL raw key events meant wine's raw-input
  state never saw the release of a key held at overlay-open. Raw PRESSES are zeroed;
  raw RELEASES pass through, matching the core-event pass-through semantics.

### Round 11-13 (state-fix build, keycode 255, motion discard)

- State fix verified: `vis=1 blk=1` stable across all fetched events (no flapping).
- Event trace (pre-filter) shows real keycodes arriving (kc=39/115/25) and being
  neutralized post-switch (kc=255 delivered to wine). Interposition confirmed live.
- Yet the game STILL reacts (camera + movement). Wine never calls `XIfEvent`/
  `XWindowEvent` (counters 0) and reads XI2 payloads only once (`XGetEventData`=1).
- Remaining suspect: an input delivery path below the Xlib event stream we instrument
  (wine 11 internals - possibly XKB state sync or a second event consumer). Requires
  WINEDEBUG=+event,+keyboard correlation against our hooks, or an architectural pivot.

## 7. Fix Directions (for the follow-up PR)

### Round 19h: cppcheck gate baseline - our-code findings fixed

The first CI run of the blocking dead-code job surfaced ~1,700 findings:
almost entirely vendored trees (imgui ~1,400, reshade parser, stb) plus a
style-class backlog in our own code. Dispositions:

- Vendored trees (src/imgui, src/reshade, src/stb_image.h,
  src/stb_image_dds.h) excluded via `.cppcheck-suppressions` with rationale
  (upstream code, updated only through upstream releases; the ReShade parser
  was vendored in 2020 and upstream has since rewritten the pipeline, so an
  "update" is a port, not a bump).
- unusedFunction suppressed project-wide with rationale: the layer is a
  hook-interposed library - wine and the Vulkan loader call the exports
  through symbol interposition, invisible to whole-program analysis.
- Our-code fixes: uninitialized members (logger, logical_device,
  logical_swapchain, builtin_effects), dangling specialization data in the
  built-in effects (cas/deband/dls/fxaa/lut now hold the data as members),
  a dangling pClearValues in effect_reshade's render-pass infos, C-casts in
  shader.cpp/x11_hook.cpp, a missing null guard in view_main, and the
  preprocessorErrorDirective/objectIndex FPs documented in the suppression
  file. The build-verify/build-xwayland compile databases were regenerated
  for the post-move source tree.

### Round 19g: virtual-cursor source reverted; lock-semantics instrument added

Round-19f verification: in-game cursor still pinned at center (the captured
pre-freeze coordinates ARE static - the synthetic events under the lock carry
the locked position), and the override regressed menus (the cursor moved a
little, stuck, jumped on click, returned on move - two position sources
fighting). The virtual-cursor override is REVERTED (menus fully restored;
XQueryPointer only) and a sampled `overlaycursor` trace was added to
getMouseState: it logs the real rootX/rootY and the returned state.x/y per
frame while blocking, which will show whether XQueryPointer moves under the
lock at all and where the pinned position sits. In-game overlay cursor
movement while blocking remains a known limitation pending that data; the
overlay stays fully keyboard-navigable (arrows/Enter/F1-F4/Esc).

### Round 19f: the cursor source is the SYNTHETIC core motion (the census settled it)

Round-19e census (definitive, per-pid): game pid ev13=0/ev17=1352, explorer pid
ev13=0/ev17=500 - **XI_RawMotion does not exist on ANY X connection in this
setup**. Every camera delta ever observed came from SYNTHETIC core MotionNotify
events: under XWayland pointer-lock (relative-mouse mode) the server cursor
sprite is pinned (XQueryPointer static - the stuck-at-center cursor) while
XWayland synthesizes core motion events whose coordinates MOVE. Those events
flow to the game's window (discarded by the game's hooks while blocking) and to
explorer's root-window selection (discarded since round 19) - and their
pre-freeze coordinates are the only live position source.

Fix: postProcessFetchedEvent's MotionNotify case captures the PRE-freeze
x_root/y_root into g_overlayCursorX/Y atomics before neutralizing; the overlay
(vkBasalt::overlayVirtualCursor) uses that position (clamped to the focused
window) while blocking and resyncs to XQueryPointer while unblocked. The dead
round-19c/d sources (postProcess cookie fetch, explorer cursor file) were
removed; the round-19e hex dump was dropped (logger truncation) and the census
kept.

### Round 20: cross-game/cross-runner verification (Reanimal)

The Genshin fix verified, the blocking was smoke-tested on Reanimal (main menu
only, identical environment except the log name):

- **Steam launch** (`/tmp/vkbasalt-reanimal-steam.log`): PARTIAL blocking.
  Pressing a menu key with the overlay open moves the menu highlight to that
  entry but never enters it (repeats blocked); hover does not move the
  highlight (mouse motion blocked). The first-input-leak pattern matches the
  shared-state propagation latency: explorer's 50 ms reader TTL plus already
  queued events let the first input through right after the toggle.
- **Bottles + Proton-Cachyos-latest (Proton Plus)**
  (`/tmp/vkbasalt-reanimal-bottles-proton.log`): blocking does not work at
  all. The log shows the layer loaded as a Vulkan layer (overlay renders,
  toggle works) but ZERO x11_hook activity - LD_PRELOAD never reaches the
  wine processes on this launcher, so the interposition never engages.

Follow-up tracked in the issue tracker (cross-game/cross-runner sub-issue of
#6): LD_PRELOAD propagation per launcher and the first-input propagation
latency.

### Round 19e: per-process GE census and shell dumps

Round-19d session: `evt rawmotion cursor=` = 0 lines - the XGetEventData hook
never processed a raw motion event in ANY instance, yet round-18 proved the
deltas flow at 200/s. The mixed layer log (game + explorer instances
interleaving into one file, with per-instance counters that looked impossible:
calls=3500 followed by calls=500) has been corrupting the analysis for
sessions.

Instruments: every hook trace now carries the pid; the XGetEventData hook keeps
an evtype census (13/17/other) per instance; postProcessFetchedEvent dumps a
sampled 40-byte hex view of each GenericEvent shell (cookie view vs wire body
ground truth). One session with these will attribute the raw motion stream to
a process and reveal the actual shell layout.

### Round 19d: the cursor source is the desktop-thread instance itself

Round-19c session: the overlay cursor DISAPPEARED and `evt rawmotion-ge` = 0 -
raw motion GEs never reach postProcessFetchedEvent in the game process (the
round-19c source assumption was wrong again). Combined with filter_event
accepting every xinput2 GE, the conclusion: the game's connection does not
receive XI_RawMotion at all - the desktop-thread instance (explorer.exe) is
the one that receives (and forwards) them.

Fix: the XGetEventData hook now captures the real pointer position BEFORE
zeroing the payload (the camera fix stays intact) and publishes it to
`$XDG_RUNTIME_DIR/vkbasalt-block.cursor` ([magic, x, y], tmp+rename, throttled
to every 8th event). mouse_input.cpp reads that file while blocking, clamps to
the focused window, and uses it as the overlay cursor. The last position
staying valid when the mouse stops is correct behavior. The dead round-19c
postProcess fetch block was removed.

### Round 19c: overlay cursor from the game-connection raw motion (round 19b reverted)

Round-19b verification: the camera stays blocked, but the overlay cursor is
STILL pinned at center - AND the change regressed menus (no camera input): the
overlay cursor stuck there too. The regression proved the round-19b source
wrong: raw motion events do NOT reach the OVERLAY's own connection (its virtual
cursor never updated), while the game's connection demonstrably receives XI2
raw events (the ev=17 raw-key samples in the ev traces come from the same
selection mask that carries XI_RawMotion).

Fix: revert the overlay-connection selection (menus work again) and feed the
virtual cursor from the GAME's connection instead: postProcessFetchedEvent's
case 35 now materializes the cookie payload for evtype XI_RawMotion itself
(XGetEventData is idempotent; our fetch is balanced with XFreeEventData so
wine's later fetch re-materializes), reads the ABSOLUTE raw valuators with
mask-safe iteration, and stores them as the overlay's virtual cursor
(g_overlayCursorX/Y atomics, read via vkBasalt::overlayVirtualCursor by
mouse_input.cpp, clamped to the focused window while blocking). Absolute
positions need no delta bookkeeping, and a double fetch by wine is harmless.

An always-on `evt rawmotion-ge` trace counts the raw-motion GEs reaching the
hook - the next session shows whether they arrive at all (if the count stays
0, wine's filter_event rejects them before dispatch and the cursor needs yet
another source).

### Round 19b: overlay cursor under pointer lock (follow-up to the round-19 fix)

Round-19 verification: the CAMERA IS BLOCKED (the root-cause fix works). One
follow-up: the overlay cursor stays pinned at the window center while blocking.

Cause: Genshin runs in XWayland pointer-lock (relative-mouse) mode - that is
why the camera rode the raw events at all. Under the lock the X server cursor
sprite is pinned at the lock point (window center), so XQueryPointer returns a
static position - and the overlay's cursor source IS XQueryPointer (on its own
connection, bypassed). Before round 19 the cursor appeared to move only
because explorer's unblocked instance was forwarding the deltas into the
session.

Fix: the overlay's own connection now also selects XI_RawMotion; getMouseState
drains the raw motion events (mask-safe valuator iteration), accumulates their
deltas into a virtual cursor, seeds it at the pinned position when blocking
starts, clamps it to the focused window geometry, and returns it as the
overlay cursor while blocking. While unblocked the virtual cursor resyncs to
the real position every frame. Harness regression: pass.

### Round 19: ROOT CAUSE - the desktop thread (explorer.exe) has its own layer instance

Round-18b (shell wire-body neutralization) did NOT stop the leak, and the
shell-GE gate never matched (0 hits) - the shell really is the cookie view.

The decisive re-read of our OWN layer log exposed what every session had been
hiding: the XCheckIfEvent counters were NON-MONOTONIC across the file
(calls=3500 followed by calls=500) - TWO layer instances were writing the same
log. wine's desktop thread lives in **explorer.exe** (confirmed in the loaddll
trace, separate wine process): it pumps the root window and the XI2 raw events
with its OWN layer instance, whose `isInputBlocked()` is ALWAYS false - the
overlay sets the state only in the game process. So while the game-side hooks
blocked perfectly (core motion discarded, XGetEventData zeroed, XQueryPointer
frozen - all the round-16 counters), explorer's unblocked instance read the raw
mouse deltas and forwarded them into the wine session (SendInput-class), which
the game received as WM_INPUT - exactly the observed 150-244/s WM_INPUT with
zero MotionNotify dispatched in the game during the overlay-open window.

This also explains the per-process counters seen all along: the game's
XGetEventData saw zero raw-motion fetches because EXPLORER's connection is the
one receiving and fetching them.

Fix (round 19): cross-process blocking state. The overlay instance publishes
[magic, blocked, frozenRootX, frozenRootY] to `$XDG_RUNTIME_DIR/vkbasalt-block`
(16 bytes, tmp file + rename) from the XQueryKeymap hook (every frame = the
reader liveness heartbeat; gated on isOverlayActive() so other processes never
clobber it). Every layer instance's gate is now `inputBlockedNow()` =
local `isInputBlocked()` OR `sharedBlockingState()` (50 ms TTL, mtime-staleness
3 s so a crashed writer reverts to unblocked). Shared instances adopt the
publisher's frozen snapshot. Snapshot capture stays local to the overlay
instance. Harness regression: pass; the shared file is written on toggle.

### Round 18: the shell wire body - wine reads the raw payload WITHOUT XGetEventData

Round-18 session (xalia disabled and VERIFIED absent, GameOverlayRenderer not
loaded): the camera STILL leaked. `+event` (added after the earlier capture
used only +mouse) proved the previous "X11 side is silent" conclusion WRONG:

- 2254 GenericEvents and 214 MotionNotify events WERE dispatched by wine's
  event.c (`call_event_handler` - the "205" numbers are serials, not line
  numbers).
- Per-second correlation found the smoking pattern: seconds with
  `WM_INPUT=150-244/s, WM_MOUSEMOVE=0, MotionNotify=0` - pure RELATIVE input
  (the X11DRV_RawMotion signature), i.e. XI2 raw motion events flowing into
  wine's raw-input path.
- The layer counters for the same window: XGetEventData raw-motion fetches = 0.

Conclusion: this wine reads the XI2 raw payload DIRECTLY FROM THE XEVENT SHELL
wire body - the round-14 analysis ("the shell does not preserve the wire") was
memory-based and wrong; the +mouse-only capture hid the X11 dispatch entirely.

Fix (round 18b): postProcessFetchedEvent now neutralizes the wire body of
type-35 events (detail @16, flags @24, valuator values region) via the same
neutralizeXcbRawBody helper the xcb hooks use, gated on strong wire evidence
(extension opcode byte 1 nonzero - 0 in the xcookie view - plus evtype/deviceid/
length sanity) so the mangled cookie shell can never match. An always-on trace
logs every raw-motion shell event with its pre-neutralization value at @40.

### Round 17b: xalia (proton-cachyos) suspected and RULED OUT as the sole cause

Round-17 session: zero /dev/input or /dev/hidraw opens in the game process (no
direct evdev reader), but +loaddll exposed **xalia.exe** - a .NET app bundled
with proton-cachyos-slr (files/share/xalia/) running as a separate wine process
with **SDL3.dll** (input capture) and **X11/Xtst + DBus** (injection), plus a
gudl script with send_key/send-mouse actions. A gamepad is connected
(/dev/input/js0), so its SDL stack is active.

proton (line ~2270): xalia is ENABLED BY DEFAULT (`PROTON_USE_XALIA=1` unless
`noxalia` is in compat_config or `PROTON_USE_XALIA=0` in the environment).

Disabling it (`PROTON_USE_XALIA=0`, verified: the process never ran) did NOT
stop the camera leak - so xalia is at most a secondary contributor, not the
root cause. Round 18 found the actual path (see below): wine reads the XI2 raw
payload from the XEvent shell wire body, bypassing XGetEventData.

### Round 17: file-captured wine trace - the X11 side is FULLY silent (branch diag/F-005-state-trace)

Round-16b session with `WINEDEBUG=+timestamp,+msg,+mouse` captured to a file:

- The wine trace holds 1067 WM_MOUSEMOVE and 4502 WM_INPUT messages with REAL,
  CONTINUOUSLY MOVING coordinates (lp 907,518 -> 902,511 -> 894,509 -> ...).
- `trace:mouse` count in the whole file: ZERO. wine's winex11 side (X11DRV_Motion,
  X11DRV_RawMotion, map_event_coords, GetCursorPos) generated NO mouse input
  during the entire traced session - not even with the overlay closed.
- Layer instruments confirm: 500 payload fetches while blocking were ALL raw
  keys (evtype 17, W auto-repeat); raw motion count = 0; XQueryPointer
  non-bypass calls = 0; core motion discarded.

Conclusion: the camera deltas NEVER pass through wine's X11 input path. The
WM_MOUSEMOVE/WM_INPUT stream is produced from the Windows side of the game
process - a module calling SendInput-class APIs (candidate: an injected DLL such
as Steam's GameOverlayRenderer, or the game's own input middleware), or a
direct evdev reader. Round 17 adds open64/openat64 hooks (glibc asm-renames
open/openat to the 64-bit names, so wine's LFS callers bind to those) that log
any open of /dev/input/* or /dev/hidraw*, and the next session runs with
+loaddll to reveal injected DLLs. Harness regression: pass.

### Round 16: instrumentation round (branch diag/F-005-state-trace)

Round-15 test: camera STILL leaked, keyboard blocked. Session ground truth with
the round-16 instruments:

- `dlsym interposed: XGetEventData (lookups=1)` - the scoped-lookup interception
  ENGAGED; wine fetched 500+ payloads through our XGetEventData hook while
  blocking.
- BUT: every sampled payload was evtype 17 (raw KEY, W auto-repeat). NO
  evtype 13 (raw motion) samples at all.
- XQueryPointer: ZERO non-bypass calls while blocking (the 500-counter was the
  overlay's own polling) - wine's GetCursorPos never runs during blocking.
- Core motion events arrive and are discarded (vis=1 blk=1 on every sample).
- WINEDEBUG=+mouse produced ZERO journal lines all day despite mouse.c having
  hot-path TRACEs (pos/pointer-at/warped) - journald capture is unreliable for
  this volume; the next session captures wine stderr to a FILE via a
  `sh -c 'exec "$@" 2>/tmp/wine-trace.log' sh %command%` launch wrapper.

Conclusion so far: no pointer data reaches wine through ANY monitored X11 path
while blocking, yet the camera rotates. Remaining hypothesis: the input enters
from the Windows side (a module inside the game process calling SendInput-class
APIs, invisible to X11 hooks). Instruments added for the decisive session:
XGetEventData per-type counters (rawmotion/rawkey/other, every 500 calls) and
ALWAYS-on raw-motion logging with pre/post values; wine side captured with
`WINEDEBUG=+timestamp,+msg,+mouse` (+msg shows WM_MOUSEMOVE/WM_INPUT delivered
to the game with values).

### Round 15: dlsym-scoped-lookup bypass closed (IMPLEMENTED, branch diag/F-005-state-trace)

Round-14 test result: camera STILL leaked, keyboard still blocked. The session
log showed: no XI_RawMotion (evtype 13) anywhere (Xlib stream, xcb stream),
XGetEventData called rarely, core motion frozen, XQueryPointer frozen.

Root cause found in wine 11 source (dlls/winex11.drv):
- x11drv_main.c:635: `pXGetEventData = dlsym( libx11, "XGetEventData" );` - a
  SCOPED lookup that never consults global-scope interposition, so the exported
  XGetEventData hook never saw the raw-event data fetch. Every event-level
  neutralization was bypassed for the payload.
- event.c:163: raw events are materialized ONLY via pXGetEventData
  (`X11DRV_RawMotion` reads `XIRawEvent *event = xev->data`).
- mouse.c map_raw_event_coords: wine reads `event->valuators.values` (@80) -
  round 14 zeroed `raw_values` (@88) instead, so even a non-bypassed hook would
  have missed the camera path.

Fix (both verified):
1. dlsym hook (XHOOK_EXPORT): scoped lookups of "XGetEventData"/"XFreeEventData"
   return the layer's hooks; everything else passes through; RTLD_NEXT (our own
   initialization) resolves the real functions. real_dlsym resolved via
   dlvsym (compat GLIBC_2.2.5, fallback GLIBC_2.34) - no recursion. Probe
   verified: with the layer preloaded, dlsym(libX11_handle, "XGetEventData")
   returns the layer's function address.
2. XGetEventData hook now zeroes BOTH XIValuatorState.values (@80) AND
   raw_values (@88) for XI_RawMotion, counted from the mask bits.

Harness regression: layer init, toggle, blocking flips pass; no crash. The
"dlsym interposed" counter will prove the interception in the Genshin session
log (vkcube never looks those symbols up, so the harness shows no line).

### Round 14: XCB-level event interposition (IMPLEMENTED, branch diag/F-005-state-trace)

Verified ground truth: Xlib-level blocking is COMPLETE (motion freeze verified:
29/29 events at frozen coords 960,540; presses kc=255; releases pass). Camera
still rotates -> deltas flow BELOW Xlib: wine 11 winex11 reads events via XCB
directly (xcb_wait_for_event/xcb_poll_for_event), bypassing XNextEvent-family
hooks.

Implementation (x11_hook.cpp, same LD_PRELOAD interposition), built and verified
in the harness before the Genshin A-E run:

1. Six XCB hooks exported (XHOOK_EXPORT, RTLD_NEXT, gate
   `isInputBlocked() && !g_isOverlayPolling`): `xcb_wait_for_event`,
   `xcb_poll_for_event`, `xcb_wait_for_special_event`,
   `xcb_poll_for_special_event`, `xcb_poll_for_reply`, `xcb_wait_for_reply`
   (the reply pair also freezes `xcb_query_pointer` replies - response_type 38,
   root_x/y @16/18, win_x/y @20/22, mask @24 - closing the "XQueryPointer via
   xcb" hole).
2. Core events in the xcb buffer: KeyPress -> keycode 255 (0 unsafe, round 8),
   ButtonPress -> button 0, state zeroed; MotionNotify frozen to the
   overlay-open snapshot (root_x/y @20/22, event_x/y @24/26); releases pass
   (key-stuck fix, round 11).
3. XI2 GenericEvents (response_type 35, evtype @8 in {13,15,16,17,18}): detail
   (@16), flags (@24) and the raw valuator values region ([36 + valuators_len*4,
   32 + length*4)) zeroed in the wire buffer. Mask bits kept: "axis moved by 0"
   is exactly the no-delta payload.
4. Wire offsets verified against the system headers with compile-time probes
   (NOT the plan's assumed XEvent offsets - the XEvent shell does NOT preserve
   the wire body for GenericEvents, xcookie fields overlay it): 
   `sizeof(xcb_generic_event_t)=36` (full_sequence @32); core detail @1;
   xcb_query_pointer_reply root_x @16.
5. XGetEventData hook FIXED (round 14): the previous hand-written XIRawEvent
   structs shifted every field by 8 bytes (omitted `time`, shrank `serial`),
   so "zero detail" actually wrote into `time` and the raw-motion loop treated
   the mask POINTER as the values array (heap-corruption risk). Offsets now
   verified against XInput2.h: detail @56, XIValuatorState @64 (mask_len @64,
   mask ptr @72), raw_values @88; the values count comes from the mask bits.
   Gate simplified to the single-source `isInputBlocked()` (it had been missed
   by the round-10 gate fix).
6. Diagnostic: per-hook HOOK_TRACE counters + sampled GE trace (evtype/detail)
   - if wine does not use xcb at all, the counters prove it and the pivot
   (gamescope / wine-internals forensics) is data-driven.

Harness regression check (vkcube --wsi xlib + key logger): layer init, overlay
toggle, blocking flips all pass; no crash; zero host-visible keys while
blocking. `xcb_poll_for_event` counters show 2500+ calls in the harness - that
is the NVIDIA Vulkan WSI polling present events (GE evtypes outside the raw set
are untouched), which also proves the interposition chain works process-wide.

1. Document + ship preload: extend the `vkbasalt` wrapper story - Steam launch options
   become `ENABLE_VKBASALT=1 LD_PRELOAD=/usr/lib/libvkbasalt-overlay.so %command%`
   (combined with `mangohud`: chain both in `LD_PRELOAD`).
2. Keep hooks as-is (they are the right mechanism once preloaded); consider logging a
   prominent warning when the layer detects it was loaded as a Vulkan layer only
   (`isOverlayActive` works, hooks cannot) so the user knows blocking is inactive.
3. Optional hardening: also neutralize XI2 `XGetEventData` raw payloads (already hooked)
   and verify key-stuck drain with a Wine host.
