// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// test_arm64_insn.cpp - tests for the AArch64 relocator (include/infinityloader/arm64_insn.h).
//
// The code under test is pure integer arithmetic, so this file runs on ANY host (x86_64 CI
// included) and also, cross-built, under qemu-aarch64.
//
// WHERE THE EXPECTED VALUES COME FROM (never hand-computed)
//   Every "golden" instruction word below was produced by the NDK's assembler and read back
//   with llvm-objdump, from the nix dev shell (several runs, one per group of forms):
//       clang --target=aarch64-linux-android21 -march=armv8.5-a -c golden.s -o golden.o
//       llvm-objdump -d golden.o
//   e.g. `cbz x3, .+0x40` -> 0xb4000203, `ldr x9, .+0x80` -> 0x58000409, `cbz w4,.+20` ->
//   0x340000a4, `tbnz w5,#3,.+20` -> 0x371800a5, `tbz x6,#40,.+20` -> 0xb64000a6, `b.al` ->
//   0x5400010e, `movz x7,#0x1234 / movk ...` -> 0xd2824687 ..., `b .+0x7fffffc` -> 0x15ffffff.
//   `b .-0x8000000` (0x16000000) needs 128 MiB of code before it (`.skip 0x8000000`). ADRP depends
//   on the final address, so it was linked first:
//       ld.lld -Ttext=0x2000 --section-start=.data=0x5000 -e _start golden.o -o golden.elf
//   (`adrp x8, tgt` with tgt at 0x5000 and pc 0x2000 -> 0xf0000008, i.e. +3 pages).
//   Each golden is also named in a comment next to its use.
//   On top of the goldens a deterministic fuzz loop checks the *semantics*: the relocated
//   instruction still reaches the same absolute target from its new address.
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "check.h"
#include "infinityloader/arm64_insn.h"

namespace a64 = il::arm64;

namespace {

/// Result of relocating one instruction.
struct Relocated {
    il::Status status = il::Status::Ok;
    std::uint32_t words[a64::kMaxRelocatedWords] = {};
    std::size_t count = 0;
};

Relocated reloc(std::uint32_t insn, std::uint64_t old_pc, std::uint64_t new_pc) {
    Relocated r;
    r.status = a64::relocate(insn, old_pc, new_pc, r.words, a64::kMaxRelocatedWords, &r.count);
    return r;
}

// A far target used by all expansion tests: its four 16-bit chunks are 0x1234, 0x5678, 0x9abc,
// 0xdef0, i.e. the value assembled as `movz x17,#0x1234; movk x17,#0x5678,lsl 16; ...`.
constexpr std::uint64_t kTarget = 0xDEF09ABC56781234ULL;
// Where relocated code lives in the expansion tests: nowhere near kTarget.
constexpr std::uint64_t kNewPc = 0x0000007000001000ULL;

// absolute jump `ldr x16,#8; br x16; .quad kTarget`
void check_abs_jump(const std::uint32_t* w, std::uint64_t target) {
    CHECK(w[0] == 0x58000050);  // ldr x16, #8
    CHECK(w[1] == 0xD61F0200);  // br x16
    CHECK(w[2] == static_cast<std::uint32_t>(target));
    CHECK(w[3] == static_cast<std::uint32_t>(target >> 32));
}

// movz/movk x<rd>, kTarget : golden for rd = 17 (`movz x17,#0x1234` = 0xd2824691 ...).
void check_mov_target(const std::uint32_t* w, unsigned rd) {
    CHECK(w[0] == (0xD2824680u | rd));
    CHECK(w[1] == (0xF2AACF00u | rd));
    CHECK(w[2] == (0xF2D35780u | rd));
    CHECK(w[3] == (0xF2FBDE00u | rd));
}

void test_encoders() {
    std::uint32_t w = 0;
    CHECK(a64::encode_b(0, 0x100, &w) == il::Status::Ok);
    CHECK(w == 0x14000040);  // b .+0x100
    CHECK(a64::encode_b(0x1000, 0x1000 - 0x40, &w) == il::Status::Ok);
    CHECK(w == 0x17FFFFF0);                                         // b .-0x40
    CHECK(a64::encode_b(2, 8, &w) == il::Status::InvalidArgument);  // unaligned
    CHECK(a64::encode_b(0, 8, nullptr) == il::Status::InvalidArgument);

    // The reach of `b` is exactly [-128 MiB, +128 MiB - 4].
    const std::uint64_t base = 0x40000000;
    CHECK(a64::encode_b(base, base + (1u << 27) - 4, &w) == il::Status::Ok);
    CHECK(w == 0x15FFFFFF);
    CHECK(a64::encode_b(base, base + (1u << 27), &w) == il::Status::Unsupported);
    CHECK(a64::encode_b(base, base - (1u << 27), &w) == il::Status::Ok);
    CHECK(w == 0x16000000);
    CHECK(a64::encode_b(base, base - (1u << 27) - 4, &w) == il::Status::Unsupported);

    std::uint32_t patch[a64::kAbsoluteJumpWords] = {};
    std::size_t words = 0;
    CHECK(a64::encode_entry_patch(0x1000, 0x1100, patch, &words) == il::Status::Ok);
    CHECK(words == 1 && patch[0] == 0x14000040);
    CHECK(a64::encode_entry_patch(0x1000, kTarget, patch, &words) == il::Status::Ok);
    CHECK(words == 4);
    check_abs_jump(patch, kTarget);
    CHECK(a64::encode_entry_patch(0x1000, 0x1101, patch, &words) == il::Status::InvalidArgument);
}

void test_classification() {
    CHECK(a64::is_bti(0xD503245F));   // bti c
    CHECK(a64::is_bti(0xD503241F));   // bti
    CHECK(a64::is_bti(0xD503249F));   // bti j
    CHECK(a64::is_bti(0xD50324DF));   // bti jc
    CHECK(!a64::is_bti(0xD503201F));  // nop
    CHECK(!a64::is_bti(0xD503233F));  // paciasp is a different hint

    CHECK(a64::is_exclusive_access(0xC85F7C20));   // ldxr x0,[x1]
    CHECK(a64::is_exclusive_access(0xC802FC20));   // stlxr w2,x0,[x1]
    CHECK(!a64::is_exclusive_access(0xC8DFFC20));  // ldar x0,[x1] is ordered, not exclusive
    CHECK(!a64::is_exclusive_access(0xA9BF7BFD));  // stp x29,x30,[sp,#-16]!

    std::uint64_t t = 0;
    CHECK(a64::direct_branch_target(0x14000040, 0x1000, &t) && t == 0x1100);  // b
    CHECK(!a64::direct_branch_target(0x94000010, 0x1000, &t));  // bl: not intra-function
    CHECK(a64::direct_branch_target(0x54000100, 0x1000, &t) && t == 0x1020);  // b.eq .+0x20
    CHECK(a64::direct_branch_target(0xB4000203, 0x1000, &t) && t == 0x1040);  // cbz
    CHECK(a64::direct_branch_target(0x36180085, 0x1000, &t) && t == 0x1010);  // tbz
    CHECK(!a64::direct_branch_target(0xD503201F, 0x1000, &t));                // nop

    CHECK(a64::pc_relative_data_target(0x58000409, 0x1000, &t) && t == 0x1080);  // ldr x9,.+0x80
    CHECK(a64::pc_relative_data_target(0x100091A7, 0x1000, &t) && t == 0x2234);  // adr x7,.+0x1234
    CHECK(!a64::pc_relative_data_target(0xD8000400, 0x1000, &t));                // prfm literal
    CHECK(!a64::pc_relative_data_target(0xD503201F, 0x1000, &t));
}

void test_scratch_register_guard() {
    // Instructions that name x16/x17 as destination/transfer register (assembler goldens).
    CHECK(a64::may_clobber_scratch_register(0xAA0003F0));  // mov x16, x0
    CHECK(a64::may_clobber_scratch_register(0xF94003F1));  // ldr x17, [sp]
    CHECK(a64::may_clobber_scratch_register(0xF90007F0));  // str x16, [sp, #8]
    CHECK(a64::may_clobber_scratch_register(0x8B020030));  // add x16, x1, x2
    CHECK(a64::may_clobber_scratch_register(0xF0000010));  // adrp x16, ...
    CHECK(a64::may_clobber_scratch_register(0xA94047E1));  // ldp x1, x17, [sp]  (Rt2 = x17)
    CHECK(a64::may_clobber_scratch_register(0xA90047F0));  // stp x16, x17, [sp]
    CHECK(a64::may_clobber_scratch_register(0xA94147F0));  // ldp x16, x17, [sp, #16]
    // Not touching them: other registers, and immediates that merely contain 16/17.
    CHECK(!a64::may_clobber_scratch_register(0xAA1103E0));  // mov x0, x17 (only READS x17)
    CHECK(!a64::may_clobber_scratch_register(
        0x91104041));  // add x1, x2, #0x410 (imm bits [14:10] = 16)
    CHECK(!a64::may_clobber_scratch_register(0xD10443FF));  // sub sp, sp, #0x110
    CHECK(!a64::may_clobber_scratch_register(0xA9BF7BFD));  // stp x29, x30, [sp, #-16]!
    CHECK(!a64::may_clobber_scratch_register(0xD503201F));  // nop
    // The real AddTlkFile prologue of the 2.7.3.2 arm64 library (ADR-0002 fact 10, disassembled
    // with tools/analyze_lib.py): stp x22,x21 / stp x20,x19 / stp x29,x30 / add x29,sp,#0x20.
    // Encodings assembled with the NDK assembler.
    CHECK(!a64::may_clobber_scratch_register(0xA9BD57F6));
    CHECK(!a64::may_clobber_scratch_register(0xA9014FF4));
    CHECK(!a64::may_clobber_scratch_register(0xA9027BFD));
    CHECK(!a64::may_clobber_scratch_register(0x910083FD));
    // Branch classes are exempt: their bits [4:0] are not a destination register.
    CHECK(!a64::may_clobber_scratch_register(0x94000010));  // bl .+0x40 (imm26 low bits = 16)
    CHECK(!a64::may_clobber_scratch_register(0xB4000210));  // cbz x16, .+0x40
    CHECK(!a64::may_clobber_scratch_register(0x36180091));  // tbz w17, #3, .+0x10
    CHECK(!a64::may_clobber_scratch_register(0x54000108));  // b.hi .+0x20
}

void test_verbatim_and_refusals() {
    for (std::uint32_t insn : {0xA9BF7BFDu /*stp*/, 0xD503201Fu /*nop*/, 0xC8DFFC20u /*ldar*/,
                               0xD61F0200u /*br x16*/, 0xD503233Fu /*paciasp*/}) {
        const Relocated r = reloc(insn, 0x1000, kNewPc);
        CHECK(r.status == il::Status::Ok && r.count == 1 && r.words[0] == insn);
    }
    CHECK(reloc(0xC85F7C20, 0x1000, kNewPc).status == il::Status::Unsupported);  // ldxr
    CHECK(reloc(0xC802FC20, 0x1000, kNewPc).status == il::Status::Unsupported);  // stlxr
    CHECK(reloc(0x54000010, 0x1000, kNewPc).status == il::Status::Unsupported);  // bc.eq
    CHECK(reloc(0xDC000402, 0x1000, kNewPc).status ==
          il::Status::Unsupported);  // V=1,opc=3: unallocated
    // Argument validation.
    std::uint32_t out[5];
    std::size_t n = 0;
    CHECK(a64::relocate(0xD503201F, 0x1002, 0x2000, out, 5, &n) == il::Status::InvalidArgument);
    CHECK(a64::relocate(0xD503201F, 0x1000, 0x2000, nullptr, 5, &n) == il::Status::InvalidArgument);
    // A far BL needs 5 words: a 4-word buffer must be reported, not overrun.
    CHECK(a64::relocate(0x94000010, kTarget - 0x40, kNewPc, out, 4, &n) ==
          il::Status::InvalidArgument);
}

void test_far_expansions() {
    // b .+0x100  -> absolute jump
    Relocated r = reloc(0x14000040, kTarget - 0x100, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 4);
    check_abs_jump(r.words, kTarget);

    // bl .+0x40 -> mov x17,target ; blr x17
    r = reloc(0x94000010, kTarget - 0x40, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5);
    check_mov_target(r.words, 17);
    CHECK(r.words[4] == 0xD63F0220);  // blr x17

    // b.eq .+0x20 -> b.ne .+20 ; absolute jump
    r = reloc(0x54000100, kTarget - 0x20, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5);
    CHECK(r.words[0] == 0x540000A1);  // b.ne .+20
    check_abs_jump(r.words + 1, kTarget);

    // b.al .+0x20 (condition 1110: always) -> plain absolute jump, no inverted condition
    r = reloc(0x5400010E, kTarget - 0x20, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 4);
    check_abs_jump(r.words, kTarget);

    // cbz x3, .+0x40 -> cbnz x3, .+20 ; absolute jump
    r = reloc(0xB4000203, kTarget - 0x40, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5);
    CHECK(r.words[0] == 0xB50000A3);
    check_abs_jump(r.words + 1, kTarget);

    // cbnz w4, .-8 (at kTarget+8) -> cbz w4, .+20 ; absolute jump
    r = reloc(0x35FFFFC4, kTarget + 8, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5);
    CHECK(r.words[0] == 0x340000A4);
    check_abs_jump(r.words + 1, kTarget);

    // tbz w5,#3,.+0x10 -> tbnz w5,#3,.+20 ; tbnz x6,#40,.+0x10 -> tbz x6,#40,.+20
    r = reloc(0x36180085, kTarget - 0x10, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5 && r.words[0] == 0x371800A5);
    check_abs_jump(r.words + 1, kTarget);
    r = reloc(0xB7400086, kTarget - 0x10, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 5 && r.words[0] == 0xB64000A6);
    check_abs_jump(r.words + 1, kTarget);

    // adr x7,.+0x1234 -> mov x7,target
    r = reloc(0x100091A7, kTarget - 0x1234, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 4);
    check_mov_target(r.words, 7);

    // adrp x8,<same page> at a page-aligned+0x234 address -> mov x8, page address
    r = reloc(0x90000008, 0xDEF09ABC56781234ULL, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 4);
    // page address = 0xDEF09ABC56781000: chunks 0x1000, 0x5678, 0x9abc, 0xdef0
    CHECK(r.words[0] == 0xD2820008);  // movz x8,#0x1000
    CHECK(r.words[1] == 0xF2AACF08);  // movk x8,#0x5678,lsl 16
    CHECK(r.words[2] == 0xF2D35788);  // movk x8,#0x9abc,lsl 32
    CHECK(r.words[3] == 0xF2FBDE08);  // movk x8,#0xdef0,lsl 48

    // Literal loads: mov x17,target ; ldr <same width>,[x17]
    struct Case {
        std::uint32_t insn;
        std::uint32_t load;
        const char* what;
    } cases[] = {
        {0x58000409, 0xF9400229, "ldr x9"},    {0x1800040A, 0xB940022A, "ldr w10"},
        {0x9800040B, 0xB980022B, "ldrsw x11"}, {0x1C000400, 0xBD400220, "ldr s0"},
        {0x5C000401, 0xFD400221, "ldr d1"},    {0x9C000402, 0x3DC00222, "ldr q2"},
    };
    for (const Case& c : cases) {
        r = reloc(c.insn, kTarget - 0x80, kNewPc);
        CHECK(r.status == il::Status::Ok && r.count == 5);
        check_mov_target(r.words, 17);
        if (r.words[4] != c.load) std::fprintf(stderr, "  (%s: got 0x%08x)\n", c.what, r.words[4]);
        CHECK(r.words[4] == c.load);
    }
    // prfm literal is only a hint: dropped (nop) when it cannot be re-encoded.
    r = reloc(0xD8000400, kTarget - 0xC0, kNewPc);
    CHECK(r.status == il::Status::Ok && r.count == 1 && r.words[0] == 0xD503201F);
}

void test_near_reencoding() {
    // Close enough: the same opcode with a recomputed displacement, one word.
    std::uint64_t t = 0;
    Relocated r = reloc(0x14000040, 0x1000, 0x3000);  // b .+0x100 moved 0x2000 forward
    CHECK(r.count == 1 && a64::direct_branch_target(r.words[0], 0x3000, &t) && t == 0x1100);
    r = reloc(0x54000100, 0x1000, 0x3000);  // b.eq
    CHECK(r.count == 1 && (r.words[0] & 0xFF00001F) == 0x54000000 &&
          a64::direct_branch_target(r.words[0], 0x3000, &t) && t == 0x1020);
    r = reloc(0x36180085, 0x1000, 0x1800);  // tbz keeps its register/bit fields
    CHECK(r.count == 1 && (r.words[0] & 0xFFF8001F) == (0x36180085 & 0xFFF8001F) &&
          a64::direct_branch_target(r.words[0], 0x1800, &t) && t == 0x1010);
    // tbz reaches only +-32 KiB: 64 KiB away it must expand.
    r = reloc(0x36180085, 0x1000, 0x11000);
    CHECK(r.count == 5 && r.words[0] == 0x371800A5);
    r = reloc(0x94000010, 0x1000, 0x3000);  // bl stays a bl
    CHECK(r.count == 1 && (r.words[0] & 0xFC000000) == 0x94000000 &&
          a64::direct_branch_target(0x14000000 | (r.words[0] & 0x3FFFFFF), 0x3000, &t) &&
          t == 0x1040);
    r = reloc(0x100091A7, 0x1000, 0x1800);  // adr x7
    CHECK(r.count == 1 && a64::pc_relative_data_target(r.words[0], 0x1800, &t) && t == 0x2234 &&
          (r.words[0] & 0x1F) == 7);
    r = reloc(0x58000409, 0x1000, 0x1400);  // ldr x9,literal
    CHECK(r.count == 1 && a64::pc_relative_data_target(r.words[0], 0x1400, &t) && t == 0x1080);
    // adrp x8 with imm 0 at 0x5000 moved to 0x2000 -> page 0x5000 is +3 pages: immlo=3, immhi=0
    r = reloc(0x90000008, 0x5234, 0x2000);
    CHECK(r.count == 1 && r.words[0] == 0xF0000008);  // adrp x8,.+0x3000
}

// Deterministic fuzz: for many (instruction, old_pc, new_pc) triples, a relocated instruction
// must still lead to the same absolute destination.
void test_fuzz_semantics() {
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    auto next = [&state]() {
        state ^= state << 13;  // xorshift64: tiny, deterministic, no libc dependency
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    // Instruction templates with the displacement field cleared (and a mask of that field).
    struct Tmpl {
        std::uint32_t base, field_mask;
        int kind;  // 0 branch, 1 data
    } tmpls[] = {
        {0x14000000, 0x03FFFFFF, 0}, {0x54000000, 0x00FFFFE0, 0}, {0xB4000003, 0x00FFFFE0, 0},
        {0x37000005, 0x0007FFE0, 0}, {0x58000009, 0x00FFFFE0, 1}, {0x1C000001, 0x00FFFFE0, 1},
        {0x10000007, 0x60FFFFE0, 1},
    };
    int checked = 0;
    for (int iter = 0; iter < 20000; ++iter) {
        const Tmpl& tm = tmpls[next() % (sizeof tmpls / sizeof tmpls[0])];
        const std::uint32_t insn = tm.base | (static_cast<std::uint32_t>(next()) & tm.field_mask);
        const std::uint64_t old_pc = (next() & 0x0000FFFFFFFFFFFCULL);
        // Mix near and far destinations of the relocated copy.
        const std::uint64_t new_pc = (next() & 1) ? ((old_pc + (next() & 0xFFFFC)) & ~3ULL)
                                                  : (next() & 0x0000FFFFFFFFFFFCULL);
        std::uint64_t want = 0;
        const bool is_branch = a64::direct_branch_target(insn, old_pc, &want);
        const bool is_data = !is_branch && a64::pc_relative_data_target(insn, old_pc, &want);
        if (!is_branch && !is_data) continue;
        const Relocated r = reloc(insn, old_pc, new_pc);
        CHECK(r.status == il::Status::Ok);
        if (r.status != il::Status::Ok) continue;
        std::uint64_t got = 0;
        if (r.count == 1 && is_branch) {
            CHECK(a64::direct_branch_target(r.words[0], new_pc, &got) && got == want);
        } else if (r.count == 1 && is_data) {
            CHECK(a64::pc_relative_data_target(r.words[0], new_pc, &got) && got == want);
        } else if (is_branch) {
            // Expanded: [inverted-condition skip +20] + absolute jump, or just the absolute jump.
            const std::size_t jump_at = (r.count == 5) ? 1 : 0;
            CHECK(r.count == 5 || r.count == 4);
            if (r.count == 5) {
                CHECK(a64::direct_branch_target(r.words[0], new_pc, &got) && got == new_pc + 20);
            }
            CHECK(r.words[jump_at] == 0x58000050 && r.words[jump_at + 1] == 0xD61F0200);
            const std::uint64_t lit =
                r.words[jump_at + 2] | (std::uint64_t{r.words[jump_at + 3]} << 32);
            CHECK(lit == want);
        } else {
            // Expanded data reference: movz/movk x<N> chain materialising `want`.
            CHECK(r.count >= 4);
            std::uint64_t value = 0;
            for (unsigned hw = 0; hw < 4; ++hw) {
                value |= std::uint64_t{(r.words[hw] >> 5) & 0xFFFF} << (16 * hw);
            }
            // For ADR the materialised value is the ADR result; for LDR-literal it is the
            // literal's address, which is what pc_relative_data_target reports as well.
            CHECK(value == want);
        }
        ++checked;
    }
    CHECK(checked > 10000);  // the loop really exercised the relocator
}

}  // namespace

int main() {
    test_encoders();
    test_classification();
    test_scratch_register_guard();
    test_verbatim_and_refusals();
    test_far_expansions();
    test_near_reencoding();
    test_fuzz_semantics();
    return TEST_MAIN_RETURN();
}
