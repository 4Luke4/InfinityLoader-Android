// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// veneer_placement.h - choose where a "veneer" page may be mapped so that a 4-byte `b` reaches it.
//
// THE PROBLEM THIS SOLVES (docs/adr/0007-short-function-veneer.md)
//   The AArch64 backend diverts a hooked function with one of two entry patches:
//       * `b <replacement>`                      4 bytes, reach +-128 MiB;
//       * `ldr x16,#8; br x16; .quad <replacement>`  16 bytes, reach: the whole address space.
//   A game function shorter than 16 bytes (`CChitin::IsTouchUI` is 8 bytes, `onNativeMouse` 12)
//   has no room for the 16-byte form, so only `b` is possible - and whether the client's
//   replacement happens to lie within 128 MiB of the game library depends on where Android's
//   address-space randomisation put it. On a device the same hook installed on one launch and
//   was refused on the next.
//
// THE FIX
//   The loader maps a tiny page that IT places within reach of the target, writes the 16-byte
//   absolute jump to the real replacement into it (the "veneer", a term from linkers for exactly
//   such a trampoline-to-far-away-code), and points the 4-byte `b` at the veneer instead. This
//   header holds only the *arithmetic* of choosing the page address, so that it can be unit-tested
//   on the build machine without a device; the mmap lives in hook_backend_aarch64.cpp.
//
// HOW THE SEARCH WORKS
//   /proc/self/maps lists every mapping of the process sorted by address. The addresses between
//   two consecutive mappings are free ("gaps"). A Placer is fed the mappings one at a time, in
//   that order; for every gap it considers the page closest to the target that lies inside the
//   permitted window [target - kMaxDistance, target + kMaxDistance], and remembers the best one.
//   Streaming means no buffer is needed, however many mappings the process has (the first
//   implementation of this idea, in EEex-Android, used a fixed buffer that truncated silently).
#pragma once

#include <cstddef>
#include <cstdint>

namespace il::veneer {

/// One mapped address range [start, end) of the process.
struct Range {
    std::uintptr_t start;
    std::uintptr_t end;
};

/// How far from the target a veneer page may be. An AArch64 `b` reaches +-128 MiB (arm64_insn.h);
/// 112 MiB leaves room for the page itself, for rounding and for the instruction's own offset.
inline constexpr std::uintptr_t kMaxDistance = 0x7000000;

/// The lowest address ever proposed: a conservative floor (64 KiB) that is meant to stay above the
/// kernel's `vm.mmap_min_addr`, below which mmap is refused; proposing such addresses would only
/// burn a retry. (Measured as 32 KiB on one device, ADR-0007 fact 9; a higher setting elsewhere
/// merely costs a retry.)
inline constexpr std::uintptr_t kFloor = 0x10000;

/// How many candidate pages the caller may report as refused (see exclude()).
inline constexpr std::size_t kMaxExcluded = 8;

class Placer {
public:
    /// `page_size` must be a power of two (checked: ok() is false otherwise and finish() fails).
    Placer(std::uintptr_t target, std::size_t page_size) noexcept;

    /// False if the constructor arguments were unusable.
    bool ok() const noexcept { return ok_; }

    /// Declare one page-aligned address as unusable although the maps do not show it occupied
    /// (the kernel refused it in the meantime, or it lies outside the user address space). The
    /// next finish() then returns the next-best page. Returns false if the table is full.
    bool exclude(std::uintptr_t page_address) noexcept;

    /// Feed the next mapping. Mappings must arrive sorted by start, as /proc/self/maps lists
    /// them (a range contained in an earlier one is tolerated; a range that arrives out of order
    /// is not supported, because the gap in front of it may already have been counted).
    void feed(const Range& range) noexcept;

    /// Account for the space after the last mapping and return the best page found. Returns
    /// false if there is none within reach. Call once, after the last feed().
    bool finish(std::uintptr_t* out) noexcept;

private:
    /// Consider the free gap [begin, end).
    void consider_gap(std::uintptr_t begin, std::uintptr_t end) noexcept;
    /// Consider the gap [begin, end), which contains no excluded page.
    void consider_clean_gap(std::uintptr_t begin, std::uintptr_t end) noexcept;

    std::uintptr_t target_;
    std::uintptr_t mask_;                    // page_size - 1
    std::uintptr_t lowest_;                  // window start, never below kFloor
    std::uintptr_t highest_;                 // window end
    std::uintptr_t gap_start_;               // first address after the mappings fed so far
    std::uintptr_t excluded_[kMaxExcluded];  // sorted ascending
    std::size_t excluded_count_;
    std::uintptr_t best_;
    std::uintptr_t best_distance_;
    bool found_;
    bool ok_;
};

}  // namespace il::veneer
