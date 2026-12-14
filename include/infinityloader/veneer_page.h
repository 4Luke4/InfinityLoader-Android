// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// veneer_page.h - map a page near a hook target that holds a jump to the real replacement.
//
// See veneer_placement.h for why a veneer exists and how the page address is chosen, and
// docs/adr/0007-short-function-veneer.md for the decision. This unit adds the part that talks to
// the kernel: map the chosen address, fill the page, make it read+execute, and - if the kernel
// refuses the address - pick a different one and try again.
//
// WHY IT IS ITS OWN UNIT
//   The refuse -> exclude -> retry loop cannot be provoked on demand with the real kernel, so the
//   one call that can be refused (mapping the page) is injectable (`MapPageFn`). The tests hand
//   in a mapper that refuses chosen addresses and check that every retry tries a *different*
//   page. Production passes nothing and gets plain mmap(2). The code is portable POSIX +
//   integer arithmetic (the veneer's bytes are plain data), so the test runs on every host.
#pragma once

#include <cstddef>
#include <cstdint>

#include "infinityloader/status.h"

namespace il {

/// How many different pages are tried before giving up.
inline constexpr int kVeneerAttempts = 3;

/// Map one anonymous, private, read+write page of `size` bytes, ideally at `address`.
/// Returns the mapped address, or MAP_FAILED with errno set. The production mapper passes
/// MAP_FIXED_NOREPLACE, so an occupied address is refused instead of being replaced; kernels
/// older than 4.17 ignore that flag and may return a different address, which the caller checks.
using MapPageFn = void* (*)(void* address, std::size_t size);

/// Map a page within reach of `target` containing `ldr x16,#8; br x16; .quad replacement`, then
/// make it read+execute (W^X: never writable again) and flush the instruction cache.
/// `*out` receives its address. `name` is only used in log lines. `map_page` may be nullptr
/// (use mmap).
///
/// Status: Unsupported if no free page lies within reach; SystemError if the kernel refuses
/// every attempt or mprotect fails. On any failure nothing stays mapped.
Status create_veneer_page(std::uintptr_t target, std::uintptr_t replacement, const char* name,
                          void** out, MapPageFn map_page = nullptr) noexcept;

}  // namespace il
