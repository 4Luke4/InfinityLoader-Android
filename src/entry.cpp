// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// entry.cpp - the one place where the shared library starts itself.
//
// This file is compiled ONLY into libInfinityLoader.so, never into the unit tests
// (which link the core as a static library), so tests do not "start" a loader.
//
// HOW CODE RUNS WHEN THE LIBRARY IS LOADED
//   Functions marked __attribute__((constructor)) are placed in the ELF
//   .init_array section; the dynamic linker calls them after relocating the
//   library and before dlopen() returns (or, for a DT_NEEDED dependency, before
//   the *dependent* library's own initialisers). This is the earliest and most
//   reliable hook point we have inside the game process.
#include "infinityloader/loader.h"

namespace {

__attribute__((constructor)) void loader_entry() {
    // The return value is always 0 today; individual module failures are logged
    // inside il_loader_start and must not prevent the game from starting.
    (void)il_loader_start();
}

}  // namespace
