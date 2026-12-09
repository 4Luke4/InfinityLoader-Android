# ADR-0005: Never remove execute permission from a code page while patching it

- **Status:** Accepted. Verified on one device (below); other devices/ROMs are *pending*.
- **Date:** 2026-12-09
- **Deciders:** project maintainer
- **Relates to:** ADR-0003 (AArch64 hook backend, decision 4 "W^X" is amended here), ADR-0004.

## Context

The first run of a patched Baldur's Gate: EE 2.7.3.2 on a real phone crashed during start-up. This ADR
records the evidence, the root cause and the fix. It is the first device test of the project; before it,
ADR-0003 listed "does SELinux let the app make the game's pages writable" as *pending*.

## Verified facts

Device: Xiaomi 2107113SG, Android 14 (API 34), `arm64-v8a`, 4 KiB pages, MIUI. App: BG:EE 2.7.3.2 patched
by EEex-Android `tools/patch_apk.py` (v0.1.0-alpha.1), installed through the package installer.
Method: `adb logcat -b all` after a cold start (`monkey -p <package> ... 1`); the full log was captured with
`adb logcat -b all -d`.

| # | Fact | Evidence (logcat, tag `InfinityLoader` / `libc` / `DEBUG`) |
| --- | --- | --- |
| 1 | The patched APK is installed, signed by the patcher's key, contains `libEEex.so` and the real (≈805 KB) `libInfinityLoader.so` in `lib/arm64-v8a`, and the dynamic linker loads them: the loader's and EEex's constructors run before the engine. | `InfinityLoader 0.1.0-alpha.1 starting (ABI 2)`, `EEex-Android 0.1.0-alpha.1: loader ...`; `unzip -l` of the pulled `base.apk` |
| 2 | While `libBaldursGate.so` is still being loaded, `resolve_symbol` already finds the engine library and `CTlkTable::AddTlkFile` (closes ADR-0004 pending item 1). | the hook was installed from the constructor chain, before the `nativeloader: Load .../libBaldursGate.so` line |
| 3 | **Old behaviour.** The page holding the target was made read+write (execute removed) successfully, the patch was written, and the restore to read+execute failed. | `E InfinityLoader: restoring protection of 0x7265076000 failed: errno=13 (Permission denied)` |
| 4 | The process then died with `SIGSEGV`, `SEGV_ACCERR`, fault address **equal to the program counter**: an instruction fetch from a page that is no longer executable. The faulting function is on the very page of fact 3. | `F libc: Fatal signal 11 (SIGSEGV), code 2 (SEGV_ACCERR), fault addr 0x726507683c`; tombstone: `pc ...94283c libBaldursGate.so (CTlkTable::CTlkTable()+0)`, called from `CBaldurChitin::CBaldurChitin(int, char**)` |
| 5 | **New behaviour.** With execute kept throughout, the hook installs (16-byte patch), the dialog.tlk override reports installed, the process stays alive, Play licensing answers, the OBB files are found and the game reaches its main menu. | `hook 'CTlkTable::AddTlkFile' installed ... (16-byte patch, trampoline ...)`, `dialog.tlk override installed (hook 1)`, screenshot of the main menu taken with `adb exec-out screencap -p` |

## Root cause

ADR-0003 chose "read+write for the store, then restore the original protection" (a textbook W^X
sequence). On this device the *second* `mprotect` is refused with `EACCES`, so the page stays `rw-` and
the next instruction fetch from it faults. The failure was invisible to the host and qemu tests because
neither enforces an SELinux policy.

*Inferred, not proven:* the kernel refuses to **add** `PROT_EXEC` to a private file mapping that has been
modified (copy-on-write); in SELinux terms the `execmod` permission, which ordinary app domains lack. No
`avc: denied` line for the app appears in the captured `adb logcat -b all` output (only unrelated denials for
the shell domain do), so the exact permission was not observed. What *is* established is the
sequence in facts 3-5.

## Decision

1. `patch_code` only ever **adds** `PROT_WRITE` to a page (`il::writable_protection`,
   `include/infinityloader/page_protection.h`) and later removes it again. A page that is executable on
   entry is executable at every instant, on every error path. Removing `PROT_WRITE` does not add a
   permission, so the restore step is not subject to the check that failed.
2. A failed restore is now a logged warning, not an error, once the patch was written: the patch is live,
   so the hook is reported as installed and the icache is flushed. The page then stays writable and
   executable, which is a smaller harm than a crashed game.
3. This amends ADR-0003 decision 4: **trampoline pages stay strictly W^X** (they are anonymous memory we
   own; that path worked on the device), while the *game's* code pages are briefly `rwx`. That is the price
   of patching file-backed code under this policy.
4. The rule is pinned by `tests/test_page_protection.cpp` (mutation-checked: dropping `PROT_EXEC` from the
   helper fails three checks). It cannot test the kernel policy itself.

## Alternatives considered

- Write through `/proc/self/mem` (never changes the mapping's protection). Not needed once decision 1
  worked on the device; keep as the fallback if another ROM refuses `rwx`.
- Relink/rewrite the target statically in the patcher. Far more invasive; deferred.

## Pending

- Other devices, Android versions and ROMs: whether `mprotect` to `rwx` of a file-backed text page is
  accepted everywhere. If it is refused, `patch_code` returns `SystemError` with the errno logged and the
  page is untouched (the game starts without the hook).
- The same test for the other four games (BG2, IWD, SoD, PST) and the other ABIs.
- That the `dialog.tlk` override actually loads a user file (ROADMAP Milestone 0 item 4).
