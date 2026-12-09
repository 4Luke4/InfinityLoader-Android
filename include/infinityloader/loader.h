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

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IL_API __attribute__((visibility("default")))

/// ABI version. Bumped on any incompatible change to this header.
#define IL_ABI_VERSION 1

typedef struct il_host_info {
    uint32_t abi_version;        ///< IL_ABI_VERSION the loader was built with
    const char* loader_version;  ///< SemVer string, e.g. "0.1.0" (never null)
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
