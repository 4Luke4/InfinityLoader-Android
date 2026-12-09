// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// loader_api.cpp - implementation of the C ABI service table (il_api).
//
// These are thin adapters: they translate the C types of loader.h into the C++ types of
// resolver.h / hook.h and the il::Status result back into a plain int32_t. Keeping the
// adapters this thin means all real behaviour (and all real tests) stay in the C++ core.
//
// NO EXCEPTIONS, NO ALLOCATION: the adapters are called from a client's init function, i.e.
// inside a dynamic-library constructor, where neither is acceptable (see status.h).
#include "infinityloader/loader_api.h"

#include <cstddef>
#include <cstdint>

#include "infinityloader/hook.h"
#include "infinityloader/resolver.h"
#include "infinityloader/status.h"

namespace {

int32_t api_resolve_symbol(const char* module_suffix, const char* mangled_name, void** address,
                           size_t* size) {
    // Check the C strings here too (il::resolve_symbol only checks the name and the out-pointer):
    // a client bug must come back as an error code, not as a crash inside the game process.
    if (module_suffix == nullptr || mangled_name == nullptr || address == nullptr) {
        return static_cast<int32_t>(il::Status::InvalidArgument);
    }
    return static_cast<int32_t>(il::resolve_symbol(module_suffix, mangled_name, address, size));
}

int32_t api_install_hook(const char* name, void* target, size_t target_size, void* replacement,
                         void** original, uint32_t* handle) {
    // Argument validation (nulls, target == replacement) happens in il::install_hook.
    il::HookRequest request;
    request.name = name;
    request.target = target;
    request.target_size = target_size;
    request.replacement = replacement;
    request.original = original;
    il::HookHandle out = 0;
    const il::Status status = il::install_hook(request, handle != nullptr ? &out : nullptr);
    if (status == il::Status::Ok) *handle = out;
    return static_cast<int32_t>(status);
}

// `const` + constant initialisation => lives in .rodata, no constructor runs for it.
const il_api g_api = {static_cast<uint32_t>(sizeof(il_api)), api_resolve_symbol, api_install_hook};

}  // namespace

namespace il {

const il_api* host_api() noexcept {
    return &g_api;
}

}  // namespace il
