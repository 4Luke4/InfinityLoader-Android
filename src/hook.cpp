// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook.cpp - argument validation shared by all architectures. The architecture
// specific work lives in hook_backend_*.cpp.
#include "infinityloader/hook.h"

#include "infinityloader/log.h"

namespace il {

Status install_hook(const HookRequest& request, HookHandle* handle) noexcept {
    // Validate once here so each backend can assume well-formed input.
    if (request.name == nullptr || request.target == nullptr || request.replacement == nullptr ||
        request.original == nullptr || handle == nullptr) {
        return Status::InvalidArgument;
    }
    if (request.target == request.replacement) return Status::InvalidArgument;

    *handle = 0;
    const Status st = backend::install(request, handle);
    if (st != Status::Ok) {
        IL_LOGE("hook '%s' not installed: %s", request.name, to_string(st));
    }
    return st;
}

Status remove_hook(HookHandle handle) noexcept {
    if (handle == 0) return Status::InvalidArgument;
    return backend::remove(handle);
}

}  // namespace il
