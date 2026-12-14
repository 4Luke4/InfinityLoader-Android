# src/ - implementation

- One concern per file. `entry.cpp` is the only file that runs code on library load and is compiled into
  `libInfinityLoader.so` only (never into tests).
- `arm64_insn.cpp` is the pure (arch-independent) AArch64 relocator; `hook_backend_aarch64.cpp` is the
  only implemented backend (ADR-0003). Change them together with `tests/test_arm64_insn.cpp` /
  `tests/test_hook_aarch64.cpp`.
- `hook_backend_<isa>.cpp` are guarded by the compiler's architecture macro; exactly one is active.
  The unimplemented ones return `NotImplemented` until written. Implementing one means: instruction relocation tests,
  W^X-safe patching, no allocation in the trampoline, and an update to `ROADMAP.md` + ADR facts.
- `veneer_placement.cpp` (pure placement arithmetic, streaming) and `proc_maps.cpp` (allocation-free `/proc/self/maps` reader) and `veneer_page.cpp` (maps the page; the page mapper is injectable for tests) serve the veneer step of `hook_backend_aarch64.cpp` (ADR-0007). The reader is deliberately **not** shared with the device-verified `query_protection`; do not merge them without a device run.
- `loader_api.cpp` adapts the C ABI service table (`il_api`, ADR-0004) to the C++ core; keep it thin (validation +
  status mapping only) and append-only like the table.
- Never read memory without bounds checks when parsing ELF data (`elf_symbols.cpp` shows the pattern:
  bounded `memchr` before `strcmp`).
- Format with `clang-format` (`hk fix --all`); builds use `-Werror`.
