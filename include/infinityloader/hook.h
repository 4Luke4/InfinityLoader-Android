// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook.h - inline function hooking (the heart of the loader).
//
// WHAT AN INLINE HOOK IS
//   To intercept a game function F we overwrite the first few instructions of F
//   with a jump to our own function R (the *replacement*). The instructions we
//   overwrote are copied into a small executable stub, the *trampoline*, followed
//   by a jump back into F just after the overwritten bytes. R can then call the
//   trampoline to run the original behaviour:
//
//        caller --> F:  [ jump R ][ rest of F ... ]
//                           |
//                           v
//                        R(...)  --calls original-->  trampoline:
//                                                       [ saved F prologue ]
//                                                       [ jump F + n       ]
//
//   Relative instructions (PC-relative loads, branches) in the saved prologue
//   must be *relocated*, because they no longer execute at their original
//   address. This is the difficult, ISA-specific part, and the reason each CPU
//   architecture has its own backend (hook_aarch64.cpp, hook_arm.cpp, ...).
//
// WHY INLINE HOOKS AND NOT PLT/GOT PATCHING?
//   PLT/GOT patching only intercepts calls through the dynamic linker's import
//   tables, i.e. calls *into other libraries*. The game's own C++ methods call
//   each other directly, so they are invisible to it. Inline hooks reach those.
//   See docs/adr/0001-hooking-mechanism.md for the full trade-off analysis.
//
// PERFORMANCE CONTRACT
//   * Installation happens once, at load time; it may allocate and call mprotect.
//   * The trampolines themselves must not allocate, take locks or call into libc.
//     A hooked function can be on the render path, so its overhead must be a
//     couple of branches.
#pragma once

#include <cstddef>
#include <cstdint>

#include "infinityloader/status.h"

namespace il {

/// Opaque identifier of an installed hook (0 is never valid).
using HookHandle = std::uint32_t;

struct HookRequest {
    /// Human-readable name used in logs ("CInfGame::AIUpdate"). Must outlive the call.
    const char* name = nullptr;
    /// Address of the function to hook, as resolved by the Resolver.
    void* target = nullptr;
    /// Size in bytes of the target function (an ELF symbol's `st_size`, which
    /// `resolve_symbol` reports). Backends need it to prove that the bytes they
    /// overwrite belong to the function and that no branch lands inside them.
    /// 0 means "unknown" and makes size-aware backends refuse the hook. On AArch64 a target of
    /// 4..15 bytes is still hookable even if `replacement` is out of reach of a 4-byte branch:
    /// the backend then places a veneer page near the target (ADR-0007).
    std::size_t target_size = 0;
    /// Function to run instead. It must have exactly the target's signature and
    /// calling convention.
    void* replacement = nullptr;
    /// Receives the address of the trampoline that runs the original code. The
    /// caller must store it in a pointer of the target's function type.
    void** original = nullptr;
};

/// CPU architecture the loader was built for (compile-time constant).
enum class Arch : std::uint8_t { Arm64, Arm32, X86_64, X86, Unknown };

/// The architecture this binary was compiled for.
constexpr Arch current_arch() noexcept {
#if defined(__aarch64__)
    return Arch::Arm64;
#elif defined(__arm__)
    return Arch::Arm32;
#elif defined(__x86_64__)
    return Arch::X86_64;
#elif defined(__i386__)
    return Arch::X86;
#else
    return Arch::Unknown;
#endif
}

/// Install an inline hook. Thread-safety: call only from the loader's init phase,
/// before the game starts its worker threads.
///
/// STATUS: the AArch64 backend is implemented (see hook_backend_aarch64.cpp and
/// docs/adr/0003-aarch64-hook-backend.md); the other backends still return
/// Status::NotImplemented.
Status install_hook(const HookRequest& request, HookHandle* handle) noexcept;

/// Remove a hook and restore the original bytes.
Status remove_hook(HookHandle handle) noexcept;

// ---- Per-architecture backends (one translation unit each) -----------------
// Selected at compile time; exactly one is built into any binary.
namespace backend {
Status install(const HookRequest& request, HookHandle* handle) noexcept;
Status remove(HookHandle handle) noexcept;
}  // namespace backend

}  // namespace il
