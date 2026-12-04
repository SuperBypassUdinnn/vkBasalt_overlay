# Plan 01: Foundation, Governance & Session Detection

- **Status**: Merged
- **Primary Stack**: cpp (C11 / C++20, Meson + Ninja)

## 1. Context & Objectives

Establish the baseline governance, verification pipeline, and CI binary build for this
fork, and land the XWayland session-detection patch so input backends stop trusting
environment variables alone.

## 2. Architectural Boundaries & Decisions

- Governance artifacts live at the repo root (`AGENTS.md`, `CODING_STANDARDS.md`);
  `CLAUDE.md` is a symlink to `AGENTS.md` to prevent configuration drift.
- Session detection becomes a contract in `src/session_detector.{hpp,cpp}`: surface
  evidence (`SurfaceKind` from `vkCreateWaylandSurfaceKHR` / `vkCreateXlibSurfaceKHR` /
  `vkCreateXcbSurfaceKHR` intercepts) is authoritative; environment detection is the
  fallback before any surface exists.
- Verification is build-based (no unit harness for a Vulkan layer): release compile +
  exported-symbol smoke check + layer JSON validity, wrapped in
  `scripts/verify_pipeline.py` and mirrored by `.github/workflows/ci.yml`.

## 3. Implementation Steps

- [x] Task 1: Scaffold governance (AGENTS.md, CODING_STANDARDS.md, .agents/, .planning/, docs/).
- [x] Task 2: Verification pipeline with build gate; pre-commit hooks via `.githooks/`.
- [x] Task 3: CI workflow on `master` running the pipeline and building the binary artifact.
- [x] Task 4: Port XWayland session detection (fork B patch) into `src/basalt.cpp` +
  `src/session_detector.*`; wire input backends to `session_detector`.

## 4. Verification Gate

```bash
python3 scripts/verify_pipeline.py
python3 scripts/sync_backlog_status.py --check
project-scaffold audit .
```
