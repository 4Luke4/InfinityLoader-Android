"""Unit tests for tools/analyze_lib.py.

No game file is needed: a tiny AArch64 ELF64 image is assembled in memory from hand-encoded
instructions, so every decoder is checked against a value computed by hand from the Arm ARM
encoding tables (not against the tool's own output).
"""

import os
import re
import struct
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import analyze_lib as al

TEXT_ADDR = 0x1000  # virtual address where the synthetic .text is "loaded"
RODATA_ADDR = 0x2000  # virtual address of the synthetic string pool


def adrp(rd: int, pc: int, target: int) -> int:
    """Encode ``ADRP Xrd, target`` for an instruction at ``pc`` (page delta in 4 KiB units)."""
    pages = ((target & ~0xFFF) - (pc & ~0xFFF)) >> 12
    imm = pages & 0x1FFFFF
    return 0x90000000 | (imm & 3) << 29 | (imm >> 2) << 5 | rd


def add_imm(rd: int, rn: int, imm: int) -> int:
    """Encode 64-bit ``ADD Xrd, Xrn, #imm`` (imm12, no shift)."""
    return 0x91000000 | (imm & 0xFFF) << 10 | rn << 5 | rd


def adr(rd: int, pc: int, target: int) -> int:
    imm = (target - pc) & 0x1FFFFF
    return 0x10000000 | (imm & 3) << 29 | (imm >> 2) << 5 | rd


NOP = 0xD503201F


def build_elf(code_words: list[int], rodata: bytes) -> bytes:
    """Assemble a minimal ELF64/AArch64 with .text, .rodata, .shstrtab and one PT_LOAD per region."""
    code = struct.pack(f"<{len(code_words)}I", *code_words)
    shstr = b"\0.text\0.rodata\0.shstrtab\0"
    name_text, name_ro, name_str = 1, 7, 15
    ehdr_size, phdr_size, shdr_size = 64, 56, 64
    off_code = 0x100
    off_ro = off_code + len(code)
    off_str = off_ro + len(rodata)
    off_sh = off_str + len(shstr)
    blob = bytearray(off_sh + 4 * shdr_size)
    # e_ident: magic, ELFCLASS64, little endian, version 1
    blob[0:16] = b"\x7fELF" + bytes([2, 1, 1]) + bytes(9)
    # e_type=ET_DYN, e_machine=EM_AARCH64, e_version, e_entry, e_phoff, e_shoff, flags, ehsize, phentsize, phnum,
    # shentsize, shnum, shstrndx
    struct.pack_into(
        "<HHIQQQIHHHHHH",
        blob,
        16,
        3,
        al.EM_AARCH64,
        1,
        0,
        ehdr_size,
        off_sh,
        0,
        ehdr_size,
        phdr_size,
        2,
        shdr_size,
        4,
        3,
    )
    struct.pack_into(
        "<IIQQQQQQ", blob, ehdr_size, al.PT_LOAD, 5, off_code, TEXT_ADDR, TEXT_ADDR, len(code), len(code), 0x1000
    )
    struct.pack_into(
        "<IIQQQQQQ",
        blob,
        ehdr_size + phdr_size,
        al.PT_LOAD,
        4,
        off_ro,
        RODATA_ADDR,
        RODATA_ADDR,
        len(rodata),
        len(rodata),
        0x1000,
    )
    blob[off_code : off_code + len(code)] = code
    blob[off_ro : off_ro + len(rodata)] = rodata
    blob[off_str : off_str + len(shstr)] = shstr
    # Section 0 is the mandatory NULL section; sections 1..3 follow.
    for i, (name, typ, flags, addr, off, size) in enumerate(
        [
            (name_text, 1, 6, TEXT_ADDR, off_code, len(code)),
            (name_ro, 1, 2, RODATA_ADDR, off_ro, len(rodata)),
            (name_str, 3, 0, 0, off_str, len(shstr)),
        ],
        start=1,
    ):
        struct.pack_into("<IIQQQQ", blob, off_sh + i * shdr_size, name, typ, flags, addr, off, size)
    return bytes(blob)


class DecoderTests(unittest.TestCase):
    def test_adrp_roundtrip_forward_and_backward(self):
        for pc, target in [(0x1000, 0x2000), (0x5C2C70, 0x3A7000), (0x3A7000, 0x1000), (0x1004, 0x1000)]:
            self.assertEqual(al.decode_adrp(adrp(5, pc, target), pc), (5, target & ~0xFFF))

    def test_adrp_rejects_other_instructions(self):
        self.assertIsNone(al.decode_adrp(add_imm(0, 0, 1), 0))
        self.assertIsNone(al.decode_adrp(NOP, 0))

    def test_real_instruction_words(self):
        # Raw words printed by `llvm-objdump --show-raw-insn` for the dialog.tlk reference (ADR-0002):
        #   5c2c70: b0ffef21  adrp x1, 0x3a7000
        #   5c2c74: 91008021  add  x1, x1, #0x20
        self.assertEqual(al.decode_adrp(0xB0FFEF21, 0x5C2C70), (1, 0x3A7000))
        self.assertEqual(al.decode_add_imm64(0x91008021), (1, 1, 0x20))

    def test_add_imm(self):
        self.assertEqual(al.decode_add_imm64(add_imm(3, 4, 0x20)), (3, 4, 0x20))
        # LSL #12 variant: bit 22 set.
        self.assertEqual(al.decode_add_imm64(add_imm(3, 4, 1) | (1 << 22)), (3, 4, 0x1000))
        # 32-bit ADD (sf=0) and SUB must not match.
        self.assertIsNone(al.decode_add_imm64(add_imm(3, 4, 1) & ~(1 << 31)))
        self.assertIsNone(al.decode_add_imm64(add_imm(3, 4, 1) | (1 << 30)))

    def test_adr(self):
        self.assertEqual(al.decode_adr(adr(2, 0x1000, 0x1ABC), 0x1000), (2, 0x1ABC))
        self.assertEqual(al.decode_adr(adr(2, 0x1000, 0x0F00), 0x1000), (2, 0x0F00))


class XrefTests(unittest.TestCase):
    def setUp(self):
        self.rodata = b"\0hello\0dialog.tlk\0"
        self.str_addr = RODATA_ADDR + self.rodata.index(b"dialog.tlk")
        pc = TEXT_ADDR
        self.code = [
            NOP,
            adrp(1, pc + 4, self.str_addr),
            add_imm(1, 1, self.str_addr & 0xFFF),  # hit at pc+8
            adrp(2, pc + 12, self.str_addr),
            add_imm(3, 2, (self.str_addr & 0xFFF) + 1),  # wrong offset: points one byte further -> no hit
            adr(4, pc + 20, RODATA_ADDR + 1),  # unrelated string
            NOP,
        ]
        self.elf = al.parse_elf(build_elf(self.code, self.rodata))

    def test_parse_elf_sections_and_mapping(self):
        text = self.elf.section(".text")
        self.assertEqual((text.addr, text.size), (TEXT_ADDR, 4 * len(self.code)))
        self.assertEqual(self.elf.vaddr_to_offset(RODATA_ADDR), self.elf.section(".rodata").offset)
        self.assertEqual(self.elf.offset_to_vaddr(self.elf.section(".rodata").offset + 3), RODATA_ADDR + 3)
        self.assertIsNone(self.elf.vaddr_to_offset(0x9000))

    def test_find_strings_reports_each_c_string_once_with_vaddr(self):
        found = list(al.find_strings(self.elf, re.compile(rb"l")))
        self.assertEqual(found, [(RODATA_ADDR + 1, "hello"), (self.str_addr, "dialog.tlk")])

    def test_xref_adrp_add_hit_and_near_miss(self):
        text = self.elf.section(".text")
        code = self.elf.data[text.offset : text.offset + text.size]
        hits = list(al.find_adrp_xrefs(code, text.addr, self.str_addr, self.str_addr + 1))
        self.assertEqual([(h.pc, h.target) for h in hits], [(TEXT_ADDR + 8, self.str_addr)])

    def test_xref_adr(self):
        text = self.elf.section(".text")
        code = self.elf.data[text.offset : text.offset + text.size]
        hits = list(al.find_adrp_xrefs(code, text.addr, RODATA_ADDR + 1, RODATA_ADDR + 2))
        self.assertEqual([h.pc for h in hits], [TEXT_ADDR + 20])

    def test_second_add_on_same_register_is_not_a_hit(self):
        pc = TEXT_ADDR
        words = [adrp(1, pc, RODATA_ADDR), add_imm(1, 1, 0x10), add_imm(1, 1, 0x20)]
        code = struct.pack(f"<{len(words)}I", *words)
        hits = list(al.find_adrp_xrefs(code, pc, RODATA_ADDR, RODATA_ADDR + 0x100))
        self.assertEqual([(h.pc, h.target) for h in hits], [(pc + 4, RODATA_ADDR + 0x10)])

    def test_xref_window_expires(self):
        pc = TEXT_ADDR
        words = [adrp(1, pc, RODATA_ADDR)] + [NOP] * (al.XREF_WINDOW_INSNS + 1) + [add_imm(1, 1, 0)]
        code = struct.pack(f"<{len(words)}I", *words)
        self.assertEqual(list(al.find_adrp_xrefs(code, pc, RODATA_ADDR, RODATA_ADDR + 1)), [])


class ErrorTests(unittest.TestCase):
    def test_bad_magic_is_a_clear_error(self):
        with self.assertRaisesRegex(al.AnalysisError, "bad magic"):
            al.parse_elf(b"MZ" + bytes(100))

    def test_big_endian_or_unknown_class_is_rejected(self):
        with self.assertRaisesRegex(al.AnalysisError, "little-endian"):
            al.parse_elf(b"\x7fELF" + bytes([2, 2, 1]) + bytes(100))  # ELFCLASS64, big endian
        with self.assertRaisesRegex(al.AnalysisError, "little-endian"):
            al.parse_elf(b"\x7fELF" + bytes([3, 1, 1]) + bytes(100))  # not a valid class

    def test_find_apk_requires_unique_match(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaisesRegex(al.AnalysisError, "exactly one APK"):
            al.find_apk("definitely-not-a-game-name", apk_dir=Path(tmp))

    def test_find_apk_missing_dir_names_every_way_to_fix_it(self):
        with self.assertRaisesRegex(al.AnalysisError, r"--apk-dir.*GAME_APK_DIR"):
            al.find_apk("x", apk_dir=Path("/nonexistent/apk-dir"))

    def test_apk_dir_precedence_flag_then_env_then_default(self):
        with unittest.mock.patch.dict(os.environ, {al.APK_DIR_ENV: "/from/env"}):
            self.assertEqual(al.resolve_apk_dir("/from/flag"), Path("/from/flag"))
            self.assertEqual(al.resolve_apk_dir(), Path("/from/env"))
        with unittest.mock.patch.dict(os.environ, clear=True):
            self.assertEqual(al.resolve_apk_dir(), al.DEFAULT_APK_DIR)
            self.assertEqual(al.DEFAULT_APK_DIR, al.ROOT.parent / "apk")

    def test_find_apk_filters_by_version_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            for version in ("1.0", "2.0"):
                (Path(tmp) / version).mkdir()
                (Path(tmp) / version / "Game.apk").write_bytes(b"x")
            found = al.find_apk("game", "2.0", Path(tmp))
            self.assertEqual(found.parent.name, "2.0")


class SymbolsTests(unittest.TestCase):
    """`symbols --mangled` must ask llvm-readelf for raw names (no --demangle) and match on them."""

    LINE = "   1: 000000000095c9c4   116 FUNC    GLOBAL DEFAULT    12 _ZN7CStringC1EPKc"

    def run_symbols(self, mangled):
        from argparse import Namespace
        from contextlib import redirect_stderr, redirect_stdout
        from io import StringIO

        calls = []

        def fake_run_tool(tool, argv, lib):
            calls.append(argv)
            return self.LINE

        args = Namespace(regex="CStringC1", functions=False, mangled=mangled)
        out = StringIO()
        with (
            unittest.mock.patch.object(al, "run_tool", fake_run_tool),
            redirect_stdout(out),
            redirect_stderr(StringIO()),
        ):
            rc = al.cmd_symbols(None, args)
        return rc, calls[0], out.getvalue()

    def test_mangled_flag_drops_demangling(self):
        rc, argv, out = self.run_symbols(True)
        self.assertEqual(rc, 0)
        self.assertNotIn("--demangle", argv)
        self.assertIn("_ZN7CStringC1EPKc", out)

    def test_default_still_demangles(self):
        _, argv, _ = self.run_symbols(False)
        self.assertIn("--demangle", argv)


class DumpTests(unittest.TestCase):
    """`dump` must show exact bytes, also where `strings` cannot (no NUL in front of the text)."""

    # 0x41 0x42 is NOT a NUL, so `strings` would extend the "C string" backwards over binary data and
    # drop it; `dump` has no such rule.  The double is 502.0 = 0x407F600000000000 (little endian below).
    TEXT = b"$Lua 5.2\x00"
    RODATA = b"\xff\xfe" + TEXT + struct.pack("<d", 502.0)
    TEXT_ADDR_ = RODATA_ADDR + 2
    DOUBLE_ADDR = RODATA_ADDR + 2 + len(TEXT)

    def run_dump(self, **kw):
        from argparse import Namespace
        from contextlib import redirect_stdout
        from io import StringIO

        elf = al.parse_elf(build_elf([NOP], self.RODATA))
        args = Namespace(**{"symbol": None, "address": None, "length": None, "double": False, **kw})
        out = StringIO()
        with redirect_stdout(out):
            rc = al.cmd_dump(None, elf, args)
        return rc, out.getvalue()

    def test_format_dump_hex_and_ascii_columns(self):
        (line,) = al.format_dump(b"Lua\x00\x7f", 0x10)
        self.assertEqual(line, "0x00000010  4c 75 61 00 7f" + " " * 33 + "  |Lua..|")

    def test_format_dump_wraps_at_16_bytes_with_advancing_address(self):
        lines = al.format_dump(bytes(range(0x41, 0x41 + 20)), 0x100)
        self.assertEqual(len(lines), 2)
        self.assertTrue(lines[1].startswith("0x00000110  51 52 53 54"))

    def test_dump_address_shows_text_that_strings_misses(self):
        rx = re.compile(rb"Lua 5\.2")
        elf = al.parse_elf(build_elf([NOP], self.RODATA))
        self.assertEqual(list(al.find_strings(elf, rx)), [])  # the premise: strings cannot see it
        rc, out = self.run_dump(address=hex(self.TEXT_ADDR_), length=len(self.TEXT))
        self.assertEqual(rc, 0)
        self.assertIn("|$Lua 5.2.|", out)

    def test_dump_double_decodes_little_endian(self):
        from argparse import Namespace
        from contextlib import redirect_stdout
        from io import StringIO

        elf = al.parse_elf(build_elf([NOP], self.RODATA))
        args = Namespace(symbol=None, address=hex(self.DOUBLE_ADDR), length=8, double=True)
        out = StringIO()
        with redirect_stdout(out):
            al.cmd_dump(None, elf, args)
        self.assertIn("double: 502.0", out.getvalue())

    def test_dump_symbol_uses_dynsym_address_and_size(self):
        line = f"   7: {self.TEXT_ADDR_:016x}   {len(self.TEXT)} OBJECT  GLOBAL DEFAULT    12 lua_ident"
        with unittest.mock.patch.object(al, "run_tool", lambda *_: line):
            self.assertEqual(al.find_dynsym(None, "lua_ident"), (self.TEXT_ADDR_, len(self.TEXT)))
            with self.assertRaises(al.AnalysisError) as ctx:
                al.find_dynsym(None, "lua_iden")  # exact match only, never a prefix
        self.assertIn("lua_iden", str(ctx.exception))

    def test_dump_rejects_unmapped_address_with_a_clear_reason(self):
        with self.assertRaises(al.AnalysisError) as ctx:
            self.run_dump(address="0x9000")
        self.assertIn("not file-backed", str(ctx.exception))

    def test_dump_rejects_range_past_segment_end(self):
        with self.assertRaises(al.AnalysisError) as ctx:
            self.run_dump(address=hex(self.DOUBLE_ADDR), length=64)
        self.assertIn("past the end", str(ctx.exception))

    def test_double_requires_eight_bytes(self):
        from argparse import Namespace

        elf = al.parse_elf(build_elf([NOP], self.RODATA))
        args = Namespace(symbol=None, address=hex(self.DOUBLE_ADDR), length=4, double=True)
        with self.assertRaises(al.AnalysisError) as ctx:
            al.cmd_dump(None, elf, args)
        self.assertIn("exactly 8 bytes", str(ctx.exception))


def ldr_x(rt: int, rn: int, offset: int) -> int:
    """Encode ``LDR Xrt, [Xrn, #offset]`` (unsigned immediate: size 11, opc 01, imm12 = offset / 8)."""
    return 0xF9400000 | (offset // 8) << 10 | rn << 5 | rt


def str_x(rt: int, rn: int, offset: int) -> int:
    """Encode ``STR Xrt, [Xrn, #offset]`` (size 11, opc 00)."""
    return 0xF9000000 | (offset // 8) << 10 | rn << 5 | rt


def ldr_w(rt: int, rn: int, offset: int) -> int:
    return 0xB9400000 | (offset // 4) << 10 | rn << 5 | rt


def str_w(rt: int, rn: int, offset: int) -> int:
    return 0xB9000000 | (offset // 4) << 10 | rn << 5 | rt


def bl(pc: int, target: int) -> int:
    """Encode ``BL target`` at ``pc``: imm26 is the signed word distance."""
    return 0x94000000 | (((target - pc) >> 2) & 0x3FFFFFF)


def b(pc: int, target: int) -> int:
    return 0x14000000 | (((target - pc) >> 2) & 0x3FFFFFF)


def words(*insns: int) -> bytes:
    return struct.pack(f"<{len(insns)}I", *insns)


class LoadStoreDecoderTests(unittest.TestCase):
    def test_decode_ldst_fields(self):
        d = al.decode_ldst_uimm(str_w(9, 8, 0x1080))
        self.assertEqual((d.store, d.size, d.rn, d.rt, d.offset), (True, 4, 8, 9, 0x1080))
        d = al.decode_ldst_uimm(ldr_x(19, 20, 0x10))
        self.assertEqual((d.store, d.size, d.rn, d.rt, d.offset), (False, 8, 20, 19, 0x10))

    def test_byte_access_offset_is_not_scaled(self):
        ldrb = 0x39400000 | 0x123 << 10 | 1 << 5 | 2  # LDRB w2, [x1, #0x123]
        self.assertEqual(al.decode_ldst_uimm(ldrb).offset, 0x123)
        self.assertEqual(al.decode_ldst_uimm(ldrb).size, 1)

    def test_prefetch_is_not_reported_as_a_load(self):
        prfm = 0xF9800000 | (0x1080 // 8) << 10 | 8 << 5  # PRFM PLDL1KEEP, [x8, #0x1080]: size 11, opc 10
        self.assertIsNone(al.decode_ldst_uimm(prfm))
        ldrsw = 0xB9800000 | (0x1080 // 4) << 10 | 8 << 5 | 9  # LDRSW x9, [x8, #0x1080]: size 10, opc 10: a real load
        self.assertEqual((al.decode_ldst_uimm(ldrsw).store, al.decode_ldst_uimm(ldrsw).size), (False, 4))

    def test_simd_and_other_instructions_are_rejected(self):
        self.assertIsNone(al.decode_ldst_uimm(0xFD400000))  # LDR d0, [x0]: V = 1
        self.assertIsNone(al.decode_ldst_uimm(NOP))
        self.assertIsNone(al.decode_ldst_uimm(add_imm(0, 1, 4)))

    def test_decode_branch_forward_backward_and_non_branch(self):
        self.assertEqual(al.decode_branch(bl(0x1000, 0x1010), 0x1000), ("bl", 0x1010))
        self.assertEqual(al.decode_branch(bl(0x1000, 0x0FF0), 0x1000), ("bl", 0x0FF0))
        self.assertEqual(al.decode_branch(b(0x1000, 0x2000), 0x1000), ("b", 0x2000))
        self.assertIsNone(al.decode_branch(NOP, 0x1000))
        self.assertIsNone(al.decode_branch(0x54000000, 0x1000))  # B.cond is not an unconditional branch


class ScanTests(unittest.TestCase):
    def test_find_branches_reports_only_listed_targets(self):
        code = words(NOP, bl(0x1004, 0x3000), b(0x1008, 0x3000), bl(0x100C, 0x4000), NOP)
        hits = list(al.find_branches(code, 0x1000, {0x3000: "direct"}))
        self.assertEqual(hits, [(0x1004, "bl", 0x3000, "direct"), (0x1008, "b", 0x3000, "direct")])

    def test_find_plt_stubs_maps_stub_to_slot(self):
        slot = 0x5018  # page 0x5000, offset 0x18
        plt = words(adrp(16, 0x2000, slot), ldr_x(17, 16, 0x18), add_imm(16, 16, 0x18), 0xD61F0220)  # ... br x17
        other = words(adrp(16, 0x2010, 0x5020), ldr_x(17, 16, 0x20), add_imm(16, 16, 0x20), 0xD61F0220)
        stubs = al.find_plt_stubs(plt + other, 0x2000, {slot})
        self.assertEqual(stubs, {0x2000: slot})  # the second stub loads another slot

    def test_find_got_refs_reports_the_store_through_the_pointer(self):
        slot = 0x5010
        code = words(
            adrp(8, 0x1000, slot),  # 0x1000
            ldr_x(8, 8, 0x10),  # 0x1004  x8 = &variable
            str_x(9, 8, 0),  # 0x1008  *x8 = x9   <- the write
            ldr_x(10, 8, 0),  # 0x100C  a read: not a store
        )
        (ref,) = al.find_got_refs(code, 0x1000, slot)
        self.assertEqual((ref.adrp_pc, ref.ldr_pc, ref.reg, ref.stores), (0x1000, 0x1004, 8, (0x1008,)))

    def test_got_load_without_store_and_other_slot_are_distinguished(self):
        slot = 0x5010
        code = words(
            adrp(8, 0x1000, slot), ldr_x(8, 8, 0x10), ldr_x(0, 8, 0), adrp(9, 0x100C, 0x6000), ldr_x(9, 9, 0x8)
        )
        refs = list(al.find_got_refs(code, 0x1000, slot))
        self.assertEqual(len(refs), 1)
        self.assertEqual(refs[0].stores, ())

    def test_store_after_the_address_register_is_overwritten_is_not_attributed(self):
        slot = 0x5010
        code = words(adrp(8, 0x1000, slot), ldr_x(8, 8, 0x10), ldr_x(8, 1, 0), str_x(9, 8, 0))
        (ref,) = al.find_got_refs(code, 0x1000, slot)
        self.assertEqual(ref.stores, ())  # x8 now holds something else

    def test_find_field_refs_matches_offset_and_size(self):
        code = words(str_w(9, 8, 0x1080), ldr_x(1, 2, 0x1080), ldr_w(3, 4, 0x1084), NOP)
        both = list(al.find_field_refs(code, 0x1000, 0x1080))
        self.assertEqual([(pc, d.store, d.size) for pc, d in both], [(0x1000, True, 4), (0x1004, False, 8)])
        only_w = list(al.find_field_refs(code, 0x1000, 0x1080, size=4))
        self.assertEqual([pc for pc, _ in only_w], [0x1000])


class DynamicSlotsTests(unittest.TestCase):
    RELOCS = "\n".join(
        [
            "Relocation section '.rela.dyn' at offset 0x1 contains 2 entries:",
            "    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend",
            "0000000000c5e7b8  00002b3500000401 R_AARCH64_GLOB_DAT     0000000000c96820 g_lua + 0",
            "0000000000c67260  0000031f00000402 R_AARCH64_JUMP_SLOT    00000000005c1060 bootstrapLua() + 0",
            "0000000000c67268  0000031f00000402 R_AARCH64_JUMP_SLOT    00000000005c1100 bootstrapLuaAgain() + 0",
        ]
    )

    def slots(self, name, kind):
        with unittest.mock.patch.object(al, "run_tool", lambda *_: self.RELOCS):
            return al._dynamic_slots(None, name, kind)

    def test_glob_dat_and_jump_slot_are_separated(self):
        self.assertEqual(self.slots("g_lua", "GLOB_DAT"), {0xC5E7B8})
        self.assertEqual(self.slots("g_lua", "JUMP_SLOT"), set())
        self.assertEqual(self.slots("bootstrapLua()", "JUMP_SLOT"), {0xC67260})

    def test_symbol_match_is_exact_not_a_prefix(self):
        self.assertEqual(self.slots("bootstrapLua", "JUMP_SLOT"), set())


def build_elf32(rodata: bytes, machine: int = 40) -> bytes:
    """A minimal ELF32 little-endian image: one PT_LOAD for .rodata, .rodata and .shstrtab sections."""
    shstr = b"\0.rodata\0.shstrtab\0"
    off_ro = 0x100
    off_str = off_ro + len(rodata)
    off_sh = off_str + len(shstr)
    blob = bytearray(off_sh + 3 * 40)
    blob[0:16] = b"\x7fELF" + bytes([1, 1, 1]) + bytes(9)
    # e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags, e_ehsize, e_phentsize, e_phnum,
    # e_shentsize, e_shnum, e_shstrndx   (ELF32: addresses and offsets are 4 bytes)
    struct.pack_into("<HHIIIIIHHHHHH", blob, 16, 3, machine, 1, 0, 52, off_sh, 0, 52, 32, 1, 40, 3, 2)
    # Elf32_Phdr: p_type p_offset p_vaddr p_paddr p_filesz p_memsz p_flags p_align
    struct.pack_into(
        "<IIIIIIII", blob, 52, al.PT_LOAD, off_ro, RODATA_ADDR, RODATA_ADDR, len(rodata), len(rodata), 4, 0x1000
    )
    blob[off_ro : off_ro + len(rodata)] = rodata
    blob[off_str : off_str + len(shstr)] = shstr
    # Elf32_Shdr: sh_name sh_type sh_flags sh_addr sh_offset sh_size sh_link sh_info sh_addralign sh_entsize
    struct.pack_into("<IIIIIIIIII", blob, off_sh + 40, 1, 1, 2, RODATA_ADDR, off_ro, len(rodata), 0, 0, 1, 0)
    struct.pack_into("<IIIIIIIIII", blob, off_sh + 80, 9, 3, 0, 0, off_str, len(shstr), 0, 0, 1, 0)
    return bytes(blob)


class Elf32Tests(unittest.TestCase):
    TEXT = b"$LuaVersion: Lua 5.2.4\0"

    def test_parse_elf32_sections_segments_and_mapping(self):
        elf = al.parse_elf(build_elf32(b"\xff\xfe" + self.TEXT))
        self.assertEqual(elf.machine, 40)  # EM_ARM
        self.assertEqual(elf.section(".rodata").addr, RODATA_ADDR)
        self.assertEqual(elf.vaddr_to_offset(RODATA_ADDR + 2), 0x102)
        self.assertEqual(elf.offset_to_vaddr(0x102), RODATA_ADDR + 2)

    def test_strings_and_dump_work_on_elf32(self):
        data = build_elf32(b"\0" + self.TEXT)
        elf = al.parse_elf(data)
        found = list(al.find_strings(elf, re.compile(rb"Lua 5\.2")))
        self.assertEqual(found, [(RODATA_ADDR + 1, self.TEXT[:-1].decode())])
        from argparse import Namespace
        from contextlib import redirect_stdout
        from io import StringIO

        out = StringIO()
        with redirect_stdout(out):
            al.cmd_dump(None, elf, Namespace(symbol=None, address=hex(RODATA_ADDR + 1), length=16, double=False))
        self.assertIn("|$LuaVersion: Lua|", out.getvalue())

    def test_instruction_scans_refuse_a_non_aarch64_image(self):
        from argparse import Namespace

        elf = al.parse_elf(build_elf32(b"x"))
        for fn in (al.cmd_callers, al.cmd_gotrefs, al.cmd_fieldrefs):
            with self.assertRaisesRegex(al.AnalysisError, "AArch64 only"):
                fn(None, elf, Namespace(symbol="x", offset="0", size=None, writes_only=False))


if __name__ == "__main__":
    unittest.main()
