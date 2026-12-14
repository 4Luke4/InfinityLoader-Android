# ADR-0007: The loader places a veneer so that functions shorter than 16 bytes can always be hooked

- **Status:** Accepted; host- and qemu-user-tested, and run on one device with two games (2026-12-14, facts 6-16; other devices/games pending).
- **Date:** 2026-12-13
- **Deciders:** project maintainer
- **Relates to:** ADR-0003 (AArch64 backend), ADR-0004 (client API), ADR-0005 (keep PROT_EXEC),
  [EEex-Android ADR-0004](https://github.com/4Luke4/EEex-Android/blob/main/docs/adr/0004-desktop-input.md) facts 1 and 6
  (where the workaround was found), [ADR-0006](0006-external-mouse-keyboard.md) fact 20.

## Context

The AArch64 backend diverts a hooked function with a 4-byte `b <replacement>` (reach +-128 MiB) or, when the
replacement is further away, a 16-byte `ldr x16,#8; br x16; .quad <replacement>` (ADR-0003 §1). A target
shorter than 16 bytes has no room for the second form. Some functions EEex-Android must hook are that short, and
whether the client library lands within 128 MiB of the game library is decided by Android's address-space
randomisation: on the maintainer's tablet the same hook was installed on one launch and refused on the next
("target size 8 is unknown or smaller than the 16-byte patch"). The game then ran untouched, so the failure was
safe but unreliable. EEex-Android worked around it with its own veneer page; every future client would need the
same code. The decision here is to move that mechanism into the loader.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | Two functions that clients hook are shorter than 16 bytes: `CChitin::IsTouchUI()` is 8 bytes (`mov w0,#1; ret`) and the JNI entry `onNativeMouse` is 12 bytes (2.7.3.2 builds, arm64-v8a; PST's `IsTouchUI` is also 8 bytes and its `onNativeMouse` 12 bytes, see fact 11). | [ADR-0006](0006-external-mouse-keyboard.md) fact 14; EEex-Android ADR-0004 fact 1 |
| 2 | Without a veneer, a 4-byte hook on those functions installed on one launch and was refused on the next, depending on where `libEEex.so` was mapped. With a veneer page placed near the target, three consecutive launches installed all hooks. | EEex-Android ADR-0004 fact 1 (logcat `EEex`, `InfinityLoader`; one device, Android 16) |
| 3 | `b` encodes a signed 26-bit word offset: -128 MiB ... +128 MiB - 4. | `arm64_insn.h` (`kBranchRangeMin/Max`), tested in `tests/test_arm64_insn.cpp` |
| 4 | The kernel flag `MAP_FIXED_NOREPLACE` (Linux 4.17) refuses to map over an occupied address instead of replacing it; older kernels ignore the flag and treat the address as a hint. | `mmap(2)`; handled by comparing the returned address |
| 5 | Under qemu-user, `mmap(..., MAP_FIXED_NOREPLACE)` on an already mapped address fails with `EEXIST` (it does not return another address), and the loader's veneer page lands at the address the placement chose (e.g. `0x1ff000` for a target at `0x2b0000`). | `test_map_fixed_noreplace_refuses_occupied_addresses` and the `veneer at ...` log lines of `qemu-aarch64 build/qemu-aarch64/tests/test_hook_aarch64` |
| 6 | **Device run (2026-12-14).** OnePlus Pad 3 (`OPD2415`), Android 16 (SDK 36), kernel `6.6.118-android15-8-...-4k`, 4 KiB pages, SELinux `Enforcing`, arm64-v8a, IWD:EE 2.7.3.2. A `libEEex.so` built from EEex-Android `main` with its own veneer **disabled** (the replacement is passed straight through) plus a `libInfinityLoader.so` built from this branch, patched into the game and installed in place with the test key. On 6 consecutive launches the process stayed up; the captured log was truncated to its first lines on these launches, so the veneer installs listed here are what it shows (the counted run is fact 12); on 4 of them the loader reported `target is only N bytes and the replacement is out of reach: veneer at 0x...` and `installed ... (4-byte patch, ..., via veneer)` for `CChitin::IsTouchUI` (8 B), `onNativeTap/LongTap/DoubleTap` (12 B) and `onNativePan/Fling` (4 B); on the other 2 the replacement happened to be in reach (direct `4-byte patch`, no veneer). Veneer pages were one page each, about 6-10 MiB below the hooked code (e.g. veneer `0x7ba20c6000` for the target `0x7ba29fa43c`). | `adb logcat -v time -s EEex:V InfinityLoader:V` per launch |
| 7 | On the same runs the game process stayed alive after each start, no `SIGSEGV`/`Fatal signal`/`avc: denied` line appeared in logcat, and no veneer `mmap`/`mprotect` warning or error was logged. SELinux therefore did not block the anonymous read+write -> read+execute veneer page. | `adb logcat -d` scan after each launch; `pidof` |
| 8 | A veneered hook **executes**, not just installs: with `CChitin::IsTouchUI` installed via a veneer (launch 6) the title screen shows the desktop layout with a QUIT GAME button, the known effect of that hook (ADR-0006 fact 19). | screenshot of that launch (`screencap`) |
| 9 | **The mmap floor, measured.** A native probe run as the `shell` user on the device (`mmap` with `MAP_FIXED_NOREPLACE` at every 4 KiB page from `0x1000` to `0x20000`) is refused with `EPERM` at `0x1000` and every page up to `0x7000` was refused too (the probe printed an errno only for `0x1000`), while `0x8000` was the first address accepted; this is consistent with an effective `vm.mmap_min_addr` of 32 KiB (the file itself is unreadable for `shell`: `Permission denied`). The placement floor `kFloor` = 64 KiB is above it. The probe ran as `shell`, not inside the game process; the threshold is a system-wide setting, but the app's SELinux domain was not probed separately. | probe `mmap` loop pushed to `/data/local/tmp` via `adb`; `adb shell cat /proc/sys/vm/mmap_min_addr` |
| 10 | On the device kernel an `mmap(..., MAP_FIXED_NOREPLACE)` on an already mapped address fails with `EEXIST` ("File exists") and does not return another address, as under qemu (fact 5). Kernel 6.6 is newer than 4.17. | probe run via `adb shell` |
| 11 | **PST:EE 3.2.2.0** (`com.beamdog.pstee`, same tablet). With the unmodified test module (its own veneer disabled) all hooks installed on 8 consecutive launches, but always as direct 4-byte patches: the module happened to be in reach each time, so the veneer was not needed. To exercise it deterministically, the test module was changed to hand the loader replacements about 1 GiB away from each target. On 5 launches the loader then built a veneer for each of 7 short targets (counted per launch: 9 hooks installed, 7 of them `via veneer`, 0 `not installed`, 0 warnings or errors from the loader, 0 crashes, the first-call decision logged): `CChitin::IsTouchUI` 8 B, `onNativeTap`/`onNativeLongTap`/`onNativeDoubleTap` 12 B, `onNativePan`/`onNativeFling` 4 B, `onNativeMouse` 12 B (the sizes are the symbol sizes the loader logged; `IsTouchUI` is 8 B in PST as in 2.7.3.2). The game stayed up, no `SIGSEGV`/`Fatal signal` and no mapping-related `avc: denied` appeared, and the module logged its first-call decision (`input mode: auto ... -> desktop UI`), which only the veneered `IsTouchUI` replacement can produce. | per-launch logcat counters and `pidof` (the sizes are from the last launch's log) |
| 12 | The same forced test on IWD:EE 2.7.3.2 with the final loader (after the retry-loop refactor): 3 launches, 7 veneers each, 0 hooks refused, 0 crashes, the same first-call decision logged. | logcat counts per launch |
| 13 | The retry loop (refuse -> exclude -> retry, give up after 3, a page placed elsewhere is unmapped) is executed by `tests/test_veneer_page.cpp` on the host and under qemu-user with an injected page mapper. | `ctest` host, `tools/run_qemu_tests.sh` |
| 14 | **A real kernel refusal, inside the game process, and the exclusion on the real kernel.** A scratch build of the loader (not part of this PR; diff and hashes in [the PR comment](https://github.com/4Luke4/InfinityLoader-Android/pull/14#issuecomment-7697310375)) occupied the page the Placer had chosen immediately before the loader's own `mmap(MAP_FIXED_NOREPLACE)` (`setprop debug.il.race 2`) and, after the kernel's answer, released the occupant again, so the refused page read as *free* in `/proc/self/maps`. On a launch of IWD:EE 2.7.3.2 the real kernel answered `errno=17 (File exists)` for `...5144000` and for `...5143000`; the retries then did **not** ask for those free-looking pages again but for the next ones and succeeded at `...5142000`, after which the other short hooks (12 B, 4 B) got veneers normally (counted: 10 hooks installed, 0 `not installed`, 0 crashes; loader warnings = exactly the 2 simulated refusals plus their 2 log lines). The race itself is simulated; the refusal, the errno, the exclusion and the retry are real. A first variant that left the occupant mapped (so the maps hid the page anyway) showed the same two `EEXIST` answers but could not prove the exclusion; the run described here replaced it. | per-launch logcat, counters over the saved logs, `pidof` |
| 15 | **The mmap floor from inside the game process** (its SELinux app domain): a probe at module start-up (scratch build) found the lowest accepted address `0x8000`, with the 7 pages below it refused and the first errno `1` (EPERM). Seen in IWD:EE 2.7.3.2 (4 launches) and PST:EE 3.2.2.0 (the launch of fact 16), same as the shell-user probe of fact 9. | logcat `DEVICE TEST floor: lowest accepted 0x8000, 7 pages below it refused (first errno 1)` |
| 16 | **PST with a naturally out-of-reach replacement.** The module with its own veneer disabled and no forcing (it passes its real replacement to the loader): launches 1-27 had it in reach (9 hooks installed, 0 via veneer); on launch 28 it was out of reach and the loader built 7 veneers (`CChitin::IsTouchUI` 8 B, `onNativeTap`/`LongTap`/`DoubleTap` 12 B, `onNativePan`/`Fling` 4 B, `onNativeMouse` 12 B), 9 hooks installed, 0 `not installed`, 0 crashes, no mapping-related `avc: denied`, the process stayed up and the first-call `input mode ... -> desktop UI` decision was logged. | per-launch logcat counters, last launch's full log |

Provenance of facts 14-16 (scratch builds, all signed with the maintainer's throw-away test key; sha256): fact 14 `iwd-proof2.apk` `6c911acc...c5e08f` (`libEEex.so` `0829c298...d3c44`, scratch `libInfinityLoader.so` `20745295...41a96`); facts 15 and 16 `iwd-proof.apk` `5b1ba833...92384` and `pst-proof.apk` `bba3b00e...6a6c0`, which carry the first scratch loader variant (`90c166b3...bbb1f`, the same race hook, left dormant with the property unset in fact 16) and the same `libEEex.so`. The instrumented code is published in the PR comment linked in fact 14; the reviewed PR code does not contain it.

## Decision

1. **Where.** In `hook_backend_aarch64.cpp`, step (2b): if the entry patch would be the 16-byte form **and**
   the target is 4..15 bytes long, the patch becomes a single `b` to a *veneer* that the loader creates. A target
   of 16 bytes or more, or a replacement already in reach, behaves exactly as before; a replacement in reach is
   branched to directly (no extra hop). There is **no C ABI change** (`IL_ABI_VERSION` stays 2).
2. **The veneer** (`veneer_page.h`; the page mapper is injectable so that the retry loop is testable) is the 16-byte absolute jump `ldr x16,#8; br x16; .quad replacement` in its own anonymous page,
   written while read+write and then switched to read+execute for good (W^X, as for trampolines). It is entered
   only through the 4-byte `b`, where x16 is dead (same contract as the long patch). A `br x16` may land on a
   `bti c`.
3. **Order.** Every validation (size, BTI, branches into the patch, x16/x17 in the stolen word) runs against the
   4-byte patch *before* a page is mapped. The veneer is owned by a scope guard until the patch is live, so every
   later failure (relocation, overlap, full table, `patch_code`) unmaps it. A *published* veneer is, like a
   trampoline, never unmapped, not even by `remove_hook`: another thread may still be inside it, and it holds only
   a jump to the replacement.
4. **Placement** (`veneer_placement.h`) is a pure, streaming search over the sorted mappings of `/proc/self/maps`
   (`proc_maps.h`): the free page nearest the target within 112 MiB, never below 64 KiB (`mmap_min_addr`),
   overflow-safe at both ends of the address space. If the kernel refuses the chosen address, it is *excluded* and
   the search is rerun (at most 3 attempts), so a retry can never pick the same page twice. Streaming means no
   fixed buffer that could silently truncate a large map.
5. **`query_protection` is not refactored.** It is the device-verified path of ADR-0005; the new reader is a
   separate unit used only by placement.
6. **Failure is still safe and explicit:** no free page in reach -> `Unsupported`; `mmap`/`mprotect` refused ->
   `SystemError`. The hook is not installed and the game runs untouched, as before.

## Consequences

- Clients no longer need their own veneer code. EEex-Android pinned the loader release `v0.1.0-alpha.4`, which contains this
  change, and deleted `src/near_island*` and its tests ([EEex-Android PR #13](https://github.com/4Luke4/EEex-Android/pull/13),
  merged 2026-12-14; its ADR-0004 item 6 records the device check with an uninstrumented build: IWD 2.7.3.2, 6 launches, veneers built on 2;
  PST 3.2.2.0, 16 launches, veneers built on 1, with the replacement naturally out of reach).
- Cost: one extra direct branch and one extra indirect branch per call of a hooked short function; nothing for
  other hooks; one extra page (4 or 16 KiB) per such hook, at installation time only.
- Hooks installed while a thread is executing the target remain non-atomic (hook.h); unchanged.
- Out of scope here: the "loader service to patch code in place" that EEex-Android ADR-0004 also lists, and veneers
  for the other CPU backends (they are not implemented).

## Pending

- **Other devices, ROMs and games.** Facts 6-16 are one tablet (IWD 2.7.3.2 and PST 3.2.2.0). BG, BG2, SoD and other SELinux policies are not covered.
- **A concurrent race was never observed naturally:** no placement was refused by the kernel on its own in any run. Fact 14 simulates the race by occupying the chosen page just before the loader maps it, which exercises the real kernel refusal and the retry, but not the timing window itself. A large reservation that `/proc/self/maps` does not show could use up all three attempts; the hook is then refused cleanly (`SystemError`).
- The measured floor (facts 9, 15) is one device; another device may set a higher `vm.mmap_min_addr` (this only costs a retry, never a wrong mapping).
- The `MAP_FIXED_NOREPLACE` fallback for kernels older than 4.17 (address compared after `mmap`) is tested with an injected mapper only, not on such a device (the test device's kernel is 6.6).
- That `br x16` may land on a `bti c` is the Arm architecture's rule for BTI; it is not exercised here because the engine libraries carry no BTI marking (ADR-0001).
- Only arm64 has a hook backend; ARMv7/x86 backends will need their own reach analysis.
