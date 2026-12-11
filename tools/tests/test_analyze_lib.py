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
from pathlib import Path
from unittest import mock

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

    def test_32bit_elf_is_rejected_with_hint(self):
        with self.assertRaisesRegex(al.AnalysisError, "64-bit"):
            al.parse_elf(b"\x7fELF" + bytes([1, 1, 1]) + bytes(100))

    def test_find_apk_requires_unique_match(self):
        with tempfile.TemporaryDirectory() as tmp, self.assertRaisesRegex(al.AnalysisError, "exactly one APK"):
            al.find_apk("definitely-not-a-game-name", apk_dir=Path(tmp))

    def test_find_apk_missing_dir_names_every_way_to_fix_it(self):
        with self.assertRaisesRegex(al.AnalysisError, r"--apk-dir.*GAME_APK_DIR"):
            al.find_apk("x", apk_dir=Path("/nonexistent/apk-dir"))

    def test_apk_dir_precedence_flag_then_env_then_default(self):
        with mock.patch.dict(os.environ, {al.APK_DIR_ENV: "/from/env"}):
            self.assertEqual(al.resolve_apk_dir("/from/flag"), Path("/from/flag"))
            self.assertEqual(al.resolve_apk_dir(), Path("/from/env"))
        with mock.patch.dict(os.environ, clear=True):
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
        from unittest import mock

        calls = []

        def fake_run_tool(tool, argv, lib):
            calls.append(argv)
            return self.LINE

        args = Namespace(regex="CStringC1", functions=False, mangled=mangled)
        out = StringIO()
        with (
            mock.patch.object(al, "run_tool", fake_run_tool),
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


if __name__ == "__main__":
    unittest.main()
