# Feature Log: F-006 Hooks Preload Split (Steam overlay coexistence)

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Issue**: #26
- **Status**: Verified in-game (2026-12-09); in review
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

Steam clients since late 2026 feed controllers to Proton games exclusively
through Steam's virtual HID pads, and that feed is activated per-app only when
Steam's `gameoverlayrenderer.so` is injected into the game process. Setting
`LD_PRELOAD` in Steam launch options replaces Steam's injected value, so the
overlay injection (and with it the controller feed) disappears: gamepads are
detected but deliver no input (issue #26, root cause verified 2026-12-08 via
`controller.txt` activation logs and `WINEDEBUG=+xinput` traces).

Merging the full `libvkbasalt-overlay.so` into Steam's preload chain instead
hangs Genshin Impact before the first window: the combined library's Vulkan
exports fight Steam's overlay at the swapchain level (create/destroy loops in
the layer log). This feature splits the X11 interpositions into their own
preload library so they can coexist with Steam's overlay.

## 2. Design

| Piece | File | Change |
| :--- | :--- | :--- |
| Hooks library | `src/meson.build` | New `libvkbasalt-hooks.so` target: `x11_hook.cpp`, `input_blocker.cpp`, `logger.cpp`, `logger_instance.cpp`. No Vulkan exports. Linked with `--no-as-needed` so libX11/libxcb stay in `DT_NEEDED` (the hooks only *define* interpositions, never call Xlib directly, and the `dlsym(RTLD_NEXT)` resolution inside the hooks depends on the interposed libraries being pinned in the global scope before any Vulkan loader dlopen). |
| C boundary | `src/hooks_api.hpp` (new) | `vkbasalt_hooks_*` functions defined by the hooks library, consumed by the layer through weak symbols. Without the hooks library preloaded the shims degrade to no-ops (Launch-12 mode: layer renders, blocking off). |
| Layer shims | `src/input_hook_control.hpp` | Historic `vkBasalt::*` names preserved as inline weak-symbol shims; `mouse_input.cpp` and `keyboard_input_x11.cpp` compile unchanged. |
| State push | `src/basalt.cpp`, `src/overlay/imgui_overlay.cpp` | The layer pushes overlay visibility (`setOverlayActive`) and blocking state (`initInputBlocker`, `setInputBlocked`) to the hooks library instead of sharing symbols. |
| Eager resolution | `src/x11_hook.cpp` | All `real_*` pointers resolve in a library constructor. The lazy per-call `dlsym(RTLD_NEXT)` transiently returned NULL when the first hooked call landed inside the Vulkan loader's ICD dlopen window (NULL-call SIGSEGV from `XOpenDisplay` during `vkEnumerateInstanceExtensionProperties`); cached pointers plus NULL guards on the xcb hooks make the failure mode safe. |
| Logger split | `src/logger.cpp`, `src/logger_instance.cpp` | The hooks library logs to `<VKBASALT_LOG_FILE>.hooks` (append) so the layer's per-run truncation cannot wipe hook traces. `Logger::s_instance` stays defined in `basalt.cpp` for the layer (static-destruction order: `ImGuiOverlay::~ImGuiOverlay` logs while the device map unwinds) and in `logger_instance.cpp` for the hooks library. `emitMsg` degrades to a silent no-op on a destroyed stream. |

## 2.1 Deadlock findings (verified via strace, 2026-12-09)

- **`/usr/bin/mangohud` wrapper script deadlock**: the script's
  `echo "$command_line" | grep -q cs2.sh` pipeline hangs under Steam's launch
  environment - the shell never closes the pipe write end (no `close` syscall
  before `wait4` in the strace), so `grep` waits for EOF forever and the whole
  launch tree stalls before wine starts. Fix: the vkBasalt preload wrapper
  absorbs mangohud's job (append the `libMangoHud_shim.so` entry + `MANGOHUD=1`)
  and the game launch drops the standalone `mangohud` command.
- **`_v2-entry-point` / Genshin hang from preload ORDER**: with the hooks
  library PREPENDED (before `gameoverlayrenderer.so`), shells hang in command
  substitutions - bash never issues the `close(write-end)` syscall, so `$( )`
  never completes. Root cause: the overlay interposes libc `close`/`dlsym`;
  with the hooks library first, interposer `dlsym(RTLD_NEXT)` resolutions cycle
  through each other's hooks instead of terminating in libc, and the overlay's
  close hook swallows the close. Fix: the wrapper APPENDS the hooks library
  (safe default; `VKBASALT_HOOKS_PREPEND=1` restores the old order). Verified:
  `_v2-entry-point --help`, full vkcube stack, and hooks-only all pass with
  the appended order.

## 3. Verification

- `vkcube --wsi xlib` survives hooks-only, hooks+keylogger, and the full
  replication (hooks + gamemode + `gameoverlayrenderer`) preloads.
- E2E blocking harness (`scripts/e2e/e2e_xwayland_blocking.sh`) updated to
  preload the hooks library. `NOT PERFORMED` (issue #26 criterion 3): the
  automated run was inconclusive because KWin focus-stealing prevention kept
  the harness from focusing the vkcube window (xdotool activation blocked, no
  manual click available during the agent run); the exact blocker is window
  focus, and blocking itself was verified in-game instead (see 3.1). Re-run
  the harness with a manual click when convenient.
- In-game Genshin verification (user, 2026-12-09, full pass - see 3.1).

## 3.1 In-game verification results (2026-12-09, user-verified)

Full pass with the appended-order preload in Genshin Impact: window opens,
gamepad input works, effects render, overlay UI opens (End), keyboard+mouse
blocking works while the overlay is open, no leaks after close, and no
perceptible performance cost (the one slow-loading report was reproduced only
under `strace` - a 22M-syscall trace run is itself a 10-50x slowdown and is
not representative).

### Optional edge-case note: keyboard behavior in gamepad mode

In gamepad mode, opening the overlay (End) fully blocks mouse input (camera
and cursor) while **keyboard input reportedly still reaches the game**. Mouse
blocking in the same session proves the blocking state itself is active, so
this is a keyboard-specific path gap, not a state-propagation issue.
Candidate mechanisms (unconfirmed, low priority):

1. the game polls the physical keymap through `XQueryKeymap` (hooked, but the
   hook only publishes blocking state - the real keymap passes through), a
   read path that event neutralization does not cover;
2. XI2 raw key events fetched via a dlsym-bound `XGetEventData` variant that
   dodges the raw wire-body neutralizer;
3. a direct evdev reader inside the game process (the open64/openat64
   diagnostics exist to detect exactly this - zero `/dev/input` opens were
   observed in earlier traces, so unlikely).

Follow-up (optional, non-blocking): an instrumented run in gamepad mode
(`VKBASALT_LOG_LEVEL=debug`) while typing - the `evt ... kc=` hook traces
show whether key events arrive neutralized (kc=255) or with real keycodes,
which discriminates candidates 1-2.

## 4. Launch options (post-fix)

```
PROTON_USE_XALIA=0 ENABLE_VKBASALT=1 <env vars...> gamemoderun vkbasalt-preload-wrapper mangohud %command%
```

The wrapper (`scripts/vkbasalt-preload-wrapper.sh`) *appends*
`libvkbasalt-hooks.so` to the existing `LD_PRELOAD` instead of replacing it
(appending is required: with the hooks library first, interposer
`dlsym(RTLD_NEXT)` resolutions cycle through the overlay's `dlsym` hook and
shells deadlock - see 2.1), preserving Steam's `gameoverlayrenderer` injection.
It also absorbs the MangoHud shim + `MANGOHUD=1` (the standalone `mangohud`
command deadlocks under Steam's launch environment and must NOT be used).
