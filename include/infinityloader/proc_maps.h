// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// proc_maps.h - stream the process's memory map (/proc/self/maps) without allocating.
//
// WHAT THE FILE IS
//   One line per mapping, sorted by address:
//       7549e00000-754a000000 r-xp 00000000 fd:00 1234  /system/lib64/libfoo.so
//       ^start     ^end(excl) ^perms ... (offset, device, inode, optional path)
//   The loader needs it to find free address space near a hooked function (veneer_placement.h).
//
// WHY STREAMING
//   A game process has thousands of mappings and the file can be hundreds of KiB. Reading it
//   whole needs either a heap allocation (not allowed in the loader's init phase, status.h) or a
//   large static buffer that silently truncates. Instead the reader keeps a 4 KiB chunk and a
//   short line buffer: only the line *prefix* "start-end perms" is ever needed, so an over-long
//   line (a long path) is evaluated once from its prefix and the rest is discarded.
//
// NOTE: ADR-0005 device-verified `query_protection` in hook_backend_aarch64.cpp has its own copy
//   of this loop on purpose; it was left untouched so that the verified code path does not change.
#pragma once

#include <cstddef>
#include <cstdint>

#include "infinityloader/status.h"

namespace il {

/// One mapping: [start, end) and its permission bits (PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4).
struct Mapping {
    std::uintptr_t start;
    std::uintptr_t end;
    int prot;
};

/// Parse the prefix of one maps line ("start-end rwxp ..."; `line` need not be NUL-terminated).
/// Returns false if the line does not have that shape or the range is empty.
bool parse_maps_line(const char* line, std::size_t length, Mapping* out) noexcept;

/// Called once per mapping in file order. Return false to stop reading early.
using MappingVisitor = bool (*)(void* context, const Mapping& mapping);

/// Read the maps text from `fd` (any readable descriptor; tests use a pipe) and call `visit`
/// for every well-formed line. `chunk_bytes` is the size of each read(2) (clamped to
/// [1, 4096]); production passes the default, tests pass 1 or odd sizes to prove that a line
/// split across reads is reassembled. Returns Ok, or SystemError if read(2) fails.
Status read_mappings(int fd, MappingVisitor visit, void* context,
                     std::size_t chunk_bytes = 4096) noexcept;

/// Open /proc/self/maps and read_mappings() it. SystemError if it cannot be opened or read.
Status read_self_mappings(MappingVisitor visit, void* context) noexcept;

}  // namespace il
