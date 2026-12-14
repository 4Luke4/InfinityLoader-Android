// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// test_veneer_page.cpp - the kernel-facing part of veneers, including the retry loop.
//
// The real kernel will not refuse a free address on demand, so the page mapper is injected
// (veneer_page.h): the test mappers below refuse chosen attempts, answer with a different address
// (what a pre-4.17 kernel does with an ignored MAP_FIXED_NOREPLACE) or record what was asked. They
// prove that
//   * every retry asks for a DIFFERENT page (a refused page is excluded, not asked for again),
//   * after kVeneerAttempts refusals the call fails with SystemError and nothing stays mapped,
//   * a page the kernel placed elsewhere is unmapped again and not used,
//   * the finished page holds exactly the absolute jump and is read+execute only.
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "check.h"
#include "infinityloader/arm64_insn.h"
#include "infinityloader/proc_maps.h"
#include "infinityloader/veneer_page.h"
#include "infinityloader/veneer_placement.h"

namespace {

namespace a64 = ::il::arm64;

// Any address inside this executable serves as the "hook target".
std::uintptr_t target_address() {
    return reinterpret_cast<std::uintptr_t>(&target_address);
}
constexpr std::uintptr_t kReplacement = 0x0000007654321098ULL;

std::size_t page_size() {
    return static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
}

/// Protection of the mapping containing `address`, or -1 if it is not mapped.
int protection_at(std::uintptr_t address) {
    struct Probe {
        std::uintptr_t address;
        int prot;
    } probe{address, -1};
    CHECK(il::read_self_mappings(
              [](void* ctx, const il::Mapping& m) {
                  auto* p = static_cast<Probe*>(ctx);
                  if (p->address >= m.start && p->address < m.end) p->prot = m.prot;
                  return true;
              },
              &probe) == il::Status::Ok);
    return probe.prot;
}

// ---- Test mappers (plain function pointers, so state lives in globals) --------------------

constexpr int kMaxAsked = 8;
std::uintptr_t g_asked[kMaxAsked];
int g_asked_count = 0;
int g_refuse_first = 0;           // refuse this many requests (errno EEXIST)
bool g_wrong_first = false;       // answer the first request with a page elsewhere
std::uintptr_t g_wrong_page = 0;  // where that page was mapped

void reset_mapper(int refuse_first, bool wrong_first) {
    g_asked_count = 0;
    g_refuse_first = refuse_first;
    g_wrong_first = wrong_first;
    g_wrong_page = 0;
}

void* scripted_mapper(void* address, std::size_t size) {
    const int n = g_asked_count;
    if (n < kMaxAsked) g_asked[n] = reinterpret_cast<std::uintptr_t>(address);
    ++g_asked_count;
    if (n < g_refuse_first) {
        errno = EEXIST;
        return MAP_FAILED;
    }
    if (n == 0 && g_wrong_first) {  // an old kernel treating the address as a mere hint
        void* elsewhere =
            mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        g_wrong_page = reinterpret_cast<std::uintptr_t>(elsewhere);
        return elsewhere;
    }
    return mmap(address, size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

bool all_distinct_and_aligned(int count) {
    for (int i = 0; i < count; ++i) {
        if (g_asked[i] % page_size() != 0) return false;
        for (int j = 0; j < i; ++j)
            if (g_asked[i] == g_asked[j]) return false;
    }
    return true;
}

void check_page_content(void* page) {
    std::uint32_t expected[a64::kAbsoluteJumpWords];
    a64::encode_absolute_jump(kReplacement, expected);
    CHECK(std::memcmp(page, expected, sizeof expected) == 0);
    CHECK(protection_at(reinterpret_cast<std::uintptr_t>(page)) == (PROT_READ | PROT_EXEC));
}

void test_production_mapper() {
    void* page = nullptr;
    CHECK(il::create_veneer_page(target_address(), kReplacement, "prod", &page) == il::Status::Ok);
    CHECK(page != nullptr);
    if (page == nullptr) return;
    const auto where = reinterpret_cast<std::uintptr_t>(page);
    const std::uintptr_t distance =
        where > target_address() ? where - target_address() : target_address() - where;
    CHECK(distance <= il::veneer::kMaxDistance);
    check_page_content(page);
    munmap(page, page_size());
}

void test_first_try_succeeds_without_retry() {
    reset_mapper(0, false);
    void* page = nullptr;
    CHECK(il::create_veneer_page(target_address(), kReplacement, "first", &page, scripted_mapper) ==
          il::Status::Ok);
    CHECK(g_asked_count == 1);
    CHECK(page != nullptr && reinterpret_cast<std::uintptr_t>(page) == g_asked[0]);
    if (page != nullptr) {
        check_page_content(page);
        munmap(page, page_size());
    }
}

void test_refused_pages_are_never_asked_for_again() {
    for (int refused = 1; refused < il::kVeneerAttempts; ++refused) {
        reset_mapper(refused, false);
        void* page = nullptr;
        CHECK(il::create_veneer_page(target_address(), kReplacement, "retry", &page,
                                     scripted_mapper) == il::Status::Ok);
        CHECK(g_asked_count == refused + 1);  // the refused ones, then the one that worked
        CHECK(all_distinct_and_aligned(g_asked_count));
        // The page that finally got used is the last one asked for; the refused ones are unmapped.
        CHECK(page != nullptr && reinterpret_cast<std::uintptr_t>(page) == g_asked[refused]);
        for (int i = 0; i < refused; ++i) CHECK(protection_at(g_asked[i]) == -1);
        if (page != nullptr) {
            check_page_content(page);
            munmap(page, page_size());
        }
    }
}

void test_giving_up_after_all_attempts() {
    reset_mapper(il::kVeneerAttempts, false);
    void* page = reinterpret_cast<void*>(0x1);  // must stay untouched on failure
    CHECK(il::create_veneer_page(target_address(), kReplacement, "giveup", &page,
                                 scripted_mapper) == il::Status::SystemError);
    CHECK(g_asked_count == il::kVeneerAttempts);
    CHECK(all_distinct_and_aligned(g_asked_count));
    CHECK(page == reinterpret_cast<void*>(0x1));
    for (int i = 0; i < il::kVeneerAttempts; ++i) CHECK(protection_at(g_asked[i]) == -1);
}

void test_page_placed_elsewhere_is_unmapped_and_not_used() {
    // The first answer is a page at an address nobody asked for (kernel ignoring the flag).
    reset_mapper(0, true);
    void* page = nullptr;
    CHECK(il::create_veneer_page(target_address(), kReplacement, "hint", &page, scripted_mapper) ==
          il::Status::Ok);
    CHECK(g_asked_count == 2);
    CHECK(g_asked[0] != g_asked[1]);  // the second attempt chose a different address
    CHECK(g_wrong_page != 0 && g_wrong_page != g_asked[0]);  // really placed elsewhere
    CHECK(protection_at(g_wrong_page) == -1);                // ... and unmapped again
    CHECK(page != nullptr && reinterpret_cast<std::uintptr_t>(page) == g_asked[1]);
    if (page != nullptr) {
        check_page_content(page);
        munmap(page, page_size());
    }
}

void test_invalid_arguments() {
    CHECK(il::create_veneer_page(target_address(), kReplacement, "null", nullptr) ==
          il::Status::InvalidArgument);
}

}  // namespace

int main() {
    test_production_mapper();
    test_first_try_succeeds_without_retry();
    test_refused_pages_are_never_asked_for_again();
    test_giving_up_after_all_attempts();
    test_page_placed_elsewhere_is_unmapped_and_not_used();
    test_invalid_arguments();
    return TEST_MAIN_RETURN();
}
