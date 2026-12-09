# tests/ - host-side unit tests

- Tiny dependency-free harness in `check.h` (`CHECK`, `TEST_MAIN_RETURN`). One executable per file,
  registered in `tests/CMakeLists.txt`.
- Tests must run on a plain Linux host with no device and no game files. `test_elf_symbols.cpp` parses
  the test executable itself (linked with `-rdynamic`) and libc.
- `test_arm64_insn.cpp` runs everywhere; `test_hook_aarch64.cpp` only on arm64 (natively, or static
  under qemu-user via `tools/run_qemu_tests.sh`). Its assembly targets sit alone in 64 KiB-aligned
  sections so patching their page never removes execute permission from running test code.
  Golden instruction words must come from the NDK assembler (see the header of the test), never by hand.
- Never add game binaries as fixtures; build synthetic ELF/byte inputs in code.
