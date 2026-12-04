# Feature Log: F-003 Issue + Pull Request Workflow

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Issue**: #1
- **Status**: Merged (PR #2)
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

Changes landed directly on `master` with no issue tracking and no PR review step. This
fork now adopts the full issue + pull request lifecycle so every behavioral change is
traceable from report to merge.

## 2. Implementation Checklist

- [x] GitHub issue templates: `bug_report.yml` (component/session/logs/environment),
      `feature_request.yml` (ties accepted requests to plans and F-XXX logs),
      `config.yml` (blank issues disabled, upstream contact links).
- [x] PR template rewritten: tracking links (issue/plan/log/branch), verification matrix
      incl. manual smoke test, CI artifact note, fork-chain attribution checklist.
- [x] New rule `.agents/rules/git-workflow.md` (lifecycle, branch-before-commit, commit
      discipline, review gate); cataloged in `.agents/rules/README.md`.
- [x] `feature-dev-workflow` skill aligned to the issue -> branch -> PR flow; stale
      OpenAPI/database steps removed.
- [x] `AGENTS.md` gains the workflow clause (Git & Operational Constraints #2).
- [x] CI contract extended to `.github/**` in `docs/contracts/doc-contracts.json`.
- [x] Repo setting `has_issues` enabled (forks disable it by default).

## 3. Objective Verification Matrix

| Command | Result | Notes |
| :--- | :--- | :--- |
| `python3 scripts/verify_pipeline.py` | PASS | Fast + full (build + smoke checks) |
| `python3 scripts/sync_backlog_status.py --check` | PASS | Plans registered, no orphans |
| `project-scaffold audit .` | PASS | Governance artifacts complete |

This change lands through the flow it introduces: issue #1 -> branch
`feature/F-003-issue-pr-workflow` -> PR -> CI -> merge.
