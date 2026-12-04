# Feature Log: F-001 Repository Governance & CI

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Status**: Merged
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

The fork had no governance contract, no verification pipeline, and no CI: builds were
manual and undocumented, and there was no drift gate between code and architecture docs.

## 2. Implementation Checklist

- [x] Scaffolded governance artifacts (`AGENTS.md`, `CODING_STANDARDS.md`, `.agents/`,
      `.planning/`, `docs/contracts/`).
- [x] Merged repository-specific guidance from `CLAUDE.md` into `AGENTS.md`;
      `CLAUDE.md` is now a symlink to `AGENTS.md`.
- [x] Extended `scripts/verify_pipeline.py` with a Meson/Ninja build gate and exported
      symbol smoke checks; wired `.githooks/pre-commit`.
- [x] Added `.github/workflows/ci.yml` on `master`: verification pipeline + release
      binary build with artifact upload (Arch Linux container for build parity).
- [x] Removed non-applicable scaffold stubs (`docs/api/` — no HTTP API in a Vulkan layer).

## 3. Objective Verification Matrix

| Command | Result | Notes |
| :--- | :--- | :--- |
| `python3 scripts/verify_pipeline.py` | PASS | Doc drift + backlog parity + release build + symbol smoke checks |
| `python3 scripts/sync_backlog_status.py --check` | PASS | Plans registered, no orphans |
| `project-scaffold audit .` | PASS | Governance artifacts complete |
