// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// pattern.h - masked byte-pattern ("signature") scanning.
//
// BACKGROUND
//   The game libraries ship with NO debug info (no .symtab, no DWARF), only a
//   dynamic symbol table. Functions that are not exported cannot be found by
//   name, so we locate them by the machine code they contain. A *pattern* is a
//   sequence of bytes in which some positions are wildcards ("??") because they
//   hold values that change between builds (relocated addresses, register
//   numbers chosen by the compiler, immediates ...).
//
//   Patterns are DATA that lives in versioned files next to each supported game
//   build. They are never compiled into the loader as magic constants, so a new
//   game patch needs a data update rather than a code change.
//
// TEXT FORMAT
//   Hexadecimal byte pairs separated by whitespace; "??" (or "?") is a wildcard.
//     "FD 7B BF A9 ?? ?? 00 94"
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "infinityloader/status.h"

namespace il {

struct Pattern {
    /// Expected byte values. For wildcard positions the value is 0 and ignored.
    std::vector<std::uint8_t> bytes;
    /// 0xFF where `bytes[i]` must match exactly, 0x00 where anything matches.
    std::vector<std::uint8_t> mask;

    std::size_t size() const noexcept { return bytes.size(); }
};

/// Parse the text format above. Fails with InvalidArgument for an empty pattern,
/// a malformed token, or a pattern consisting only of wildcards (such a pattern
/// matches everywhere and is certainly a data bug).
Status parse_pattern(std::string_view text, Pattern* out) noexcept;

/// Find every match of `pattern` in `[data, data + size)`.
/// Returns the number of matches found and writes the offset of the first one
/// (if any) to `first_offset`. Scanning stops after `max_matches` matches, so a
/// caller that only needs to know "unique or not" can pass 2.
std::size_t scan_pattern(const std::uint8_t* data, std::size_t size, const Pattern& pattern,
                         std::size_t max_matches, std::size_t* first_offset) noexcept;

}  // namespace il
