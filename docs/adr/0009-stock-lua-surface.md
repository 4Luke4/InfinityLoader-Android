# ADR-0009: What Lua can reach in the stock engine (survey)

- **Status:** Accepted. Measured on **one device** (OnePlus Pad 3, Android 16, arm64) with IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 on 2026-12-14, from Lua run by the engine's Cucumber mode ([ADR-0008](0008-engine-embedded-lua.md) facts 16-24). All runs used our patched builds, only to capture the log; the Lua environment itself is the engine's. An unmodified APK was not run.
- **Date:** 2026-12-14
- **Deciders:** project maintainer
- **Relates to:** ADR-0008 (Lua 5.2.4, Cucumber mode, no `package.loadlib`); EEex-Android ROADMAP Milestone 2 items 7-9.

## Context

ADR-0008 showed that a user-supplied Lua file can run inside the stock engine without a native loader, but that it cannot load native code. The open question was how far that Lua reaches: can it do anything native hooks do (read or write engine memory, call engine functions), or only script the game? That decides whether the patched, re-signed APK is still required for the EEex API.

## Method (reproducible)

`tools/lua/survey_engine_lua.lua` (this repository) is run through Cucumber mode (the header of the file gives the steps, including backing up and restoring `Baldur.lua`). It only lists names and types and calls nothing from the game's bindings; its output is read from `adb logcat` (`SV|` lines). Names alone say what a function is called, not what it does: behaviour that was not run is marked as such.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The state seen by that Lua (after `CLUAConsole::LuaInit()`): IWD has **4,903** global functions, 199 global tables and 31 userdata globals (`game`, `gameOptions`, the screen objects, ...); PST has 3,331 functions, 159 tables and 31 userdata. | survey records `A function/table/userdata (n)` |
| 2 | Of the global functions, **4,731 (IWD) / 3,165 (PST) are Lua functions** and only **172 (IWD) / 166 (PST) are native**: 148 / 142 named `Infinity_*`, 23 base-library functions (`assert, collectgarbage, dofile, error, getmetatable, ipairs, load, loadfile, next, pairs, pcall, print, rawequal, rawget, rawlen, rawset, require, select, setmetatable, tonumber, tostring, type, xpcall`) and `Chitin_GetSectionCallback`. The Lua functions are ordinary global values, so Lua code can read and replace them. | record `H global functions: Lua=4731 C=172` (PST `3165`, `166`) from `debug.getinfo(f,'S').what` |
| 3 | No native global function has a name suggesting memory, pointer, address, allocation, library or process access. The native `Infinity_*` names are about UI and game state (menus, items, screens, sound, movies, key binds, options), INI values, files, the Google Play and Android user-folder flows, and the game's console. The ones that touch the file system or the platform are: `Infinity_DoFile`, `Infinity_GetFileExists`, `Infinity_GetFilesOfType`, `Infinity_GetFileExistsInZip` (IWD only), `Infinity_GetINIString`, `Infinity_GetINIValue`, `Infinity_SetINIValue`, `Infinity_WriteINILine`, `Infinity_RemoveINIEntry`, `Infinity_GetUserDataFolder`, `Infinity_InitiateAndroidUserFolderPicker`, `Infinity_ImportAndroidUserDataFiles`, `Infinity_LaunchURL`, `Infinity_RebootAndroidApp`, `Infinity_LuaConsoleInput`, `Infinity_ShutdownGame`, `Infinity_CloseEngine`, `Infinity_ClipboardCopy`/`Infinity_ClipboardPaste` and `Infinity_TakeScreenshot` (IWD only). **What they do beyond their names was not run.** | record `H C functions`; the full list is in the survey output |
| 4 | The `tolua` table has exactly five functions: `cast`, `release`, `releaseownership`, `takeownership`, `type`. Classes bound through tolua: **33 (IWD)** / 36 (PST) entries, which are UI screens (`CScreenWorld`, `CScreenInventory`, ...), `CBaldurChitin`, `CChitin`, `CInfGame` (28 table entries on IWD, 42 on PST; counts include tolua's `.collector` and metamethod slots), `CGameOptions`, `CInfButtonArray`, `CInfToolTip`, `CSoundMixer`, `CTimerWorld`, `CWarp`, `CLUAConsole`, `CLUACheats`; PST adds `CPlanescape`, `CPlatform` (`GetPlatformType`, `IsPlatformServiceConnected`), `CInfCursor` and a `DWORD` type. **No sprite, area, item, effect, spell or object class is bound** (`CScreenPriestSpell`/`CScreenWizSpell` are screens). | records `B tolua`, `G class field counts` |
| 5 | `CLUAConsole` (43 table entries, both games, including `.collector` and metamethod slots) has `Exec`, `Eval`, `WriteScript`, `CreateItem`, `CreateCreature`, `AddGold`, `AddSpell`, `SetCurrentXP`, `GetGlobal`, `SetGlobal`, `MoveToArea`, `ExploreArea`, `PlayMovie`, `PlaySound` and more; `CLUACheats` (21 entries) has cheat entries such as `CowKill`, `Midas`, `ExploreArea`. Their semantics were not run. | record `C CLUAConsole{43}` |
| 6 | Code and file loading from Lua: `load` accepts binary chunks (`load(string.dump(f), 'x', 'b')` succeeds), `loadstring` is `nil` (5.2), `loadfile`, `dofile` and `require` are real. `loadfile('/system/etc/hosts')` returned a Lua **parse error naming the file and line** (so the file was read), `loadfile('<files>/tests/../Baldur.lua')` returned a function (the game's own settings script loads), and a missing path returned `cannot open ...: No such file or directory`. Nothing read this way was executed. | records `D base`, `D string.dump`, `D loadfile(...)` |
| 7 | The `debug` library is complete (`debug, gethook, getinfo, getlocal, getmetatable, getregistry, getupvalue, getuservalue, sethook, setlocal, setmetatable, setupvalue, setuservalue, traceback, upvalueid, upvaluejoin`); `io` has only `output` and `os` only `getenv` (stubs, ADR-0008 fact 16); `package.loadlib` cannot load libraries (ADR-0008 fact 24). | records `B debug`, `B package`, `B io`, `B os` |
| 8 | A scan of every name (globals, global tables, registry class tables) for `Mem`, `Peek`, `Poke`, `Ptr`, `Pointer`, `Addr`, `Alloc`, `Malloc`, `Free`, `Raw`, `Buffer`, `Exec`, `Hook`, `Eval`, `Cast`, `Call`, `Load`, `Read`, `Write`, `File`, `Dll`, `Lib`, `Sys`, `Shell` found 94 (IWD) / 76 (PST) hits; they are spell memorisation, load-game and file/INI helpers, `CLUAConsole.Eval/Exec/WriteScript`, and similar. None is a raw memory, pointer or code-execution primitive by name. | record `F suspicious name hits (94)` |
| 9 | Differences between the games: IWD has `coroutine`, `CScreenDLC`, clipboard and screenshot functions; PST has `Infinity_DoTacticAction`, `Infinity_GetAreaScreen`, `Infinity_GetKeyName`, `Infinity_InKeybind`, `Infinity_InstanceAtPoint`, `Infinity_SelectSpecial`, `Infinity_SelectSpecialSpell`, `Infinity_SetFocus`, `CPlanescape`, `CPlatform`. | survey records of both runs |

## Decision

1. **Cucumber-mode Lua is a UI/game-scripting layer, not a native extension point.** It can read and replace the ~4.7k (IWD) / ~3.2k (PST) Lua globals, call the ~150 `Infinity_*` natives and the bound classes, read files, and use `lpeg`/`socket.core`/`mime.core` (ADR-0008 fact 22); by name it has no primitive for engine memory or native code.
2. **EEex-compatible APIs that need engine structures (sprites, areas, items, effects, opcodes) cannot come from the stock bindings** (fact 4) and therefore need the native module, i.e. the patched, re-signed APK. EEex-Android ROADMAP Milestone 2 stays as planned.
3. **A "no repackaging" mode is possible only for features that can be written as Lua over the existing surface** (UI changes, options, helpers). Whether that is worth offering is a product decision, not taken here.

## Pending

- Whether `tolua.cast` can be used to forge a userdata from a number or to reinterpret engine userdata in a harmful way (not tried; `tolua.cast` is the only function in the `tolua` table that could matter). Binary chunks (fact 6) are a known unsafe surface in Lua 5.2; this project does not intend to build on it.
- What `Infinity_DoFile`, the file/INI natives, `CLUAConsole.Exec/Eval/WriteScript` and the cheat entries actually do, and whether files outside the app's own folder (e.g. the Data Folder under `Documents`) are readable by `loadfile` (only a missing path was tried there).
- Whether the ini edit that enables Cucumber mode is possible on a stock install without `adb`, and whether the game keeps the line when it rewrites `Baldur.lua` (all runs restored the file from a backup).
- BG, BG2 and SoD (not installed), other devices, 32-bit ABIs.

## Consequences

- The architecture stays: native hooks and the EEex native API need `libInfinityLoader.so` and `libEEex.so` in the process (patched APK); Cucumber mode is an optional Lua-only extra.
- If Lua-level mods on stock installs are wanted later, the survey script is the starting inventory of what can be wrapped.
