# ADR-0003: AArch64 inline-hook backend

- **Status:** Proposed. Implemented and tested on the host (encoder) and under `qemu-aarch64`
  (execution). **Nothing was run on a real device**; items marked *pending* must be confirmed there.
- **Date:** 2026-12-09
- **Deciders:** project maintainer
- **Relates to:** ADR-0001 (mechanism: inline trampolines), ADR-0002 (first hook target),
  ROADMAP Milestone 2 item 4.

## Context

The first tweak (EEex-Android: `dialog.tlk` override) needs `CTlkTable::AddTlkFile` hooked on arm64-v8a,
the ABI of nearly every current phone. ADR-0001 chose inline hooks; this ADR records how the AArch64
backend works, what it proves before it patches, and what remains unverified.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The relocator's encodings match the NDK assembler: every golden word in `tests/test_arm64_insn.cpp` was produced by `clang --target=aarch64-linux-android21 -march=armv8.5-a -c` and read back with `llvm-objdump -d` (command in the file header). | `nix develop -c ctest --test-dir build/host` |
| 2 | A relocated PC-relative instruction still reaches the same absolute destination, for 20,000 deterministic random (instruction, old pc, new pc) triples covering near and far placements. | `test_fuzz_semantics` |
| 3 | Real execution: a function whose first four instructions are `ldr x2,<lit>`, `adr x3,<lit>`, `cbz x0,+16`, `add` returns the same values hooked and un-hooked, with a 4-byte `b` patch (1 stolen instruction) **and** a 16-byte patch (4 stolen instructions); the bytes are restored exactly on removal. | `tests/test_hook_aarch64.cpp` under `qemu-aarch64` 11.1.2 (`tools/run_qemu_tests.sh`) |
| 4 | Refusals work: unknown size, misaligned target, function shorter than the patch, branch into the overwritten bytes (16-byte patch only; the same function is hookable with a 4-byte patch), exclusive load, `bti c` first instruction, overlapping hook, double removal. | same test |
| 5 | Mutation check: disabling the `cbz` relocation makes `test_arm64_insn` fail with specific `CHECK FAILED` lines. | run during development |
| 6 | NDK executables are dynamic bionic binaries and cannot run under qemu-user on a glibc host. A **static** build works if the TLS segment is 64-byte aligned and the platform level is >= 29 (lower levels use emulated TLS, so an aligned `__thread` variable never reaches the TLS segment). | spike: static `clang` API 21 aborted with "TLS segment is underaligned"; API 29 + aligned `__thread` ran |

## Decision

1. **Entry patch.** `b <replacement>` (4 bytes) when the replacement is within +-128 MiB, otherwise
   `ldr x16,#8; br x16; .quad replacement` (16 bytes). Only x16 (IP0), a scratch register by AAPCS64,
   is clobbered. Consequence: a function that *expects* x16/x17 live on entry (a PLT/linker veneer) must
   not be hooked.
2. **Relocation by re-encode-or-expand.** The trampoline is mapped wherever the kernel chooses, so most
   PC-relative displacements will not fit after the move (`b.cond`/`cbz`/`ldr`-literal reach 1 MiB,
   `tbz` 32 KiB, `adr` 1 MiB, `b`/`bl` 128 MiB). Each such instruction is re-encoded when it fits and
   otherwise expanded into a position-independent sequence (`movz/movk` into x16/x17, inverted
   conditional branch over an absolute jump, `blr x17` for calls). `prfm` literal is dropped to a `nop`
   (a hint). Load/store-exclusive instructions and `bc.cond` are refused. See `arm64_insn.h`.
3. **Safety scan before patching** (needs `HookRequest::target_size`, i.e. the symbol's `st_size`): the
   hook is refused if any direct branch in the function lands strictly inside the overwritten bytes
   (a branch to the first byte is fine: it re-enters through the hook), if any `adr`/`ldr` literal reads
   them, if the function starts with `bti`, or if it is smaller than the patch. *Limits:* indirect
   branches and jump tables cannot be followed, and literal data embedded in a function can look like a
   branch, which can only cause a refusal, never a missed one for direct branches.
4. **W^X.** Each trampoline lives in its own anonymous page: written while read+write, then switched to
   read+execute and never made writable again. The target's pages are switched to read+write (not
   executable) just for the store, then restored to the protection read from `/proc/self/maps`. One page
   per hook costs one page (4 or 16 KiB) each, acceptable for tens to hundreds of hooks; a shared pool
   would need a dual mapping and is deferred.
5. **Removal** restores the saved bytes (refusing, with `Corrupt`, if someone else changed them) but
   leaks the trampoline page on purpose: another thread may still be inside it.
6. **Install before the game starts threads.** Patching up to 16 bytes of live code is not atomic.

## Pending (needs a device or further analysis)

- Whether Android's SELinux policy permits `mprotect(PROT_READ|PROT_WRITE)` on the file-backed text of
  `libBaldursGate.so` for a targetSdk-36 app. The backend logs the exact `errno` and returns
  `SystemError` if not; fallbacks (writing through `/proc/self/mem`, or relinking) are not designed.
- Real instruction-cache behaviour (qemu does not model it).
- The real `AddTlkFile` prologue was inspected statically (ADR-0002 fact 10: no PC-relative instruction,
  no `bti`/`paciasp`); hooking it on a device is the follow-up PR. The expansion paths are therefore
  covered by synthetic tests only.
- Placing the trampoline near the target (to get the 4-byte entry patch more often) is not implemented.
- ARMv7 (ARM + Thumb-2), x86 and x86_64 backends.

## Consequences

- `HookRequest` gained `target_size`; `resolve_symbol` / `find_symbol` return a symbol's size.
- CI executes the AArch64 tests under qemu-user in the existing `build` job (the dev shell gained
  `qemu-user`).
