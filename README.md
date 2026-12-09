# vkBasalt Overlay

A Vulkan post-processing layer with an in-game ImGui overlay for real-time
effect configuration - and an input system that keeps your game under control
while the overlay is open.

vkBasalt_overlay runs as a **Vulkan implicit layer** (C11/C++20, Meson + Ninja)
inside game processes. It applies post-processing effect chains (including
ReShade shaders) and renders a dockable ImGui overlay without restarting the
game.

<details>
  <summary>Screenshots</summary>
  <img width="1920" height="1080" alt="Screenshot_20251231_184224" src="https://github.com/user-attachments/assets/06f05dfd-b429-4f1d-bb5d-b9d49a1719b1" />
  <img width="1920" height="1080" alt="Screenshot_20251231_183856" src="https://github.com/user-attachments/assets/3ba85dc9-d3de-4795-bd3a-6bbc2028e0dd" />
  <img width="1920" height="1080" alt="Screenshot_20251231_183700" src="https://github.com/user-attachments/assets/195e44df-1cd6-47bd-b543-5ee431b53483" />
</details>

Feature showcase (slightly outdated): https://www.youtube.com/watch?v=_KJTToAynr0

## Why this fork exists

Upstream chain: [DadSchoorse/vkBasalt](https://github.com/DadSchoorse/vkBasalt)
-> [Boux/vkBasalt_overlay](https://github.com/Boux/vkBasalt_overlay) -> this
repository. Boux added the ImGui overlay; this fork continues the work with a
focus on correctness under Wine/Proton on Wayland sessions:

- **Authoritative XWayland session detection** - the layer identifies the
  session from the Vulkan surface the game actually created
  (`vkCreateWaylandSurfaceKHR` / `vkCreateXlibSurfaceKHR` /
  `vkCreateXcbSurfaceKHR`) instead of trusting `WAYLAND_DISPLAY` /
  `XDG_SESSION_TYPE`. Wine and Proton create X11 surfaces even when
  `WAYLAND_DISPLAY` is set.
- **Per-application configuration profiles** -
  `~/.config/vkBasalt-overlay/app_configs.json` maps executables to saved
  configs, resolved by process name.
- **Input blocking that actually works (#6)** - while the overlay is open the
  game receives none of your keyboard or mouse input. The blocking state is
  shared across every wine process that loads the layer (including the
  desktop thread in explorer.exe), X11 and XCB event streams are both
  interposed, and wine's scoped `dlsym` lookup for the raw-event accessor is
  covered. The full 20-round forensic trail and the verified root cause live
  in [F-005](docs/backlog/features/F-005-input-blocking-analysis.md).
- **Repository governance, verification pipeline, and CI** - see
  [Development](#development--governance).

## Status

**Fixed** (verified in Genshin under Proton on Wayland):

- Camera/mouse input no longer leaks into the game while the overlay is open.
- Keys held before opening the overlay stop cleanly on release; nothing sticks
  after closing.
- Overlay keyboard navigation: arrows and Enter drive the UI, `F1`-`F4` switch
  docked windows, `Esc` re-focuses the current tab.

**In development** (#21):

- First input right after opening the overlay may still leak while the
  blocking state propagates across wine's processes.
- Launchers that do not propagate `LD_PRELOAD` (e.g. Bottles) load the overlay
  as a Vulkan layer only - blocking stays inactive there.

**Known limitation**: during pointer-lock gameplay the overlay cursor stays at
the locked position - XWayland delivers relative motion outside X11, so the
overlay is keyboard-navigable while blocking (arrows/Enter/F1-F4/Esc).

## Features

Upstream vkBasalt requires editing config files and restarting. This fork adds:

- **In-game overlay** (`End` key) with dockable windows
- **Add/remove/reorder effects** without restart
- **Parameter sliders** for all types (float, int, bool, vectors)
- **Preprocessor definitions** - edit `#define` values directly
- **Multiple effect instances** - use the same effect multiple times (e.g., cas.1, cas.2)
- **Save/load named configs** and per-application profiles
- **Shader manager** - browse and test ReShade shaders
- **Diagnostics** - FPS, frame time, GPU/VRAM usage (AMD)
- **Debug window** - effect state, log viewer, error display
- **Auto-apply** - changes apply after configurable delay
- **Up to 200 effects** with VRAM estimates
- **Graceful error handling** - failed effects show errors instead of crashing
- **Input blocking** - capture keyboard/mouse while the overlay is open

ReShade shader sources to try:

- https://github.com/crosire/reshade-shaders
- https://github.com/HelelSingh/CRT-Guest-ReShade
- https://github.com/kevinlekiller/reshade-steam-proton

## Installation

You must uninstall the original vkBasalt first: both use the same
`ENABLE_VKBASALT` environment variable and cannot coexist (see
[why](#why-cant-this-fork-coexist-with-original-vkbasalt)).

**From source**

There is no package for this fork yet: the AUR `vkbasalt-overlay-git` package
tracks [Boux/vkBasalt_overlay](https://github.com/Boux/vkBasalt_overlay)
(upstream), not this repository. Build from source:

```bash
git clone https://github.com/SuperBypassUdinnn/vkBasalt_overlay.git
cd vkBasalt_overlay
meson setup --buildtype=release --prefix=/usr build-release
sudo ninja -C build-release install
```

## Usage

### Test with vkgears

```bash
ENABLE_VKBASALT=1 LD_PRELOAD="/usr/lib/libvkbasalt-hooks.so" vkgears
```

Input blocking lives in `libvkbasalt-hooks.so` (preloaded); effects and the
overlay UI load through the Vulkan layer manifest with `ENABLE_VKBASALT=1`
alone. While blocking, the overlay cursor is fed from kernel evdev deltas
(F-007) so it tracks the physical mouse even under XWayland pointer lock; this
needs read access to `/dev/input/event*` (add your user to the `input` group
and re-login), otherwise the overlay cursor degrades to the pointer-locked
position and logs a warning.

### Steam

Do **not** set `LD_PRELOAD` directly in Steam launch options: Steam injects its
own overlay through `LD_PRELOAD` and only activates controller feeding for apps
that carry it — replacing the value silently kills gamepad input. Use the
wrapper, which appends the hooks library to Steam's value (appending keeps
every interposer's `dlsym(RTLD_NEXT)` resolution terminating in libc), and
absorbs the MangoHud shim so the standalone `mangohud` command is not needed:

```
ENABLE_VKBASALT=1 gamemoderun /usr/local/bin/vkbasalt-preload-wrapper %command%
```

Install the wrapper once: `sudo install -m 755 scripts/vkbasalt-preload-wrapper.sh /usr/local/bin/vkbasalt-preload-wrapper`

### Lutris

1. Right-click game -> Configure
2. System options -> Environment variables
3. Add `ENABLE_VKBASALT` = `1`; for input blocking add the hooks library to
   `LD_PRELOAD` (`/usr/lib/libvkbasalt-hooks.so`) — keep any existing
   `LD_PRELOAD` entries when appending

### Bottles and other runners

Runners that do not propagate `LD_PRELOAD` to the wine processes load the
overlay as a Vulkan layer only: effects and the overlay render, but input
blocking stays inactive. Verify with the layer log
(`VKBASALT_LOG_LEVEL=debug VKBASALT_LOG_FILE=/tmp/vkbasalt.log`): a session
with interposition shows `x11_hook ...` lines.

### Input blocking notes

- Blocking works on XWayland sessions; the overlay stays fully
  keyboard-navigable while blocking (arrows, Enter, F1-F4, Esc).
- During pointer-lock gameplay the overlay cursor stays at the locked
  position (XWayland delivers relative motion outside X11); use keyboard
  navigation.
- The first input right after opening the overlay may still leak while the
  blocking state propagates across wine's processes (#21).

### Why can't this fork coexist with original vkBasalt?

This fork **cannot** be installed alongside the original vkBasalt because both
must use the same `ENABLE_VKBASALT` environment variable. Gamescope and other
Vulkan compositors [filter known layer environment
variables](https://github.com/Boux/vkBasalt_overlay/issues/5#issuecomment-3706694598)
to prevent layers from loading twice (on both the compositor and nested apps).
Using a different env var name would break this filtering, causing the overlay
and all active effects to render twice when using gamescope.

The library and layer names are still different to avoid file conflicts:

- Library: `libvkbasalt-overlay.so` (vs `libvkbasalt.so`)
- Layer JSON: `vkBasalt-overlay.json` (vs `vkBasalt.json`)

In theory, you could still change the env var to anything you want in
`/usr/share/vulkan/implicit_layer.d/vkBasalt-overlay.json`, but only do that
if you are never gonna use gamescope.

## Configuration

Configuration is stored in `~/.config/vkBasalt-overlay/`. All required config
files and subfolders are generated on first run. Configs from the original
vkBasalt are not compatible with this fork, which is why the config folder has
a different name.

### Key Bindings

| Key            | Default | Description                |
| -------------- | ------- | -------------------------- |
| Toggle Effects | `Home`  | Enable/disable all effects |
| Reload Config  | `F10`   | Reload configuration file  |
| Toggle Overlay | `End`   | Show/hide the overlay GUI  |

### Settings File

The main settings live in `~/.config/vkBasalt-overlay/vkBasalt.conf`:

```ini
# Maximum effects (requires restart, 1-200)
# Higher values use more VRAM (~8 bytes x width x height per slot)
maxEffects = 10

# Key bindings
toggleKey = Home
reloadKey = F10
overlayKey = End

# Startup behavior
enableOnLaunch = true
depthCapture = false

# Overlay options
overlayBlockInput = false
autoApplyDelay = 200  # ms delay before auto-applying changes
```

ReShade shader and texture paths are managed through the Shader Manager tab in
the overlay. Saved configs live in `~/.config/vkBasalt-overlay/configs/`;
per-app bindings in `~/.config/vkBasalt-overlay/app_configs.json`.

## Known Limitations

- **Pure Wayland sessions** without `DISPLAY`: the overlay renders but input
  handling requires X11/XWayland (see the Wayland notes below).
- **Pointer-lock overlay cursor**: during relative-mouse gameplay the overlay
  cursor stays at the locked position; keyboard navigation covers the overlay.
- Some ReShade shaders with multiple techniques may not work.
- Depth buffer access is experimental.

### Wayland session detection

The layer detects the session from the Vulkan surface the game creates
(`vkCreateWaylandSurfaceKHR` vs `vkCreateXlibSurfaceKHR` /
`vkCreateXcbSurfaceKHR`), falling back to environment variables only before
any surface exists. Environment-based detection alone misreports XWayland
because Wine and Proton create X11 surfaces even when `WAYLAND_DISPLAY` is
set.

**Works:** pure X11 sessions, XWayland (KDE Plasma Wayland, GNOME Wayland -
most games run through XWayland by default).
**Does not work (yet):** pure Wayland sessions without a `DISPLAY`
environment; full native Wayland support is a long-term goal.

For native Wayland games where `DISPLAY` is unset: `ENABLE_VKBASALT=1
DISPLAY=:0 %command%`.

## Development & Governance

This repository ships an agent/contributor governance contract and automated
verification:

- **Governance**: `AGENTS.md` (canonical contract), `CODING_STANDARDS.md`
  (judgement calls for the C++/Vulkan layer), `.agents/rules/` and
  `.agents/skills/` (project-local rules and workflows), `.planning/`
  (roadmap), `docs/ARCHITECTURE.md` (layer architecture and contracts).
- **Verification pipeline**:
  ```bash
  python3 scripts/verify_pipeline.py --fast   # drift + parity + dead-code gates
  python3 scripts/verify_pipeline.py          # + release build & layer smoke checks
  python3 scripts/sync_backlog_status.py --check
  python3 scripts/doc_drift_check.py --check
  ```
- **Pre-commit hook**: `sh scripts/install_git_hooks.sh` (sets
  `core.hooksPath .githooks`) runs the fast pipeline before every commit.
- **CI** (`.github/workflows/ci.yml`, branch `master`): runs the verification
  pipeline and builds the release binary in an Arch Linux container, publishing
  `libvkbasalt-overlay.so` + the generated layer JSON as a build artifact.
- **Releases** (`.github/workflows/release.yml`): cut from `release/<tag>`
  branches created from `master`. Pushing `release/0.1.0` (with
  `VERSION=0.1.0`) builds the binary and publishes the GitHub Release `v0.1.0`
  with `vkbasalt-overlay-<version>-linux64.tar.xz`.
- **Feature tracking**: task-level execution logs live in
  `docs/backlog/features/` (`F-XXX-*.md`), linked to plans in `.planning/`.

## Contributing

Issues and discussion first, code second:

1. **Bugs**: open an [issue](../../issues) with the game, runner
   (Steam/Lutris/Bottles/gamescope), session type, and the layer log
   (`VKBASALT_LOG_LEVEL=debug VKBASALT_LOG_FILE=/tmp/vkbasalt.log`).
2. **Features / design**: open an issue to discuss the approach before writing
   code; large behavior changes follow
   [F-005-style](docs/backlog/features/F-005-input-blocking-analysis.md)
   instrumented verification.
3. **Pull requests**: branch from `master`
   (`feature/<issue>-<topic>` or `fix/<topic>`), keep documentation updates in
   the same commit as the code they describe, and make CI green. See
   [CONTRIBUTING.md](CONTRIBUTING.md) for the full setup and review flow, and
   `CODING_STANDARDS.md` for code conventions.

Good first contributions: cross-runner verification (Lutris, Bottles,
gamescope), additional effect handling, and documentation improvements.

## Credits

- Original vkBasalt by [@DadSchoorse](https://github.com/DadSchoorse)
- ImGui overlay fork by [@Boux](https://github.com/Boux)
- ReShade shader compiler by [@crosire](https://github.com/crosire)
- ImGui by [@ocornut](https://github.com/ocornut)