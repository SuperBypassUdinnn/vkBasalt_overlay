---
name: feature-dev-workflow
description: Build features contract-first from backlog issue to verified Pull Request for vkBasalt_overlay.
---

# Feature Development Workflow (vkBasalt_overlay)

- **Target Stacks**: `cpp`

## Trigger Keywords
`new feature`, `feature`, `implementation`, `overlay`, `effect`, `session detection`, `input`, `config profile`, `bugfix`, `crash`

---

## Workflow Summary

| Step | Action | Artifacts |
| :--- | :--- | :--- |
| **-2** | **Backlog Overview** — Run `python3 scripts/sync_backlog_status.py --check`, inspect open issues and `.planning/README.md` before planning anything. | Compact status summary |
| **-1** | **Issue & Log** — Match or create the GitHub issue; create `docs/backlog/features/F-XXX-name.md` linked to the issue and its parent plan in `.planning/`. | Initialized feature log |
| **0** | **Branch & Assign** — Create the branch `feature/F-XXX-name` from `master` BEFORE any commit (see `.agents/rules/git-workflow.md`). | Git branch |
| **1** | **Design Contract** — For layer-contract changes (intercepts, session detection, config keys), update `docs/ARCHITECTURE.md` and `CODING_STANDARDS.md` first; commit docs together with code. | Updated contracts |
| **2** | **Implementation** — Implement with Architecture Headers, `globalLock` discipline for maps, and graceful degradation for the host game. | Clean source files |
| **3** | **Verification** — Run `python3 scripts/verify_pipeline.py` (full mode builds the layer and smoke-checks symbols/manifest) and the manual smoke matrix from the DoD. | Green pipeline + manual notes in the feature log |
| **4** | **Review Gate & PR** — Run the two-axis `code-review` gate (Standards against `CODING_STANDARDS.md` + `.agents/rules/`; Spec against plan, feature log, and issue), resolve blocking findings, push the branch, open the PR against `master` (GFM template), wait for CI, merge, and comment on the issue. | Clean review, merged PR, closed issue |

---

## Agent Invariants
1. **Backlog Overview First**: Always verify parity (`python3 scripts/sync_backlog_status.py --check`) before planning changes.
2. **Issue + PR Flow**: Never commit behavioral changes directly to `master`; they travel issue -> branch -> PR (`.agents/rules/git-workflow.md`).
3. **EffectRegistry First**: Effects/overlay/config changes read and write `EffectRegistry` — never the parsed config at runtime (`docs/ARCHITECTURE.md` section 4).
4. **Architecture Headers**: Every non-trivial file must begin with `Purpose`, `Data & Logic Flow`, and `Key Components`.
5. **Goal-Driven Verification**: Never claim a task is complete without running `python3 scripts/verify_pipeline.py` and the manual smoke test.
6. **Pre-Commit Code Review**: Never commit implementation or technical contract changes before passing the two-axis `code-review` gate.
