// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_aarch64.cpp - inline hook backend for AArch64 (arm64-v8a).
//
// STATUS: NOT IMPLEMENTED. This translation unit reserves the architecture slot
// and returns Status::NotImplemented, so that a build can never pretend that a
// hook was installed.
//
// WHAT THE REAL IMPLEMENTATION MUST HANDLE (design notes, not yet verified on
// device against the game libraries):
//   fixed 4-byte instructions; a branch is B imm26 (+-128 MiB) or LDR+BR for long range;
//   PC-relative ADRP/ADR/LDR-literal must be relocated; BTI landing pads (if present) must be
//   preserved.
//
// See docs/ARCHITECTURE.md and docs/adr/0001-hooking-mechanism.md.
#include "infinityloader/hook.h"

#if defined(__aarch64__)

namespace il::backend {

Status install(const HookRequest& /*request*/, HookHandle* /*handle*/) noexcept {
    return Status::NotImplemented;
}

Status remove(HookHandle /*handle*/) noexcept {
    return Status::NotImplemented;
}

}  // namespace il::backend

#endif  // __aarch64__
