# Feature Log: F-007 Overlay Cursor Capture (XWayland pointer lock)

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Issue**: #28
- **Status**: Design approved (grill-me interview, 2026-12-09); implementation in progress
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

With the overlay open and input blocking active, the ImGui cursor stays pinned
at the window center in pointer-lock games (Genshin Impact on XWayland). The
overlay remains keyboard-navigable only. The goal: while blocking, the overlay
cursor follows the physical mouse (absolute position or integrated deltas) and
clicks land on the overlay UI, while the game receives nothing. Blocking
behavior itself must not regress.

Out of scope: the F-006 section 3.1 gamepad-mode keyboard note (separate
optional follow-up).

## 2. Evidence Base (F-005 rounds 19b-19g)

| Attempt | Result | Verdict |
| :--- | :--- | :--- |
| `XQueryPointer` (current overlay cursor source) | Static under pointer lock: the X server cursor sprite is pinned at the lock point | Dead as a position source while blocking |
| Overlay-connection `XI_RawMotion` selection (19b) | Regressed menus; reverted | Dead |
| Game-connection raw motion (19c/d) | Census proved `XI_RawMotion` reaches no X connection in this setup (19e) | Dead |
| Pre-freeze synthetic core-motion coordinates (19f) | Coordinates static in practice; the override fought the real source and regressed menus (19g revert) | Dead |
| Sampled `overlaycursor` trace in `getMouseState()` | Merged, not yet collected in-game | Discriminating instrument |
| Button/scroll state | Live via the overlay-polling bypass (`XQueryPointer` mask, XI2 raw buttons) | Not affected; position is the only gap |

Conclusion: no in-process X-side position source is live under pointer lock.
The capture must happen below or beside the X server (kernel evdev or the
Wayland compositor).

## 3. Local Feasibility Probe (2026-12-09)

- The user is in the `input` group; `/dev/input/event*` are `root:input 0660`.
  The game process (running as the user) can open evdev devices directly.
- Pointer-capable devices present: `event10` (external mouse), `event11`
  (touchpad), `event18` (`mouce-library-fake-mouse`), `event19` (`ydotoold`
  virtual device). The overlay must enumerate devices by `EVIOCGBIT(EV_REL)`
  capability at blocking-start instead of hard-coding paths.
- Physical motion appears exactly once, on its source device node, so summing
  deltas across all enumerated devices is the correct merge semantics (the
  libinput model). Known edge: an injector that forwards hardware deltas into
  a virtual device would double-count; detected and revisited only if observed.

## 4. Approved Design (grill-me interview, 2026-12-09)

| Decision | Choice |
| :--- | :--- |
| Capture mechanism | Kernel evdev (candidate A); libei/EIS stays a documented fallback, wire analysis ruled out by the 19g data |
| Reader location | The layer: new `src/evdev_cursor.cpp` + `src/evdev_cursor.hpp`, wired from `mouse_input.cpp`; the hooks library keeps no cursor state |
| Dead-code cleanup | The 19f remnants in the hooks library are removed (`g_overlayCursorX/Y` atomics, the `postProcessFetchedEvent` capture block, `overlayVirtualCursor`, its `input_blocker.hpp` declaration) |
| Device policy | All `EVIOCGBIT(EV_REL)`-capable devices (virtual ones included), deltas summed (libinput merge semantics) |
| Sensitivity | 1:1 device units, no X acceleration; a config multiplier is added only if the in-game feel demands it |
| Wheel | `REL_WHEEL` from evdev feeds `scrollDelta` while blocking (`REL_WHEEL_HI_RES` and `REL_HWHEEL` ignored in v1); XI2 raw buttons stay the unblocked scroll path |
| E2E | `ydotool` (ydotoold already running) injects relative deltas through the uinput virtual device - covered by the all-EV_REL policy - and the harness asserts the `overlaycursor` `win=` coordinates change while blocking |

Implementation assumptions (approved with the design):

- Enumerate and open at layer input init (`O_RDONLY | O_NONBLOCK`, `FD_CLOEXEC`);
  fds are kept; reads are drained only while blocking, and the device queues
  are flushed once on the unblocked->blocking transition (deltas buffered while
  unblocked were already consumed by the live X cursor - integrating them would
  jump the overlay cursor; found and fixed via the Spec-axis review); a failed
  fd is dropped; no hotplug re-enumeration in v1.
- Seed: the position the overlay itself observed at the unblocked->blocking
  transition (the pinned sprite position under pointer lock); single source of
  truth while blocking (no 19g-class "two sources fighting"); resync to
  `XQueryPointer` while unblocked.
- `SYN_DROPPED` is handled per protocol (discard until the next `SYN_REPORT`).
- Never `EVIOCGRAB` (the compositor keeps its stream; multiple evdev readers
  are legal).
- No devices or no permission: degrade to today's pinned-cursor behavior, one
  log warning, README note.
- Buttons keep the `XQueryPointer` mask path; only pointer deltas and the wheel
  come from evdev; keyboard-only devices are never opened.

## 5. Plan

1. Architecture contract: extend the `docs/ARCHITECTURE.md` input inventory
   with the evdev capture path (workflow step 1: contract first). DONE.
2. Implementation: `src/evdev_cursor.{hpp,cpp}` (enumeration, drain, virtual
   cursor + wheel integration, `SYN_DROPPED` resync), wiring in
   `mouse_input.cpp`, 19f cleanup in the hooks library.
3. Harness: `scripts/e2e/e2e_xwayland_blocking.sh` gains a ydotool injection
   phase asserting `overlaycursor` `win=` movement while blocking.
4. Verification: Genshin manual checklist per issue #28 acceptance criteria,
   harness regression, `python3 scripts/verify_pipeline.py` full, two-axis
   code-review gate before any commit.
5. The in-game `overlaycursor` trace run remains a cheap parallel
   confirmation (the debug-level launch options already collect it).

## 6. Verification

- 2026-12-09 (implementation build): `ninja -C build-xwayland` clean;
  `python3 scripts/verify_pipeline.py --fast` green (doc drift, backlog parity,
  cppcheck dead-code including the 19f removal). The 32-bit build is left to CI.
- E2E harness (`scripts/e2e/e2e_xwayland_blocking.sh`, 2026-12-09, rebuilt libs
  installed): virtual-cursor phase **PASS** - 5 EV_REL devices captured, the
  ydotool-injected deltas moved the overlay cursor while blocking
  (`overlaycursor` win=(384,104) -> (424,129), evdev=yes). The keyboard-blocking
  phase was again inconclusive - `NOT PERFORMED` (KWin focus-stealing prevention
  kept the harness from focusing the vkcube window, the same documented blocker
  as F-006); in-game blocking verification stands in.
- 2026-12-09 (two-axis code review, pre-commit gate): Standards - 4 hard
  findings, all fixed in-commit (missing architecture headers on
  `evdev_cursor.cpp` / `mouse_input.cpp` / `x11_hook.cpp`; Indonesian strings
  in the new harness hunks). Spec - 1 behavioral finding, fixed: the kernel
  queues buffered deltas while unblocked, so the first blocked frame jumped
  the cursor by pre-toggle motion; the transition now flushes the queues
  (also recorded in the assumptions above). Judgement calls accepted as-is:
  inline X/Y clamp blocks (KISS, two sites), cursor-coordinate statics kept
  plain. Full `python3 scripts/verify_pipeline.py` green after the fixes
  (release build + smoke checks).
- 2026-12-09 (in-game Genshin, user-verified): blocking works fully (camera
  blocked, no leaks), the overlay cursor tracks the mouse in pointer-lock
  camera mode and clicks stay on the UI. Two findings:
  (1) cursor movement feels choppy ("patah-patah") - analysis: the cursor is
  a software sprite drawn at the game's frame rate (`io.MouseDrawCursor`)
  instead of a compositor hardware cursor, combined with raw 1:1 deltas
  without acceleration, plus possible delta drops on frame hitches (64-event
  kernel queue). (2) gamepad input still reaches the game while the overlay
  is open - expected: the X11 blocking hooks cannot see Steam's virtual HID
  feed (F-006 root cause); captured as issue #29 (gamepad mode).
- 2026-12-09 (iteration 2): adaptive acceleration added per the approved
  design note ("config multiplier if the in-game feel demands it").
  Velocity-based, time-normalized gain (`cursorAccel` in vkBasalt.conf,
  default 1.0, 0 disables): 1:1 below ~250 units/s, linear ramp to
  (1 + strength) at ~1800 units/s; position rounding via lround. Device
  identity re-check: no forwarding injector active (mouce fake mouse idle),
  so double-counting is ruled out for the reported choppiness.
- 2026-12-09 (user OBS clip 2026-12-09 23-09-29.mp4, media-mcp frame analysis):
  the appearance-position report resolves as follows - the overlay cursor
  seeds from the TRUE X pointer position (game window verified 1920x1080 at
  origin (0,0), so root/win/swapchain/video coordinate spaces are identical),
  while Genshin draws its own map cursor sprite with internal easing that
  lags the true pointer; at overlay-open the sprite freezes (blocking works)
  at its eased position while the overlay cursor starts at the true pointer.
  Not a seeding bug; the game sprite position is not observable from outside
  the game's render. Scene-dependent smoothness: in light scenes (map, GPU
  ~25-40%, steady 60 fps per the on-screen counter) the overlay frame cadence
  is stable and the cursor feels smooth; in pointer-lock camera mode the
  heavy scene skips/hitches overlay frames, so the redraw cadence drops and
  evdev deltas arrive in bursts. Candidate next fix (proposed, not
  implemented): a dedicated evdev reader thread decoupling capture from the
  frame cadence (no lost deltas, always-fresh position).
- 2026-12-09 (user decision): `cursorAccel = 1.5` applied to the user's
  vkBasalt.conf (repo default stays 1.0); effective on the next game start.
- 2026-12-09 (iteration 3, user-approved): the evdev capture moved to a
  detached reader thread (4 ms poll budget) - decoupled from the overlay's
  frame cadence, the root-cause fix for the scene-dependent choppiness: no
  lost deltas on frame hitches, always-fresh position, and the acceleration
  gain now measures the true device velocity per ~4 ms batch instead of a
  frame-quantized approximation. `pollEvdevVirtualCursor` no longer touches
  the devices (mutex-guarded seed/resync/sample only); batches straddling the
  unblocked->blocking transition are discarded (supersedes the transition
  flush). E2E harness cursor phase re-run: PASS with the thread. The delta
  re-review (both axes) required one hard fix, applied: the thread is now
  joinable with a stop atomic and `shutdownEvdevCursor()` (atexit backstop
  joins before static destruction; device recreation restarts the capture).
- 2026-12-09 (bug triage, game-side): the user's recurring "mouse+keyboard
  dead except LMB/RMB, only gamepad works" episode (predates this session,
  random, pad connected) is NOT our blocking state - the hooks log shows
  `blocking=no` on every instance throughout the final third of the session
  including the episode, and live LMB/RMB clicks contradict a stuck-on
  blocking (we neutralize button presses). Attributed to Genshin's own
  input-mode state machine stuck in gamepad mode; documented with a live
  capture plan in issue #29.
