# Contributing

Thank you for helping. This is a **source-available, proprietary** project (see
[LICENSE.md](LICENSE.md)); contributions are accepted under section 6 of that license. Please read this
whole file once: the rules exist because the code runs inside someone else's game process and because
the legal footing of this project is narrow.

## 1. Clean-room rule (most important)

The upstream Windows projects [InfinityLoader](https://github.com/Bubb13/InfinityLoader) and
[EEex](https://github.com/Bubb13/EEex) carry **no license**, which means all rights are reserved by
their author. Therefore:

- **Do not copy, translate, paraphrase or port any upstream source code or comments**, not even a
  helper function. Do not paste upstream code into issues, PRs or AI prompts.
- It is fine to rely on the **public interface** that mods depend on: function *names*, *signatures*
  and documented behaviour of the Lua API (that is what EEex-Android reproduces).
- Everything else is derived from **our own analysis** of the game libraries, recorded in
  [docs/adr/](docs/adr/) with the evidence ("never guess, speculate or hard-code").
- Never commit game files (APK, AAB, OBB, extracted libraries or assets) or signing keys. `hk` and CI
  both reject them, and so does the release workflow.

## 2. Set-up

```sh
git clone git@github.com:4Luke4/InfinityLoader-Android.git && cd InfinityLoader-Android
nix develop            # needs Nix with flakes; installs git hooks (hk) and the commit template
```

> **Nix needs two experimental features.** If a command fails with *experimental Nix feature 'nix-command' is disabled*, either enable them once
> (`mkdir -p ~/.config/nix && echo 'experimental-features = nix-command flakes' >> ~/.config/nix/nix.conf`) or add
> `--extra-experimental-features 'nix-command flakes'` after `nix`.

Tools are never installed globally: if you need a new one, add it to `flake.nix` in its own PR.

## 3. Everyday commands

| Task | Command |
| --- | --- |
| All lint hooks (same as CI) | `nix develop -c hk check --all` |
| Auto-fix formatting | `nix develop -c hk fix --all` |
| Host unit tests | `cmake -S . -B build/host -G Ninja -DIL_BUILD_TESTS=ON && cmake --build build/host && ctest --test-dir build/host --output-on-failure` |
| Tooling tests | `python3 -m unittest discover -s tools/tests -t tools` |
| Android build, all ABIs | `nix develop -c tools/build_android.sh` |

## 4. Commit messages (Conventional Commits 1.0.0)

Format: `<type>(<optional scope>)[!]: <imperative summary>`; the template in `.gitmessage` is
installed by the dev shell. CI (`commitlint.yml`) checks the PR title and every commit; Dependabot is
exempt. Commit types drive the version number (see section 6):

| Type | Meaning | Version effect |
| --- | --- | --- |
| `feat` | new capability | minor |
| `fix`, `perf`, `revert` | bug fix / speed-up / revert | patch |
| `refactor`, `docs`, `style`, `test`, `build`, `ci`, `chore` | no user-visible change | none |
| any type with `!` or a `BREAKING CHANGE:` footer | incompatible change | major (minor while `0.y.z`) |

Keep commits small and reviewable; one logical change each.

## 5. Code standards

- **Comment for the next reverse engineer.** Every source file starts with what it does and *why*;
  non-obvious ISA/ELF/linker details are explained where they are used.
- C++20, `-fno-exceptions -fno-rtti`, return `il::Status`; no hidden allocation on hook paths.
- No magic numbers or addresses: derive them from the ELF/ABI or load them from versioned data files,
  and cite the evidence.
- A stub must fail loudly (`Status::NotImplemented`), never pretend to succeed.
- Add tests for every new pure function; host tests must not need a device.

## 6. Pull requests, versions and releases

1. Branch from `main`, keep CI green, request review from the CODEOWNERS.
2. Keep the PR title Conventional (it becomes the squash-commit subject).
3. User-facing notes: the release script generates changelog entries from Conventional Commit subjects
   (`feat`, `fix`, `perf`, `refactor`, `revert`, breaking changes; a trailing `(#N)` becomes a PR link). If you want
   different wording, add a bullet under `## [Unreleased]` in the **same pull request**. Pull requests are
   squash-merged, so the PR becomes one commit, and a commit that edits `CHANGELOG.md` is treated as already
   documented: it gets **no** generated entry. Hand-written bullets must therefore cover everything user-facing in
   that PR, otherwise it is missing from the release notes.
4. **Releases are automated** (maintainers only): run *Actions → Release* with `mode=prepare`
   (optionally a pre-release series `alpha|beta|rc`). The workflow computes the next
   [SemVer](https://semver.org/spec/v2.0.0.html) number from the commits since the last stable tag,
   updates `VERSION` and `CHANGELOG.md`, and opens a PR. After merging it, run the workflow again with
   `mode=publish`. `tools/release.py check` (also run in CI) fails if `VERSION` and the changelog drift.
5. Releases carry **no downloadable files** (the release workflow fails if they do): EEex-Android builds the loader
   from the tagged commit and ships it. Never add APK/AAB/OBB or any binary.

## 7. Dependencies and Dependabot

Dependabot proposes GitHub Actions and Nix flake updates weekly, waiting 3 days after each release.
`dependabot-automerge.yml` merges a PR automatically **only if** every check is green **and** the
Dependabot commit message carries `update-type: version-update:semver-patch` or `semver-minor` for every
dependency. Majors, PRs without that metadata (we have not verified that `flake.lock` bumps carry it, so
assume they do not and expect to merge them by hand), and PRs labelled `no-automerge` wait for a human.
hk and its schema are pinned together: when a flake bump changes hk, update both package URLs in
`hk.pkl` (CI's *hk binary matches the schema* step says so).

- To **pin** something (stop Dependabot proposing it), add an `ignore:` entry for it in
  `.github/dependabot.yml` with a comment saying why and when to revisit.
- To keep one specific PR out of auto-merge, add the `no-automerge` label.
- The Android NDK / build-tools versions are pinned in `flake.nix` and bumped by hand.

## 8. Reporting problems

Use the issue forms (*Issues → New issue*), which ask for: game + version, device + Android version + ABI, `adb logcat -s InfinityLoader`
output. Do not attach game files.

**Security problems are different:** never report them in a public issue. Follow [SECURITY.md](SECURITY.md).
