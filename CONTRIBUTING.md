# Contributing to vkBasalt_overlay

Thank you for considering a contribution. This fork adds an in-game ImGui
overlay with input blocking on top of [vkBasalt](https://github.com/DadSchoorse/vkBasalt).

## Ways to contribute

- **Bug reports**: open an [issue](../../issues) with the game, runner
  (Steam/Lutris/Bottles/gamescope), session type (Wayland/X11), and the layer
  log (`VKBASALT_LOG_FILE`). Enable debug logging with `VKBASALT_LOG_LEVEL=debug`.
- **Feature discussion**: open an issue before large changes; see
  `docs/backlog/features/` for past and in-flight work.
- **Pull requests**: fork, create a branch, and open a PR against `master`.

## Development setup (Linux)

This is a Linux-native Vulkan layer. Development happens on Linux; other
platforms are not supported targets.

Dependencies (Arch package names):

```bash
sudo pacman -S meson ninja glslang vulkan-headers spirv-headers libx11 libxi libxfixes
```

Build and verify:

```bash
# Linux/macOS invocation form
python3 scripts/verify_pipeline.py --fast     # drift + parity + dead-code gates
python3 scripts/verify_pipeline.py            # full: build + smoke checks
```

Debug build for quick iteration:

```bash
meson setup --buildtype=debug builddir && ninja -C builddir
```

There is no Windows/macOS target: the layer interposes X11/XCB on the host.
Windows contributors can browse and review code, but compilation and testing
require Linux (physical, WSL2 with WSLg is untested).

## Git hooks

The pre-commit hook runs the fast verification pipeline. Install it once:

```bash
sh scripts/install_git_hooks.sh
```

If it blocks a commit, the verification output tells you which gate failed.
Do not bypass with `--no-verify` unless the failure is a false positive you
have documented in the PR.

## Pull requests

1. Create an issue first for behavioral changes.
2. Branch from `master` (naming: `feature/<issue>-<topic>` or `fix/<topic>`).
3. Update the governing documentation in the same commit when behavior
   changes (the drift gate enforces this).
4. CI must be green before merge.

### Branch protection

`master` is protected by repository rulesets: force-pushes and deletions are
blocked, changes land via pull request (the CI checks
`Build Vulkan Layer (Arch Linux)` and `Docs & Backlog Verification` are
required), and `release/*` / `hotfix/*` branches plus `v*` tags cannot be
deleted or force-updated. This is a solo repository, so approving reviews are
not required - the PR is the audit trail.

## Code style

See `CODING_STANDARDS.md` and `AGENTS.md`. Highlights: keep edits surgical,
add architecture headers to non-trivial files, prefer the simplest working
design, and keep commit messages in Conventional Commits format.
