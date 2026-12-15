# Roadmap

Status legend: ✅ done · 🚧 in progress · ⬜ planned · ❓ needs verification first.
Nothing below is promised for a date. Every ❓ item is a fact that must be checked on a real device or
against the game libraries before dependent work starts (this project does not guess).

## Foundation (this repository)

- ✅ Reproducible Nix dev shell, `hk` hooks, CI, release automation, Dependabot.
- ✅ Resolver core: pattern scanner, ELF dynamic symbol reader, module lookup, host unit tests.
- ✅ Build for all four ABIs with structural verification.

## Milestone 1 - first code running inside the game

1. 🚧 Confirm the loader is picked up through a `DT_NEEDED` patch on a real device for all five games,
   and that the games still start after re-signing (Play licensing is present, see ADR-0001). ✅ BG:EE
   2.7.3.2 on one arm64 phone: loader and EEex load, Play licensing answers, the game reaches its main menu
   (ADR-0005). ❓ BG2, IWD, SoD, PST and other devices.
2. ⬜ Logcat-only "hello" module proving the constructor runs before the engine initialises.
3. 🚧 Run the resolver against the real `libBaldursGate.so` of every game: report which candidate hook
   targets are exported (tier 1) and which need patterns (tier 2). First result: the `dialog.tlk` target
   `CTlkTable::AddTlkFile` is exported on all four ABIs (ADR-0002); the four 2.7.3.2 games share one
   byte-identical library per ABI.

- 🚧 External mouse and keyboard ([ADR-0006](docs/adr/0006-external-mouse-keyboard.md)): on one device (OnePlus Pad 3,
   Android 16, IWD 2.7.3.2 and PST 3.2.2.0) Android delivers correct mouse events, but `CChitin::IsTouchUI()` is
   hard-wired to 1 in both builds and gates world hover/edge-scroll. ✅ The `IsTouchUI()` replacement (EEex-Android ADR-0003) enables edge scroll and hover on IWD 2.7.3.2. ✅ The Android arrow, the right-button drag and the left selection box were fixed in EEex-Android (ADR-0004; needs a Java edit in the patcher). ❓ PST confirmed on the same tablet; BG/BG2/SoD untested. ✅ Loader-side support for hooks on functions shorter than 16 bytes ([ADR-0007](docs/adr/0007-short-function-veneer.md)): ✅ implemented, host- and qemu-tested, ✅ device-tested on one tablet (IWD 2.7.3.2 and PST 3.2.2.0; ADR-0007 facts 6-16); ❓ BG/BG2/SoD and other devices. ✅ EEex-Android pins `v0.1.0-alpha.4` and has deleted its own copy ([EEex-Android PR #13](https://github.com/4Luke4/EEex-Android/pull/13), device-tested with this loader on IWD and PST, including a PST launch whose replacement was naturally out of reach).

## Milestone 2 - hooks

4. 🚧 AArch64 inline-hook backend ([ADR-0003](docs/adr/0003-aarch64-hook-backend.md)): relocator, W^X-safe
   patching and trampolines are implemented and tested under qemu-user. ✅ Confirmed on one device (BG:EE
   2.7.3.2, Android 14): patching must keep `PROT_EXEC` ([ADR-0005](docs/adr/0005-keep-exec-while-patching.md)).
   ❓ Other devices/ROMs and the other four games.
5. ⬜ ARMv7 (ARM + Thumb-2) backend.
6. ⬜ x86_64 and x86 backends (emulators / Chromebooks).
7. ⬜ Data-driven target tables per game version (symbols and patterns, no addresses).

- ✅ Client service table (C ABI 2) so EEex-Android can resolve symbols and install hooks
  ([ADR-0004](docs/adr/0004-client-api-table.md)). ✅ Module lookup while the game library is loading works
  (BG:EE 2.7.3.2, one device); ❓ other games/ABIs.

## Milestone 3 - Lua

8. ✅ ([ADR-0009](docs/adr/0009-stock-lua-surface.md): what stock Lua can reach, incl. that imported `override/M_*.lua` files run on the engine: observed on patched builds, not yet on an unmodified APK.) The engine embeds **Lua 5.2.4** (`lua_ident`, `lua_version` = 502.0) in both the 2.7.3.2 and the PST 3.2.2.0 builds, exports the
   C API a bridge needs, and the same names on all four ABIs: the engine's own VM is driven directly
   ([ADR-0008](docs/adr/0008-engine-embedded-lua.md)). Device-verified on one tablet (IWD 2.7.3.2, PST 3.2.2.0): `g_lua` is created by `bootstrapLua()` after the loader and modules are initialised, and the default state has only `_G`, `table`, `string`, `bit32`, `math`, `debug` (no `io`/`os`/`coroutine`/`package`). The engine's own `Cucumber=1` test mode (ini key) also runs `<files>/tests/cucumber.lua` and adds `package`/stub `io`/`os` (device-verified, ADR-0008 fact 20). The mode's flag makes the engine call a Lua global `tick_cucumber()` every frame and forward `Infinity_Log` messages to a Lua global `log`, and its preloaded `lpeg`, `mime.core` and `socket.core` modules load and work (ADR-0008 facts 21-22). `CUCUMBER_TEST_ROOT` is an either/or with `<files>/tests/` and was device-verified (fact 23). ❓ Pending there: BG/BG2/SoD, 32-bit ABIs.
9. 🚧 Lua bridge used by EEex-Android: lives in EEex-Android (it calls the engine's exported C API directly). Loader-side groundwork ✅ [ADR-0010](docs/adr/0010-lua-number-types-and-hook-collision.md): arm64 `lua_Number`/`lua_Integer` types and the hook-collision rule (a second hook is refused); no loader API change is needed. ❓ 32-bit ABIs' numeric types.

## Later

- ⬜ Release artifact signing / provenance attestation.
- ⬜ Performance budget tests (hook overhead measured on a mid-range device).
- ⬜ Game version 2.8 support once it ships.
