// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_arm.cpp - inline hook backend for 32-bit ARM (armeabi-v7a).
//
// STATUS: NOT IMPLEMENTED. This translation unit reserves the architecture slot
// and returns Status::NotImplemented, so that a build can never pretend that a
// hook was installed.
//
// WHAT THE REAL IMPLEMENTATION MUST HANDLE (design notes, not yet verified on
// device against the game libraries):
//   ARM and Thumb-2 instruction sets mix in one binary (bit 0 of the address selects Thumb); IT
//   blocks and PC-relative loads need special relocation.
//
// See docs/ARCHITECTURE.md and docs/adr/0001-hooking-mechanism.md.
#include "infinityloader/hook.h"

#if defined(__arm__)

namespace il::backend {

Status install(const HookRequest& /*request*/, HookHandle* /*handle*/) noexcept {
    return Status::NotImplemented;
}

Status remove(HookHandle /*handle*/) noexcept {
    return Status::NotImplemented;
}

}  // namespace il::backend

#endif  // __arm__
