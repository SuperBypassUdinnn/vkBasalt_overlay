# vkBasalt_overlay Agent Governance & System Rules

Canonical repository governance contract for OpenCode and Antigravity AI agents.

## Project Context (Mandatory Reading)

- vkBasalt_overlay is a **Vulkan implicit layer** (C11/C++20, Meson + Ninja) that applies
  post-processing effects to games and provides an in-game ImGui overlay. There is no
  HTTP API and no database; do not scaffold for them.
- Fork chain: [DadSchoorse/vkBasalt](https://github.com/DadSchoorse/vkBasalt)
  -> [Boux/vkBasalt_overlay](https://github.com/Boux/vkBasalt_overlay) -> this fork.
  Preserve upstream attribution in `README.md` when changing user-facing behavior.
- `EffectRegistry` is the single source of truth for effect parameters at runtime — see
  `docs/ARCHITECTURE.md` section 4 before touching effects, overlay, or config code.
- Build commands:
  - Release: `meson setup --buildtype=release --prefix=/usr build-release && ninja -C build-release`
  - Debug: `meson setup --buildtype=debug builddir && ninja -C builddir`
  - 32-bit: `ASFLAGS=--32 CFLAGS=-m32 CXXFLAGS=-m32 PKG_CONFIG_PATH=/usr/lib32/pkgconfig meson setup --prefix=/usr --buildtype=release --libdir=lib32 -Dwith_json=false builddir.32 && ninja -C builddir.32`
- Build dependencies: `glslang` (glslangValidator), Vulkan headers, SPIR-V headers,
  `libx11`, `libxi`, `libxfixes`.

## Session Start (Mandatory)

1. Read `.planning/README.md` to identify the active architectural roadmap and target issues.
2. Read `CODING_STANDARDS.md` and `.agents/rules/README.md` for project coding standards, rules, and invariants.
3. Read `.agents/skills/README.md` to select and activate the required workflow skill (e.g. `feature-dev-workflow`).
4. Read `docs/ARCHITECTURE.md` before proposing or modifying structural boundaries.
5. Review `docs/backlog/features/` for in-flight task execution logs (`F-XXX-name.md`).
6. Execute the verification pipeline (`python3 scripts/verify_pipeline.py --fast`) to ensure clean initial state.

## Session End

1. Verify all automated pipeline checks pass (`python3 scripts/verify_pipeline.py`).
2. Run the documentation drift gate (`python3 scripts/doc_drift_check.py --check`) and update the governing docs before committing.
3. Run backlog status check (`python3 scripts/sync_backlog_status.py --check`).
4. Persist technical gotchas and architectural decisions to workspace memory. Notify user upon completion.

## Tool Mapping (Dual-Support)

| Antigravity Native | OpenCode Native |
| :--- | :--- |
| `grep_search` | `grep` |
| `find_by_name` | `glob` |
| `view_file` | `read` |
| `ask_question` | `question` |
| skill trigger keywords | `skill` tool or `@<skill-id>` mention |

## Verification Defaults

- Automated Pipeline Gate: `python3 scripts/verify_pipeline.py --fast` (fast iterations; drift + parity + `run_dead_code` cppcheck gates, non-blocking) or `python3 scripts/verify_pipeline.py` (full pre-PR; adds the release build, layer smoke checks, and blocking dead-code findings). cppcheck suppressions live in `.cppcheck-suppressions` (vendored trees, hook-interposed unusedFunction, two documented false positives)
- Backlog Parity Gate: `python3 scripts/sync_backlog_status.py --check`
- Documentation Drift Gate: `python3 scripts/doc_drift_check.py --check`
- Input-Blocking E2E: `scripts/e2e/e2e_xwayland_blocking.sh <hooks.so>` (F-006: preloads
  `libvkbasalt-hooks.so`; the Vulkan layer loads through its implicit-layer manifest;
  F-007: adds a virtual-cursor phase - ydotool-injected deltas while the overlay is
  open, asserted through the `overlaycursor` `win=` trace;
  XWayland, vkcube --use_xlib host + key logger — reflects the game's input path;
  verifies focus (window by PID — vkcube sets no WM_CLASS), holds the End toggle long
  enough for the keymap-poll detector, and traces motion coordinates post-freeze
  (camera-leak diagnosis); replaces the Xvfb harness, issue #6; results in F-005).
  `scripts/e2e/ge_shell_probe.c` dumps the XI2 GenericEvent shell vs the XGetEventData
  copy on the live XWayland display (round-18 wire-body diagnosis). The overlay cursor
  is fed from the game-connection raw motion events (round 19c)
- Preload Wrapper: `scripts/vkbasalt-preload-wrapper.sh` (installed to
  `/usr/local/bin/vkbasalt-preload-wrapper`) - Steam launch-options shim that appends
  `libvkbasalt-hooks.so` to `LD_PRELOAD` (never replace Steam's injected value: the
  overlay injection activates controller feeding) and absorbs the MangoHud shim;
  `mangohud` must NOT be used standalone in launch options (its wrapper script
  deadlocks under Steam's launch environment, F-006); the shim injection
  auto-skips when mangohud is not installed

## Architectural & Behavioral Governance

### 1. Karpathy Behavioral Guidelines
1. **Think Before Coding**: Surface assumptions explicitly, inspect the codebase autonomously before asking questions, and state trade-offs.
2. **Simplicity First (KISS & YAGNI)**: Implement the minimum code that solves the problem. Forbid speculative abstractions, unrequested features, or unnecessary indirection.
3. **Surgical Changes**: Restrict code edits strictly to target symbols. Never modify adjacent lines, reformat untouched code, or refactor unrelated files.
4. **Goal-Driven Execution**: Define objective verification commands before applying changes and iterate until all checks pass.

### 2. Code File Hygiene & Architecture Headers
1. **Top-of-File Architecture Header**: Every non-trivial source file must begin with an architectural header comment detailing:
   - `Purpose`: Why the file exists and its primary responsibility.
   - `Data & Logic Flow`: High-level summary of inputs, processing pipeline, and outputs.
   - `Key Components`: Primary structs, classes, handlers, or services.
2. **Visual Breathing Room**: Maintain 2 blank lines between major functions, classes, structs, endpoint handlers, and distinct logic sections.

### 3. Documentation Consistency Gate
1. **Contract Map**: `docs/contracts/doc-contracts.json` maps code paths to the documentation that governs them through `codePaths`, `docPaths`, and `prohibitedStaleReferences`.
2. **Local Gate**: `python3 scripts/doc_drift_check.py --check` fails when a governing document mentions a deprecated entity, or when staged code changes lack a staged documentation update.
3. **Pre-Commit Enforcement**: `.githooks/pre-commit` runs `scripts/verify_pipeline.py --fast`, which includes the documentation drift gate. Update the governing docs, or adjust the contract map when a mapping is obsolete.

### 4. Persistent Planning & Archiving Lifecycle
1. **Hybrid Planning Hierarchy**:
   - `.planning/`: High-level architectural roadmaps, domain epic specifications, and technical designs (`NN-name.md`), cataloged in `.planning/README.md`.
   - `docs/backlog/features/`: Task-level feature execution logs (`F-XXX-name.md`) tied to specific issues. Every feature log must link to its parent plan in `.planning/`.
2. **Active Frontier in Root**: Plans under active consideration (`Draft`, `Backlog`, `In Progress`) or completed in the current cycle (`Merged`) remain in `.planning/`.
3. **Milestone Release Archiving Trigger**: When cutting a release and incrementing `VERSION` (e.g. `v1.0.0`), all plans marked `Merged` during that cycle MUST be archived into `.planning/archive/<version>/`.


## Git & Operational Constraints

1. **Strictly No Uninstructed Commits/Pushes**: AI workers must never create Git commits, push branches, or open Pull Requests unless specifically commanded by the user in the current turn.
2. **Issue + Pull Request Workflow**: behavioral changes travel `issue (#N) -> feature log (F-XXX) -> branch (feature/F-XXX-name) -> PR -> CI green -> merge to master`; the branch is created BEFORE staging or committing. Releases are cut from `release/<tag>` branches (`VERSION` must match the branch name; CI publishes the binary to the GitHub Release). See `.agents/rules/git-workflow.md` for the full lifecycle, including issue status comments and branch-recovery steps.
3. **Mandatory Pre-Commit Code Review**: Before committing implementation changes (source code, scripts, hooks, tests, CI workflows, runtime configuration, behavior-changing rules/skills) or technical contract documents (`docs/decisions/**`, `docs/ARCHITECTURE.md`, `CODING_STANDARDS.md`, `docs/contracts/doc-contracts.json`, `AGENTS.md`), run the two-axis `code-review` check (**Standards** against `CODING_STANDARDS.md` and `.agents/rules/`; **Spec** against `.planning/`, `docs/backlog/features/`, or the originating issue), resolve every blocking finding, and verify `python3 scripts/verify_pipeline.py` passes. Lightweight prose documentation (READMEs, notes, plans) remains review-free.
4. **Concise Plain-Text Commit Messages vs Rich Detailed PRs**:
   - **Commit Messages**: Keep commit messages short, concise, and focused. Follow Conventional Commits (`<type>(<scope>): <subject>`) with an optional brief 1-3 line plain-text explanation of WHY. Never use Markdown formatting (no `#`, `**`, code fences) in commit messages.
   - **Pull Request Descriptions**: Place comprehensive breakdowns (problem context, architectural rationale, component updates, verification matrix) in the PR description where rich GitHub Flavored Markdown is supported.
5. **Exclude Local Tooling from PRs & Commits**: Never include status, checkboxes, or verification logs for developer-side indexing tools (like `codegraph sync`) in commit messages or PR descriptions.
6. **Language Policy**:
   - All written code, repository artifacts, documentation, and agent task files must be authored in formal **technical English**.
   - Interactive chat dialogue adapts to the user's conversational preference.
