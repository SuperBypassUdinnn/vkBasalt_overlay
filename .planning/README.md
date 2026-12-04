# vkBasalt_overlay Roadmap

## 1. Executive Summary
This directory contains the operational technical plans for vkBasalt_overlay, a Vulkan
implicit layer fork (upstream: DadSchoorse/vkBasalt -> Boux/vkBasalt_overlay) adding an
in-game ImGui overlay, per-app configs, and authoritative XWayland session detection.
All plans are contract-first and verified through `scripts/verify_pipeline.py`.

---

## 2. Plan Catalog & Execution Sequence

```mermaid
graph TD
    P1["01: Foundation, Governance & Session Detection"] --> P2["02: Overlay UX & Effect Lifecycle"]
    P2 --> P3["03: Native Wayland Input Backend"]
```

| Plan | Document | Target Issues | Parent | Primary Stack | Status | Core Objective |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **01** | [`01-architecture-mvp.md`](./01-architecture-mvp.md) | - | - | cpp | Merged | Governance scaffold, verification gates, CI binary build, XWayland session detection. |

---

## 3. Definition of Done (DoD) for Any Change

Before declaring a plan complete and merging:
1. **Build**: release build compiles clean (`ninja -C build-xwayland` or a fresh
   `meson setup --buildtype=release` build dir) with zero new warnings in touched files.
2. **Automated Quality Verification**:
   - Pipeline passes: `python3 scripts/verify_pipeline.py`.
   - Backlog parity verified: `python3 scripts/sync_backlog_status.py --check`.
   - Documentation drift gate passes: `python3 scripts/doc_drift_check.py --check`.
3. **Layer Correctness**:
   - `libvkbasalt-overlay.so` exports `vkBasalt_GetInstanceProcAddr` and
     `vkBasalt_GetDeviceProcAddr`.
   - Generated `vkBasalt-overlay.json` parses as JSON with the correct layer name
     `VK_LAYER_VKBASALT_OVERLAY_post_processing`.
4. **Manual Smoke Test**: effects toggle (Home), overlay GUI (End), config reload (F10)
   verified in a Vulkan application; host game survives effect reload and alt-tab.

---

## 4. Planning Lifecycle & Archiving Governance

### Hybrid Planning Hierarchy
- **Epic & Architectural Roadmaps (`.planning/`)**: High-level technical specifications and cross-cutting plans (`NN-name.md`).
- **Feature Execution Logs (`docs/backlog/features/`)**: Task-level logs (`F-XXX-name.md`) tied to specific issues, linking to parent plans in `.planning/`.

### Plan Lifecycle Statuses
1. `Draft`: Architectural exploration or planning alignment in progress.
2. `Backlog`: Approved plan awaiting implementation priority.
3. `In Progress`: Active development under feature branches.
4. `Merged`: All child issues and pull requests merged into `master`. Retained in root `.planning/` until release.
5. `Archived`: Moved to `.planning/archive/<version>/` upon milestone release.
