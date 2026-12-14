# ADR-0001: Hooking and injection mechanism

- **Status:** Proposed. The decision is made on verified static facts; **nothing here has been run on a
  device yet**. Items marked *pending* must be confirmed before the first hook ships.
- **Date:** 2026-12-09
- **Deciders:** project maintainer

## Context

InfinityLoader-Android must run our code inside the unmodified-but-re-signed Android build of the
Enhanced Edition games, intercept engine functions, and keep the frame-rate smooth on phones. The
upstream Windows project (not used as a source of code, see `CONTRIBUTING.md`) patches a Windows
executable; Android offers neither `LD_PRELOAD` (without root) nor easy process attachment, so the
mechanism has to be re-decided from first principles.

## Verified facts

Gathered read-only from the five APKs in the local APK folder outside the repository (never committed). "BG" = Baldur's Gate EE 2.7.3.2,
"PST" = Planescape: Torment EE 3.2.2.0. Method: read the `.so` from the ZIP into memory and inspect it
with `readelf`; inspect the manifest with the `android` CLI and a minimal AXML reader.

| Fact | Evidence |
| --- | --- |
| Every APK ships `lib/{arm64-v8a,armeabi-v7a,x86,x86_64}/libBaldursGate.so`, also PST:EE. | `unzip -l` |
| `minSdkVersion` 21, `targetSdkVersion` 36, `extractNativeLibs` = true, in all five APKs. | manifest |
| Package names: `com.beamdog.baldursgateenhancededition` (BG), `…baldursgateIIenhancededition` (BG2), `com.beamdog.icewinddale` (IWD), `com.beamdog.siegeofdragonspear` (SoD), `com.beamdog.pstee` (PST). | `android analyze` |
| The manifest declares `com.android.vending.BILLING` and `CHECK_LICENSE`; the dex contains many `licensing` / `expansion` strings (a Play licensing / expansion-file check is likely; to be confirmed). | `android analyze`, dex strings |
| APKs carry a v1 signature (`META-INF/CERT.RSA`) **and** an APK Signing Block (v2+). | zip listing, magic scan |
| `libBaldursGate.so` has **no `.symtab` and no `.debug_*`** sections, but a large **dynamic** symbol table: BG arm64 29,738 symbols (≈22.7k mangled C++ `_Z…`), PST arm64 33,117 (≈26.0k). | `readelf -S --dyn-syms` |
| 139 of these exports are `lua_*` / `luaL_*`: the engine exports its embedded Lua C API. | `readelf --dyn-syms` |
| `DT_NEEDED`: `libopenal, libandroid, libGLESv2, libEGL, liblog, libm, libdl, libc` (+ `libOpenSLES` for PST). | `readelf -d` |
| All `PT_LOAD` segments are 0x4000-aligned (16 KiB page-size ready). | `readelf -l` |
| No `.note.gnu.property` (no BTI/PAC marking) in the arm64 libraries. | `readelf -n` |
| Library loading goes through `SDLActivity.getLibraries` / `loadLibrary` (SDL). | dex strings |

## Decision

### 1. Injection: an in-process native library loaded by the game

`libInfinityLoader.so` (NDK, C++20, `-fno-exceptions -fno-rtti`) is loaded **inside the game
process** before the engine initialises. Two ways to cause the load were considered:

| Option | How | For | Against |
| --- | --- | --- | --- |
| **A. Add a `DT_NEEDED` entry to `libBaldursGate.so`** (preferred) | `patchelf --add-needed libInfinityLoader.so` in the patcher | Earliest possible init (our constructors run before the engine's); no dex/smali editing; one code path for every ABI and game; `patchelf` is packaged for Termux (termux-packages lists 0.19.3). | Rewrites a 10-16 MB ELF in place; the patcher must verify the result (pending: write that verification). |
| B. Edit `SDLActivity` (dex) to call `System.loadLibrary` | `apktool`/smali | Standard, easy to explain. | Needs a dex toolchain in Termux (`apktool` + JDK, heavy); loads later; more moving parts that can break per game version. |

Option A is the working choice. **Pending:** confirm with a real device that the linker resolves
`libInfinityLoader.so` from the APK's `lib/<abi>/` directory (it should, because
`extractNativeLibs=true` places all libraries in one directory).

### 2. Hooking: inline trampolines, one small in-repo implementation per ISA

| Technique | Verdict |
| --- | --- |
| **PLT/GOT patching** | Only sees calls through the import tables, i.e. into *other* libraries. The engine's own C++ methods call each other directly, so they cannot be reached. Useful later for cheap libc/GL interception only. |
| **Inline (detour) hook** | Reaches any function; one jump of overhead when the replacement calls the original. **Chosen.** |
| **Hardware/software breakpoints, ptrace, signal handlers** | Orders of magnitude slower per hit; unacceptable on the render/AI path. Rejected. |
| **Java/ART hooking (Xposed-style)** | The engine is native code; irrelevant. |
| **Vendoring a third-party hook library** | Possible, but it would be an unaudited, per-ISA binary dependency on the most security-sensitive path. Revisit only if a reviewed, permissively licensed library clearly beats the cost of writing the four backends. |

Smoothness comes from design rules, not from the technique alone:

1. All installation work (scanning, allocation, `mprotect`) happens once at load.
2. Trampolines contain no allocation, locks or libc calls.
3. Lua-facing work is batched; hooks that fire per frame do the minimum and defer the rest.
4. Backends start with AArch64 (the only ABI most current phones run), then ARMv7, then x86/x86_64.

*Pending:* AArch64 prologues use PC-relative `ADRP`/`ADR`/literal loads that the trampoline must
relocate. No BTI/PAC marking was found in the libraries, but individual functions must still be
checked when each hook is written.

### 3. Resolution: symbols first, byte patterns second, never absolute addresses

Because the dynamic symbol table already names tens of thousands of mangled C++ functions, most
hook targets can be found **by exact name** (tier 1, see `resolver.h`). Only functions that are not
exported need a **masked byte pattern** (tier 2), stored as per-game-version data. Hard-coded offsets
are rejected: they change with every build and with ASLR.

*Pending:* decide which targets are exported by inspecting the five libraries with the resolver
once hook targets are chosen; the count of exports does not say which specific functions are among them.

### 4. Lua: reuse the engine's own Lua

The 139 exported `lua_*`/`luaL_*` symbols mean the engine's VM can be driven through its own C API,
avoiding a second embedded Lua and the cost of marshalling between two VMs. *Update:* the version was
identified as Lua 5.2.4 and the bridge's minimum API is exported in every build, see
[ADR-0008](0008-engine-embedded-lua.md), including a run-time check on one device.

## Consequences

- The patcher (EEex-Android) must edit an ELF and re-sign the APK. Because the signing key changes,
  the original app must be uninstalled first; user data lives outside the APK (see EEex-Android docs).
- The Play licensing / billing code is untouched by this approach, but whether the games still start
  after re-signing is **pending** and is the first thing to test on a device.
- Every hook backend returns `Status::NotImplemented` until it is written and verified; the host unit
  tests assert that a stub can never report success.
