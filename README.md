## About This Fork

This repository is a fork of [Boux/vkBasalt_overlay](https://github.com/Boux/vkBasalt_overlay),
which is itself a fork of [vkBasalt](https://github.com/DadSchoorse/vkBasalt) with an
experimental ImGui overlay for in-game effect configuration. Upstream chain:

```
DadSchoorse/vkBasalt  ->  Boux/vkBasalt_overlay  ->  this fork
```

### Changes carried by this fork (on top of Boux/vkBasalt_overlay)

- **Authoritative XWayland session detection** - the layer intercepts
  `vkCreateWaylandSurfaceKHR` / `vkCreateXlibSurfaceKHR` / `vkCreateXcbSurfaceKHR` and locks
  the session type to the surface the game actually created, instead of trusting
  `WAYLAND_DISPLAY` / `XDG_SESSION_TYPE`. Wine and Proton create X11 Vulkan surfaces even
  when `WAYLAND_DISPLAY` is set, so env-only detection misreports XWayland. The input
  backends (`keyboard_input_x11.cpp`, `mouse_input.cpp`) consult `session_detector` instead
  of raw environment checks. See `docs/ARCHITECTURE.md` and feature log
  [F-002](docs/backlog/features/F-002-xwayland-session-detection.md).
- **Per-application configuration profiles** - `~/.config/vkBasalt-overlay/app_configs.json`
  maps executables to saved configs (`configs/<name>.conf`), resolved by process name.
- **Repository governance & CI** - `AGENTS.md` / `CODING_STANDARDS.md` / `.agents/` rules, a
  verification pipeline (`scripts/verify_pipeline.py`), pre-commit hooks, and a CI workflow
  on `master` that runs the pipeline and publishes the built `libvkbasalt-overlay.so` as a
  build artifact.

### Upstream fork notice (Boux)

> This is a fork of [vkBasalt](https://github.com/DadSchoorse/vkBasalt) with an experimental
> ImGui overlay for in-game effect configuration. Most of this fork was written with
> vibe-coding. I won't even pretend to own any of this code as I am not a C++ or Vulkan dev.
> I'm a webdev, I do CSS and I enjoy it. My monkey brain is too small for this low level
> stuff. I wanted these features in vkBasalt since forever so I just asked the AI to do it
> for me.
>
> If you want to request features, feel free to do so, it's still pretty incomplete, and
> kind of buggy, it may or may not crash or freeze some games. Adding one of those CRT-Guest
> shaders to a game that already caps-out your GPU to 100% WILL freeze your game and you
> WILL need to switch to a different TTY to kill the process. Just a heads-up.

---

# vkBasalt Overlay

A Vulkan post-processing layer with an in-game GUI for real-time effect configuration.

Feature showcase (slightly outdated): https://www.youtube.com/watch?v=_KJTToAynr0

<details>
  <summary>Click to view screenshots</summary>
  <img width="1920" height="1080" alt="Screenshot_20251231_184224" src="https://github.com/user-attachments/assets/06f05dfd-b429-4f1d-bb5d-b9d49a1719b1" />
  <img width="1920" height="1080" alt="Screenshot_20251231_183856" src="https://github.com/user-attachments/assets/3ba85dc9-d3de-4795-bd3a-6bbc2028e0dd" />
  <img width="1920" height="1080" alt="Screenshot_20251231_183700" src="https://github.com/user-attachments/assets/195e44df-1cd6-47bd-b543-5ee431b53483" />
</details>

## Bugs and Jank

- **Wayland Support**: Currently limited. Input handling (keyboard/mouse) requires X11 DISPLAY environment variable. Works well on XWayland, but pure Wayland sessions will not receive input. See [Wayland Troubleshooting](#wayland-troubleshooting) below for workarounds.
- **Mouse input**: Can be weird in some games (especially first person shooters or games that hide your cursor). It will sometimes lock the cursor to the middle of the screen and you have to pause the game or open a menu to be able to use the mouse.
- **GPU intensive shaders**: Don't enable a bunch of GPU intensive shaders all at once when your GPU is already running at 100% usage. ImGui will freak the fuck out and vertex explode on your ass for about 2 seconds until your entire system hard-crashes.

## Features

Upstream requires editing config files and restarting. This fork adds:

- **In-game overlay** (`End` key) with dockable windows
- **Add/remove/reorder effects** without restart
- **Parameter sliders** for all types (float, int, bool, vectors)
- **Preprocessor definitions** - edit `#define` values directly
- **Multiple effect instances** - use the same effect multiple times (e.g., cas.1, cas.2)
- **Save/load named configs**
- **Shader manager** - browse and test ReShade shaders
- **Diagnostics** - FPS, frame time, GPU/VRAM usage (AMD)
- **Debug window** - effect state, log viewer, error display
- **Auto-apply** - changes apply after configurable delay
- **Up to 200 effects** with VRAM estimates
- **Graceful error handling** - failed effects show errors instead of crashing

### ReShade Support

Try downloading shaders from these sources

- https://github.com/crosire/reshade-shaders
- https://github.com/HelelSingh/CRT-Guest-ReShade
- https://github.com/kevinlekiller/reshade-steam-proton

### Feature wishlist

- Effect injection without affecting game UI/HUD
- Native wayland support (for `PROTON_ENABLE_WAYLAND=1` and just native linux games under wayland)
- Fixing input grabbing to prevent click-throughs when the overlay is visible
- Reshade preset importation

> Per-game profiles are now implemented in this fork via
> `~/.config/vkBasalt-overlay/app_configs.json` (see
> [Changes carried by this fork](#changes-carried-by-this-fork-on-top-of-bouxvkbasalt_overlay)).

## Installation

**Warning!** You must uninstall the original vkBasalt before installing this fork. Both use the same `ENABLE_VKBASALT` environment variable and cannot coexist (see [why](#why-cant-this-fork-coexist-with-original-vkbasalt)).

**AUR**

```
yay -S vkbasalt-overlay-git
```

**From source**

```bash
# This fork
git clone https://github.com/fadhlur-alaudin86/vkBasalt_overlay.git
# ... or upstream overlay fork
git clone https://github.com/Boux/vkBasalt_overlay.git
cd vkBasalt_overlay
meson setup --buildtype=release --prefix=/usr build-release
sudo ninja -C build-release install
```

## Usage

### Test with vkgears

```bash
ENABLE_VKBASALT=1 vkgears
```

### Steam

Add to launch options:

```
ENABLE_VKBASALT=1 %command%
```

### Lutris

1. Right-click game → Configure
2. System options → Environment variables
3. Add `ENABLE_VKBASALT` = `1`

### Input blocking (overlay captures game input)

The overlay can capture the game's keyboard and mouse while it is open
(`overlayBlockInput` in the Settings tab). This requires the library to be
**preloaded**, not just loaded as a Vulkan layer - add `LD_PRELOAD` to the
launch options:

```
ENABLE_VKBASALT=1 LD_PRELOAD="/usr/lib/libvkbasalt-overlay.so" %command%
```

Notes and current limitations (see `docs/backlog/features/F-005-input-blocking-analysis.md`):

- Blocking works on XWayland sessions; the overlay stays fully
  keyboard-navigable while blocking (arrows, Enter, F1-F4, Esc).
- During pointer-lock gameplay the overlay cursor stays at the locked
  position (XWayland delivers relative motion outside X11); use keyboard
  navigation.
- Launchers that do not propagate `LD_PRELOAD` to the wine processes (e.g.
  Bottles) load the overlay as a Vulkan layer only - the overlay renders but
  input blocking stays inactive.
- The first input right after opening the overlay may still leak while the
  blocking state propagates across wine's processes.

### Why can't this fork coexist with original vkBasalt?

This fork **cannot** be installed alongside the original vkBasalt because both must use the same `ENABLE_VKBASALT` environment variable. Gamescope and other Vulkan compositors [filter known layer environment variables](https://github.com/Boux/vkBasalt_overlay/issues/5#issuecomment-3706694598) to prevent layers from loading twice (on both the compositor and nested apps). Using a different env var name would break this filtering, causing the overlay and all active effects to render twice when using gamescope.

The library and layer names are still different to avoid file conflicts:

- Library: `libvkbasalt-overlay.so` (vs `libvkbasalt.so`)
- Layer JSON: `vkBasalt-overlay.json` (vs `vkBasalt.json`)

In theory, you could still change the env var to anything you want in `/usr/share/vulkan/implicit_layer.d/vkBasalt-overlay.json`, but only do that if you are never gonna use gamescope.

## Configuration

Configuration is stored in `~/.config/vkBasalt-overlay/`. All required config files and subfolders will be generated when vkBasalt_overlay is executed at least once. Note that configs from the original vkBasalt are not compatible with this fork, which is why I've changed the name of the config folder.

### Key Bindings

| Key            | Default | Description                |
| -------------- | ------- | -------------------------- |
| Toggle Effects | `Home`  | Enable/disable all effects |
| Reload Config  | `F10`   | Reload configuration file  |
| Toggle Overlay | `End`   | Show/hide the overlay GUI  |

### Settings File

The main settings are stored in `~/.config/vkBasalt-overlay/vkBasalt.conf`:

```ini
# Maximum effects (requires restart, 1-200)
# Higher values use more VRAM (~8 bytes × width × height per slot)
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

ReShade shader and texture paths are managed through the Shader Manager tab in the overlay.

### Saved Configs

Save named configurations through the overlay GUI. They are stored in `~/.config/vkBasalt-overlay/configs/`. You can set any saved config as the default.

## Known Limitations

- **Wayland**: Input handling (keyboard and mouse) requires X11. Pure Wayland sessions will show warnings and input will not work.
- Some ReShade shaders with multiple techniques may not work
- Depth buffer access is experimental
- Input blocking may cause issues in some games (now uses ImGui-based capture instead of X11 grab)

## Wayland Troubleshooting

### Current Status

vkBasalt Overlay requires X11 for input handling (keyboard and mouse). The overlay will detect your session type and provide helpful warnings.

This fork detects the session authoritatively from the Vulkan surface the game creates
(`vkCreateWaylandSurfaceKHR` vs `vkCreateXlibSurfaceKHR` / `vkCreateXcbSurfaceKHR`), falling
back to environment variables only before any surface exists. Environment-based detection
alone misreports XWayland because Wine and Proton create X11 surfaces even when
`WAYLAND_DISPLAY` is set. Note that Proton games usually create Win32 surfaces via
winevulkan, in which case the environment fallback applies (and correctly classifies
XWayland when `WAYLAND_DISPLAY` and `DISPLAY` are both set).

**What works:**

- ✅ Pure X11 sessions
- ✅ XWayland (Wayland with X11 compatibility layer)

**What doesn't work (yet):**

- ❌ Pure Wayland sessions without DISPLAY variable

### Workaround for Wayland Users

If you're running on Wayland (e.g., KDE Plasma Wayland, GNOME Wayland), the overlay will work through **XWayland**. Most games already run through XWayland by default.

**For Steam games:**

```
ENABLE_VKBASALT=1 %command%
```

This usually works without additional changes.

**For native Wayland games** (rare case where DISPLAY is not set):

```
ENABLE_VKBASALT=1 DISPLAY=:0 %command%
```

**For Lutris:**

1. Right-click game → Configure
2. System options → Environment variables
3. Add `ENABLE_VKBASALT` = `1`
4. If needed, add `DISPLAY` = `:0`

### Checking Your Session Type

The overlay will log your session type on startup:

```
# X11 session:
[vkBasalt] Keyboard input initialized successfully (X11/XWayland)

# Wayland without X11:
[vkBasalt] WARN: vkBasalt overlay detected Wayland session without X11 DISPLAY.
[vkBasalt] WARN: Keyboard input will not work on pure Wayland.
[vkBasalt] WARN: Workaround: Run your game with XWayland by ensuring DISPLAY is set.
```

### Future Plans

Full native Wayland support is planned but requires significant work (~7-10 weeks). The current implementation prioritizes stability and compatibility with the existing X11/XWayland ecosystem.

## Development & Governance

This fork ships an agent/contributor governance contract and automated verification:

- **Governance**: `AGENTS.md` (canonical contract; `CLAUDE.md` is a symlink to it),
  `CODING_STANDARDS.md` (judgement calls for the C++/Vulkan layer), `.agents/rules/`
  and `.agents/skills/` (project-local rules and workflows), `.planning/` (roadmap),
  `docs/ARCHITECTURE.md` (layer architecture and contracts).
- **Verification pipeline**:
  ```bash
  python3 scripts/verify_pipeline.py --fast   # doc drift + backlog parity
  python3 scripts/verify_pipeline.py          # + release build & layer smoke checks
  python3 scripts/sync_backlog_status.py --check
  python3 scripts/doc_drift_check.py --check
  ```
- **Pre-commit hook**: `bash scripts/install_git_hooks.sh` (sets `core.hooksPath .githooks`)
  runs the fast pipeline before every commit.
- **CI** (`.github/workflows/ci.yml`, branch `master`): runs the verification pipeline and
  builds the release binary in an Arch Linux container, publishing
  `libvkbasalt-overlay.so` + the generated layer JSON as a build artifact.
- **Releases** (`.github/workflows/release.yml`): cut from `release/<tag>` branches created
  from `master`. Pushing `release/0.1.0` (with `VERSION=0.1.0`) builds the binary and
  publishes the GitHub Release `v0.1.0` with `vkbasalt-overlay-<version>-linux64.tar.xz`
  (containing `libvkbasalt-overlay.so` + `vkBasalt-overlay.json`). See
  `.agents/rules/git-workflow.md` section 4.
- **Feature tracking**: task-level execution logs live in `docs/backlog/features/`
  (`F-XXX-*.md`), linked to plans in `.planning/`.

## Credits

- Original vkBasalt by [@DadSchoorse](https://github.com/DadSchoorse)
- ImGui overlay fork by [@Boux](https://github.com/Boux)
- ReShade shader compiler by [@crosire](https://github.com/crosire)
- ImGui by [@ocornut](https://github.com/ocornut)
