## Summary
Brief explanation of WHY this change was made and the high-level solution.

## Tracking
- Closes #
- Parent Plan: `.planning/NN-name.md`
- Feature Log: `docs/backlog/features/F-XXX-name.md`
- Branch: `feature/F-XXX-name` (from `master`)

## Architectural Rationale & Trade-offs
Explain key decisions, patterns selected, and any discarded alternatives. Reference the
governing sections in `docs/ARCHITECTURE.md` (layer contract, EffectRegistry, session
detection).

## Component Changes
- `path/to/component`: Specific updates made.

## Verification Matrix
| Check | Command | Result |
| :--- | :--- | :--- |
| Verification pipeline (full: build + smoke checks) | `python3 scripts/verify_pipeline.py` | PASS |
| Backlog parity | `python3 scripts/sync_backlog_status.py --check` | PASS |
| Documentation drift gate | `python3 scripts/doc_drift_check.py --check` | PASS |
| Governance audit | `project-scaffold audit .` | PASS |
| Manual smoke test | effects toggle (Home), overlay (End), reload (F10), alt-tab | PASS |

## CI
- CI builds the release binary in an Arch Linux container and publishes
  `libvkbasalt-overlay.so` + the generated layer JSON as a build artifact.
- Confirm the `CI Quality Gate` run is green before merging.

## Checklist
- [ ] Two-axis `code-review` gate passed (Standards against `CODING_STANDARDS.md` + `.agents/rules/`; Spec against plan + feature log + issue).
- [ ] Non-trivial code files include Architecture Headers (Purpose / Data & Logic Flow / Key Components).
- [ ] Governing documentation updated in the same commit (doc drift gate enforces this).
- [ ] Upstream attribution preserved (fork chain: DadSchoorse/vkBasalt -> Boux/vkBasalt_overlay -> this fork).
- [ ] Commit messages follow concise plain-text Conventional Commits.
