# tests/ - host-side unit tests

- Tiny dependency-free harness in `check.h` (`CHECK`, `TEST_MAIN_RETURN`). One executable per file,
  registered in `tests/CMakeLists.txt`.
- Tests must run on a plain Linux host with no device and no game files. `test_elf_symbols.cpp` parses
  the test executable itself (linked with `-rdynamic`) and libc.
- Never add game binaries as fixtures; build synthetic ELF/byte inputs in code.
