// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// check.h - a deliberately tiny test harness (no third-party dependency to pin,
// update or audit). A failed CHECK prints file, line and the failed expression
// - never just "exit code 1" - and makes the process exit non-zero at the end.
#pragma once

#include <cstdio>

#if defined(IL_QEMU_STATIC_TEST)
// WHY THIS EXISTS: bionic's static start-up code aborts unless the executable's TLS segment is
// aligned to 64 bytes ("TLS segment is underaligned"). Nothing in our tests has thread-local
// data, so the linker emits an 8-byte-aligned segment. One deliberately 64-byte-aligned
// thread-local variable raises the segment's alignment; `used` keeps the linker from dropping it.
// (Needs the NDK's native TLS, i.e. ANDROID_PLATFORM >= 29; older levels use emulated TLS.)
static __thread char il_tls_alignment_pad[1] __attribute__((aligned(64), used));
#endif

namespace il_test {
inline int& failures() {
    static int count = 0;
    return count;
}
}  // namespace il_test

#define CHECK(expr)                                                                       \
    do {                                                                                  \
        if (!(expr)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK FAILED: %s\n", __FILE__, __LINE__, #expr); \
            ++il_test::failures();                                                        \
        }                                                                                 \
    } while (0)

#define TEST_MAIN_RETURN()                         \
    (il_test::failures() == 0                      \
         ? (std::printf("all checks passed\n"), 0) \
         : (std::fprintf(stderr, "%d check(s) failed\n", il_test::failures()), 1))
