// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// Tests the module registry, the status vocabulary and the hook front-end.
#include <cstring>

#include "check.h"
#include "infinityloader/hook.h"
#include "infinityloader/loader.h"

namespace {
int g_init_calls = 0;
int g_late_calls = 0;
const il_host_info* g_seen_host = nullptr;

int32_t ok_module(const il_host_info* host) {
    ++g_init_calls;
    g_seen_host = host;
    return 0;
}
int32_t late_module(const il_host_info*) {
    ++g_late_calls;
    return 0;
}
int32_t failing_module(const il_host_info*) {
    return 7;
}

int dummy_target() {
    return 1;
}
int dummy_replacement() {
    return 2;
}
}  // namespace

int main() {
    // ---- status names are stable and never null ----
    CHECK(std::strcmp(il::to_string(il::Status::Ok), "Ok") == 0);
    CHECK(std::strcmp(il::to_string(il::Status::NotImplemented), "NotImplemented") == 0);
    CHECK(il::to_string(static_cast<il::Status>(12345)) != nullptr);

    // ---- registry ----
    CHECK(il_register_module(nullptr, ok_module) != 0);
    CHECK(il_register_module("a", nullptr) != 0);
    CHECK(il_register_module("a", ok_module) == 0);
    CHECK(il_register_module("a", ok_module) != 0);  // duplicate name rejected
    CHECK(il_register_module("bad", failing_module) == 0);
    CHECK(g_init_calls == 0);  // nothing runs before start

    CHECK(il_loader_start() == 0);
    CHECK(g_init_calls == 1);
    CHECK(g_seen_host != nullptr && g_seen_host->abi_version == IL_ABI_VERSION);
    CHECK(g_seen_host != nullptr && g_seen_host->loader_version[0] != '\0');
    CHECK(il_loader_start() == 0);  // idempotent
    CHECK(g_init_calls == 1);

    CHECK(il_register_module("late", late_module) == 0);  // registered after start
    CHECK(g_late_calls == 1);

    // ---- hook front-end: validation, then honest NotImplemented/Unsupported ----
    void* original = nullptr;
    il::HookHandle handle = 0;
    il::HookRequest request;
    CHECK(il::install_hook(request, &handle) == il::Status::InvalidArgument);  // empty request

    request.name = "dummy";
    request.target = reinterpret_cast<void*>(&dummy_target);
    request.replacement = reinterpret_cast<void*>(&dummy_replacement);
    request.original = &original;
    const il::Status st = il::install_hook(request, &handle);
    // A stub backend must never claim success, and the AArch64 backend refuses a request whose
    // target_size is unknown (0) - this request leaves it unset.
    CHECK(st != il::Status::Ok);
    CHECK(handle == 0);

    request.replacement = request.target;  // hooking a function onto itself
    CHECK(il::install_hook(request, &handle) == il::Status::InvalidArgument);
    CHECK(il::remove_hook(0) == il::Status::InvalidArgument);

    // ---- C ABI service table (il_api) ----
    CHECK(g_seen_host != nullptr && g_seen_host->api != nullptr);
    const il_api* api = g_seen_host != nullptr ? g_seen_host->api : nullptr;
    if (api != nullptr) {
        CHECK(api->size == sizeof(il_api));
        CHECK(api->resolve_symbol != nullptr && api->install_hook != nullptr);

        // Argument validation must come back as codes, never crash.
        void* addr = nullptr;
        size_t sym_size = 0;
        const auto invalid = static_cast<int32_t>(il::Status::InvalidArgument);
        CHECK(api->resolve_symbol(nullptr, "strlen", &addr, &sym_size) == invalid);
        CHECK(api->resolve_symbol("libc.so.6", nullptr, &addr, &sym_size) == invalid);
        CHECK(api->resolve_symbol("libc.so.6", "strlen", nullptr, &sym_size) == invalid);
        CHECK(api->install_hook(nullptr, nullptr, 0, nullptr, nullptr, nullptr) == invalid);
        uint32_t h = 123;
        CHECK(api->install_hook("dummy", reinterpret_cast<void*>(&dummy_target), 0,
                                reinterpret_cast<void*>(&dummy_replacement), &original, &h) != 0);
        CHECK(h == 123 || h == 0);  // an error never hands out a live handle
        CHECK(api->install_hook("dummy", reinterpret_cast<void*>(&dummy_target), 0,
                                reinterpret_cast<void*>(&dummy_replacement), &original,
                                nullptr) == invalid);

        // Status mapping: a missing module is NotFound, with `size` left alone.
        sym_size = 77;
        CHECK(api->resolve_symbol("no_such_library.so", "strlen", &addr, &sym_size) ==
              static_cast<int32_t>(il::Status::NotFound));
        CHECK(sym_size == 77);
    }

    return TEST_MAIN_RETURN();
}
