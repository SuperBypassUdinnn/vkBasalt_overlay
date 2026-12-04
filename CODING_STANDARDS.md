# Coding Standards — vkBasalt_overlay

Canonical repository coding standards evaluated during the `code-review` **Standards** axis and human code review.

- **Mode**: `standalone`
- **Active Stacks**: `cpp` (C11 / C++20, Meson + Ninja, Vulkan implicit layer)

## Scope and Non-Duplication Rule

- Reserve this document for **judgement calls**, cross-file consistency, architectural conventions, and explicit overrides that automated tools cannot verify.
- Do **not** duplicate mechanical formatting, import-order, or syntax rules already enforced by `scripts/verify_pipeline.py` and stack linters. If a recurring mistake can be caught deterministically, add a linter rule or CI check instead of prose here.

## Cross-Stack Standards

### 1. Naming and Intent
- Name functions, types, and files after the Vulkan/domain concept they represent (`LogicalSwapchain`, `FakeSwapchain`, `SessionDetector`).
- Keep the upstream vocabulary: "fake images" are intermediate effect targets, not debugging aids.

### 2. Module Boundaries and Dependencies
- Respect the boundaries in `docs/ARCHITECTURE.md`: `basalt.cpp` (layer entry) -> dispatch -> effects/overlay/input/session.
- X11-dependent translation units (`keyboard_input_x11.cpp`, `mouse_input.cpp`, `input_blocker.cpp`, `x11_hook.cpp`) must stay in their isolated static libraries; never include X11 headers from other translation units.
- New subsystems must not read raw environment variables for session decisions; consult `session_detector` instead.

### 3. Error Handling and Observability
- A failing effect, shader, or input backend must degrade gracefully (error entry in the overlay debug window, feature disabled) — it must never terminate the host game.
- Use `Logger::debug/info/warn/err`; one concise message per decision point, no `std::cerr`/`printf` in layer code.
- Never swallow Vulkan return codes: check and log `VkResult` at every interception point.

### 4. Testing Expectations
- No unit test harness exists (Vulkan layer); verification is build + symbol smoke checks (`scripts/verify_pipeline.py`) plus manual in-game testing.
- Behavioral changes to effects/overlay require a manual verification note in the feature log (`docs/backlog/features/F-XXX-*.md`): game tested, keybinds used, effect reload path exercised.

### 5. Change Discipline and Scope
- Keep changes surgical and scoped to the task; avoid speculative abstractions (KISS/YAGNI).
- Do not mix unrelated formatting sweeps or refactors into feature or bugfix commits.

## Stack-Specific Standards (cpp / Vulkan layer)

1. **EffectRegistry is the single source of truth** for effect parameters at runtime. Config is parsed once at startup; the UI reads/writes the registry in place; effects read from the registry — never from `pConfig` at runtime. See `docs/ARCHITECTURE.md` section 4.
2. **Thread safety**: all access to `instanceDispatchMap`, `deviceMap`, and `swapchainMap` happens under `globalLock` (`scoped_lock`). New global maps follow the same rule.
3. **Dispatch discipline**: intercepted functions forward through the stored dispatch tables (`instanceDispatchMap[GetKey(instance)]...`); a missing next-stage function returns `VK_ERROR_EXTENSION_NOT_PRESENT`, never a null call.
4. **Format handling**: always consider SRGB vs UNORM variants via `src/format.cpp` helpers when creating images/views.
5. **Code style**: flat control flow with early returns/guard clauses over nested ifs; keep 2 blank lines between major functions/classes; no decorative icons in code or comments.
6. **Session detection contract**: surface evidence (`SurfaceKind`) is authoritative; environment variables are a fallback only before any surface exists. Input backends must not duplicate env parsing.
7. **Architecture headers**: every non-trivial source file starts with a header comment (Purpose / Data & Logic Flow / Key Components) per `.agents/rules/architecture.md`.

## Fowler Smell Baseline Overrides

`code-review` applies a Fowler code-smell baseline heuristic by default. Document deliberate repository patterns here when a smell warning should be suppressed:

| Smell | Permitted Context / Rationale |
| :--- | :--- |
| Large class / long function | `src/basalt.cpp` is the upstream layer entry point; splitting it is desirable long-term but must happen in a dedicated refactor, not opportunistically. |
| Switch statements | Dispatch and effect-kind switches mirror Vulkan enums; table-driven rewrites are only worthwhile when the enum set changes. |
| Data clumps (Vk*Info structs) | Vulkan API shapes these structs; do not abstract them away. |
