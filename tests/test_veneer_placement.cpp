// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// test_veneer_placement.cpp - the arithmetic that chooses a veneer page (veneer_placement.h).
//
// Pure integer logic, so it runs on every host. The maps below are synthetic: hand-written
// address layouts that exercise each decision (nearest gap, window edges, exclusions, wrap-around).
#include <cstdint>
#include <initializer_list>

#include "check.h"
#include "infinityloader/arm64_insn.h"
#include "infinityloader/veneer_placement.h"

using il::veneer::kFloor;
using il::veneer::kMaxDistance;
using il::veneer::Placer;
using il::veneer::Range;

namespace {

constexpr std::size_t kPage = 4096;

/// Run a Placer over `maps` for `target`; returns whether a page was found and stores it.
template <std::size_t N>
bool place(const Range (&maps)[N], std::uintptr_t target, std::uintptr_t* where,
           std::size_t page = kPage) {
    Placer placer(target, page);
    for (const Range& r : maps) placer.feed(r);
    return placer.finish(where);
}

std::uintptr_t distance(std::uintptr_t a, std::uintptr_t b) {
    return a > b ? a - b : b - a;
}

void test_nearest_free_page_is_chosen() {
    // The target lies in one mapping; the closest free page is the one right behind it.
    const Range maps[] = {{0x70000000, 0x70100000}};
    std::uintptr_t where = 0;
    CHECK(place(maps, 0x700ff000, &where));
    CHECK(where == 0x70100000);
    // ... or the one right before it when the target is at the start.
    CHECK(place(maps, 0x70000010, &where));
    CHECK(where == 0x6ffff000);
}

void test_free_target_page_is_used_in_place() {
    const Range maps[] = {{0x10000000, 0x10010000}};
    std::uintptr_t where = 0;
    CHECK(place(maps, 0x20000123, &where));
    CHECK(where == 0x20000000);  // the target's own (free) page, rounded down
}

void test_gap_further_away_is_found() {
    const Range maps[] = {
        {0x10000000, 0x20400000},  // everything around the target is mapped ...
        {0x20500000, 0x28000000},  // ... except a 1 MiB hole in between
    };
    std::uintptr_t where = 0;
    CHECK(place(maps, 0x20000000, &where));
    CHECK(where >= 0x20400000 && where + kPage <= 0x20500000);
    CHECK(where == 0x20400000);  // the hole page closest to the target
}

void test_fails_when_everything_in_reach_is_mapped() {
    const Range maps[] = {{0x1000, 0x100000000ULL}};
    std::uintptr_t where = 0;
    CHECK(!place(maps, 0x40000000, &where));
}

void test_unusable_page_size() {
    const Range maps[] = {{0x70000000, 0x70100000}};
    std::uintptr_t where = 0;
    CHECK(!place(maps, 0x70000000, &where, 0));
    CHECK(!place(maps, 0x70000000, &where, 3000));
    CHECK(!Placer(0x70000000, 0).ok());
    Placer bad(0x70000000, 3000);
    CHECK(!bad.exclude(0x1000));  // must not misbehave on an unusable Placer
}

void test_16k_pages() {
    // Android 15+ devices may use 16 KiB pages: the result must be aligned to the page size.
    const Range maps[] = {{0x70000000, 0x70100000}};
    std::uintptr_t where = 0;
    CHECK(place(maps, 0x700ff000, &where, 16384));
    CHECK(where % 16384 == 0);
    CHECK(where == 0x70100000);
}

void test_result_is_within_branch_reach() {
    // A `b` reaches [-128 MiB, +128 MiB - 4] (arm64_insn.h): every pick must satisfy it.
    const Range maps[] = {{0x7000000000ULL, 0x7000100000ULL}, {0x7000100000ULL, 0x7000200000ULL}};
    for (std::uintptr_t target : {0x7000000100ULL, 0x70001fff00ULL, 0x7000150000ULL}) {
        std::uintptr_t where = 0;
        CHECK(place(maps, target, &where));
        const std::int64_t offset =
            static_cast<std::int64_t>(where) - static_cast<std::int64_t>(target);
        CHECK(offset >= il::arm64::kBranchRangeMin && offset <= il::arm64::kBranchRangeMax);
        CHECK(where >= 0x7000200000ULL || where + kPage <= 0x7000000000ULL);
        CHECK(distance(where, target) <= kMaxDistance);
    }
}

void test_window_edges_are_respected() {
    // Only space more than kMaxDistance away is free: no page may be returned.
    const std::uintptr_t target = 0x40000000;
    const Range maps[] = {{kFloor, target + kMaxDistance + 0x1000}};
    std::uintptr_t where = 0;
    // Free space starts one page beyond the window's end: just out of reach.
    CHECK(!place(maps, target, &where));
    // Open the last page inside the window: now it is usable.
    const Range maps2[] = {{kFloor, target + kMaxDistance - kPage}};
    CHECK(place(maps2, target, &where));
    CHECK(where == target + kMaxDistance - kPage);
}

void test_floor_and_no_underflow() {
    // Near the bottom of the address space the window must neither wrap nor go below kFloor.
    std::uintptr_t where = 0;
    const Range none[] = {{0, 0}};  // an empty range changes nothing
    CHECK(place(none, 0x2000, &where));
    CHECK(where >= kFloor);
    CHECK(where % kPage == 0);
    CHECK(distance(where, 0x2000) <= kMaxDistance);
    // Target 0 as well.
    CHECK(place(none, 0, &where));
    CHECK(where >= kFloor);
}

void test_no_overflow_at_the_top() {
    const std::uintptr_t top = ~static_cast<std::uintptr_t>(0);
    const std::uintptr_t target = top - 0x1000;
    const Range maps[] = {{0x1000, 0x2000}};
    std::uintptr_t where = 0;
    CHECK(place(maps, target, &where));
    CHECK(where % kPage == 0);
    CHECK(where + kPage > where);  // the page does not wrap around the address space
    CHECK(distance(where, target) <= kMaxDistance);
}

void test_excluded_pages_are_skipped() {
    const Range maps[] = {{0x70000000, 0x70100000}};
    // Without exclusions the page right behind the mapping wins (see the first test).
    Placer first(0x700ff000, kPage);
    first.feed(maps[0]);
    std::uintptr_t a = 0;
    CHECK(first.finish(&a) && a == 0x70100000);
    // The kernel refused it: the next best page is the following one, then the one before the
    // mapping. Each retry re-runs the search with one more exclusion.
    Placer second(0x700ff000, kPage);
    CHECK(second.exclude(a));
    second.feed(maps[0]);
    std::uintptr_t b = 0;
    CHECK(second.finish(&b) && b != a);
    CHECK(b == 0x70101000);

    Placer third(0x700ff000, kPage);
    CHECK(third.exclude(b));  // out of order on purpose: the table keeps itself sorted
    CHECK(third.exclude(a));
    third.feed(maps[0]);
    std::uintptr_t c = 0;
    CHECK(third.finish(&c));
    CHECK(c == 0x70102000);
}

void test_exclusion_splits_the_gap_on_both_sides() {
    // Excluding the closest page of a gap must still allow its neighbours on either side.
    const Range maps[] = {{0x10000000, 0x20000000}, {0x20003000, 0x30000000}};
    Placer p(0x20001000, kPage);
    CHECK(p.exclude(0x20001000));  // the target's own page, the best candidate
    for (const Range& r : maps) p.feed(r);
    std::uintptr_t where = 0;
    CHECK(p.finish(&where));
    CHECK(where == 0x20000000 || where == 0x20002000);
    CHECK(where != 0x20001000);
}

void test_exclusion_table_is_bounded() {
    Placer p(0x70000000, kPage);
    for (std::size_t i = 0; i < il::veneer::kMaxExcluded; ++i)
        CHECK(p.exclude(0x1000000 + i * kPage));
    CHECK(!p.exclude(0x2000000));
}

void test_contained_ranges_do_not_reopen_space() {
    // /proc/self/maps never overlaps, but a range contained in an earlier one must not make the
    // Placer believe that space after it is free.
    Placer p(0x50000000, kPage);
    p.feed({0x50000000, 0x50100000});
    p.feed({0x50050000, 0x50060000});  // inside the previous one
    std::uintptr_t where = 0;
    CHECK(p.finish(&where));
    CHECK(where == 0x4ffff000);  // right in front of the first mapping; nothing inside either one
}

}  // namespace

int main() {
    test_nearest_free_page_is_chosen();
    test_free_target_page_is_used_in_place();
    test_gap_further_away_is_found();
    test_fails_when_everything_in_reach_is_mapped();
    test_unusable_page_size();
    test_16k_pages();
    test_result_is_within_branch_reach();
    test_window_edges_are_respected();
    test_floor_and_no_underflow();
    test_no_overflow_at_the_top();
    test_excluded_pages_are_skipped();
    test_exclusion_splits_the_gap_on_both_sides();
    test_exclusion_table_is_bounded();
    test_contained_ranges_do_not_reopen_space();
    return TEST_MAIN_RETURN();
}
