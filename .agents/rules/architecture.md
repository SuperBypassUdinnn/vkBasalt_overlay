# Architecture & Coding Rules — vkBasalt_overlay

Canonical system rules for code quality, architectural consistency, and agent discipline.

- **Mode**: `standalone`
- **Active Stacks**: `cpp`
- **Database**: `none`
- **Infrastructure**: `none`

---

## 1. Karpathy Behavioral Invariants (MANDATORY)

Every AI worker and human contributor must adhere to these 4 principles:
1. **Think Before Coding**: Explicitly surface assumptions, inspect the codebase before asking questions, and state trade-offs.
2. **Simplicity First (KISS & YAGNI)**: Implement the minimum code that solves the problem. Never introduce speculative abstractions, unrequested features, or unnecessary indirection.
3. **Surgical Changes**: Restrict code edits strictly to target symbols. Never modify adjacent lines, reformat untouched code, or refactor unrelated files.
4. **Goal-Driven Execution**: Define objective verification commands before applying changes and iterate until all checks pass.

---

## 2. File Hygiene & Architecture Headers

1. **Top-of-File Architecture Header**: Every non-trivial source file must begin with an architectural header comment detailing:
   - `Purpose`: Why the file exists and its primary responsibility.
   - `Data & Logic Flow`: High-level summary of inputs, processing pipeline, and outputs.
   - `Key Components`: Primary structs, classes, handlers, or services.
2. **Visual Breathing Room**: Maintain 2 blank lines between major functions, classes, structs, endpoint handlers, and distinct logic sections.

---

## 3. Vulkan Layer Contracts

1. **EffectRegistry Single Source of Truth**: effect parameter values are read from
   `EffectRegistry` at runtime — never from the parsed config file. The UI mutates the
   registry in place; saving serializes registry values back to disk. See
   `docs/ARCHITECTURE.md` section 4.
2. **Layer Intercept Contract**: interception points and their responsibilities are
   cataloged in `docs/ARCHITECTURE.md` section 3. New intercepts must forward through the
   stored dispatch tables and handle a missing next-stage function with
   `VK_ERROR_EXTENSION_NOT_PRESENT`.
3. **Session Detection Contract**: `SurfaceKind` evidence from surface creation intercepts
   is authoritative; environment variables are a fallback before any surface exists.
   Input backends consult `session_detector`, never raw `getenv`.
4. **Graceful Degradation**: any failing effect/shader/input backend degrades to an error
   entry in the overlay debug window; the host game must keep running.
5. **Upstream Attribution**: user-facing changes must keep the fork chain
   (DadSchoorse/vkBasalt -> Boux/vkBasalt_overlay -> this fork) documented in `README.md`.
