// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// test_hook_aarch64.cpp - installs REAL inline hooks on AArch64 and runs the hooked code.
//
// Built only for arm64: natively on an arm64 host, or as a static NDK executable that runs
// under `qemu-aarch64` on x86_64 (tools/run_qemu_tests.sh). It proves the whole chain:
// entry patch, relocated trampoline, W^X page handling, icache flush and removal.
//
// WHY ASSEMBLY TARGETS?
//   A compiler decides the prologue of a C function; we need to *control* it. The functions
//   below are written in assembly so that their first instructions are exactly the hard ones
//   for a hook engine: an `ldr` literal, an `adr`, and a `cbz` whose destination lies beyond the
//   overwritten bytes. Hooking them and still getting correct results proves relocation works
//   in the real CPU (or qemu), not just in the encoder's unit tests.
//
//   Each target sits alone in a 64 KiB-aligned section, followed by padding, because patching
//   makes the target's page temporarily non-executable (read+write only, see the backend).
//   If our own test code lived on that page, the CPU would fault while patching.
//
//   Short targets (8 and 12 bytes) with an out-of-reach replacement exercise the veneer path.
//
//   Test hooks use the replacement `repl_*`, which calls the original through the trampoline
//   and adds 7. Two replacement placements are used:
//     * "near": the real function, inside +-128 MiB -> a 4-byte `b` entry patch (1 stolen insn);
//     * "far":  a thunk mapped >256 MiB away -> the 16-byte `ldr x16/br x16/.quad` patch
//               (4 stolen instructions, including the `cbz`).
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "check.h"
#include "infinityloader/arm64_insn.h"
#include "infinityloader/hook.h"
#include "infinityloader/loader.h"
#include "infinityloader/proc_maps.h"

// ---- Assembly targets ------------------------------------------------------------------
// IL_FN_BEGIN/IL_FN_END bracket one function: own section, 64 KiB aligned, an exported
// `<name>_end` label for the size, and trailing padding so nothing else shares its page.
#define IL_FN_BEGIN(name)               \
    ".section .text.il_hooktest_" #name \
    ",\"ax\",@progbits\n"               \
    ".balign 65536\n"                   \
    ".globl " #name                     \
    "\n"                                \
    ".type " #name ",@function\n" #name ":\n"
#define IL_FN_END(name)            \
    ".globl " #name "_end\n" #name \
    "_end:\n"                      \
    ".size " #name ", . - " #name  \
    "\n"                           \
    ".balign 65536\n"              \
    ".previous\n"

// pcrel(x0): x0 + 2*0x1000 for x0 != 0, and 0x1000 for x0 == 0.
//   +0  ldr x2, <lit>     LDR literal  (PC-relative load)
//   +4  adr x3, <lit>     ADR          (PC-relative address)
//   +8  cbz x0, 2f        CBZ          (PC-relative branch to +16, i.e. just past a 16-byte patch)
//   +12 add x0, x0, x2
//   +16 2: ldr x4,[x3] ; add x0,x0,x4 ; ret ; <lit: .quad 0x1000>
#define IL_PCREL_BODY(name) \
    IL_FN_BEGIN(name)       \
    "ldr x2, 3f\n"          \
    "adr x3, 3f\n"          \
    "cbz x0, 2f\n"          \
    "add x0, x0, x2\n"      \
    "2: ldr x4, [x3]\n"     \
    "add x0, x0, x4\n"      \
    "ret\n"                 \
    ".balign 8\n"           \
    "3: .quad 0x1000\n" IL_FN_END(name)

asm(IL_PCREL_BODY(il_t_pcrel_near) IL_PCREL_BODY(il_t_pcrel_far) IL_PCREL_BODY(il_t_pcrel_dup));

// badbranch: `cbz x0, 1f` at +0 jumps to +8 - INSIDE a 16-byte patch, harmless for a 4-byte one.
asm(IL_FN_BEGIN(il_t_badbranch) "cbz x0, 1f\n"
    "nop\n"
    "1: nop\n"
    "nop\n"
    "mov x0, #1\n"
    "ret\n" IL_FN_END(il_t_badbranch));

// exclusive: starts with an exclusive load, which must never be moved on its own.
asm(IL_FN_BEGIN(il_t_exclusive) "ldxr x1, [x0]\n"
    "mov x0, #1\n"
    "nop\n"
    "nop\n"
    "ret\n" IL_FN_END(il_t_exclusive));

// bti: starts with `bti c` (encoded with .inst so older assemblers accept it).
asm(IL_FN_BEGIN(il_t_bti) ".inst 0xd503245f\n"
    "mov x0, #1\n"
    "nop\n"
    "nop\n"
    "ret\n" IL_FN_END(il_t_bti));

// tiny: 8 bytes - too small for a 16-byte patch, big enough for a 4-byte one.
asm(IL_FN_BEGIN(il_t_tiny) "mov x0, #3\n"
    "ret\n" IL_FN_END(il_t_tiny));

// short12: 12 bytes - the size of the real `onNativeMouse` that motivated veneers.
asm(IL_FN_BEGIN(il_t_short12) "mov x0, #5\n"
    "nop\n"
    "ret\n" IL_FN_END(il_t_short12));

// short_x16: 8 bytes whose FIRST instruction writes x16 (the engine's scratch register): refused.
asm(IL_FN_BEGIN(il_t_short_x16) "mov x16, x0\n"
    "ret\n" IL_FN_END(il_t_short_x16));

// scratch_early: its FIRST instruction writes x16, which the trampoline would clobber.
asm(IL_FN_BEGIN(il_t_scratch_early) "mov x16, x0\n"
    "add x1, x1, #1\n"
    "nop\n"
    "nop\n"
    "add x0, x16, x1\n"
    "ret\n" IL_FN_END(il_t_scratch_early));

// scratch_late: x16 is only used AFTER the 16 bytes a hook overwrites, so it is hookable.
asm(IL_FN_BEGIN(il_t_scratch_late) "nop\n"
    "nop\n"
    "nop\n"
    "nop\n"
    "mov x16, x0\n"
    "add x0, x16, #5\n"
    "ret\n" IL_FN_END(il_t_scratch_late));

extern "C" {
long il_t_scratch_early(long);
long il_t_scratch_late(long);
extern const char il_t_scratch_early_end[];
extern const char il_t_scratch_late_end[];
long il_t_pcrel_near(long);
long il_t_pcrel_far(long);
long il_t_pcrel_dup(long);
long il_t_badbranch(long);
long il_t_exclusive(long);
long il_t_bti(long);
long il_t_tiny(long);
long il_t_short12(long);
long il_t_short_x16(long);
extern const char il_t_short12_end[];
extern const char il_t_short_x16_end[];
extern const char il_t_pcrel_near_end[];
extern const char il_t_pcrel_far_end[];
extern const char il_t_pcrel_dup_end[];
extern const char il_t_badbranch_end[];
extern const char il_t_exclusive_end[];
extern const char il_t_bti_end[];
extern const char il_t_tiny_end[];
}

namespace {

namespace a64 = ::il::arm64;
using Fn = long (*)(long);

constexpr long kAdded = 7;

// Trampolines are published through these pointers by install_hook().
void* g_orig_near = nullptr;
void* g_orig_far = nullptr;
void* g_orig_misc = nullptr;
long g_calls = 0;

long repl_near(long x) {
    ++g_calls;
    return reinterpret_cast<Fn>(g_orig_near)(x) + kAdded;
}
long repl_far(long x) {
    ++g_calls;
    return reinterpret_cast<Fn>(g_orig_far)(x) + kAdded;
}
long repl_misc(long x) {
    return reinterpret_cast<Fn>(g_orig_misc)(x) + kAdded;
}

std::size_t size_of(const void* begin, const char* end) {
    return static_cast<std::size_t>(end - static_cast<const char*>(begin));
}

/// Map a thunk at least 256 MiB away from `near_address` that jumps to `destination` through an
/// absolute jump, so that an entry patch to it cannot be a 4-byte `b`.
void* make_far_thunk(const void* near_address, const void* destination) {
    const std::size_t ps = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    const std::uintptr_t hint =
        ((reinterpret_cast<std::uintptr_t>(near_address) + (std::uintptr_t{1} << 30)) & ~(ps - 1));
    void* page = mmap(reinterpret_cast<void*>(hint), ps, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return nullptr;
    std::uint32_t code[a64::kAbsoluteJumpWords];
    a64::encode_absolute_jump(reinterpret_cast<std::uintptr_t>(destination), code);
    std::memcpy(page, code, sizeof code);
    mprotect(page, ps, PROT_READ | PROT_EXEC);
    __builtin___clear_cache(static_cast<char*>(page), static_cast<char*>(page) + sizeof code);
    const auto distance =
        reinterpret_cast<std::intptr_t>(page) - reinterpret_cast<std::intptr_t>(near_address);
    if (distance < (std::intptr_t{1} << 28) && distance > -(std::intptr_t{1} << 28)) return nullptr;
    return page;
}

il::HookRequest request(const char* name, void* target, std::size_t size, void* replacement,
                        void** original) {
    il::HookRequest r;
    r.name = name;
    r.target = target;
    r.target_size = size;
    r.replacement = replacement;
    r.original = original;
    return r;
}

std::uint32_t first_word(const void* function) {
    std::uint32_t w;
    std::memcpy(&w, function, sizeof w);
    return w;
}

/// Where the `b` at `at` goes (its imm26 field is a signed word offset from its own address).
std::uintptr_t branch_destination(const void* at) {
    const std::uint32_t word = first_word(at);
    CHECK((word & 0xFC000000) == 0x14000000);  // really an unconditional `b`
    std::int64_t offset = static_cast<std::int64_t>(word & 0x03FFFFFF);
    if (offset & 0x02000000) offset -= 0x04000000;  // sign-extend the 26-bit field
    return static_cast<std::uintptr_t>(
        static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(at)) + offset * 4);
}

/// Total bytes of address space currently mapped (to prove a refused hook leaks no page).
std::size_t total_mapped_bytes() {
    std::size_t total = 0;
    CHECK(il::read_self_mappings(
              [](void* ctx, const il::Mapping& m) {
                  *static_cast<std::size_t*>(ctx) += m.end - m.start;
                  return true;
              },
              &total) == il::Status::Ok);
    return total;
}

/// Protection of the mapping that contains `address`, or -1.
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

void test_near_hook_with_pc_relative_prologue() {
    auto* target = reinterpret_cast<void*>(&il_t_pcrel_near);
    const std::size_t size = size_of(target, il_t_pcrel_near_end);
    CHECK(il_t_pcrel_near(5) == 5 + 0x2000);  // baseline, before any hook
    CHECK(il_t_pcrel_near(0) == 0x1000);

    std::uint8_t before[16];
    std::memcpy(before, target, sizeof before);

    il::HookHandle h = 0;
    CHECK(il::install_hook(request("pcrel_near", target, size, reinterpret_cast<void*>(&repl_near),
                                   &g_orig_near),
                           &h) == il::Status::Ok);
    CHECK(h != 0);
    // Replacement is in the same binary => within +-128 MiB => a single `b` (opcode 000101).
    CHECK((first_word(target) & 0xFC000000) == 0x14000000);

    g_calls = 0;
    CHECK(il_t_pcrel_near(5) ==
          5 + 0x2000 + kAdded);  // relocated ldr-literal ran in the trampoline
    CHECK(il_t_pcrel_near(0) == 0x1000 + kAdded);
    CHECK(g_calls == 2);

    // A second hook on the same function overlaps the first and must be refused.
    void* dummy = nullptr;
    il::HookHandle h2 = 0;
    CHECK(il::install_hook(
              request("again", target, size, reinterpret_cast<void*>(&repl_misc), &dummy), &h2) ==
          il::Status::InvalidArgument);

    CHECK(il::remove_hook(h) == il::Status::Ok);
    CHECK(std::memcmp(target, before, sizeof before) == 0);  // bytes restored exactly
    CHECK(il_t_pcrel_near(5) == 5 + 0x2000);
    CHECK(il_t_pcrel_near(0) == 0x1000);
    CHECK(il::remove_hook(h) == il::Status::InvalidArgument);  // already removed
}

void test_far_hook_relocates_adr_ldr_and_cbz() {
    auto* target = reinterpret_cast<void*>(&il_t_pcrel_far);
    const std::size_t size = size_of(target, il_t_pcrel_far_end);
    void* thunk = make_far_thunk(target, reinterpret_cast<void*>(&repl_far));
    CHECK(thunk != nullptr);
    if (thunk == nullptr) return;

    std::uint8_t before[16];
    std::memcpy(before, target, sizeof before);

    il::HookHandle h = 0;
    CHECK(il::install_hook(request("pcrel_far", target, size, thunk, &g_orig_far), &h) ==
          il::Status::Ok);
    CHECK(first_word(target) == 0x58000050);  // ldr x16, #8: the 16-byte absolute patch

    g_calls = 0;
    // 4 stolen instructions (ldr-literal, adr, cbz, add) now run from the trampoline: the
    // x0 == 0 case takes the relocated cbz, the x0 != 0 case falls through it.
    CHECK(il_t_pcrel_far(5) == 5 + 0x2000 + kAdded);
    CHECK(il_t_pcrel_far(0) == 0x1000 + kAdded);
    CHECK(g_calls == 2);

    CHECK(il::remove_hook(h) == il::Status::Ok);
    CHECK(std::memcmp(target, before, sizeof before) == 0);
    CHECK(il_t_pcrel_far(5) == 5 + 0x2000);
    CHECK(il_t_pcrel_far(0) == 0x1000);
    munmap(thunk, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
}

void test_refusals() {
    void* far_thunk = make_far_thunk(reinterpret_cast<void*>(&il_t_badbranch),
                                     reinterpret_cast<void*>(&repl_misc));
    CHECK(far_thunk != nullptr);
    if (far_thunk == nullptr) return;
    il::HookHandle h = 0;

    // Unknown size.
    auto* dup = reinterpret_cast<void*>(&il_t_pcrel_dup);
    CHECK(il::install_hook(request("nosize", dup, 0, far_thunk, &g_orig_misc), &h) ==
          il::Status::InvalidArgument);
    CHECK(h == 0);
    // Misaligned target.
    CHECK(il::install_hook(
              request("misaligned", reinterpret_cast<char*>(dup) + 2, 64, far_thunk, &g_orig_misc),
              &h) == il::Status::InvalidArgument);

    // A function smaller than ONE instruction word cannot be patched at all, whatever the reach.
    auto* tiny = reinterpret_cast<void*>(&il_t_tiny);
    const std::size_t tiny_size = size_of(tiny, il_t_tiny_end);
    CHECK(tiny_size == 8);
    CHECK(il::install_hook(request("size3", tiny, 3, far_thunk, &g_orig_misc), &h) ==
          il::Status::InvalidArgument);
    // (An 8-byte function with an out-of-reach replacement is NOT refused any more: it gets a
    // veneer, see test_short_functions_get_a_veneer.)

    // A branch landing inside the 16 overwritten bytes.
    auto* bad = reinterpret_cast<void*>(&il_t_badbranch);
    const std::size_t bad_size = size_of(bad, il_t_badbranch_end);
    CHECK(il::install_hook(request("badbranch_far", bad, bad_size, far_thunk, &g_orig_misc), &h) ==
          il::Status::Unsupported);
    CHECK(h == 0);

    // Exclusive access and BTI landing pads are refused regardless of patch size.
    auto* excl = reinterpret_cast<void*>(&il_t_exclusive);
    CHECK(il::install_hook(request("excl", excl, size_of(excl, il_t_exclusive_end),
                                   reinterpret_cast<void*>(&repl_misc), &g_orig_misc),
                           &h) == il::Status::Unsupported);
    auto* bti = reinterpret_cast<void*>(&il_t_bti);
    CHECK(il::install_hook(request("bti", bti, size_of(bti, il_t_bti_end),
                                   reinterpret_cast<void*>(&repl_misc), &g_orig_misc),
                           &h) == il::Status::Unsupported);

    // A stolen instruction that writes x16 (the engine's scratch register) is refused, however
    // small the patch; the same register used beyond the patched bytes is fine (below).
    auto* early = reinterpret_cast<void*>(&il_t_scratch_early);
    CHECK(il::install_hook(request("scratch_early_far", early,
                                   size_of(early, il_t_scratch_early_end), far_thunk, &g_orig_misc),
                           &h) == il::Status::Unsupported);
    CHECK(il::install_hook(
              request("scratch_early_near", early, size_of(early, il_t_scratch_early_end),
                      reinterpret_cast<void*>(&repl_misc), &g_orig_misc),
              &h) == il::Status::Unsupported);
    auto* late = reinterpret_cast<void*>(&il_t_scratch_late);
    CHECK(il_t_scratch_late(2) == 7);
    CHECK(il::install_hook(request("scratch_late_far", late, size_of(late, il_t_scratch_late_end),
                                   far_thunk, &g_orig_misc),
                           &h) == il::Status::Ok);
    CHECK(il_t_scratch_late(2) == 7 + kAdded);
    CHECK(il::remove_hook(h) == il::Status::Ok);
    CHECK(il_t_scratch_late(2) == 7);

    // The same "bad" branch is fine with a 4-byte patch (its target at +8 is outside it).
    CHECK(il::install_hook(request("badbranch_near", bad, bad_size,
                                   reinterpret_cast<void*>(&repl_misc), &g_orig_misc),
                           &h) == il::Status::Ok);
    CHECK(il_t_badbranch(0) == 1 + kAdded);  // cbz taken through the relocated trampoline
    CHECK(il::remove_hook(h) == il::Status::Ok);
    CHECK(il_t_badbranch(0) == 1);

    // The tiny function accepts a 4-byte patch. COMPATIBILITY PIN: EEex-Android builds its own
    // in-reach veneer and passes it as the replacement, so an in-reach replacement must be
    // branched to DIRECTLY - the loader must not stack a second veneer on top of it.
    CHECK(il::install_hook(request("tiny_near", tiny, tiny_size,
                                   reinterpret_cast<void*>(&repl_misc), &g_orig_misc),
                           &h) == il::Status::Ok);
    CHECK(branch_destination(tiny) == reinterpret_cast<std::uintptr_t>(&repl_misc));
    CHECK(il_t_tiny(0) == 3 + kAdded);
    CHECK(il::remove_hook(h) == il::Status::Ok);
    CHECK(il_t_tiny(0) == 3);

    CHECK(il::remove_hook(0) == il::Status::InvalidArgument);
    CHECK(il::remove_hook(100000) == il::Status::InvalidArgument);
    munmap(far_thunk, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
}

// A target shorter than 16 bytes with an out-of-reach replacement: the loader maps a veneer.
void test_short_functions_get_a_veneer() {
    struct Case {
        const char* name;
        Fn function;
        const char* end;
        long expected;
    };
    const Case cases[] = {{"tiny8_veneer", &il_t_tiny, il_t_tiny_end, 3},
                          {"short12_veneer", &il_t_short12, il_t_short12_end, 5}};
    for (const Case& c : cases) {
        auto* target = reinterpret_cast<void*>(c.function);
        const std::size_t size = size_of(target, c.end);
        CHECK(size < 16);
        void* thunk = make_far_thunk(target, reinterpret_cast<void*>(&repl_misc));
        CHECK(thunk != nullptr);
        if (thunk == nullptr) return;
        std::uint8_t before[16];
        std::memcpy(before, target, sizeof before);

        il::HookHandle h = 0;
        CHECK(il::install_hook(request(c.name, target, size, thunk, &g_orig_misc), &h) ==
              il::Status::Ok);
        CHECK(h != 0);

        // The entry patch is a 4-byte `b` to a page near the target - NOT to the far thunk ...
        const std::uintptr_t veneer = branch_destination(target);
        CHECK(veneer != reinterpret_cast<std::uintptr_t>(thunk));
        const std::int64_t offset =
            static_cast<std::int64_t>(veneer) -
            static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(target));
        CHECK(offset > -(std::int64_t{1} << 27) && offset < (std::int64_t{1} << 27));
        // ... and that page holds exactly `ldr x16,#8; br x16; .quad <thunk>`, read+execute only.
        std::uint32_t expected_words[a64::kAbsoluteJumpWords];
        a64::encode_absolute_jump(reinterpret_cast<std::uintptr_t>(thunk), expected_words);
        CHECK(std::memcmp(reinterpret_cast<const void*>(veneer), expected_words,
                          sizeof expected_words) == 0);
        CHECK(protection_at(veneer) == (PROT_READ | PROT_EXEC));

        // Behaviour: target -> b -> veneer -> thunk -> repl_misc -> trampoline -> original.
        CHECK(c.function(0) == c.expected + kAdded);
        CHECK(il::remove_hook(h) == il::Status::Ok);
        CHECK(std::memcmp(target, before, sizeof before) == 0);  // bytes restored exactly
        CHECK(c.function(0) == c.expected);
        // The veneer page outlives the hook (a thread could still be inside it).
        CHECK(protection_at(veneer) == (PROT_READ | PROT_EXEC));
        munmap(thunk, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
    }
}

// The veneer code relies on MAP_FIXED_NOREPLACE refusing an occupied address. Prove the kernel (or
// qemu-user) really does, instead of inferring it from a page landing where it was asked to.
void test_map_fixed_noreplace_refuses_occupied_addresses() {
    const std::size_t ps = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* first = mmap(nullptr, ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(first != MAP_FAILED);
    if (first == MAP_FAILED) return;
    void* second = mmap(first, ps, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    CHECK(second == MAP_FAILED);  // a kernel that ignored the flag would return another address
    if (second == MAP_FAILED) {
        CHECK(errno == EEXIST);
    } else {
        munmap(second, ps);
    }
    munmap(first, ps);
}

// A veneer that was created but whose hook is then refused must be unmapped again.
void test_refused_hooks_leak_no_veneer_page() {
    auto* tiny = reinterpret_cast<void*>(&il_t_tiny);
    const std::size_t size = size_of(tiny, il_t_tiny_end);
    void* thunk = make_far_thunk(tiny, reinterpret_cast<void*>(&repl_misc));
    CHECK(thunk != nullptr);
    if (thunk == nullptr) return;

    il::HookHandle first = 0;
    CHECK(il::install_hook(request("leak_first", tiny, size, thunk, &g_orig_misc), &first) ==
          il::Status::Ok);
    // The second hook overlaps the first. That is only discovered after the veneer was built.
    void* dummy = nullptr;
    il::HookHandle second = 0;
    const std::size_t mapped_before = total_mapped_bytes();
    CHECK(il::install_hook(request("leak_second", tiny, size, thunk, &dummy), &second) ==
          il::Status::InvalidArgument);
    CHECK(second == 0);
    CHECK(total_mapped_bytes() == mapped_before);
    CHECK(il::remove_hook(first) == il::Status::Ok);

    // A short function whose first instruction writes x16 is refused during validation, before
    // any page is mapped (and it must not be reported as a veneer problem).
    auto* x16 = reinterpret_cast<void*>(&il_t_short_x16);
    const std::size_t mapped_x16 = total_mapped_bytes();
    CHECK(
        il::install_hook(request("short_x16", x16, size_of(x16, il_t_short_x16_end), thunk, &dummy),
                         &second) == il::Status::Unsupported);
    CHECK(total_mapped_bytes() == mapped_x16);
    munmap(thunk, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
}

// A second hook on a function that is already hooked (two modules wanting the same engine
// function). InfinityLoader-Android ADR-0010 fact 6: the loader must refuse it, leave the first
// hook working and leak nothing. The REFUSAL PATH DIFFERS by the first hook's patch form:
//   * near `b` (4 bytes): the new hook's stolen instruction is the first hook's `b`; it is not
//     rejected earlier, so the lock-protected overlap check refuses it (InvalidArgument);
//   * absolute jump (16 bytes): the first instruction is now `ldr x16, ...`, which the scratch
//     register scan rejects first (Unsupported).
// Both are asserted here so the documented behaviour is the tested one.
void test_second_hook_on_a_hooked_function_is_refused() {
    struct Case {
        const char* name;
        Fn function;
        const char* end;
        bool first_far;
        bool second_far;
    };
    // pcrel_dup is hooked and unhooked by the earlier refusal tests; each case below installs the
    // first hook itself and removes it again, so the order of the cases does not matter.
    const Case cases[] = {{"near-then-near", &il_t_pcrel_near, il_t_pcrel_near_end, false, false},
                          {"near-then-far", &il_t_pcrel_near, il_t_pcrel_near_end, false, true},
                          {"far-then-near", &il_t_pcrel_far, il_t_pcrel_far_end, true, false},
                          {"far-then-far", &il_t_pcrel_far, il_t_pcrel_far_end, true, true}};
    for (const Case& c : cases) {
        auto* target = reinterpret_cast<void*>(c.function);
        const std::size_t size = size_of(target, c.end);
        std::uint8_t before[16];
        std::memcpy(before, target, sizeof before);
        void* far_first = make_far_thunk(target, reinterpret_cast<void*>(&repl_near));
        void* far_second = make_far_thunk(target, reinterpret_cast<void*>(&repl_misc));
        CHECK(far_first != nullptr && far_second != nullptr);
        if (far_first == nullptr || far_second == nullptr) return;

        void* orig_first = nullptr;
        il::HookHandle first = 0;
        // Near replacement: the real function (within +-128 MiB). Far: the thunk.
        void* first_replacement = c.first_far ? far_first : reinterpret_cast<void*>(&repl_near);
        g_orig_near = nullptr;
        CHECK(il::install_hook(request(c.name, target, size, first_replacement, &g_orig_near),
                               &first) == il::Status::Ok);
        orig_first = g_orig_near;
        std::uint8_t patched[16];
        std::memcpy(patched, target, sizeof patched);
        const bool first_is_branch = (first_word(target) & 0xFC000000) == 0x14000000;
        CHECK(first_is_branch == !c.first_far);  // the form the case name promises

        // The second hook: refused, with the status of the form the FIRST hook left behind.
        void* second_replacement = c.second_far ? far_second : reinterpret_cast<void*>(&repl_misc);
        void* dummy = nullptr;
        il::HookHandle second = 0;
        const std::size_t mapped_before = total_mapped_bytes();
        const il::Status status =
            il::install_hook(request("second", target, size, second_replacement, &dummy), &second);
        std::fprintf(stderr, "second hook on %s: status %d\n", c.name, static_cast<int>(status));
        CHECK(status == (c.first_far ? il::Status::Unsupported : il::Status::InvalidArgument));
        CHECK(second == 0);
        CHECK(dummy == nullptr);                                   // no trampoline was handed out
        CHECK(total_mapped_bytes() == mapped_before);              // and no page leaked
        CHECK(std::memcmp(target, patched, sizeof patched) == 0);  // first patch untouched

        // The first hook still works, and removing it restores the original bytes.
        CHECK(g_orig_near == orig_first);
        CHECK(c.function(5) == 5 + 0x2000 + kAdded);
        CHECK(il::remove_hook(first) == il::Status::Ok);
        CHECK(std::memcmp(target, before, sizeof before) == 0);
        CHECK(c.function(5) == 5 + 0x2000);
        munmap(far_first, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
        munmap(far_second, static_cast<std::size_t>(sysconf(_SC_PAGESIZE)));
    }
}

// The same hook, installed through the C ABI service table that clients (EEex-Android) use.
void test_install_through_c_abi() {
    CHECK(il_register_module("hook_test_client", [](const il_host_info* host) -> int32_t {
              CHECK(host->abi_version == IL_ABI_VERSION);
              CHECK(host->api != nullptr && host->api->size >= sizeof(il_api));
              auto* target = reinterpret_cast<void*>(&il_t_pcrel_near);
              const std::size_t size = size_of(target, il_t_pcrel_near_end);
              uint32_t handle = 0;
              // The trampoline address is stored in g_orig_near before the patch becomes visible.
              const int32_t rc = host->api->install_hook("pcrel_near_c_abi", target, size,
                                                         reinterpret_cast<void*>(&repl_near),
                                                         &g_orig_near, &handle);
              CHECK(rc == 0);
              CHECK(handle != 0);
              CHECK(il_t_pcrel_near(5) == 5 + 0x2000 + kAdded);
              CHECK(il::remove_hook(handle) == il::Status::Ok);
              CHECK(il_t_pcrel_near(5) == 5 + 0x2000);
              return 0;
          }) == 0);
    CHECK(il_loader_start() == 0);  // runs the client above through the real host table
}

}  // namespace

int main() {
    test_near_hook_with_pc_relative_prologue();
    test_far_hook_relocates_adr_ldr_and_cbz();
    test_refusals();
    test_map_fixed_noreplace_refuses_occupied_addresses();
    test_short_functions_get_a_veneer();
    test_refused_hooks_leak_no_veneer_page();
    test_second_hook_on_a_hooked_function_is_refused();
    test_install_through_c_abi();
    return TEST_MAIN_RETURN();
}
