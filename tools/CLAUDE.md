# tools/ - automation

- `release.py`: SemVer + Conventional Commits + Keep a Changelog logic. stdlib only. All rules are unit
  tested in `tests/test_release.py`; change both together. It prints `::error` annotations for CI.
- `commitlint.py`: Conventional Commits validator (CI + local). Keep its type list in sync with
  `.gitmessage` and `CONTRIBUTING.md`.
- `build_android.sh` / `verify_android_lib.sh`: 4-ABI build and structural verification. Failing checks
  must say *which* property failed.
- `check_no_binaries.sh`: hk hook that blocks game/binary artifacts.
- Shell scripts must pass `shellcheck`; Python must pass `ruff` (config in `ruff.toml`).
