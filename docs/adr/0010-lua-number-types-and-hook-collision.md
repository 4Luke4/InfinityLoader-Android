# ADR-0010: The engine's Lua number types (arm64) and what happens when two modules hook one function

- **Status:** Accepted. Facts 1-5 are **static analysis** of the five local APKs on arm64-v8a only (`tools/analyze_lib.py`, 2026-12-15); facts 6-7 are **run under qemu-user** (`tools/run_qemu_tests.sh`) with a test added together with this ADR. Nothing here was run on a device. Anything not covered is under *Pending*.
- **Date:** 2026-12-15
- **Deciders:** project maintainer
- **Relates to:** [ADR-0008](0008-engine-embedded-lua.md) (the engine's Lua 5.2.4 and its exported C API); [ADR-0003](0003-aarch64-hook-backend.md); EEex-Android ADR-0005 (the Lua state probe) and ADR-0007 (the Lua bridge).

## Context

EEex-Android is about to call the engine's exported Lua C API through plain function pointers. For the
functions that pass or return a `lua_Number` or `lua_Integer` the C declaration decides the register in
which the value travels (a `double` goes in `d0`, an integer in `x1`) and the width of the integer.
ADR-0008 proved the Lua *version* (5.2.4, `lua_version` = 502.0) but not the numeric types, which are
build-time choices in `luaconf.h`. A wrong declaration would not crash: it would pass garbage silently.
Separately, EEex-Android has two consumers that want to observe `bootstrapLua()` (the probe and the
bridge); the question is what the loader does with a second hook on the same function.

## Method (reproducible)

From the repository root inside `nix develop`, once per game (`Gate_2.7` = the four 2.7.3.2 games, which
share one byte-identical library per ABI; `Planescape` = 3.2.2.0):

```sh
nix develop -c python3 tools/analyze_lib.py --game Gate_2.7  disasm --symbol lua_pushnumber
nix develop -c python3 tools/analyze_lib.py --game Gate_2.7  disasm --symbol lua_pushinteger
nix develop -c python3 tools/analyze_lib.py --game Gate_2.7  disasm --symbol lua_pushunsigned
nix develop -c python3 tools/analyze_lib.py --game Planescape disasm --symbol lua_pushnumber   # and the other two
```

Library hashes (arm64): BG `02214cb66196...`, PST `60fc835de553...` (printed in each command's header).

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | **`lua_Number` is a 64-bit `double`.** `lua_pushnumber(L, n)` stores the argument **from `d0`** (`str d0, [x8]`) into the stack slot, i.e. the number arrives in a floating-point register, as for a C `double`. | BG `0x960868`: `ldr x8,[x0,#0x10]; mov w9,#3; str d0,[x8]; str w9,[x8,#8]`; PST `0xa8619c`: identical |
| 2 | **`lua_Integer` is a 64-bit integer passed in `x1`, and Lua stores it as a double.** `lua_pushinteger(L, n)` executes `scvtf d0, x1` (signed 64-bit integer to double) and stores the result with the number tag. There is no separate integer representation (consistent with Lua 5.2). Integers above 2^53 therefore lose precision when pushed. | BG `0x960888`; PST `0xa861bc` |
| 3 | **`lua_Unsigned` is a 32-bit integer.** `lua_pushunsigned(L, n)` converts from `w1` (`scvtf d0, w1` / `ucvtf d1, w1`, selected with `fcsel`), so its argument is 32 bits wide. | BG `0x9608ac`; PST `0xa861e0` |
| 4 | **Stack slot (`TValue`) layout:** 16 bytes, value at offset 0, type tag (a 32-bit value) at offset 8; `L->top` is at offset `0x10` of `lua_State` and each push advances it by `0x10`. The number tag is `3`. | the three push functions above; `lua_tonumberx` reads the tag with `ldr w8,[x0,#8]` and indexes with `w1, sxtw #4` |
| 5 | The same code shape appears in both builds; no 2.7.3.2-versus-3.2.2.0 difference was found for these functions. | facts 1-3 |
| 6 | **A second hook on an already-hooked function is always refused, nothing is patched, and the first hook keeps working.** The status and the check that refuses depend on the patch form the first hook left behind: **near `b` (4 bytes)** -> `InvalidArgument`, log `hook '<name>': overlaps the existing hook at <address>` (this check runs under the hook lock after the trampoline page was built; the page is unmapped again); **absolute jump (16 bytes)** -> `Unsupported`, refused earlier by the scratch-register scan (the first instruction is now `ldr x16, ...`, 0x58000050: `stolen instruction 0 (0x58000050) uses x16/x17`) or, when the new patch would be 16 bytes too, by the body check (`the instruction at <target> reads the bytes to be overwritten`). In all four combinations (near/far first x near/far second): no trampoline is handed out (`*original` untouched), the number of mapped bytes is unchanged, the first patch bytes are unchanged, the first hook still redirects calls, and removing it restores the original bytes exactly. | `tests/test_hook_aarch64.cpp::test_second_hook_on_a_hooked_function_is_refused` under qemu-user; logs `second hook on near-then-near: status 2`, `near-then-far: 2`, `far-then-near: 5`, `far-then-far: 5` (5 = `Unsupported`); code `src/hook_backend_aarch64.cpp` (scratch scan, `check_function_body`, overlap check) |
| 7 | Which form a hook gets depends on the distance between the target and the replacement, i.e. on where the two libraries happen to be loaded, so **both outcomes are possible for the same engine function on a device**. A client must therefore treat any non-zero status from `install_hook` on a function another module may hook as "refused", not as a specific code. | fact 6 and ADR-0003 (patch forms) |

## Decision

1. A client that needs `lua_pushnumber`-style functions may declare `lua_Number` as `double` and
   `lua_Integer` as a 64-bit signed integer **on arm64** (facts 1-2). Other ABIs stay unproven (below), so
   clients must not use numeric C-API functions there until a fact is added.
2. **Two modules cannot both hook one engine function through the loader.** The refusal is clean (fact 6; the status differs by patch form, fact 7),
   so nothing corrupts, but the loser simply has no hook. Consumers inside one library (EEex-Android's
   probe and bridge) must therefore share a single hook and fan out themselves; the loader gets no new API
   for this. If two *separate* libraries ever need the same function, a loader-side event (appended to
   `il_api`, ADR-0004) is the answer; there is no such client today.

## Pending

- armeabi-v7a, x86 and x86_64: `lua_Integer` is `ptrdiff_t` in the default `luaconf.h`, which is 32 bits on the two 32-bit ABIs; not read from these libraries.
- Return types of `lua_tonumberx` / `lua_tointegerx` (only their prologue and tag read were inspected, not the conversion tail); a client must not rely on them until read.
- Device behaviour of a refused hook was not observed (qemu-user only).
