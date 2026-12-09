# .github/ - CI, Dependabot, release

- Every job has `timeout-minutes`; PR runs are cancelled when superseded; the heavy NDK job is skipped
  for documentation-only changes. `ci-ok` is the single required check.
- Toolchain comes from the Nix composite action `actions/setup-nix` (one place for caching policy).
- Failures must carry actionable annotations (`::error title=...::how to reproduce`), never a bare exit code.
- `release.yml` is two-step (prepare PR, then publish) and must keep the asset guard that rejects
  APK/AAB/OBB. Never add upload steps that publish binaries as CI artifacts either.
- Dependabot: ecosystems must exist in GitHub's official supported list; pinned deps go in `ignore:`.
- Run `actionlint` (via `hk check --all`) after any workflow change.
