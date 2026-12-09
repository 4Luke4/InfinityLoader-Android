// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_x86.cpp - inline hook backend for x86 (32-bit).
//
// STATUS: NOT IMPLEMENTED. This translation unit reserves the architecture slot
// and returns Status::NotImplemented, so that a build can never pretend that a
// hook was installed.
//
// WHAT THE REAL IMPLEMENTATION MUST HANDLE (design notes, not yet verified on
// device against the game libraries):
//   like x86-64 but with absolute addressing and no RIP-relative form.
//
// See docs/ARCHITECTURE.md and docs/adr/0001-hooking-mechanism.md.
#include "infinityloader/hook.h"

#if defined(__i386__)

namespace il::backend {

Status install(const HookRequest& /*request*/, HookHandle* /*handle*/) noexcept {
    return Status::NotImplemented;
}

Status remove(HookHandle /*handle*/) noexcept {
    return Status::NotImplemented;
}

}  // namespace il::backend

#endif  // __i386__
