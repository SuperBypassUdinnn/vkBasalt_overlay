# E2E: Overlay Input Blocking

Headless measurement harness for issue #6 (overlay input leaking into the game).

## What it measures

A "game-like" reader inside the host process (via `xlib_probe_shim.c`, loaded with
`LD_PRELOAD` after the layer) records:

- what `XQueryKeymap` returns (the path Wine's `GetAsyncKeyState` polling uses),
- what `XNextEvent` returns (core + XI2 generic events, i.e. Wine's event stream).

while a `vkcube` host runs with the layer, the overlay is opened (`End`), keys are
injected (`xdotool`, XTEST), and the overlay is closed again. `LD_DEBUG=bindings`
proves whether the layer's hook symbols are actually interposed.

Two load modes are compared:

| Mode | Load | Expected |
| :--- | :--- | :--- |
| `layer-only` | `ENABLE_VKBASALT=1` (Vulkan loader, Steam-like) | hooks NOT interposed -> keymap/event leaks while overlay open |
| `preloaded` | `LD_PRELOAD=<layer>` (wrapper-like) | hooks interposed -> keymap neutralized while overlay open |

## Run

```bash
# one-time: software Vulkan ICD for the headless display
sudo pacman -S --needed vulkan-swrast

scripts/e2e/e2e_input_blocking.sh /usr/lib/libvkbasalt-overlay.so
```

Artifacts land in `scripts/e2e/out/<mode>/` (`probe.log`, `lddebug.log`,
`vkbasalt.log`, `summary.txt`). Do not commit the `out/` directory.

## Reading the summary

- `hooks_interposed: yes` + `keymap transitions while open: 0` -> blocking works.
- `hooks_interposed: no` + nonzero leak counts -> blocking is inert (issue #6).
- The gap between the two modes is the evidence base for choosing the fix path.
