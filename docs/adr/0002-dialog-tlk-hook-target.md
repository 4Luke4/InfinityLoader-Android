# ADR-0002: Hook target for the `dialog.tlk` override tweak

- **Status:** Proposed. Everything below is **static analysis** of the five APKs in `apk/`; nothing was
  executed on a device. Items marked *pending* must be confirmed on hardware before the hook ships.
- **Date:** 2026-12-09
- **Deciders:** project maintainer
- **Relates to:** ADR-0001 (hooking mechanism); EEex-Android ROADMAP Milestone 0, items 1-2.

## Context

PST:EE 3.2.1/3.2.2 can load `home:/override/<LANG>/dialog.tlk` and falls back to
`home:/override/dialog.tlk`; the 2.7.3.2 builds (BG, BG2, IWD, SoD) cannot. The first tweak backports
that behaviour. Which function must be hooked, is it exported, and what does `home:/` mean?

## Method (reproducible)

Every row below was produced with `tools/analyze_lib.py` (read-only; the library is decompressed from
the APK into an anonymous `memfd`, never to disk). Disassembly is `llvm-objdump` from the pinned NDK.
Example: `python3 tools/analyze_lib.py --game Gate_2.7 xrefs --string install:/dialog.tlk`.
Addresses are virtual addresses **of one build** and are quoted only as evidence; the hook itself must
resolve by symbol name (ADR-0001 §3).

## Verified facts

| # | Fact | Evidence (command / location) |
| --- | --- | --- |
| 1 | The four 2.7.3.2 APKs (BG, BG2, IWD, SoD) contain **byte-identical** `libBaldursGate.so` for each ABI (one engine, game chosen by data). PST 3.2.2.0 has a different build. | SHA-256 of each `lib/<abi>/libBaldursGate.so` (prefixes `02214cb66196` arm64, `d7cec2c69e50` armv7, `576c93545b49` x86, `111451d2a94d` x86_64 for all four) |
| 2 | In 2.7.3.2 the only references to `install:/dialog.tlk` and `install:/dialogf.tlk` are in `CBaldurChitin::LoadDialogFiles()` (exported). | `xrefs --string …` -> 1 hit each, `LoadDialogFiles()+0xf0` / `+0x118` |
| 3 | `LoadDialogFiles` calls `CTlkTable::AddTlkFile(int slot, CString const& path)` twice: slot 0 with `install:/dialog.tlk`, slot 1 with `install:/dialogf.tlk`. | `disasm --symbol "CBaldurChitin::LoadDialogFiles()"`: `mov w1, wzr` / `mov w1, #1` before each `bl AddTlkFile` |
| 4 | `AddTlkFile` (exported, 180 bytes on arm64) allocates a `CFileView`, calls `CFileView::Open(path)`, accepts the file only if its first 4 bytes are `"TLK "` (`0x204b4c54`), stores it at `this + 0x40 + slot*8`, and for slot 1 on failure aliases slot 1 to slot 0 (`[this+0x48] = [this+0x40]`). | `disasm --symbol "CTlkTable::AddTlkFile(int, CString const&)"` |
| 5 | `CTlkTable::AddTlkFile` and `CBaldurChitin::LoadDialogFiles` are exported (tier-1 resolvable) on **all four ABIs**; `CFileView::Open`, `dimmGetLanguage` and `dimmResolveFileName` were checked on arm64 only. | `symbols --functions` for each ABI (armv7 addresses are odd, i.e. Thumb-2 functions) |
| 6 | `CFileView::Open`'s helper tests the path with `strncasecmp(path, "install:/", 9)` and `strncmp(path, "home:/", 6)`; `dimmResolveFileName` maps `home:/` -> the global `CString` at arm64 address `0x356e0c8` and `install:/` -> `0x356e0c0` (prefix dropped, remainder appended), formatting with `"%s%s"`. | `disasm` of both; strings at `0x3a96f2` (`home:/`), `0x380c66` (`install:/`), `0x3ab3d6` (`%s%s`) |
| 7 | Those two globals are assigned in `dimmInitPathNames()` from `CPlatform::GetDataDirectory()` (install) and `CPlatform::GetWriteableDirectory()` (home). | `disasm --symbol "dimmInitPathNames()"` |
| 8 | **PST 3.2.2.0 implements the override inside `AddTlkFile`** (368 bytes vs 180). If the path starts with `install:/` (9 chars), it reads a language string through the Lua VM (`lua_getglobal`, `lua_tolstring`, `lua_settop`; the global's name comes from the variable `luaSavedLocale`), then tries in order: `home:/override/%s/%s` (language, rest of path), `home:/override/%s` (rest of path), and finally the original path. | PST `disasm --symbol "CTlkTable::AddTlkFile(int, CString const&)"`; `xrefs --address 0x3f8385` -> only `AddTlkFile+0xa4`; `home:/override/%s` (`0x40a5fe`) is the format of the second `va()` call in the same listing; relocations of the two GOT slots resolve to `g_lua` and `luaSavedLocale` |
| 9 | The 2.7.3.2 library exports `g_lua` but **no `luaSavedLocale`**; it exports `dimmGetLanguage()` (returns the address of a global language string). | `symbols "luaSavedLocale\|^g_lua"`, `disasm --symbol "dimmGetLanguage()"` |
| 10 | The first four instructions of the arm64 `AddTlkFile` prologue are `stp`/`stp`/`stp`/`add`: no PC-relative instruction (nothing to relocate in a 16-byte trampoline overwrite) and no `bti`/`paciasp`. | `disasm` above |

## Decision

1. **Hook `CTlkTable::AddTlkFile(int, CString const&)`** (tier-1 symbol, mangled
   `_ZN9CTlkTable10AddTlkFileEiRK7CString`, visible in the PLT calls of fact 3). It is the exact function
   Beamdog changed in PST, it is small, and it sees both the `install:/dialog.tlk` and
   `install:/dialogf.tlk` requests.
2. **Replacement behaviour** (mirrors fact 8, written from scratch): if the path starts with `install:/`
   (case-insensitive, 9 chars), first call the *original* `AddTlkFile` with
   `home:/override/<LANG>/<rest>`, then with `home:/override/<rest>`, then with the unchanged path;
   return the first success. Using the original function for each attempt reuses its `"TLK "` validation,
   so a corrupt override falls through to the next candidate instead of crashing the game.
   *Pending:* confirm that the slot-1 alias side effect (fact 4) is harmless when an earlier candidate
   fails (reasoning: a later success overwrites the alias; a final failure leaves it as the original did).
3. **Language source:** PST reads it from Lua; 2.7.3.2 lacks that variable. The candidate is
   `dimmGetLanguage()` (fact 9). *Pending:* its exact content/format on a device (is it `en_US`?), and
   whether it equals the directory name under `install:/lang/`.
4. **No hook on `LoadDialogFiles`**: it would need to replicate more code and offers nothing `AddTlkFile`
   does not.

## Pending (needs a device or further analysis)

- The concrete paths returned by `CPlatform::GetWriteableDirectory()` / `GetDataDirectory()` on Android
  (facts 6-7 only prove *which* functions produce them). EEex-Android ROADMAP item 2 stays ❓ until
  confirmed.
- Language string value (decision 3).
- Verification that the game still starts after re-signing (ADR-0001).
- armv7 and x86 backends: facts 5 only prove the symbols exist; the Thumb-2 prologue of
  `AddTlkFile` (114 bytes) must be inspected when that backend is written.
- Whether PST's `luaSavedLocale` string is the same value as `dimmGetLanguage()` in the 2.7.3.2 build
  (would need PST analysis of `luaSavedLocale`'s initialiser).

## Consequences

- Milestone 2 item 7 (target tables) gains its first entry: symbol
  `_ZN9CTlkTable10AddTlkFileEiRK7CString`, no byte pattern required.
- The tweak depends on the AArch64 hook backend (Milestone 2 item 4); no code is added by this ADR.
