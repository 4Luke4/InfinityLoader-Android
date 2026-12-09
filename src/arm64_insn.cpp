// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// arm64_insn.cpp - decode / re-encode / expand AArch64 PC-relative instructions.
//
// Written from the encodings in the Arm Architecture Reference Manual (A64 instruction set,
// "Branches, Exception generating and System instructions", "Data processing - immediate"
// and "Loads and stores"). Every golden encoding used by tests/test_arm64_insn.cpp was
// produced by the NDK assembler and checked with llvm-objdump (command recorded there).
//
// NOTATION: bit ranges are written [hi:lo]; "sext(x, n)" sign-extends an n-bit field.
#include "infinityloader/arm64_insn.h"

namespace il::arm64 {

namespace {

// ---- Fixed instruction words -------------------------------------------------------
constexpr std::uint32_t kNop = 0xD503201F;     // hint #0
constexpr std::uint32_t kBrX16 = 0xD61F0200;   // br  x16   (BR: 1101011 0000 11111 000000 Rn 00000)
constexpr std::uint32_t kBlrX17 = 0xD63F0220;  // blr x17
constexpr std::uint32_t kLdrX16Lit8 =
    0x58000050;  // ldr x16, #8  (LDR literal, X, imm19 = 2, Rt = 16)

// x16 (IP0) is baked into the absolute-jump words above; x17 (IP1) carries addresses for
// calls and literal loads.
constexpr unsigned kScratchAddr = 17;

// ---- Small bit helpers -------------------------------------------------------------

/// Sign-extend the low `bits` bits of `value`.
constexpr std::int64_t sext(std::uint64_t value, unsigned bits) noexcept {
    const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
    value &= (std::uint64_t{1} << bits) - 1;
    return static_cast<std::int64_t>((value ^ sign) - sign);
}

/// Does `value` fit in a signed field of `bits` bits?
constexpr bool fits_signed(std::int64_t value, unsigned bits) noexcept {
    const std::int64_t limit = std::int64_t{1} << (bits - 1);
    return value >= -limit && value < limit;
}

/// Signed distance `to - from`, computed with well-defined unsigned wrap-around.
constexpr std::int64_t distance(std::uint64_t from, std::uint64_t to) noexcept {
    return static_cast<std::int64_t>(to - from);
}

// ---- Instruction classes (mask / value pairs) ----------------------------------------
constexpr bool is_b(std::uint32_t i) noexcept {
    return (i & 0xFC000000) == 0x14000000;
}
constexpr bool is_bl(std::uint32_t i) noexcept {
    return (i & 0xFC000000) == 0x94000000;
}
// B.cond is 0101010 0 imm19 0 cond; the bit at [4] is "o0": 0 = B.cond, 1 = BC.cond (FEAT_HBC).
constexpr bool is_b_cond(std::uint32_t i) noexcept {
    return (i & 0xFF000010) == 0x54000000;
}
constexpr bool is_bc_cond(std::uint32_t i) noexcept {
    return (i & 0xFF000010) == 0x54000010;
}
// CBZ/CBNZ: sf 011010 op imm19 Rt   (sf = 64-bit compare; op [24] = 1 for CBNZ)
constexpr bool is_cbz(std::uint32_t i) noexcept {
    return (i & 0x7E000000) == 0x34000000;
}
// TBZ/TBNZ: b5 011011 op b40 imm14 Rt  (op [24] = 1 for TBNZ)
constexpr bool is_tbz(std::uint32_t i) noexcept {
    return (i & 0x7E000000) == 0x36000000;
}
// ADR: 0 immlo 10000 immhi Rd ; ADRP: 1 immlo 10000 immhi Rd
constexpr bool is_adr(std::uint32_t i) noexcept {
    return (i & 0x9F000000) == 0x10000000;
}
constexpr bool is_adrp(std::uint32_t i) noexcept {
    return (i & 0x9F000000) == 0x90000000;
}
// LDR (literal), all variants: opc 011 V 00 imm19 Rt
constexpr bool is_ldr_literal(std::uint32_t i) noexcept {
    return (i & 0x3B000000) == 0x18000000;
}

constexpr std::int64_t imm19_bytes(std::uint32_t i) noexcept {
    return sext((i >> 5) & 0x7FFFF, 19) * 4;
}
constexpr std::int64_t imm14_bytes(std::uint32_t i) noexcept {
    return sext((i >> 5) & 0x3FFF, 14) * 4;
}
constexpr std::int64_t imm26_bytes(std::uint32_t i) noexcept {
    return sext(i & 0x3FFFFFF, 26) * 4;
}

/// ADR/ADRP immediate: 21 bits split as immhi [23:5] (19 bits) and immlo [30:29] (2 bits).
constexpr std::int64_t adr_imm21(std::uint32_t i) noexcept {
    const std::uint64_t immhi = (i >> 5) & 0x7FFFF;
    const std::uint64_t immlo = (i >> 29) & 0x3;
    return sext((immhi << 2) | immlo, 21);
}

constexpr std::uint32_t with_imm19(std::uint32_t i, std::int64_t byte_delta) noexcept {
    return (i & ~(0x7FFFFu << 5)) | ((static_cast<std::uint32_t>(byte_delta >> 2) & 0x7FFFF) << 5);
}
constexpr std::uint32_t with_imm14(std::uint32_t i, std::int64_t byte_delta) noexcept {
    return (i & ~(0x3FFFu << 5)) | ((static_cast<std::uint32_t>(byte_delta >> 2) & 0x3FFF) << 5);
}
constexpr std::uint32_t with_adr_imm21(std::uint32_t i, std::int64_t imm21) noexcept {
    const auto v = static_cast<std::uint32_t>(imm21) & 0x1FFFFF;
    return (i & ~((0x7FFFFu << 5) | (0x3u << 29))) | ((v >> 2) << 5) | ((v & 0x3) << 29);
}

/// Absolute address an ADR/ADRP at `pc` computes. ADRP works on 4 KiB pages: the base is
/// the page of `pc` and the immediate counts pages.
constexpr std::uint64_t adr_result(std::uint32_t i, std::uint64_t pc) noexcept {
    if (is_adrp(i)) {
        return (pc & ~std::uint64_t{0xFFF}) + static_cast<std::uint64_t>(adr_imm21(i) * 4096);
    }
    return pc + static_cast<std::uint64_t>(adr_imm21(i));
}

// ---- Emitters ----------------------------------------------------------------------

/// MOVZ + 3x MOVK: load an arbitrary 64-bit constant into x<rd> with no memory access and
/// no PC dependence. MOVZ writes one 16-bit chunk and zeroes the rest; MOVK ("keep")
/// overwrites one chunk and leaves the others. Encoding: sf=1, opc, 100101, hw, imm16, Rd.
std::size_t emit_mov64(std::uint64_t value, unsigned rd, std::uint32_t* out) noexcept {
    for (unsigned hw = 0; hw < 4; ++hw) {
        const auto imm16 = static_cast<std::uint32_t>((value >> (16 * hw)) & 0xFFFF);
        const std::uint32_t base = (hw == 0) ? 0xD2800000u : 0xF2800000u;  // MOVZ : MOVK
        out[hw] = base | (hw << 21) | (imm16 << 5) | rd;
    }
    return 4;
}

/// Wrapper so expansions can be written with a running write index and a capacity check.
struct Writer {
    std::uint32_t* out;
    std::size_t capacity;
    std::size_t count = 0;
    bool overflow = false;

    void put(std::uint32_t w) noexcept {
        if (count >= capacity) {
            overflow = true;
            return;
        }
        out[count++] = w;
    }
    void put_mov64(std::uint64_t v, unsigned rd) noexcept {
        std::uint32_t tmp[4];
        emit_mov64(v, rd, tmp);
        for (std::uint32_t w : tmp) put(w);
    }
    void put_absolute_jump(std::uint64_t target) noexcept {
        std::uint32_t tmp[kAbsoluteJumpWords];
        encode_absolute_jump(target, tmp);
        for (std::uint32_t w : tmp) put(w);
    }
};

/// Register-based load matching an LDR-literal's width, `ldr Rt, [x17]`. Returns false for
/// encodings that are not loads (PRFM, unallocated).
/// Encoding (LDR immediate, unsigned offset 0): size 111 V 01 opc imm12=0 Rn Rt.
bool register_load_for(std::uint32_t literal, std::uint32_t* word) noexcept {
    const unsigned opc = (literal >> 30) & 0x3;
    const bool vector = ((literal >> 26) & 1) != 0;
    const std::uint32_t rt = literal & 0x1F;
    std::uint32_t base = 0;
    if (!vector) {
        if (opc == 0)
            base = 0xB9400000;  // ldr  Wt, [Xn]
        else if (opc == 1)
            base = 0xF9400000;  // ldr  Xt, [Xn]
        else if (opc == 2)
            base = 0xB9800000;  // ldrsw Xt, [Xn]
        else
            return false;  // opc 3 = PRFM
    } else {
        if (opc == 0)
            base = 0xBD400000;  // ldr  St, [Xn]
        else if (opc == 1)
            base = 0xFD400000;  // ldr  Dt, [Xn]
        else if (opc == 2)
            base = 0x3DC00000;  // ldr  Qt, [Xn]
        else
            return false;  // unallocated
    }
    *word = base | (kScratchAddr << 5) | rt;
    return true;
}

}  // namespace

// ---- Public: encoders ----------------------------------------------------------------

Status encode_b(std::uint64_t from, std::uint64_t to, std::uint32_t* word) noexcept {
    if (word == nullptr || (from & 3) != 0 || (to & 3) != 0) return Status::InvalidArgument;
    const std::int64_t delta = distance(from, to);
    if (delta < kBranchRangeMin || delta > kBranchRangeMax) return Status::Unsupported;
    *word = 0x14000000u | (static_cast<std::uint32_t>(delta >> 2) & 0x3FFFFFF);
    return Status::Ok;
}

void encode_absolute_jump(std::uint64_t target, std::uint32_t out[kAbsoluteJumpWords]) noexcept {
    out[0] = kLdrX16Lit8;
    out[1] = kBrX16;
    // The literal is read by `ldr` as one little-endian 64-bit value = low word first.
    out[2] = static_cast<std::uint32_t>(target & 0xFFFFFFFF);
    out[3] = static_cast<std::uint32_t>(target >> 32);
}

Status encode_entry_patch(std::uint64_t from, std::uint64_t to,
                          std::uint32_t out[kAbsoluteJumpWords], std::size_t* words) noexcept {
    if (out == nullptr || words == nullptr || (from & 3) != 0 || (to & 3) != 0) {
        return Status::InvalidArgument;
    }
    std::uint32_t b = 0;
    if (encode_b(from, to, &b) == Status::Ok) {
        out[0] = b;
        *words = 1;
        return Status::Ok;
    }
    encode_absolute_jump(to, out);
    *words = kAbsoluteJumpWords;
    return Status::Ok;
}

// ---- Public: classification ----------------------------------------------------------

bool is_bti(std::uint32_t insn) noexcept {
    // BTI is HINT #32/#34/#36/#38 = 0xD503241F | (op << 6); the mask drops the 2-bit op.
    return (insn & 0xFFFFFF3F) == 0xD503241F;
}

bool may_clobber_scratch_register(std::uint32_t insn) noexcept {
    if (is_b(insn) || is_bl(insn) || is_b_cond(insn) || is_bc_cond(insn) || is_cbz(insn) ||
        is_tbz(insn)) {
        return false;
    }
    const auto is_scratch = [](std::uint32_t reg) { return reg == 16 || reg == 17; };
    if (is_scratch(insn & 0x1F)) return true;
    // Load/store pair (LDP/STP/LDNP/STNP/LDPSW, every addressing mode): op0[29:27] = 101 with
    // bit 25 clear. Only there do bits [14:10] name a register (Rt2); elsewhere they are
    // immediate bits (e.g. `add x1,x2,#0x410`), and testing them would refuse valid prologues.
    if ((insn & 0x3A000000) == 0x28000000 && is_scratch((insn >> 10) & 0x1F)) return true;
    return false;
}

bool is_exclusive_access(std::uint32_t insn) noexcept {
    // "Load/store exclusive" class: [29:24] = 001000. Within it, o2 (bit 23) = 0 selects the
    // exclusive forms; o2 = 1 is LDAR/STLR/CAS... which are ordinary single-copy atomic ops.
    return (insn & 0x3F000000) == 0x08000000 && (insn & 0x00800000) == 0;
}

bool direct_branch_target(std::uint32_t insn, std::uint64_t pc, std::uint64_t* target) noexcept {
    std::int64_t delta = 0;
    if (is_b(insn)) {
        delta = imm26_bytes(insn);
    } else if (is_b_cond(insn) || is_cbz(insn)) {
        delta = imm19_bytes(insn);
    } else if (is_tbz(insn)) {
        delta = imm14_bytes(insn);
    } else {
        return false;
    }
    *target = pc + static_cast<std::uint64_t>(delta);
    return true;
}

bool pc_relative_data_target(std::uint32_t insn, std::uint64_t pc, std::uint64_t* target) noexcept {
    if (is_adr(insn)) {
        *target = adr_result(insn, pc);
        return true;
    }
    // PRFM (opc 11, V 0) only hints; it reads nothing, so it is excluded.
    if (is_ldr_literal(insn) && !(((insn >> 30) & 3) == 3)) {
        *target = pc + static_cast<std::uint64_t>(imm19_bytes(insn));
        return true;
    }
    return false;
}

// ---- Public: relocation --------------------------------------------------------------

Status relocate(std::uint32_t insn, std::uint64_t old_pc, std::uint64_t new_pc, std::uint32_t* out,
                std::size_t capacity, std::size_t* words) noexcept {
    if (out == nullptr || words == nullptr || (old_pc & 3) != 0 || (new_pc & 3) != 0) {
        return Status::InvalidArgument;
    }
    Writer w{out, capacity};
    *words = 0;

    if (is_exclusive_access(insn) || is_bc_cond(insn)) return Status::Unsupported;

    if (is_b(insn) || is_bl(insn)) {
        const std::uint64_t target = old_pc + static_cast<std::uint64_t>(imm26_bytes(insn));
        const std::int64_t d = distance(new_pc, target);
        if (d >= kBranchRangeMin && d <= kBranchRangeMax) {
            // Same opcode (B or BL), new displacement.
            w.put((insn & 0xFC000000) | (static_cast<std::uint32_t>(d >> 2) & 0x3FFFFFF));
        } else if (is_b(insn)) {
            w.put_absolute_jump(target);  // never returns here, so x16 is free to use
        } else {
            // BL must set the link register: `blr` does that, and the callee then returns
            // to the instruction after our `blr`, i.e. the rest of the relocated block.
            w.put_mov64(target, kScratchAddr);
            w.put(kBlrX17);
        }
    } else if (is_b_cond(insn)) {
        const std::uint64_t target = old_pc + static_cast<std::uint64_t>(imm19_bytes(insn));
        const std::int64_t d = distance(new_pc, target);
        const std::uint32_t cond = insn & 0xF;
        if (fits_signed(d / 4, 19)) {
            w.put(with_imm19(insn, d));
        } else if (cond >= 0xE) {
            // Conditions 1110 (AL) and 1111 (NV) both mean "always" for B.cond.
            w.put_absolute_jump(target);
        } else {
            // Invert the condition (flip its low bit) and hop over the 16-byte absolute jump:
            //   b.!cond  +20      ; skip this word + the 4 jump words
            //   <absolute jump to target>
            // imm19 = 5 words. Falls through (not taken) to the next relocated instruction.
            w.put(0x54000000u | (5u << 5) | (cond ^ 1u));
            w.put_absolute_jump(target);
        }
    } else if (is_cbz(insn)) {
        const std::uint64_t target = old_pc + static_cast<std::uint64_t>(imm19_bytes(insn));
        const std::int64_t d = distance(new_pc, target);
        if (fits_signed(d / 4, 19)) {
            w.put(with_imm19(insn, d));
        } else {
            // Keep sf/Rt, flip op (CBZ <-> CBNZ), skip 5 words.
            w.put(((insn & 0xFF00001Fu) ^ 0x01000000u) | (5u << 5));
            w.put_absolute_jump(target);
        }
    } else if (is_tbz(insn)) {
        const std::uint64_t target = old_pc + static_cast<std::uint64_t>(imm14_bytes(insn));
        const std::int64_t d = distance(new_pc, target);
        if (fits_signed(d / 4, 14)) {
            w.put(with_imm14(insn, d));
        } else {
            // Keep b5/b40/Rt, flip op (TBZ <-> TBNZ), skip 5 words.
            w.put(((insn & 0xFFF8001Fu) ^ 0x01000000u) | (5u << 5));
            w.put_absolute_jump(target);
        }
    } else if (is_adr(insn) || is_adrp(insn)) {
        const std::uint64_t value = adr_result(insn, old_pc);
        const unsigned rd = insn & 0x1F;
        bool direct = false;
        if (is_adr(insn)) {
            const std::int64_t d = distance(new_pc, value);
            if (fits_signed(d, 21)) {
                w.put(with_adr_imm21(insn, d));
                direct = true;
            }
        } else {
            const std::int64_t pages = distance(new_pc & ~std::uint64_t{0xFFF}, value) / 4096;
            if (fits_signed(pages, 21)) {
                w.put(with_adr_imm21(insn, pages));
                direct = true;
            }
        }
        // ADR/ADRP only compute an address, so the fallback is just "materialise it".
        if (!direct) w.put_mov64(value, rd);
    } else if (is_ldr_literal(insn)) {
        const unsigned opc = (insn >> 30) & 3;
        const bool vector = ((insn >> 26) & 1) != 0;
        if (vector && opc == 3) return Status::Unsupported;  // unallocated encoding
        const std::uint64_t target = old_pc + static_cast<std::uint64_t>(imm19_bytes(insn));
        const std::int64_t d = distance(new_pc, target);
        if (fits_signed(d / 4, 19)) {
            w.put(with_imm19(insn, d));
        } else if (!vector && opc == 3) {
            // PRFM literal is a performance hint with no architectural effect: dropping it
            // is always correct.
            w.put(kNop);
        } else {
            std::uint32_t load = 0;
            if (!register_load_for(insn, &load)) return Status::Unsupported;
            w.put_mov64(target, kScratchAddr);
            w.put(load);  // ldr Rt, [x17]  (Rt may itself be x17: the address is consumed first)
        }
    } else {
        w.put(insn);  // not PC-relative: position independent, copy as is
    }

    if (w.overflow) return Status::InvalidArgument;
    *words = w.count;
    return Status::Ok;
}

}  // namespace il::arm64
