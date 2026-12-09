# ADR-0004: Client services are delivered as a function table (C ABI v2)

- **Status:** Accepted (design); host- and qemu-tested. Not run on a device.
- **Date:** 2026-12-09
- **Deciders:** project maintainer
- **Relates to:** ADR-0001 (mechanism), ADR-0002 (first hook target), ADR-0003 (AArch64 backend),
  EEex-Android ROADMAP Milestone 0 item 3.

## Context

EEex-Android is a separate library that must resolve engine symbols and install hooks. The v1 C ABI
(`loader.h`) only offered `il_register_module` and `il_loader_start`, so the AArch64 backend of ADR-0003
could not be reached by any client.

## Decision

1. Services are exposed as an `il_api` struct of function pointers, reachable as `il_host_info::api` in the
   argument of every module's init function. Members: `resolve_symbol`, `install_hook`. They return `il::Status`
   values as `int32_t`.
2. **Why not new exported functions?** Bionic binds all imported symbols while loading a library. A
   `libEEex.so` importing `il_install_hook` would fail `dlopen` against a loader that lacks it; because
   `libBaldursGate.so` depends on `libEEex.so`, the *game* would fail to start before any version check could
   run. With a table the only import remains `il_register_module`, and the client degrades gracefully after
   inspecting `abi_version` and `api->size`.
3. **Evolution:** members are only appended; `il_api::size` tells a client which members exist. `IL_ABI_VERSION`
   is bumped to **2** now because `il_host_info` gained a member; clients refuse a version they do not know
   (EEex-Android does).
4. **Threading:** the functions are for the loader's init phase only (same rule as `install_hook`, hook.h).
5. The adapters (`src/loader_api.cpp`) add argument validation and the status mapping only; no behaviour
   lives in them.

## Verified here

- Host: argument validation, status mapping and the table's presence (`tests/test_loader.cpp`).
- AArch64 execution under qemu-user: a hook installed through `il_api::install_hook` redirects, the trampoline
  runs the relocated prologue and `remove_hook` restores the function (`tests/test_hook_aarch64.cpp`).

## Pending (needs a device)

- ~~That `find_module` (`dl_iterate_phdr`) finds `libBaldursGate.so` while that library is still being
  loaded.~~ Observed on a device (BG:EE 2.7.3.2, arm64-v8a): the hook on `CTlkTable::AddTlkFile` was
  resolved and installed from the dependency's constructor ([ADR-0005](0005-keep-exec-while-patching.md)
  fact 2). Other games and ABIs remain pending.
- ~~That the game library's pages can be made writable under Android's SELinux policy.~~ See
  [ADR-0005](0005-keep-exec-while-patching.md): yes, provided execute is never removed.
