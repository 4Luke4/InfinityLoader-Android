# tools/ - automation

- `release.py`: SemVer + Conventional Commits + Keep a Changelog logic. stdlib only. All rules are unit
  tested in `tests/test_release.py`; change both together. It prints `::error` annotations for CI.
- `commitlint.py`: Conventional Commits validator (CI + local). Keep its type list in sync with
  `.gitmessage` and `CONTRIBUTING.md`.
- `analyze_lib.py`: read-only RE helper (symbols / strings / relocs / AArch64 xrefs / disasm / dump / callers / gotrefs / fieldrefs; `dump`, `strings` and the others also read the 32-bit ABIs, the three scans are AArch64 only) that reads the library from
  the APK into a memfd. APKs are found via `--apk-dir`, `$GAME_APK_DIR`, or the workspace default `../apk` (outside both repos). Every address quoted in an ADR must be reproducible with it; tests in
  `tests/test_analyze_lib.py` use a synthetic ELF.
- `lua/survey_engine_lua.lua`: read-only Lua diagnostic run through the engine's Cucumber mode (steps in its header; ADR-0009). Lua 5.2 only, calls nothing from the game's bindings.
- `build_android.sh` / `verify_android_lib.sh`: 4-ABI build and structural verification. Failing checks
  must say *which* property failed.
- `run_qemu_tests.sh`: cross-builds the AArch64 tests (static, android-29) and runs them under
  `qemu-aarch64`; used by CI and runnable locally in the dev shell.
- `check_no_binaries.sh`: hk hook that blocks game/binary artifacts. `check_hk_version.sh`: CI guard that `hk.pkl`'s pinned schema equals the hk binary.
- Shell scripts must pass `shellcheck`; Python must pass `ruff` (config in `ruff.toml`).
