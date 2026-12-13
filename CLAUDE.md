# CLAUDE.md - InfinityLoader-Android (index)

Native Android loader/hook engine (`libInfinityLoader.so`) for Beamdog's Enhanced Edition games.
This file is the **index**: read it first, then the nested `CLAUDE.md` of the directory you touch.

## Non-negotiable rules

1. **Never guess, speculate or hard-code.** Every fact about the game libraries must come from
   inspecting them, and be recorded with evidence in `docs/adr/`. Mark anything unverified *pending*.
2. **Clean-room.** Never copy or paraphrase upstream InfinityLoader/EEex code (no license). Only
   public Lua API names/signatures may be reproduced. See `CONTRIBUTING.md` §1.
3. **No game files in git.** Game APKs used for analysis live outside both repos (workspace `../apk`, or `--apk-dir` / `$GAME_APK_DIR`). Never commit/release APK, AAB,
   OBB, game `.so`s or keys. Read APKs in memory (e.g. `os.memfd_create` + `readelf`) rather than
   extracting them to disk.
4. **Stubs fail loudly:** `Status::NotImplemented`, never a fake success.
5. **Educational comments in every source file** (what + why; ISA/ELF details explained).
6. Conventional Commits; run `nix develop -c hk check --all` before committing.
7. Tools come from `flake.nix` only; ask the user before adding anything else.

## Index

| Path | Read when | Nested guide |
| --- | --- | --- |
| `include/infinityloader/` | changing public API / C ABI | [include/CLAUDE.md](include/CLAUDE.md) |
| `src/` | changing implementation | [src/CLAUDE.md](src/CLAUDE.md) |
| `tests/` | adding/running host tests | [tests/CLAUDE.md](tests/CLAUDE.md) |
| `tools/` | release, lint, build scripts | [tools/CLAUDE.md](tools/CLAUDE.md) |
| `docs/` | decisions and architecture | [docs/CLAUDE.md](docs/CLAUDE.md) |
| `.github/` | workflows, Dependabot | [.github/CLAUDE.md](.github/CLAUDE.md) |

Other key files: `README.md`, `SECURITY.md`, `ROADMAP.md`, `CHANGELOG.md` (Keep a Changelog), `VERSION`,
`flake.nix`, `hk.pkl`, `CMakeLists.txt`.

## Quick commands

(If `nix` says the `nix-command` feature is disabled, add `--extra-experimental-features 'nix-command flakes'` after `nix`; see CONTRIBUTING.)

```sh
nix develop -c hk check --all                 # lint (same as CI)
nix develop -c tools/build_android.sh         # 4-ABI NDK build + verification
nix develop -c tools/run_qemu_tests.sh #  AArch64 relocator/hook tests under qemu-user
nix develop -c python3 -m unittest discover -s tools/tests -t tools
```
