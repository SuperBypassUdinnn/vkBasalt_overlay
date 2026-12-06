# Git Workflow Rules — vkBasalt_overlay

How changes travel from report to `master`. These rules are mandatory for AI agents and
human contributors.

## 1. Issue + Pull Request Lifecycle

Every change lands through this sequence:

```text
Issue (#N) -> Feature Log (F-XXX) -> Branch (feature/F-XXX-name)
           -> Commit(s) -> Pull Request -> CI green -> Merge to master -> Issue closes
```

1. **Issue first**: every behavioral change starts as a GitHub issue (bug report or
   feature request). Trivial typo/doc fixes may skip the issue but still go through a PR.
2. **Feature log**: implementers create `docs/backlog/features/F-XXX-name.md` linked to
   the issue and its parent plan in `.planning/`.
3. **Branch before commit**: create the feature branch BEFORE staging or committing
   (`feature/F-XXX-name` from `master`). A commit that lands on `master` by mistake is
   recovered with `git branch <feature> HEAD && git reset --hard origin/master`, then
   continued on the branch.
4. **Pull request**: open the PR against `master` with the rich GFM template; the body
   must link the issue (`Closes #N`) and the feature log. CI must be green before merge.
5. **Issue status comments**: when an issue changes status (in progress, in review,
   blocked, closed), post a short comment explaining the reason or outcome.
6. **Merge**: merge (not rebase) so the PR number and CI run stay attached to history;
   delete the branch after merge; sync local `master` with
   `git checkout master && git pull --ff-only`.

## 2. Commit Discipline

- Conventional Commits, concise plain text (`<type>(<scope>): <subject>`), with a brief
  1-3 line WHY. No Markdown syntax in commit messages.
- Never mix unrelated formatting or refactor sweeps into a change.
- Never include local tooling status (indexers, local verification logs) in commits or
  PR descriptions.
- The `.githooks/pre-commit` pipeline (doc drift + backlog parity) must pass; bypassing
  with `--no-verify` is reserved for emergencies and must be called out in the PR.

## 3. Review Gate

- Implementation changes (source, scripts, hooks, CI workflows, runtime configuration)
  and technical contract documents require the two-axis `code-review` gate before the
  commit is created: **Standards** against `CODING_STANDARDS.md` + `.agents/rules/`,
  **Spec** against the plan, feature log, and issue. Blocking findings must be resolved.
- Lightweight prose documentation (READMEs, notes, plans) is review-free.

## 4. Release Lifecycle (`release/<tag>` Branches)

Releases are cut from `release/<tag>` branches created from `master` — never by tagging
`master` directly:

```text
VERSION bump on master (via PR)
    -> git checkout -b release/<version> master && git push origin release/<version>
    -> Release workflow (.github/workflows/release.yml):
         validates branch == VERSION
         -> release build + layer smoke checks
         -> publishes GitHub Release v<version> with the binary tarball
    -> merge/delete the release branch after the release is published
```

Rules:

1. The version in the branch name must equal the `VERSION` file (`release/0.1.0` with
   `VERSION=0.1.0`); a mismatch fails the workflow before anything is published.
2. The published tag is `v<version>` (e.g. `v0.1.0`); release notes are generated from
   merged PRs, so keep PR titles meaningful.
3. Regular CI (verification + binary build on PRs/pushes to `master`) is unaffected;
   release branches do not re-trigger it. The CI quality gate runs three jobs:
   docs/backlog verification, blocking cppcheck dead-code analysis (via the
   compile database, full build dependencies required for meson setup), and
   the Arch Linux build with layer smoke checks. The
   container jobs init the pacman keyring and exclude `archlinux-keyring` from
   the upgrade (its post-install scriptlet needs a secret key the container
   does not have). The build job uploads its layer artifact on pull requests
   only - master pushes validate the merged state, while the published binary
   comes from the release workflow. cppcheck suppressions live in
   `.cppcheck-suppressions` (vendored imgui/reshade/stb trees, hook-interposed
   unusedFunction, and two documented false positives).
4. When a release is cut, archive plans marked `Merged` into
   `.planning/archive/<version>/` per the archiving trigger in `AGENTS.md`.

