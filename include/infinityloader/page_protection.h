// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// page_protection.h - which memory protection a code page gets while we patch it.
//
// WHY THIS IS A SEPARATE, TINY HEADER
//   The rule below was learned from a real crash (docs/adr/0005-keep-exec-while-patching.md), and
//   the rule is easy to break by "tidying up". Keeping it as a pure function lets a host unit test
//   pin it down, because the SELinux behaviour that motivates it can only be observed on a device.
#pragma once

#include <sys/mman.h>

namespace il {

/// Protection to apply to a page that is about to be written, given its current protection.
///
/// THE RULE: never remove PROT_EXEC from a page that has it, only add PROT_WRITE.
///
/// Why. The game's code pages are *private file mappings* of libBaldursGate.so. Android's SELinux
/// policy denies the `execmod` permission to ordinary apps: re-adding PROT_EXEC to a private file
/// mapping that has already been modified (copy-on-write, i.e. after we patched it) fails with
/// EACCES. The previous strategy (read+write for the store, then restore read+execute) therefore
/// worked for the first half and failed for the second: the page stayed non-executable and the
/// game crashed with SEGV_ACCERR on its next instruction fetch from that page (observed on a
/// Xiaomi 2107113SG, Android 14, see ADR-0005). The kernel only runs that check when a mapping
/// *gains* PROT_EXEC, so a page that keeps PROT_EXEC throughout is never subject to it.
constexpr int writable_protection(int original) noexcept {
    return original | PROT_WRITE;
}

}  // namespace il
