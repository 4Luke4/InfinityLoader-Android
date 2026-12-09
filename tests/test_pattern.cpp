// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// Unit tests for pattern parsing and scanning. These inputs are synthetic byte
// strings; no game code is involved.
#include "check.h"
#include "infinityloader/pattern.h"

int main() {
    using il::Pattern;
    using il::Status;

    // ---- parsing ----
    Pattern p;
    CHECK(il::parse_pattern("FD 7B ?? A9", &p) == Status::Ok);
    CHECK(p.size() == 4);
    CHECK(p.bytes[0] == 0xFD && p.mask[0] == 0xFF);
    CHECK(p.mask[2] == 0x00);                                         // wildcard
    CHECK(il::parse_pattern("  fd\t7b  ?  a9\n", &p) == Status::Ok);  // case, spacing, single '?'
    CHECK(p.size() == 4 && p.bytes[1] == 0x7B);

    CHECK(il::parse_pattern("", &p) == Status::InvalidArgument);
    CHECK(il::parse_pattern("?? ??", &p) == Status::InvalidArgument);  // all wildcards
    CHECK(il::parse_pattern("F", &p) == Status::InvalidArgument);      // one digit
    CHECK(il::parse_pattern("FFF", &p) == Status::InvalidArgument);    // three digits
    CHECK(il::parse_pattern("GG", &p) == Status::InvalidArgument);     // not hex
    CHECK(il::parse_pattern("AA", nullptr) == Status::InvalidArgument);

    // ---- scanning ----
    const std::uint8_t data[] = {0x00, 0xFD, 0x7B, 0x11, 0xA9, 0xFD, 0x7B, 0x22, 0xA9, 0xFD};
    std::size_t first = 99;

    CHECK(il::parse_pattern("FD 7B ?? A9", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 10, &first) == 2);  // two matches
    CHECK(first == 1);
    CHECK(il::scan_pattern(data, sizeof data, p, 1, &first) == 1);  // honours max_matches

    CHECK(il::parse_pattern("7B 22", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 2, &first) == 1);
    CHECK(first == 6);

    CHECK(il::parse_pattern("DE AD", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 2, &first) == 0);

    // A match flush against the end of the buffer must be found (off-by-one guard)...
    CHECK(il::parse_pattern("22 A9 FD", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 2, &first) == 1 && first == 7);
    // ...and a pattern longer than the buffer must not read out of bounds.
    CHECK(il::parse_pattern("00 FD 7B 11 A9 FD 7B 22 A9 FD 00", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 2, &first) == 0);

    // Leading wildcard: the anchor logic must skip it.
    CHECK(il::parse_pattern("?? 7B 22", &p) == Status::Ok);
    CHECK(il::scan_pattern(data, sizeof data, p, 2, &first) == 1 && first == 5);

    return TEST_MAIN_RETURN();
}
