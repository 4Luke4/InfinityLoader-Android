# ADR-0008: The engine embeds Lua 5.2.4 and exports its C API

- **Status:** Accepted for the *decision*; every runtime claim is **pending** a device test. All facts below are **static analysis** of the five APKs in the local, uncommitted APK folder (`tools/analyze_lib.py`); nothing was executed on a device.
- **Date:** 2026-12-14
- **Deciders:** project maintainer
- **Relates to:** ADR-0001 §4 (resolves its *Pending* note); ADR-0002 fact 8; ROADMAP Milestone 3 item 8; EEex-Android ROADMAP Milestone 2.

## Context

ADR-0001 §4 proposed reusing the engine's own Lua VM through the 139 exported `lua_*`/`luaL_*` symbols, but left
open *which* Lua it is and whether the API a bridge needs is complete. A wrong guess (5.1 vs 5.2 vs 5.3) would
change signatures (`lua_getglobal` returns `void` in 5.2 and `int` in 5.3), pseudo-indices and the unsigned
helpers, so it must be established from the binary, not assumed.

## Method (reproducible)

Run from the repository root inside `nix develop` (the NDK supplies `llvm-readelf`/`llvm-objdump`); the
`--game` argument is a substring of the APK name. Libraries are read from the APK in memory.
Short names: **BG** = `Gate_2.7` (the four 2.7.3.2 games ship one byte-identical library per ABI, ADR-0002 fact 1),
**PST** = `Planescape` (3.2.2.0). Library hashes appear in each command's header line (arm64: BG `02214cb66196`, PST `60fc835de553`).
`dump` needs a 64-bit ELF, so it covers arm64-v8a and x86_64; the two 32-bit ABIs are covered by `symbols` only.
Manual citations are to the official manuals at lua.org; only passages read verbatim are cited as evidence for a version.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The exported object `lua_ident` (129 bytes) holds `$LuaVersion: Lua 5.2.4  Copyright (C) 1994-2015 Lua.org, PUC-Rio $$LuaAuthors: R. Ierusalimschy, L. H. de Figueiredo, W. Celes $` in **both** BG and PST (arm64). The BG x86_64 copy was only read up to `$LuaVersion: Lua 5.2.4  Copyrigh`. | `analyze_lib.py --game <BG\|PST> dump --symbol lua_ident` (BG: `0x3c7652`, PST: `0x446c56`; add `--abi x86_64`). `strings` cannot show it (the bytes before it are not NUL), which is why `dump` was added. |
| 2 | The Lua `_VERSION` string `Lua 5.2` sits next to `_VERSION` in both builds. | `dump --address 0x3a9b28 --length 16` (BG), `--address 0x424dbf --length 16` (PST): `Lua 5.2\0_VERSION` |
| 3 | `lua_version` is exported. With `L == NULL` it returns a pointer to a static `double` that is **502.0** in both builds; otherwise it returns `G(L)->version` (`[[x0+0x18]+0x110]`). | `disasm --symbol lua_version`; `dump --address 0x3c76d8 --length 8 --double` (BG), `--address 0x446cd8 ...` (PST) |
| 4 | Exact `lua_*`/`luaL_*`/`luaopen_*`/`tolua_*`/`g_lua` export counts (216 symbols per build): 92 `lua_`, 47 `luaL_`, 64 `tolua*`, `g_lua`, plus 12 (BG) / 11 (PST) `luaopen_*`, plus `luaSavedLocale` in PST only. 92 + 47 = **139**, the figure ADR-0001 quoted. | `symbols '^(lua\|luaL\|luaopen\|tolua\|luaJIT\|lj)_\|g_lua\|luaSavedLocale'`, counted by prefix |
| 5 | The exported name sets are identical across arm64-v8a, armeabi-v7a, x86 and x86_64 within each build (name column compared). | same command with `--abi` for each of the four ABIs |
| 6 | The set contains names that exist in Lua 5.2 and were removed or deprecated in 5.3: `lua_getctx`, `lua_pushunsigned`, `lua_tounsignedx`, `luaL_checkunsigned`, `luaopen_bit32`. Manual 5.3 §8.3 states "`lua_getctx` has been removed" and lists the unsigned functions as deprecated; 5.3 §8.2 states "The `bit32` library has been deprecated"; the 5.2 manual §6 lists `luaopen_bit32` and §5.1 documents `luaL_checkunsigned`. It also has 5.2's new continuation API names `lua_callk`, `lua_pcallk`, `lua_yieldk` and `lua_getuservalue`/`lua_setuservalue` (5.2 manual §8.1: "use the new functions"). | `symbols` output of fact 4; manuals: <https://www.lua.org/manual/5.2/manual.html#8.1>, <https://www.lua.org/manual/5.3/manual.html#8.3>, <https://www.lua.org/manual/5.3/manual.html#8.2> |
| 7 | It is not LuaJIT: no `luaJIT_*` or `lj_*` export exists in either build. | the regex of fact 4 includes both prefixes and matches none |
| 8 | `lua_getglobal` is an exported **function** in both builds. The 5.2.4 `lua.h` declares it `LUA_API void  (lua_getglobal) (lua_State *L, const char *var);` (5.3 changes the return type to `int`, 5.3 manual §4.8, seen through a page summary only). The disassembly alone cannot show the return type, so the proof of the version is facts 1 and 3, not this row. ADR-0002 fact 8 (PST `AddTlkFile` calls `lua_getglobal`) therefore refers to a real export. | `symbols '^lua_getglobal$'`; `lua.h` of the headers cited under fact 10 |
| 9 | `LUA_REGISTRYINDEX` is `LUAI_FIRSTPSEUDOIDX`, defined in `luaconf.h` as `(-LUAI_MAXSTACK - 1000)` with `LUAI_MAXSTACK` = `1000000` when `LUAI_BITSINT >= 32`, i.e. **-1001000** = `0xFFF0B9D8`. The compiled `lua_pushvalue` builds exactly that constant (`mov w9,#0xb9d8; movk w9,#0xfff0,lsl #16`) and compares the index against it. The 5.2 manual removes `LUA_GLOBALSINDEX` (§8.3: "was removed. You must get the global environment from the registry"); the global table is `lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS)` with `LUA_RIDX_GLOBALS` = `2` (`lua.h`). | `disasm --symbol lua_pushvalue` (BG); `luaconf.h` and `lua.h` of the headers cited under fact 10 |
| 10 | The minimum a bridge needs is exported: `luaL_newstate`, `lua_close`, `luaL_loadstring`, `luaL_loadbufferx`, `luaL_loadfilex`, `lua_load`, `lua_pcallk`, `lua_callk`, `lua_pushcclosure`, `lua_getglobal`, `lua_setglobal`, `lua_getfield`, `lua_setfield`, `lua_gettop`, `lua_settop`, `lua_newuserdata`, `lua_touserdata`, `lua_pushlightuserdata`, `lua_rawgeti`, `lua_rawseti`, `lua_rawgetp`, `lua_rawsetp`, `luaL_ref`, `luaL_unref`, `luaL_newmetatable`, `luaL_setmetatable`, `luaL_checkudata`, `luaL_traceback`, `luaL_error`, `lua_atpanic`. **Not exported, and macros in `lua.h`/`lauxlib.h` (so absence is expected):** `lua_pcall` (`lua_pcallk(L,n,r,f,0,NULL)`), `lua_call` (`lua_callk(L,n,r,0,NULL)`), `lua_tonumber` (`lua_tonumberx(L,i,NULL)`), `lua_pushglobaltable` (`lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS)`), `luaL_loadbuffer` (`luaL_loadbufferx(L,s,sz,n,NULL)`). **Not exported, real functions in 5.2.4:** `luaL_openlibs` (`lualib.h`), `luaopen_io`, `luaopen_os` (`lualib.h`). **Not exported, present in `lauxlib.h` only under `LUA_COMPAT_MODULE`:** `luaL_openlib`, `luaL_register`. Exported but **not** in 5.2.4's `lauxlib.h`: `luaL_typerror` (a 5.1-era name; origin in this engine not determined) and `luaL_loadfilexptr` (engine-specific, not in any header read). | `symbols` output of fact 4; headers: <https://www.lua.org/source/5.2/lua.h.html>, <https://www.lua.org/source/5.2/luaconf.h.html>, <https://www.lua.org/source/5.2/lauxlib.h.html>, <https://www.lua.org/source/5.2/lualib.h.html> (read verbatim) |
| 11 | tolua-style binding API exported (64 `tolua_*` names, e.g. `tolua_BaldurLUA_open`, `tolua_usertype`, `tolua_cclass`, `tolua_pushusertype`, `tolua_tousertype`, `tolua_isusertype`, `tolua_variable`, `tolua_function`). `luaopen_BaldurLUA` is the game's own binding module. Which tolua release this is was **not** determined. | `symbols` (fact 4 regex); same 64 names in BG and PST |
| 12 | Standard library openers exported: `luaopen_base`, `package`, `string`, `table`, `math`, `debug`, `bit32` (+ `coroutine` in BG, **absent in PST**) and third-party `luaopen_lpeg`, `luaopen_socket_core`, `luaopen_mime_core`. **No** `luaopen_io` or `luaopen_os`, and no `luaL_openlibs`. An unexported opener could still exist, so this does not prove `io`/`os` are missing at runtime. | `symbols` (fact 4 regex) |
| 13 | `g_lua` is an exported 8-byte `OBJECT` in `.bss` (not file-backed; `dump` refuses it). Code reaches it through a GOT slot (`R_AARCH64_GLOB_DAT g_lua`, BG slot `0xc5e7b8`). `luaSavedLocale` is exported only by PST (ADR-0002). | `symbols '^g_lua$'`, `relocs 'g_lua'`, `dump --symbol g_lua` (error) |

## Decision

1. **Reuse the engine's Lua 5.2.4 VM through its exported C API.** No second VM is embedded and nothing is
   marshalled between VMs. The loader/EEex code must be written against the **5.2** API: `lua_getglobal` returns
   `void`, use `lua_pcallk`/`lua_callk` (or the `lua_pcall` macro semantics) with `k = NULL`, the global environment is
   read from the registry, not through `LUA_GLOBALSINDEX` (removed, 5.2 manual §8.3), no `lua_pushglobaltable`/`lua_pcall`/`lua_call` symbols (macros, fact 10: expand them yourself), and `lua_Unsigned` helpers exist but are deprecated in later versions.
2. **Resolve every `lua_*` function by exported name** through the loader's resolver (tier 1, ADR-0001 §3); never by
   address and never by linking against a bundled Lua. Any Lua 5.2 header definitions (struct layouts, constants such
   as fact 9) must be checked against the binary first; vendoring headers is pending a licence review (below).
3. **Do not assume `io`, `os` or `coroutine` are available** to mods until checked on a device (fact 12).

## Pending (needs a device or further analysis; none is assumed true)

- Whether `io`, `os` and `coroutine` tables exist at runtime in each game (check `_G` from a hook).
- Where and when `g_lua` is assigned (which exported function) and whether that is before or after the loader's
  constructor: `analyze_lib.py xrefs` decodes ADRP+ADD only; finding writers through the GOT slot (ADRP+LDR) needs a
  small decoder extension. This is the candidate hook point for "Lua state ready".
- 32-bit ABIs: only the exported-name evidence (fact 5) applies; no `lua_ident` dump (the tool parses 64-bit ELF only).
- Which tolua release the 64 `tolua_*` functions belong to, and the layout of the engine's userdata types (EEex-Android Milestone 2 item 9).
- Legal/licensing review before vendoring any Lua 5.2 headers into the repo (Lua itself is MIT-licensed; confirm and record).

## Consequences

- ROADMAP Milestone 3 item 8 is answered; item 9 (Lua bridge) can start with a state-capture hook once the `g_lua` writer is found.
- EEex-Android's registry names map onto the 5.2 API; upstream EEex code written for other Lua versions must not be assumed portable (names only are reproduced there, clean-room).
- PST differs from 2.7.3.2 only in `luaSavedLocale` and the missing `luaopen_coroutine` export; the bridge needs no per-game Lua API table.
