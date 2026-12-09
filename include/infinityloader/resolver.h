// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// resolver.h - turn "the function I want" into an address in the running game.
//
// TWO-TIER STRATEGY (see docs/adr/0001-hooking-mechanism.md)
//   Tier 1 - exported symbol name. The game libraries export tens of thousands of
//            mangled C++ names in their dynamic symbol table, so most functions
//            can be found exactly and cheaply with no guessing.
//   Tier 2 - byte pattern. For anything not exported, scan the executable
//            segments for a unique signature (see pattern.h).
//
//   Neither tier ever uses a hard-coded address: addresses change with every game
//   build and with ASLR. A lookup either finds the thing, or fails loudly.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "infinityloader/pattern.h"
#include "infinityloader/status.h"

namespace il {

/// Find an already-loaded module whose file path ends with `module_suffix`
/// (for example "libBaldursGate.so") and return its address range.
Status find_module(const char* module_suffix, std::uintptr_t* base, std::size_t* size) noexcept;

/// Tier 1: resolve a defined, exported symbol in `module_suffix`. If `size` is non-null it
/// receives the symbol's size in bytes (needed by HookRequest::target_size).
Status resolve_symbol(const char* module_suffix, const char* mangled_name, void** address,
                      std::size_t* size = nullptr) noexcept;

/// Tier 2: resolve a function by byte pattern inside the executable segments of
/// `module_suffix`. Requires exactly one match (otherwise Ambiguous / NotFound),
/// then adds `offset_in_pattern` to the match address, so a pattern may anchor
/// somewhere inside the function rather than at its first byte.
Status resolve_pattern(const char* module_suffix, std::string_view pattern_text,
                       std::ptrdiff_t offset_in_pattern, void** address) noexcept;

}  // namespace il
