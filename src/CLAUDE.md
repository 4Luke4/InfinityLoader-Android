# src/ - implementation

- One concern per file. `entry.cpp` is the only file that runs code on library load and is compiled into
  `libInfinityLoader.so` only (never into tests).
- `hook_backend_<isa>.cpp` are guarded by the compiler's architecture macro; exactly one is active.
  They return `NotImplemented` until written. Implementing one means: instruction relocation tests,
  W^X-safe patching, no allocation in the trampoline, and an update to `ROADMAP.md` + ADR facts.
- Never read memory without bounds checks when parsing ELF data (`elf_symbols.cpp` shows the pattern:
  bounded `memchr` before `strcmp`).
- Format with `clang-format` (`hk fix --all`); builds use `-Werror`.
