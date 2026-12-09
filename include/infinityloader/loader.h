// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// loader.h - the stable C ABI between the loader and its clients (EEex-Android).
//
// WHY A C ABI?
//   EEex-Android is built and released separately. A plain C interface has no
//   name mangling, no STL types and no exceptions crossing the boundary, so the
//   two libraries can be compiled by different NDK versions without breaking.
//
// LIFECYCLE
//   1. The patched game loads libInfinityLoader.so (see ADR-0001 for how).
//   2. The library's constructor runs `il_loader_start()` once.
//   3. Clients registered with il_register_module() are initialised in order.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IL_API __attribute__((visibility("default")))

/// ABI version. Bumped on any incompatible change to this header.
#define IL_ABI_VERSION 2

/// Services the loader offers to clients, as a table of function pointers.
///
/// WHY A TABLE AND NOT MORE EXPORTED FUNCTIONS?
///   The dynamic linker (bionic) binds every imported symbol when a library is loaded. If
///   libEEex.so imported a function that an older libInfinityLoader.so lacks, `dlopen` would fail,
///   the game's own library (which depends on libEEex.so) would fail with it, and the game would
///   crash at start-up before any version check could run. With a table the only import is
///   il_register_module(); a client checks `abi_version` and `api->size` at run time and degrades
///   gracefully. See docs/adr/0004-client-api-table.md.
///
/// EVOLUTION RULE: members are only ever appended. `size` is sizeof(il_api) of the loader that
/// built the table; a client may use a member only if `api->size` covers it.
///
/// All functions return an il::Status value as int32_t (0 = success). They are for the loader's
/// init phase only (module init functions), before the game starts other threads.
typedef struct il_api {
    uint32_t size;  ///< sizeof(il_api) in the loader's build

    /// Tier-1 lookup of an exported symbol in the loaded library whose path ends with
    /// `module_suffix` (e.g. "libBaldursGate.so"). `size` may be NULL; otherwise it receives
    /// the symbol's size in bytes, which install_hook needs as `target_size`.
    int32_t (*resolve_symbol)(const char* module_suffix, const char* mangled_name, void** address,
                              size_t* size);

    /// Install an inline hook on `target` (see hook.h for what that means). `*original` receives
    /// the trampoline that runs the original code; `*handle` receives an opaque id.
    /// Fails with NotImplemented on CPU architectures whose backend is not written yet.
    int32_t (*install_hook)(const char* name, void* target, size_t target_size, void* replacement,
                            void** original, uint32_t* handle);
} il_api;

typedef struct il_host_info {
    uint32_t abi_version;        ///< IL_ABI_VERSION the loader was built with
    const char* loader_version;  ///< SemVer string, e.g. "0.1.0" (never null)
    const il_api* api;           ///< service table (never null in ABI 2); see il_api
} il_host_info;

/// Signature of a client module's init entry point. Return 0 on success; any
/// non-zero value is logged and that module is skipped (the game keeps running).
typedef int32_t (*il_module_init_fn)(const il_host_info* host);

/// Register a client module. May be called from a static constructor of the
/// client library. Returns 0 on success, a non-zero il::Status otherwise.
IL_API int32_t il_register_module(const char* name, il_module_init_fn init);

/// Runs all registered modules. Called by the loader itself; exposed for tests.
IL_API int32_t il_loader_start(void);

#ifdef __cplusplus
}  // extern "C"
#endif
