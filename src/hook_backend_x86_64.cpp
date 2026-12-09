// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_x86_64.cpp - inline hook backend for x86-64.
//
// STATUS: NOT IMPLEMENTED. This translation unit reserves the architecture slot
// and returns Status::NotImplemented, so that a build can never pretend that a
// hook was installed.
//
// WHAT THE REAL IMPLEMENTATION MUST HANDLE (design notes, not yet verified on
// device against the game libraries):
//   variable-length instructions, so the prologue length must come from a disassembler;
//   RIP-relative operands must be re-encoded.
//
// See docs/ARCHITECTURE.md and docs/adr/0001-hooking-mechanism.md.
#include "infinityloader/hook.h"

#if defined(__x86_64__)

namespace il::backend {

Status install(const HookRequest& /*request*/, HookHandle* /*handle*/) noexcept {
    return Status::NotImplemented;
}

Status remove(HookHandle /*handle*/) noexcept {
    return Status::NotImplemented;
}

}  // namespace il::backend

#endif  // __x86_64__
