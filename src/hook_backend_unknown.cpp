// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_unknown.cpp - fallback for CPU architectures we do not support, so
// that the library still links (and reports Unsupported) instead of failing with
// an undefined-symbol error far from the cause.
#include "infinityloader/hook.h"

#if !defined(__aarch64__) && !defined(__arm__) && !defined(__x86_64__) && !defined(__i386__)

namespace il::backend {

Status install(const HookRequest& /*request*/, HookHandle* /*handle*/) noexcept {
    return Status::Unsupported;
}

Status remove(HookHandle /*handle*/) noexcept {
    return Status::Unsupported;
}

}  // namespace il::backend

#endif
