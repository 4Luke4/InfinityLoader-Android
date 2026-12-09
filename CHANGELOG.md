# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and this
project adheres to [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).

`VERSION` and the newest release section below are kept in sync by `tools/release.py` (CI fails if
they drift). While the version is `0.y.z` the public API is not stable.

## [Unreleased]

### Added

- Portable NDK core: status-based error handling, masked byte-pattern scanner, ELF dynamic symbol
  table reader, two-tier resolver and the C ABI module registry.
- Hook engine interface with per-architecture backends that report `NotImplemented` until written.
- Reproducible Nix development shell with `hk` git hooks, host unit tests and a 4-ABI Android build
  with structural verification (architecture, exports, 16 KiB alignment, dependencies).
- CI, Conventional Commits enforcement, Dependabot with safe auto-merge, and a two-step SemVer
  release workflow that refuses to publish APK/AAB/OBB files.
- ADR-0001 documenting the hooking mechanism with the facts verified from the game libraries.

[Unreleased]: https://github.com/4Luke4/InfinityLoader-Android/compare/9a2a269...HEAD
