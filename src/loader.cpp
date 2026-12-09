// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// loader.cpp - registry of client modules and the startup sequence.
//
// THREADING MODEL
//   Everything here runs from dynamic-library constructors, which the dynamic
//   linker executes one at a time while the library is being loaded. There is
//   therefore no concurrent access and no lock; adding one would only create
//   a deadlock risk inside the loader lock.
#include "infinityloader/loader.h"

#include <cstring>

#include "infinityloader/loader_api.h"
#include "infinityloader/log.h"
#include "infinityloader/status.h"
#include "version.h"

namespace {

constexpr int kMaxModules = 16;

struct Module {
    const char* name;
    il_module_init_fn init;
    bool initialised;
};

// Plain-old-data with constant initialisation: safe to use from static
// constructors of *other* libraries that run before ours (no init-order fiasco).
Module g_modules[kMaxModules];
int g_module_count = 0;
bool g_started = false;

// `api` is filled in by il_loader_start() before any module runs (host_api() is a function call, so
// it cannot be part of the constant initialiser).
il_host_info g_host = {IL_ABI_VERSION, IL_VERSION_STRING, nullptr};

void run_module(Module& module) {
    if (module.initialised) return;
    module.initialised = true;  // mark first: a failing module must not be retried
    const int32_t rc = module.init(&g_host);
    if (rc != 0) {
        IL_LOGE("module '%s' init failed (code %d); continuing without it", module.name, rc);
    } else {
        IL_LOGI("module '%s' initialised", module.name);
    }
}

}  // namespace

extern "C" {

int32_t il_register_module(const char* name, il_module_init_fn init) {
    if (name == nullptr || init == nullptr)
        return static_cast<int32_t>(il::Status::InvalidArgument);
    if (g_module_count >= kMaxModules) return static_cast<int32_t>(il::Status::Unsupported);
    // Reject duplicates: registering twice would run init twice.
    for (int i = 0; i < g_module_count; ++i) {
        if (std::strcmp(g_modules[i].name, name) == 0) {
            return static_cast<int32_t>(il::Status::InvalidArgument);
        }
    }
    g_modules[g_module_count] = Module{name, init, false};
    Module& added = g_modules[g_module_count++];
    // A client that registers after startup (library loaded later) still gets
    // initialised, instead of being silently ignored.
    if (g_started) run_module(added);
    return 0;
}

int32_t il_loader_start(void) {
    if (g_started) return 0;
    g_started = true;
    g_host.api = il::host_api();
    IL_LOGI("InfinityLoader %s starting (ABI %d)", IL_VERSION_STRING, IL_ABI_VERSION);
    for (int i = 0; i < g_module_count; ++i) run_module(g_modules[i]);
    return 0;
}

}  // extern "C"
