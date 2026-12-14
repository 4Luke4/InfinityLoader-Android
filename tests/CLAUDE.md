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
- `test_veneer_placement.cpp` and `test_proc_maps.cpp` are portable (host + qemu). The maps reader is tested over a pipe with reads of 1..4096 bytes, because chunk boundaries are where it can break. `test_hook_aarch64.cpp` also covers the veneer path (8/12-byte targets, no page leak on refusal).
- `test_veneer_page.cpp` injects a page mapper that refuses attempts, so the retry loop is covered without a misbehaving kernel (host + qemu).
