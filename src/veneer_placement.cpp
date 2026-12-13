// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// veneer_placement.cpp - see veneer_placement.h. Pure integer arithmetic; no system calls.
#include "infinityloader/veneer_placement.h"

namespace il::veneer {

namespace {

constexpr std::uintptr_t kMaxAddress = ~static_cast<std::uintptr_t>(0);

}  // namespace

Placer::Placer(std::uintptr_t target, std::size_t page_size) noexcept
    : target_(target),
      mask_(static_cast<std::uintptr_t>(page_size) - 1),
      lowest_(0),
      highest_(0),
      gap_start_(0),
      excluded_{},
      excluded_count_(0),
      best_(0),
      best_distance_(0),
      found_(false),
      ok_(page_size != 0 && (page_size & (page_size - 1)) == 0) {
    // The window is clamped on both sides so that neither "target - distance" nor
    // "target + distance" can wrap around the 64-bit address space.
    lowest_ = target > kMaxDistance ? target - kMaxDistance : 0;
    if (lowest_ < kFloor) lowest_ = kFloor;
    highest_ = target > kMaxAddress - kMaxDistance ? kMaxAddress : target + kMaxDistance;
}

bool Placer::exclude(std::uintptr_t page_address) noexcept {
    if (!ok_ || excluded_count_ == kMaxExcluded) return false;
    // Insertion sort keeps the table ascending, which consider_gap() relies on.
    std::size_t i = excluded_count_++;
    while (i > 0 && excluded_[i - 1] > page_address) {
        excluded_[i] = excluded_[i - 1];
        --i;
    }
    excluded_[i] = page_address;
    return true;
}

void Placer::consider_clean_gap(std::uintptr_t begin, std::uintptr_t end) noexcept {
    // Clip the gap to the permitted window, then to whole pages: `lo` is the first page start in
    // the gap, `hi` the start of the last page that still fits entirely before `end`.
    std::uintptr_t lo = begin > lowest_ ? begin : lowest_;
    std::uintptr_t hi = end < highest_ ? end : highest_;
    const std::uintptr_t page = mask_ + 1;
    if (lo > kMaxAddress - mask_) return;  // rounding up would wrap
    lo = (lo + mask_) & ~mask_;
    if (hi < page || hi - page < lo) return;  // not even one page fits
    hi = (hi - page) & ~mask_;
    if (lo > hi) return;
    // The page of the window closest to the target: the target's own page, clamped into [lo, hi].
    const std::uintptr_t aligned_target = target_ & ~mask_;
    const std::uintptr_t pick =
        aligned_target < lo ? lo : (aligned_target > hi ? hi : aligned_target);
    const std::uintptr_t distance = pick > target_ ? pick - target_ : target_ - pick;
    if (!found_ || distance < best_distance_) {
        found_ = true;
        best_ = pick;
        best_distance_ = distance;
    }
}

void Placer::consider_gap(std::uintptr_t begin, std::uintptr_t end) noexcept {
    if (!ok_ || end <= begin) return;  // !ok_: the page size was unusable, so mask_ is meaningless
    // Excluded pages behave like tiny mappings inside the gap: split the gap around each.
    std::uintptr_t cursor = begin;
    for (std::size_t i = 0; i < excluded_count_; ++i) {
        const std::uintptr_t ex = excluded_[i];
        const std::uintptr_t ex_end = ex > kMaxAddress - mask_ - 1 ? kMaxAddress : ex + mask_ + 1;
        if (ex_end <= cursor || ex >= end) continue;  // outside what is left of this gap
        if (ex > cursor) consider_clean_gap(cursor, ex);
        if (ex_end > cursor) cursor = ex_end;
    }
    if (cursor < end) consider_clean_gap(cursor, end);
}

void Placer::feed(const Range& range) noexcept {
    consider_gap(gap_start_, range.start);
    if (range.end > gap_start_) gap_start_ = range.end;
}

bool Placer::finish(std::uintptr_t* out) noexcept {
    if (!ok_ || out == nullptr) return false;
    consider_gap(gap_start_, kMaxAddress);
    if (found_) *out = best_;
    return found_;
}

}  // namespace il::veneer
