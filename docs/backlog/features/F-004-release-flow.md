# Feature Log: F-004 Release Flow (release/<tag> Branches)

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Issue**: #4
- **Status**: In Review
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

There was no release path: binaries existed only as CI build artifacts, and versions were
implicit. Releases are now cut from `release/<tag>` branches created from `master`;
pushing such a branch builds the binary and publishes a GitHub Release.

## 2. Implementation Checklist

- [x] `.github/workflows/release.yml`: triggered by push to `release/**`; validates the
      branch version against the `VERSION` file, runs doc/backlog parity, release build
      (Arch container), exported-symbol + layer-manifest smoke checks, packages
      `vkbasalt-overlay-<version>-linux64.tar.xz` (`libvkbasalt-overlay.so` +
      `vkBasalt-overlay.json`), publishes GitHub Release `v<version>` with generated
      release notes.
- [x] Release lifecycle documented in `.agents/rules/git-workflow.md` section 4
      (branch naming, `v` tag prefix, mismatch = fail, archiving trigger).
- [x] `AGENTS.md` constraint #2 and README "Development & Governance" updated.
- [x] Regular CI (PRs/pushes to `master`) unchanged.

## 3. Deliberate Decisions

- Branch `release/0.1.0` -> tag `v0.1.0`: the `v` prefix is normalized in the workflow so
  either branch spelling works, but the tag is always `v`-prefixed.
- Version mismatch fails the workflow BEFORE building/publishing — no partial releases.
- Releases publish from the release branch head (`target_commitish: github.sha`); the
  branch is merged/deleted afterwards per `git-workflow.md`.

## 4. Objective Verification Matrix

| Command | Result | Notes |
| :--- | :--- | :--- |
| `python3 scripts/verify_pipeline.py --fast` | PASS | Doc drift + backlog parity |
| `python3 scripts/verify_pipeline.py` | PASS | Full: release build + smoke checks |
| `project-scaffold audit .` | PASS | Governance complete |
| YAML validity | PASS | `.github/workflows/release.yml` parses |
| End-to-end release test | pending | Cut `release/0.1.0` after merge to validate publishing |
