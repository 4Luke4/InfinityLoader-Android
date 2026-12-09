// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// pattern.cpp - parsing and scanning of masked byte patterns. See pattern.h.
#include "infinityloader/pattern.h"

#include <cstring>

namespace il {

namespace {

bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/// Value of one hexadecimal digit, or -1.
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

Status parse_pattern(std::string_view text, Pattern* out) noexcept {
    if (out == nullptr) return Status::InvalidArgument;
    out->bytes.clear();
    out->mask.clear();

    bool has_concrete_byte = false;
    std::size_t i = 0;
    while (i < text.size()) {
        if (is_space(text[i])) {
            ++i;
            continue;
        }
        // Isolate one whitespace-delimited token.
        std::size_t start = i;
        while (i < text.size() && !is_space(text[i])) ++i;
        std::string_view token = text.substr(start, i - start);

        if (token == "?" || token == "??") {
            out->bytes.push_back(0x00);
            out->mask.push_back(0x00);
            continue;
        }
        // A concrete byte is exactly two hex digits. We require both digits so
        // that "F" is rejected rather than silently read as 0x0F.
        if (token.size() != 2) return Status::InvalidArgument;
        int hi = hex_value(token[0]);
        int lo = hex_value(token[1]);
        if (hi < 0 || lo < 0) return Status::InvalidArgument;
        out->bytes.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
        out->mask.push_back(0xFF);
        has_concrete_byte = true;
    }

    if (out->bytes.empty() || !has_concrete_byte) {
        out->bytes.clear();
        out->mask.clear();
        return Status::InvalidArgument;
    }
    return Status::Ok;
}

std::size_t scan_pattern(const std::uint8_t* data, std::size_t size, const Pattern& pattern,
                         std::size_t max_matches, std::size_t* first_offset) noexcept {
    const std::size_t n = pattern.size();
    if (data == nullptr || n == 0 || size < n || max_matches == 0) return 0;

    // Pre-compute the first position with a concrete byte. The parser guarantees
    // one exists. We use it as a cheap pre-filter: for most offsets the very first
    // comparison fails, so the inner loop is rarely entered. A linear scan of a
    // ~15 MB library takes a few milliseconds, once, at startup, which is fine.
    std::size_t anchor = 0;
    while (anchor < n && pattern.mask[anchor] == 0x00) ++anchor;
    if (anchor == n) return 0;
    const std::uint8_t anchor_byte = pattern.bytes[anchor];

    std::size_t found = 0;
    const std::size_t last_start = size - n;
    for (std::size_t pos = 0; pos <= last_start; ++pos) {
        if (data[pos + anchor] != anchor_byte) continue;
        bool match = true;
        for (std::size_t k = 0; k < n; ++k) {
            if ((data[pos + k] & pattern.mask[k]) != (pattern.bytes[k] & pattern.mask[k])) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        if (found == 0 && first_offset != nullptr) *first_offset = pos;
        if (++found >= max_matches) break;
    }
    return found;
}

}  // namespace il
