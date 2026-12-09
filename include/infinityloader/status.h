// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// status.h - the single error vocabulary used by every InfinityLoader module.
//
// WHY NOT EXCEPTIONS?
//   This library is injected into a game process that was built without our
//   cooperation. We compile with -fno-exceptions -fno-rtti for three reasons:
//     1. An exception that unwinds through a *hooked* game frame would need
//        unwind tables for our trampolines, which we do not (and must not)
//        generate. Unwinding through them is undefined behaviour.
//     2. It removes the dependency on the C++ unwinder runtime, shrinking the
//        loader and its startup cost.
//     3. Every failure becomes an explicit value the caller must look at, which
//        is what you want when a failed hook could silently corrupt the game.
//   So every fallible function returns a `Status` and reports results through
//   out-parameters.
#pragma once

#include <cstdint>

namespace il {

/// Result of a fallible operation. `Ok` is deliberately 0 so `if (st != Status::Ok)`
/// reads naturally and C callers can treat the value as an int error code.
enum class Status : std::int32_t {
    Ok = 0,
    /// The requested feature is part of the design but has not been written yet.
    /// This is returned instead of silently doing nothing, so that a partially
    /// finished feature can never be mistaken for a working one.
    NotImplemented = 1,
    /// A caller-supplied argument was null, malformed or out of range.
    InvalidArgument = 2,
    /// A module, symbol or pattern could not be found.
    NotFound = 3,
    /// A pattern matched more than once where a unique match was required.
    Ambiguous = 4,
    /// The input is well-formed but belongs to something we do not support
    /// (for example an unknown CPU architecture or ELF class).
    Unsupported = 5,
    /// The operating system refused (mprotect failed, dlopen failed, ...).
    SystemError = 6,
    /// Data read from the game image is inconsistent (truncated ELF tables ...).
    Corrupt = 7,
};

/// Stable, human readable name of a status. Never returns null. The strings are
/// used in log lines and CI diagnostics, so they are part of the interface.
const char* to_string(Status status) noexcept;

}  // namespace il
