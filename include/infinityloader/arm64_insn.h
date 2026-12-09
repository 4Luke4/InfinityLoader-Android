// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// arm64_insn.h - the AArch64 instruction-level helpers behind the inline-hook backend.
//
// WHY A SEPARATE, ARCHITECTURE-INDEPENDENT MODULE?
//   Everything in here is pure integer arithmetic on 32-bit instruction words: it never
//   executes the instructions and never touches memory. It therefore compiles and is
//   unit-tested on every host (x86_64 CI included), while the part that really patches
//   memory (hook_backend_aarch64.cpp) is only built for arm64.
//
// A 60-SECOND TOUR OF AArch64 (the Arm Architecture Reference Manual, "A64" chapters)
//   * Every instruction is exactly 4 bytes, little-endian, 4-byte aligned. There is no
//     variable-length decoding: "the next instruction" is always pc + 4.
//   * Registers x0..x30 (64-bit) and the zero/stack register (31). By the procedure call
//     standard (AAPCS64) x16/x17 - also called IP0/IP1 - are *scratch* registers that
//     the linker's veneers are allowed to clobber between a call and the callee's first
//     instruction. They carry NO live value at a function's entry, which is why the entry
//     patch and trampoline may use them... but only at the entry. Further into a function
//     they are ordinary temporaries (compilers use them, e.g. `mov x16,#0x1010; sub sp,sp,x16`
//     for big frames). A trampoline that clobbers x16/x17 *after* a stolen instruction has
//     set one of them would corrupt the function, so `may_clobber_scratch_register()` lets the
//     hook engine refuse any stolen instruction that touches them.
//   * Branches are PC-relative with a limited reach:
//         B / BL                 imm26  * 4  -> +-128 MiB
//         B.cond / CBZ / CBNZ    imm19  * 4  -> +-1 MiB
//         TBZ / TBNZ             imm14  * 4  -> +-32 KiB
//         ADR                    imm21       -> +-1 MiB
//         ADRP                   imm21 * 4 KiB -> +-4 GiB (works on 4 KiB *pages*)
//         LDR (literal)          imm19  * 4  -> +-1 MiB
//     "PC-relative" means the encoded number is a distance from the instruction's own
//     address. Copy such an instruction to a different address and it silently refers to
//     something else. That is the whole problem this module solves.
//
// THE RELOCATION STRATEGY: RE-ENCODE IF IT FITS, OTHERWISE EXPAND
//   A trampoline is allocated wherever the kernel hands us memory, usually far (many MiB or
//   GiB) from the game library, so most PC-relative displacements will NOT fit after the
//   move. `relocate()` therefore tries, per instruction:
//     1. re-encode the same instruction with the new displacement (1 word) - if it fits;
//     2. otherwise replace it with an equivalent *position-independent* sequence that
//        materialises the absolute target address in x16/x17 and uses it (up to 5 words).
//   The expanded sequences contain only MOVZ/MOVK/BR/BLR/LDR-register instructions plus
//   one short, fixed-distance branch that skips over the absolute jump, so they never
//   depend on where they are placed.
//
// WHAT IS *NOT* HANDLED (returns Status::Unsupported, the hook is then refused):
//   * load/store-exclusive (LDXR/STXR/...) - a load-link/store-conditional pair must stay
//     together; moving half of one can make the store fail forever.
//   * BC.cond (FEAT_HBC "branch consistent"); BTI landing pads are handled by the caller.
//   * unallocated encodings of the literal-load class.
#pragma once

#include <cstddef>
#include <cstdint>

#include "infinityloader/status.h"

namespace il::arm64 {

/// Size in bytes of every A64 instruction.
inline constexpr std::size_t kInsnBytes = 4;

/// The most 32-bit words one relocated instruction can expand to
/// (a far BL / far B.cond / far literal load is 5 words).
inline constexpr std::size_t kMaxRelocatedWords = 5;

/// The most words an absolute jump needs (`ldr x16, #8; br x16; .quad target`).
inline constexpr std::size_t kAbsoluteJumpWords = 4;

/// Reach of an unconditional `B`: signed 26-bit word offset, i.e. -128 MiB ... +128 MiB - 4.
inline constexpr std::int64_t kBranchRangeMin = -(std::int64_t{1} << 27);
inline constexpr std::int64_t kBranchRangeMax = (std::int64_t{1} << 27) - 4;

/// Encode `b <to>` placed at `from`. Fails with InvalidArgument when either address is not
/// 4-byte aligned and with Unsupported when the distance exceeds the +-128 MiB reach.
Status encode_b(std::uint64_t from, std::uint64_t to, std::uint32_t* word) noexcept;

/// Encode an *absolute* jump that works at any distance and clobbers only x16:
///     ldr x16, #8      ; load the 64-bit literal that sits 8 bytes ahead
///     br  x16          ; jump to it
///     .quad target     ; the literal (two 32-bit words, low half first)
/// The literal lives in the instruction stream, so it is only ever *read* as data, and a
/// debugger shows it as junk after the `br`; execution never reaches it.
void encode_absolute_jump(std::uint64_t target, std::uint32_t out[kAbsoluteJumpWords]) noexcept;

/// Build the patch that diverts a function entry at `from` to `to`:
///   * 1 word  (`b to`)              when `to` is within +-128 MiB;
///   * 4 words (absolute jump above) otherwise.
/// `*words` receives 1 or 4. `out` must have room for kAbsoluteJumpWords words.
Status encode_entry_patch(std::uint64_t from, std::uint64_t to,
                          std::uint32_t out[kAbsoluteJumpWords], std::size_t* words) noexcept;

/// Move one instruction from `old_pc` to `new_pc`, preserving its behaviour (see the file
/// comment for the strategy). Writes 1..kMaxRelocatedWords words to `out`
/// (`capacity` is checked) and stores the count in `*words`.
///
/// `new_pc` is the address the FIRST emitted word will have. Expanded sequences are
/// position independent, so the caller may simply advance `new_pc` by 4 * *words.
///
/// Instructions that are not PC-relative are copied unchanged.
/// Returns Unsupported for the cases listed in the file comment.
Status relocate(std::uint32_t insn, std::uint64_t old_pc, std::uint64_t new_pc, std::uint32_t* out,
                std::size_t capacity, std::size_t* words) noexcept;

/// If `insn` is a *direct, intra-function* branch (B, B.cond, CBZ/CBNZ, TBZ/TBNZ - not BL,
/// which targets other functions) located at `pc`, store its destination and return true.
/// Used to discover branches that land in the middle of the bytes a hook overwrites.
bool direct_branch_target(std::uint32_t insn, std::uint64_t pc, std::uint64_t* target) noexcept;

/// If `insn` is ADR or a (non-prefetch) LDR-literal located at `pc`, store the address it
/// refers to and return true. A hook must refuse code whose such reference points into the
/// overwritten bytes, because relocation would make it observe the patch, not the original.
bool pc_relative_data_target(std::uint32_t insn, std::uint64_t pc, std::uint64_t* target) noexcept;

/// True for `bti`, `bti c`, `bti j`, `bti jc`. A function that starts with one is entered
/// through an indirect branch that the CPU *checks* when Branch Target Identification is
/// enforced, so replacing it with a non-BTI instruction could fault. Such targets are refused.
bool is_bti(std::uint32_t insn) noexcept;

/// Conservative guard for the x16/x17 contract (see the file comment): true if `insn` names
/// x16 or x17 in its destination/transfer register field (bits [4:0]) or, for load/store PAIRS,
/// in the second transfer register (bits [14:10]). Stores of x16/x17 are included on purpose:
/// they read a value that could only be live-in from a veneer. The branch classes B, BL, B.cond,
/// BC.cond, CBZ/CBNZ and TBZ/TBNZ are exempt because bits [4:0] hold an immediate, a condition
/// or a *read* register there (CBZ/TBZ keep their register when relocated, and read it before
/// the scratch register is touched).
bool may_clobber_scratch_register(std::uint32_t insn) noexcept;

/// True for load/store-EXCLUSIVE instructions (LDXR, LDAXR, STXR, STLXR, LDXP, STXP, ...),
/// which must not be moved piecemeal. Ordered but non-exclusive ones (LDAR, STLR, CAS ...)
/// are *not* exclusive and return false.
bool is_exclusive_access(std::uint32_t insn) noexcept;

}  // namespace il::arm64
