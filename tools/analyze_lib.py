#!/usr/bin/env python3
"""Read-only static analysis of a game's ``libBaldursGate.so`` straight from its APK.

Why this tool exists
--------------------
ADR-0001 forbids guessing: every hook target must be backed by evidence that anybody can
reproduce.  This script is that reproducible evidence generator.  It answers these questions
about a native library *without ever writing the library (or any game data) to disk*:

``symbols``  which exported (``.dynsym``) functions match a regular expression?  (tier-1 targets)
``strings``  where are the NUL-terminated strings that match a regular expression?
``xrefs``    which AArch64 instructions *reference* a given address or string?
``relocs``   which dynamic relocations (GOT slots, pointer tables) match a regular expression?
``disasm``   what does a given function / address range look like?  (delegates to ``llvm-objdump``)
``dump``     what are the raw bytes of a data object / address range?  (64-bit ABIs; see below)

Privacy / legal design
----------------------
* The APK is opened with :mod:`zipfile`; the library is decompressed **into memory** and handed to
  the LLVM tools through an anonymous ``memfd`` file descriptor (``/proc/<pid>/fd/<n>``).  Nothing
  is extracted into the working tree, so nothing can be committed by accident (CLAUDE.md rule 3).
* The tool only *reads*.  It never patches an APK or a library.

Background: how AArch64 code references data
--------------------------------------------
AArch64 instructions are fixed 4 bytes wide.  Position-independent code cannot embed a 64-bit
address in one instruction, so a reference to a string literal is normally a **pair**::

    adrp x0, <page>        ; x0 = (pc & ~0xFFF) + (imm21 << 12)   -> the 4 KiB *page* of the target
    add  x0, x0, #<off>    ; x0 = x0 + imm12                       -> page + offset inside the page

``xrefs`` finds those pairs by decoding the 32-bit instruction words itself (see
:func:`find_adrp_xrefs`), so it is fast, has no external dependency and is unit-testable with a
synthetic ELF.  The encodings are from the Arm Architecture Reference Manual (A64 "Data
Processing -- Immediate": *PC-rel. addressing* and *Add/subtract (immediate)*).

Only AArch64 (``arm64-v8a``) is decoded for ``xrefs``; the other ABIs are inspected through
``symbols`` / ``strings`` / ``disasm``, which are architecture independent.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# The game APKs are shared by InfinityLoader-Android and EEex-Android, so they live OUTSIDE both
# repositories, in a folder next to them (``<workspace>/apk``). Where to look is resolved by
# ``resolve_apk_dir`` below: ``--apk-dir`` > ``$GAME_APK_DIR`` > this default.
APK_DIR_ENV = "GAME_APK_DIR"
DEFAULT_APK_DIR = ROOT.parent / "apk"

# Library name inside every Beamdog APK (ADR-0001, "Verified facts").
LIB_NAME = "libBaldursGate.so"
ABIS = ("arm64-v8a", "armeabi-v7a", "x86", "x86_64")

# ELF constants used below (System V ABI / elf.h).
ELF_MAGIC = b"\x7fELF"
ELFCLASS64 = 2
PT_LOAD = 1
SHT_NOBITS = 8
SHF_EXECINSTR = 0x4
EM_AARCH64 = 183

# Mask applied to an address to get its 4 KiB page (what ADRP computes).
PAGE_MASK = ~0xFFF
# After an ADRP, the matching ADD normally follows within a few instructions, but the compiler may
# schedule unrelated instructions in between.  16 instructions is a deliberately generous window;
# the register must not be overwritten by another ADRP in that span (we track it per register).
XREF_WINDOW_INSNS = 16


class AnalysisError(Exception):
    """A user-facing failure with an actionable message (no bare "exit code 1")."""


# --------------------------------------------------------------------------------------------
# Locating the library inside an APK and the LLVM tools
# --------------------------------------------------------------------------------------------


def resolve_apk_dir(explicit: str | None = None) -> Path:
    """Folder searched for game APKs: ``--apk-dir``, else ``$GAME_APK_DIR``, else ``<repo>/../apk``."""
    if explicit:
        return Path(explicit).expanduser()
    from_env = os.environ.get(APK_DIR_ENV)
    return Path(from_env).expanduser() if from_env else DEFAULT_APK_DIR


def find_apk(game: str, version: str | None = None, apk_dir: Path | None = None) -> Path:
    """Resolve ``--game`` to an APK under the APK folder (see ``resolve_apk_dir``).

    ``game`` is matched case-insensitively against the APK file name (e.g. ``"Siege"``), or it may be
    a direct path.  Exactly one APK must match so the evidence is unambiguous.
    """
    direct = Path(game)
    if direct.is_file():
        return direct
    apk_dir = apk_dir if apk_dir is not None else resolve_apk_dir()
    if not apk_dir.is_dir():
        raise AnalysisError(
            f"no APK directory at {apk_dir}. Pass --apk-dir, set ${APK_DIR_ENV}, or put the APKs in "
            f"{DEFAULT_APK_DIR} (outside both git repositories; they must never be committed)"
        )
    needle = game.lower()
    candidates = [
        p for p in sorted(apk_dir.rglob("*.apk")) if needle in p.name.lower() and (version is None or version in str(p))
    ]
    if len(candidates) != 1:
        names = ", ".join(p.name for p in candidates) or "none"
        raise AnalysisError(
            f"--game {game!r} must match exactly one APK under {apk_dir} (matched: {names}). "
            "Use a more specific name or pass the APK path."
        )
    return candidates[0]


def read_library(apk: Path, abi: str) -> bytes:
    """Decompress ``lib/<abi>/libBaldursGate.so`` from the APK into memory."""
    member = f"lib/{abi}/{LIB_NAME}"
    try:
        with zipfile.ZipFile(apk) as zf:
            return zf.read(member)
    except KeyError:
        raise AnalysisError(f"{apk.name} has no member {member}") from None
    except (OSError, zipfile.BadZipFile) as exc:
        raise AnalysisError(f"cannot read {apk}: {exc}") from exc


def find_llvm_tool(name: str) -> str:
    """Find an LLVM binutils tool: ``$LLVM_<NAME>``, the NDK from the nix shell, then ``PATH``."""
    env = os.environ.get("LLVM_" + name.replace("llvm-", "").replace("-", "_").upper())
    if env:
        return env
    ndk = os.environ.get("ANDROID_NDK_ROOT") or os.environ.get("ANDROID_NDK_HOME")
    if ndk:
        hits = sorted(Path(ndk).glob(f"toolchains/llvm/prebuilt/*/bin/{name}"))
        if hits:
            return str(hits[0])
    found = shutil.which(name)
    if found:
        return found
    raise AnalysisError(
        f"{name} not found. Run inside `nix develop` (the NDK provides it) or set LLVM_"
        f"{name.replace('llvm-', '').upper()} to its path."
    )


class MemfdFile:
    """Expose in-memory bytes as a real path (``/proc/self/fd/N``) for external tools."""

    def __init__(self, data: bytes, label: str = "lib"):
        if not hasattr(os, "memfd_create"):
            raise AnalysisError("os.memfd_create is unavailable (Linux only); cannot avoid writing to disk")
        self.fd = os.memfd_create(label)
        view = memoryview(data)
        while view:  # os.write may be partial for large buffers
            view = view[os.write(self.fd, view) :]
        # The path must be resolved in the *child's* view, so reference our own pid explicitly.
        self.path = f"/proc/{os.getpid()}/fd/{self.fd}"

    def close(self) -> None:
        os.close(self.fd)

    def __enter__(self) -> MemfdFile:
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()


def run_tool(tool: str, args: list[str], lib: MemfdFile) -> str:
    """Run an LLVM tool on the in-memory library and return stdout, or raise with stderr."""
    cmd = [find_llvm_tool(tool), *args, lib.path]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise AnalysisError(f"{' '.join(cmd[:1] + args)} failed (exit {proc.returncode}): {proc.stderr.strip()}")
    return proc.stdout


# --------------------------------------------------------------------------------------------
# Minimal ELF64 reader (just enough to map file offsets <-> virtual addresses)
# --------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Segment:
    """A ``PT_LOAD`` program header: ``filesz`` bytes at ``offset`` are mapped at ``vaddr``."""

    offset: int
    vaddr: int
    filesz: int
    memsz: int


@dataclass(frozen=True)
class Section:
    name: str
    flags: int
    addr: int
    offset: int
    size: int
    type: int


@dataclass(frozen=True)
class Elf:
    data: bytes
    machine: int
    segments: tuple[Segment, ...]
    sections: tuple[Section, ...]

    def section(self, name: str) -> Section:
        for sec in self.sections:
            if sec.name == name:
                return sec
        raise AnalysisError(f"ELF has no section {name}")

    def vaddr_to_offset(self, vaddr: int) -> int | None:
        """Translate a virtual address to a file offset (None if not file-backed)."""
        for seg in self.segments:
            if seg.vaddr <= vaddr < seg.vaddr + seg.filesz:
                return seg.offset + (vaddr - seg.vaddr)
        return None

    def offset_to_vaddr(self, offset: int) -> int | None:
        for seg in self.segments:
            if seg.offset <= offset < seg.offset + seg.filesz:
                return seg.vaddr + (offset - seg.offset)
        return None


def parse_elf(data: bytes) -> Elf:
    """Parse the ELF64 little-endian header, program headers and section headers."""
    if data[:4] != ELF_MAGIC:
        raise AnalysisError("not an ELF file (bad magic)")
    if data[4] != ELFCLASS64 or data[5] != 1:
        raise AnalysisError("only 64-bit little-endian ELF is parsed here (the 32-bit ABIs use llvm-readelf)")
    # e_machine @0x12, e_phoff @0x20, e_shoff @0x28, e_phentsize/num @0x36/0x38, e_shentsize/num/shstrndx @0x3A..
    (machine,) = struct.unpack_from("<H", data, 0x12)
    (phoff,) = struct.unpack_from("<Q", data, 0x20)
    (shoff,) = struct.unpack_from("<Q", data, 0x28)
    phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from("<HHHHH", data, 0x36)

    segments = []
    for i in range(phnum):
        # Elf64_Phdr: p_type(4) p_flags(4) p_offset(8) p_vaddr(8) p_paddr(8) p_filesz(8) p_memsz(8) p_align(8)
        p_type, _flags, offset, vaddr, _paddr, filesz, memsz, _align = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + i * phentsize
        )
        if p_type == PT_LOAD:
            segments.append(Segment(offset, vaddr, filesz, memsz))

    raw = []
    for i in range(shnum):
        # Elf64_Shdr: sh_name(4) sh_type(4) sh_flags(8) sh_addr(8) sh_offset(8) sh_size(8) ...
        name, typ, flags, addr, offset, size = struct.unpack_from("<IIQQQQ", data, shoff + i * shentsize)
        raw.append((name, typ, flags, addr, offset, size))
    sections = []
    if shnum and shstrndx < shnum:
        stroff = raw[shstrndx][4]
        for name, typ, flags, addr, offset, size in raw:
            end = data.index(b"\0", stroff + name)
            sections.append(
                Section(data[stroff + name : end].decode("ascii", "replace"), flags, addr, offset, size, typ)
            )
    return Elf(data, machine, tuple(segments), tuple(sections))


# --------------------------------------------------------------------------------------------
# strings
# --------------------------------------------------------------------------------------------


def find_strings(elf: Elf, pattern: re.Pattern[bytes], context: int = 0) -> Iterator[tuple[int, str]]:
    """Yield ``(vaddr, text)`` for every NUL-terminated printable string matching ``pattern``.

    The match is extended to the whole surrounding C string (back to the previous NUL / forward to the
    next one) so that the printed address is the address code would actually load.
    """
    data = elf.data
    last_end = -1  # a C string with several matches must be reported once, not once per match
    for m in pattern.finditer(data):
        if m.start() < last_end:
            continue
        start = data.rfind(b"\0", 0, m.start()) + 1
        end = data.find(b"\0", m.end())
        end = len(data) if end < 0 else end
        last_end = end
        text = data[start:end]
        if not all(0x20 <= b < 0x7F for b in text):
            continue  # not a plain-ASCII C string; likely binary data that happens to contain the bytes
        vaddr = elf.offset_to_vaddr(start)
        if vaddr is None:
            continue  # not part of a loaded segment (e.g. section names)
        yield vaddr, text.decode("ascii")


# --------------------------------------------------------------------------------------------
# xrefs (AArch64 ADRP+ADD / ADR decoding)
# --------------------------------------------------------------------------------------------


def _sign_extend(value: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    return (value ^ sign) - sign


def decode_adrp(insn: int, pc: int) -> tuple[int, int] | None:
    """If ``insn`` is ``ADRP Xd, label`` return ``(rd, page_address)``.

    Encoding: ``1 immlo[2] 10000 immhi[19] Rd[5]``.  The 21-bit signed immediate is
    ``immhi:immlo`` and counts *pages* (4 KiB), relative to the page of the instruction itself.
    """
    if insn & 0x9F000000 != 0x90000000:
        return None
    imm = _sign_extend(((insn >> 5) & 0x7FFFF) << 2 | ((insn >> 29) & 0x3), 21)
    return insn & 0x1F, (pc & PAGE_MASK) + (imm << 12)


def decode_adr(insn: int, pc: int) -> tuple[int, int] | None:
    """If ``insn`` is ``ADR Xd, label`` return ``(rd, address)``: ``pc + signed 21-bit byte offset``."""
    if insn & 0x9F000000 != 0x10000000:
        return None
    imm = _sign_extend(((insn >> 5) & 0x7FFFF) << 2 | ((insn >> 29) & 0x3), 21)
    return insn & 0x1F, pc + imm


def decode_add_imm64(insn: int) -> tuple[int, int, int] | None:
    """If ``insn`` is the 64-bit ``ADD Xd, Xn, #imm{, LSL #12}`` return ``(rd, rn, imm)``.

    Encoding: ``sf=1 op=0 S=0 100010 sh imm12 Rn Rd``; ``sh`` set means ``imm12 << 12``.
    """
    top = insn >> 23
    if top != 0b100100010:  # sf=1, op=0 (add), S=0, 100010
        return None
    imm = (insn >> 10) & 0xFFF
    if (insn >> 22) & 1:
        imm <<= 12
    return insn & 0x1F, (insn >> 5) & 0x1F, imm


@dataclass(frozen=True)
class XRef:
    pc: int  # address of the instruction that completes the reference (ADD, or ADR)
    target: int


def find_adrp_xrefs(code: bytes, base: int, lo: int, hi: int) -> Iterator[XRef]:
    """Find instructions in ``code`` (loaded at ``base``) that materialise an address in ``[lo, hi)``.

    Two patterns are recognised: ``ADRP+ADD`` (the common one, tracked per destination register inside
    a window of :data:`XREF_WINDOW_INSNS` instructions) and a lone ``ADR`` (used for nearby data).
    Anything else (ADRP followed by LDR from the GOT, literal pools, pointer tables, ...) is *not*
    reported, so a missing hit only means "not referenced through these idioms".  Hits are register
    tracked, but only ADDs invalidate a pending ADRP: an unrelated ``mov``/``ldr`` that overwrites the
    register inside the window could in theory yield a false positive, so confirm each hit with ``disasm``.
    """
    pending: dict[int, tuple[int, int]] = {}  # rd -> (page, index of the ADRP)
    count = len(code) // 4
    words = struct.unpack_from(f"<{count}I", code)
    for idx, insn in enumerate(words):
        pc = base + idx * 4
        adrp = decode_adrp(insn, pc)
        if adrp:
            pending[adrp[0]] = (adrp[1], idx)
            continue
        adr = decode_adr(insn, pc)
        if adr and lo <= adr[1] < hi:
            yield XRef(pc, adr[1])
            continue
        add = decode_add_imm64(insn)
        if add:
            rd, rn, imm = add
            hit = pending.get(rn)
            if hit and idx - hit[1] <= XREF_WINDOW_INSNS:
                target = hit[0] + imm
                if lo <= target < hi:
                    yield XRef(pc, target)
            # The ADD overwrote its destination, so the page held for that register is stale (this also
            # stops a second `add xN, xN, #imm` from being reported as page+imm).
            pending.pop(rd, None)


# --------------------------------------------------------------------------------------------
# Sub-commands
# --------------------------------------------------------------------------------------------


def cmd_symbols(lib: MemfdFile, args: argparse.Namespace) -> int:
    # `--mangled` prints the raw Itanium-ABI names: the exact strings that the resolver's
    # resolve_symbol() must be given (a demangler merges constructor variants such as C1/C2).
    demangle = [] if args.mangled else ["--demangle"]
    out = run_tool("llvm-readelf", ["--dyn-syms", "-W", *demangle], lib)
    rx = re.compile(args.regex)
    shown = 0
    for line in out.splitlines():
        # `Num: Value Size Type Bind Vis Ndx Name` - the name may contain spaces, so split 7 times.
        parts = line.split(None, 7)
        if len(parts) == 8 and rx.search(parts[7]) and (not args.functions or parts[3] == "FUNC"):
            print(f"{parts[1]} {parts[2]:>6} {parts[3]:<6} {parts[7]}")
            shown += 1
    print(f"-- {shown} symbol(s) match {args.regex!r}", file=sys.stderr)
    return 0 if shown else 1


def cmd_relocs(lib: MemfdFile, args: argparse.Namespace) -> int:
    """Print dynamic relocations whose text matches REGEX.

    A ``R_AARCH64_GLOB_DAT`` entry tells which symbol a GOT slot is bound to (used to name the
    variable behind ``adrp+ldr`` accesses); a ``RELATIVE`` entry's addend is the address a pointer
    table entry points to, so grepping an address finds data references that ADRP scanning cannot.
    """
    rx = re.compile(args.regex, re.IGNORECASE)
    shown = 0
    for line in run_tool("llvm-readelf", ["-r", "-W", "--demangle"], lib).splitlines():
        if rx.search(line):
            print(line)
            shown += 1
    print(f"-- {shown} relocation(s) match {args.regex!r}", file=sys.stderr)
    return 0 if shown else 1


def cmd_strings(elf: Elf, args: argparse.Namespace) -> int:
    shown = 0
    # ``^``/``$`` would anchor to the whole file, not to one C string, so --exact is provided instead:
    # it matches the literal text only when it is a complete NUL-delimited string.
    regex = (rb"(?<![^\x00])" + re.escape(args.regex.encode()) + rb"(?![^\x00])") if args.exact else args.regex.encode()
    for vaddr, text in find_strings(elf, re.compile(regex)):
        print(f"{vaddr:#x} {text}")
        shown += 1
    print(f"-- {shown} string(s) match {args.regex!r}", file=sys.stderr)
    return 0 if shown else 1


# Bytes shown per output line of ``dump`` (the classic ``hexdump -C`` width).
DUMP_WIDTH = 16
# Default number of bytes printed for ``dump --address`` when ``--length`` is omitted.
DUMP_DEFAULT_LENGTH = 64


def format_dump(data: bytes, vaddr: int) -> list[str]:
    """Format ``data`` (which starts at virtual address ``vaddr``) like ``hexdump -C``.

    Each line is ``<address>  <hex bytes>  |<ASCII>|``; non-printable bytes are shown as ``.`` in
    the ASCII column.  Showing both views is what lets a reader verify, byte for byte, a claim such as
    "this object holds the text ``$LuaVersion: Lua 5.2.4 ...``" without trusting the tool's reading.
    """
    lines = []
    for i in range(0, len(data), DUMP_WIDTH):
        chunk = data[i : i + DUMP_WIDTH]
        hexes = " ".join(f"{b:02x}" for b in chunk)
        text = "".join(chr(b) if 0x20 <= b < 0x7F else "." for b in chunk)
        lines.append(f"{vaddr + i:#010x}  {hexes:<{DUMP_WIDTH * 3 - 1}}  |{text}|")
    return lines


def find_dynsym(lib: MemfdFile, name: str) -> tuple[int, int]:
    """Return ``(value, size)`` of the exported symbol called exactly ``name`` (mangled spelling).

    ``value`` is a virtual address, ``size`` the symbol's ``st_size`` in bytes.  This is how ``dump``
    turns ``--symbol lua_ident`` into an address range: the dynamic symbol table says where the object
    starts and how long it is, so no address has to be typed (or guessed) by hand.
    """
    out = run_tool("llvm-readelf", ["--dyn-syms", "-W"], lib)
    for line in out.splitlines():
        # `Num: Value Size Type Bind Vis Ndx Name` - same layout that cmd_symbols parses.
        parts = line.split(None, 7)
        if len(parts) == 8 and parts[7] == name:
            return int(parts[1], 16), int(parts[2])
    raise AnalysisError(f"no exported symbol named exactly {name!r} (try `symbols` to list candidates)")


def cmd_dump(lib: MemfdFile, elf: Elf, args: argparse.Namespace) -> int:
    """Print the file-backed bytes at an exported symbol or at an address.

    Why this exists: ``strings`` only reports a run of bytes that is delimited by NULs on *both*
    sides, so a constant that directly follows other data (such as the ``lua_ident`` text, ADR-0008)
    is invisible to it, and a numeric constant (such as the value ``lua_version`` returns) is not text
    at all.  ``--double`` additionally decodes 8 bytes as a little-endian IEEE-754 double.
    """
    if args.symbol:
        vaddr, size = find_dynsym(lib, args.symbol)
        length = args.length if args.length is not None else size
    else:
        vaddr = int(args.address, 0)
        length = args.length if args.length is not None else DUMP_DEFAULT_LENGTH
    if length <= 0:
        raise AnalysisError(f"nothing to dump: length is {length} (the symbol has no size; pass --length)")
    offset = elf.vaddr_to_offset(vaddr)
    if offset is None:
        raise AnalysisError(
            f"{vaddr:#x} is not file-backed (outside every PT_LOAD file range, e.g. .bss): there are no bytes to show"
        )
    if elf.vaddr_to_offset(vaddr + length - 1) != offset + length - 1:
        raise AnalysisError(f"{length} bytes at {vaddr:#x} run past the end of the file-backed segment")
    if args.double and length != 8:
        # Checked before printing anything so a bad invocation produces an error and no partial output.
        raise AnalysisError("--double needs exactly 8 bytes (pass --length 8 or a symbol of size 8)")
    raw = elf.data[offset : offset + length]
    print("\n".join(format_dump(raw, vaddr)))
    if args.double:
        print(f"as little-endian IEEE-754 double: {struct.unpack('<d', raw)[0]!r}")
    return 0


def cmd_xrefs(elf: Elf, args: argparse.Namespace) -> int:
    if elf.machine != EM_AARCH64:
        raise AnalysisError("xrefs decodes AArch64 only; pass --abi arm64-v8a")
    targets: list[tuple[int, str]] = []
    if args.string is not None:
        targets = [
            (v, t) for v, t in find_strings(elf, re.compile(re.escape(args.string.encode()))) if t == args.string
        ]
        if not targets:
            raise AnalysisError(f"no exact string {args.string!r} found")
    else:
        targets = [(int(args.address, 0), "")]
    text = elf.section(".text")
    code = elf.data[text.offset : text.offset + text.size]
    symbols = _symbol_index(args)
    total = 0
    for target, label in targets:
        for ref in find_adrp_xrefs(code, text.addr, target, target + 1):
            print(f"{ref.pc:#x} -> {target:#x} {label!r}  in {symbols(ref.pc)}")
            total += 1
    print(f"-- {total} reference(s)", file=sys.stderr)
    return 0 if total else 1


def _symbol_index(args: argparse.Namespace):
    """Return a function ``pc -> "Class::method+0xNN"`` built from ``.dynsym`` (best effort)."""
    table: list[tuple[int, int, str]] = []
    lib = args._lib  # noqa: SLF001 - attached by main()
    for line in run_tool("llvm-readelf", ["--dyn-syms", "-W", "--demangle"], lib).splitlines():
        parts = line.split(None, 7)
        if len(parts) == 8 and parts[3] == "FUNC" and parts[1] != "0000000000000000":
            table.append((int(parts[1], 16), int(parts[2]), parts[7]))
    table.sort()

    def lookup(pc: int) -> str:
        lo, hi = 0, len(table)
        while lo < hi:
            mid = (lo + hi) // 2
            if table[mid][0] <= pc:
                lo = mid + 1
            else:
                hi = mid
        if lo:
            start, size, name = table[lo - 1]
            if pc < start + max(size, 1):
                return f"{name}+{pc - start:#x}"
        return "<no exported symbol covers this address>"

    return lookup


def cmd_disasm(lib: MemfdFile, args: argparse.Namespace) -> int:
    if args.symbol:
        # Resolve the exact (demangled) name to its address and size from .dynsym.
        match = None
        for line in run_tool("llvm-readelf", ["--dyn-syms", "-W", "--demangle"], lib).splitlines():
            parts = line.split(None, 7)
            if len(parts) == 8 and parts[3] == "FUNC" and parts[7] == args.symbol and parts[1] != "0" * 16:
                match = (int(parts[1], 16), int(parts[2]))
                break
        if match is None:
            raise AnalysisError(f"no exported function named exactly {args.symbol!r} (try `symbols` first)")
        start, size = match
        stop = start + size
    else:
        start = int(args.start, 0)
        stop = int(args.stop, 0)
    flags = ["-d", "--demangle", f"--start-address={start:#x}", f"--stop-address={stop:#x}"]
    if not args.raw:
        flags.append("--no-show-raw-insn")
    sys.stdout.write(run_tool("llvm-objdump", flags, lib))
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--game", required=True, help="substring of the APK name under the APK folder (or an APK path)")
    ap.add_argument("--apk-dir", help=f"folder with the game APKs (default: ${APK_DIR_ENV}, else {DEFAULT_APK_DIR})")
    ap.add_argument("--apk-version", help="restrict to <apk-dir>/<version>/ (e.g. 2.7.3.2)")
    ap.add_argument("--abi", default="arm64-v8a", choices=ABIS)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("symbols", help="list exported symbols matching REGEX (demangled)")
    p.add_argument("regex")
    p.add_argument("--functions", action="store_true", help="only FUNC symbols")
    p.add_argument("--mangled", action="store_true", help="print and match raw (mangled) names")

    p = sub.add_parser("relocs", help="list dynamic relocations matching REGEX (e.g. a hex address or symbol)")
    p.add_argument("regex")

    p = sub.add_parser("strings", help="list C strings matching REGEX with their virtual addresses")
    p.add_argument("regex")
    p.add_argument("--exact", action="store_true", help="treat REGEX as a literal and require a whole C string")

    p = sub.add_parser("dump", help="hex+ASCII dump of an exported object or address range (64-bit ABIs only)")
    grp = p.add_mutually_exclusive_group(required=True)
    grp.add_argument("--symbol", help="exact (mangled) exported symbol name; defaults to its whole st_size")
    grp.add_argument("--address", help="virtual address (e.g. 0x3c7652)")
    p.add_argument("--length", type=int, help=f"bytes to show (default: symbol size, else {DUMP_DEFAULT_LENGTH})")
    p.add_argument("--double", action="store_true", help="also decode the 8 bytes as a little-endian double")

    p = sub.add_parser("xrefs", help="find AArch64 ADRP+ADD/ADR references to a string or address")
    grp = p.add_mutually_exclusive_group(required=True)
    grp.add_argument("--string", help="exact C string whose address to look for")
    grp.add_argument("--address", help="virtual address (e.g. 0x3a7020)")

    p = sub.add_parser("disasm", help="disassemble a function or range with llvm-objdump")
    grp = p.add_mutually_exclusive_group(required=True)
    grp.add_argument("--symbol", help="exact demangled exported function name")
    grp.add_argument("--start", help="start address")
    p.add_argument("--stop", help="stop address (with --start)")
    p.add_argument("--raw", action="store_true", help="also show instruction bytes")
    return ap


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.cmd == "disasm" and args.start and not args.stop:
            raise AnalysisError("--start requires --stop")
        apk = find_apk(args.game, args.apk_version, resolve_apk_dir(args.apk_dir))
        data = read_library(apk, args.abi)
        digest = hashlib.sha256(data).hexdigest()
        print(
            f"# {apk.name} lib/{args.abi}/{LIB_NAME} ({len(data)} bytes, sha256 {digest}, read in memory)",
            file=sys.stderr,
        )
        with MemfdFile(data) as lib:
            args._lib = lib  # noqa: SLF001
            if args.cmd == "symbols":
                return cmd_symbols(lib, args)
            if args.cmd == "disasm":
                return cmd_disasm(lib, args)
            if args.cmd == "relocs":
                return cmd_relocs(lib, args)
            elf = parse_elf(data)
            if args.cmd == "dump":
                return cmd_dump(lib, elf, args)
            return cmd_strings(elf, args) if args.cmd == "strings" else cmd_xrefs(elf, args)
    except AnalysisError as exc:
        print(
            f"::error title=analyze_lib::{exc}" if os.environ.get("GITHUB_ACTIONS") else f"error: {exc}",
            file=sys.stderr,
        )
        return 2


if __name__ == "__main__":
    sys.exit(main())
