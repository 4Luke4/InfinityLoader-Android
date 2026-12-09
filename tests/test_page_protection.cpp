// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// Pins down the one rule that keeps hook installation from crashing the game on Android:
// a page that is executable must stay executable while it is made writable (see
// include/infinityloader/page_protection.h and ADR-0005). The SELinux denial itself cannot be
// reproduced on a host or under qemu-user, so the rule is tested where it is decided.
#include <sys/mman.h>

#include "check.h"
#include "infinityloader/page_protection.h"

int main() {
    // The case that crashed the game: a code page (r-x) must come out as rwx, NOT rw-.
    CHECK(il::writable_protection(PROT_READ | PROT_EXEC) == (PROT_READ | PROT_WRITE | PROT_EXEC));
    CHECK((il::writable_protection(PROT_READ | PROT_EXEC) & PROT_EXEC) != 0);

    // Non-executable pages must not gain execute permission (it would widen the attack surface and
    // would itself trigger the SELinux check we are avoiding).
    CHECK(il::writable_protection(PROT_READ) == (PROT_READ | PROT_WRITE));
    CHECK((il::writable_protection(PROT_READ) & PROT_EXEC) == 0);

    // Idempotent for pages that are already writable.
    CHECK(il::writable_protection(PROT_READ | PROT_WRITE) == (PROT_READ | PROT_WRITE));
    CHECK(il::writable_protection(PROT_READ | PROT_WRITE | PROT_EXEC) ==
          (PROT_READ | PROT_WRITE | PROT_EXEC));

    return TEST_MAIN_RETURN();
}
