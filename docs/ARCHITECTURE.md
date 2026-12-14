# Architecture

InfinityLoader-Android is one shared library, `libInfinityLoader.so`, that the patcher makes the game
load. This document describes the layers; the reasoning behind the mechanism is in
[ADR-0001](adr/0001-hooking-mechanism.md). Status of each layer is stated honestly in the table.

```
 game process (patched APK)
 ┌────────────────────────────────────────────────────────────────────┐
 │ libBaldursGate.so  ──DT_NEEDED──▶  libInfinityLoader.so            │
 │   (engine)                          │ constructor → il_loader_start │
 │                                     ▼                              │
 │        ┌──────────── il_register_module (C ABI) ◀── EEex-Android   │
 │        │                                                           │
 │   Resolver ──▶ ElfSymbolTable (tier 1)  /  Pattern scan (tier 2)   │
 │        │                                                           │
 │        ▼                                                           │
 │   Hook engine ── per-ISA backend (AArch64 / ARM / x86 / x86_64)    │
 └────────────────────────────────────────────────────────────────────┘
```

| Layer | Files | Status |
| --- | --- | --- |
| Status / logging | `status.h`, `log.h` | implemented, unit-tested |
| Pattern parse + scan | `pattern.h` | implemented, unit-tested |
| ELF dynamic symbol reader (`DT_HASH` + `DT_GNU_HASH`) | `elf_symbols.h` | implemented, tested against a real mapped image |
| Resolver (module lookup, symbol, unique pattern) | `resolver.h` | implemented, tested against libc on the host; **not yet run against the game** |
| Module registry / C ABI | `loader.h` | implemented, unit-tested |
| Client service table (`il_api`: resolve + hook, ABI 2) | `loader.h`, `loader_api.cpp` | implemented, host + qemu tested (ADR-0004) |
| Hook engine front-end | `hook.h` | argument validation implemented |
| AArch64 instruction relocator | `arm64_insn.h` | implemented, unit-tested on every host (golden encodings + fuzz) |
| Veneer placement, page creation + `/proc/self/maps` reader | `veneer_placement.h`, `veneer_page.h`, `proc_maps.h` | implemented, unit-tested on every host (placement arithmetic, retry loop with an injected mapper, chunk-boundary parsing) |
| Hook backend: AArch64 | `hook_backend_aarch64.cpp` | implemented (targets of 4..15 bytes get a veneer when the replacement is out of `b` reach, [ADR-0007](adr/0007-short-function-veneer.md), qemu-tested; device-tested on one tablet with IWD 2.7.3.2 and PST 3.2.2.0); run under qemu-user in CI ([ADR-0003](adr/0003-aarch64-hook-backend.md)); verified on one device (BG:EE 2.7.3.2, [ADR-0005](adr/0005-keep-exec-while-patching.md)); other games/ROMs pending |
| Hook backends: ARMv7, x86, x86_64 | `hook_backend_*.cpp` | **not implemented** (`Status::NotImplemented`) |
| Lua bridge | - | not started (lives in EEex-Android, see ADR-0001 §4); target VM identified as the engine's own Lua 5.2.4 ([ADR-0008](adr/0008-engine-embedded-lua.md)); state creation and default libraries confirmed on one device (IWD 2.7.3.2, PST 3.2.2.0) |

## Error handling

No exceptions and no RTTI: every fallible call returns `il::Status` (see `status.h` for why).

## Build and test

- Android: `nix develop -c tools/build_android.sh [abi...]` builds and structurally verifies the library.
- AArch64 hook tests: `nix develop -c tools/run_qemu_tests.sh` cross-builds them with the NDK (static) and
  runs them under `qemu-aarch64`.
- Host: `cmake -S . -B build/host -G Ninja -DIL_BUILD_TESTS=ON && cmake --build build/host && ctest --test-dir build/host`.
  The tests run the real ELF reader against the test executable and libc, so they exercise the same code
  that will later read the game library.
