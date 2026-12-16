# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and this
project adheres to [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).

`VERSION` and the newest release section below are kept in sync by `tools/release.py` (CI fails if
they drift). While the version is `0.y.z` the public API is not stable.

## [Unreleased]

## [0.1.0-alpha.5] - 2026-12-16

### Added

- **docs:** [ADR-0010](docs/adr/0010-lua-number-types-and-hook-collision.md): on arm64 the engine's `lua_Number` is a double and `lua_Integer` a 64-bit integer (both games, static analysis), and a second hook on an already-hooked function is refused by the loader (InvalidArgument or Unsupported depending on the first hook's patch form; tested under qemu-user), so modules inside one library must share one hook
- **tools:** `analyze_lib.py dump` prints a hex+ASCII view (and optionally a decoded double) of an exported data object or address range, for byte-exact ADR evidence; ELF32 images (armeabi-v7a, x86) are now parsed too
- **tools:** `analyze_lib.py callers` (direct and PLT-stub call sites of an exported function), `gotrefs` (code that loads an exported variable's GOT slot, and the stores through it) and `fieldrefs` (loads/stores at one byte offset), so "who calls/writes/touches X" claims are reproducible with the committed tool (AArch64)
- **docs:** [ADR-0009](docs/adr/0009-stock-lua-surface.md), `tools/lua/survey_engine_lua.lua` and `tools/lua/m_file_tests/`: what Lua can reach in the stock engine (4,731/3,165 Lua and 172/166 native global functions, no bound sprite/area classes, no memory or native-code primitive by name) and that `override/M_*.lua` files imported through the Data Folder are run at start-up with no ini edit or `adb` (rules, limits and error behaviour measured on patched builds; not yet run on an unmodified APK); device-measured on IWD 2.7.3.2 and PST 3.2.2.0
- **docs:** [ADR-0008](docs/adr/0008-engine-embedded-lua.md): the engine embeds Lua 5.2.4 and exports the C API the Lua bridge needs (static analysis plus a run-time check on one device: the state is created after the loader is initialised, and `io`/`os`/`coroutine`/`package` are absent by default)

### Fixed

- **elf:** the GNU hash bucket array address is computed by stepping over the bloom filter in 32-bit words instead of casting an `ElfW(Addr)*` result (CodeQL `cpp/suspicious-pointer-scaling`); behaviour is unchanged

### Security

- **ci:** every GitHub Action is pinned to a full commit SHA (CodeQL `actions/unpinned-tag`); Dependabot keeps the pins current

## [0.1.0-alpha.4] - 2026-12-14

### Added

- **hook:** functions shorter than 16 bytes can always be hooked on AArch64: when the replacement is out of reach of a 4-byte branch the loader maps a veneer page near the target ([ADR-0007](docs/adr/0007-short-function-veneer.md)); no C ABI change

## [0.1.0-alpha.3] - 2026-12-13

### Changed

- Releases no longer attach `libInfinityLoader-<abi>.so` or `SHA256SUMS`: EEex-Android builds the loader from the
  tagged source and is the only place to download from. The release workflow fails if a release has any asset.

## [0.1.0-alpha.2] - 2026-12-11

### Added

- `SECURITY.md` (private vulnerability reporting policy), CodeQL code scanning (`actions`, `python`, `c-cpp`) and issue
  forms plus a pull request template.

### Changed

- `tools/analyze_lib.py` reads the game APKs from `--apk-dir`, else `$GAME_APK_DIR`, else the sibling `../apk` folder
  (the APK folder lives outside both repositories).
- README and every release page now state that this repository is not meant for installing EEex: the loader is
  bundled with the EEex-Android releases.

### Fixed

- Release tooling: pull-request references in generated changelog entries are now clickable links, and a commit
  that already edited `CHANGELOG.md` no longer gets a second, auto-generated entry (the `[0.1.0-alpha.1]` section
  of this file had such duplicates, now removed).
- **hook:** keep PROT_EXEC on code pages while patching them ([#6](https://github.com/4Luke4/InfinityLoader-Android/pull/6))

## [0.1.0-alpha.1] - 2026-12-09

### Added

- Portable NDK core: status-based error handling, masked byte-pattern scanner, ELF dynamic symbol
  table reader, two-tier resolver and the C ABI module registry.
- Hook engine interface with per-architecture backends that report `NotImplemented` until written.
- Reproducible Nix development shell with `hk` git hooks, host unit tests and a 4-ABI Android build
  with structural verification (architecture, exports, 16 KiB alignment, dependencies).
- CI, Conventional Commits enforcement, Dependabot with safe auto-merge, and a two-step SemVer
  release workflow that refuses to publish APK/AAB/OBB files.
- ADR-0001 documenting the hooking mechanism with the facts verified from the game libraries.
- `tools/analyze_lib.py`: reproducible, read-only static analysis of the game libraries (reads them
  from the APK in memory) with unit tests.
- ADR-0002: the `dialog.tlk` override hook target (`CTlkTable::AddTlkFile`), derived from the 2.7.3.2
  libraries and from how PST:EE 3.2.2.0 implements the feature.
- AArch64 inline-hook backend: `B` (4-byte) or `ldr x16/br x16` (16-byte) entry patch, relocating
  trampolines (PC-relative instructions are re-encoded or expanded to absolute sequences), one
  W^X page per trampoline, safety scan of the target function (also refuses stolen
  instructions that use the engine's scratch registers x16/x17); `HookRequest::target_size` and
  `resolve_symbol(..., size)`. Pure relocator in `arm64_insn.h` with golden-encoding and fuzz tests.
- `tools/run_qemu_tests.sh` and a CI step that run the AArch64 tests under qemu-user (`qemu-user`
  added to the dev shell). ADR-0003.
- `tools/analyze_lib.py symbols --mangled`: print raw Itanium names (what `resolve_symbol` needs).

### Changed

- **BREAKING** C ABI version 2: `il_host_info` gains `api`, a service table (`il_api`) with
  `resolve_symbol` and `install_hook`, so clients can use the hook engine without importing more symbols
  (ADR-0004).

[Unreleased]: https://github.com/4Luke4/InfinityLoader-Android/compare/v0.1.0-alpha.5...HEAD
[0.1.0-alpha.5]: https://github.com/4Luke4/InfinityLoader-Android/compare/v0.1.0-alpha.4...v0.1.0-alpha.5
[0.1.0-alpha.4]: https://github.com/4Luke4/InfinityLoader-Android/compare/v0.1.0-alpha.3...v0.1.0-alpha.4
[0.1.0-alpha.3]: https://github.com/4Luke4/InfinityLoader-Android/compare/v0.1.0-alpha.2...v0.1.0-alpha.3
[0.1.0-alpha.2]: https://github.com/4Luke4/InfinityLoader-Android/compare/v0.1.0-alpha.1...v0.1.0-alpha.2
[0.1.0-alpha.1]: https://github.com/4Luke4/InfinityLoader-Android/releases/tag/v0.1.0-alpha.1
