# .github/ - CI, Dependabot, release

- Every job has `timeout-minutes`; PR runs are cancelled when superseded; the heavy NDK job is skipped
  for documentation-only changes. `ci-ok` is the single required check.
- Toolchain comes from the Nix composite action `actions/setup-nix` (one place for caching policy).
- Failures must carry actionable annotations (`::error title=...::how to reproduce`), never a bare exit code.
- `release.yml` is two-step (prepare PR, then publish) and must keep the guard that fails when the release has
  any asset: releases carry no binaries (EEex-Android builds the loader from the tag). Never add upload steps that publish binaries as CI artifacts either.
- Dependabot: ecosystems must exist in GitHub's official supported list; pinned deps go in `ignore:`.
- Actions are pinned to full commit SHAs with a `# vX.Y.Z` comment (CodeQL `actions/unpinned-tag`); Dependabot still updates them, only `ignore:` entries are frozen.
- Run `actionlint` (via `hk check --all`) after any workflow change.
- `codeql.yml`: advanced CodeQL setup (actions + python without a build, c-cpp via the real arm64-v8a NDK build under
  Nix). Code-scanning *default setup* must stay off or uploads are rejected. When CI is green but CodeQL c-cpp reports
  "no source code seen", the compiler was not traced: fix the build step, do not weaken the analysis.
  The ruleset requires the `Analyze (c-cpp)` check, so the `pull_request` trigger must never have a path filter
  (a filtered-out workflow never reports the check and the PR stays BLOCKED).
  `dependabot-automerge.yml` lists `CodeQL` in its `workflow_run` trigger so the last workflow to finish merges.
- `ISSUE_TEMPLATE/` (bug report + feature request forms, `config.yml` disables blank issues and routes security reports to the private form) and
  `PULL_REQUEST_TEMPLATE.md` (Conventional-title reminder, verification, clean-room checklist). Keep the dropdown of game builds in
  sync with `README.md` / `tools/games.json`.
