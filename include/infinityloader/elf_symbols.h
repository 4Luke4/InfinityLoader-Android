// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// elf_symbols.h - find exported symbols in an ELF image that is already mapped
// into this process.
//
// WHY NOT JUST dlsym()?
//   dlsym() works for libraries opened with dlopen(), and on Android 7+ it is
//   restricted by the linker namespaces for non-NDK libraries. Our loader is
//   pulled in *by* the game's own library, so we want to walk the dynamic symbol
//   table of that mapped image directly. It also lets us enumerate symbols, which
//   dlsym() cannot do (needed for diagnostics and for demangled-name searches).
//
// HOW AN ELF DYNAMIC SYMBOL TABLE IS FOUND (ELF gABI + the Linux/Android loaders)
//   1. The program headers (PT_*) of a mapped image are reported by
//      dl_iterate_phdr(). `dlpi_addr` is the load bias: the difference between the
//      virtual addresses stored in the file and where the image really sits.
//   2. PT_DYNAMIC points at an array of {tag, value} pairs.
//   3. DT_SYMTAB / DT_STRTAB / DT_STRSZ give the symbol and string tables.
//   4. The table has no explicit length. It is derived from the hash table
//      (DT_HASH: `nchain`; DT_GNU_HASH: walk the chains) - see elf_symbols.cpp.
#pragma once

#include <link.h>

#include <cstddef>
#include <cstdint>

#include "infinityloader/status.h"

namespace il {

/// A view over the dynamic symbol table of one mapped ELF image. Non-owning.
struct ElfSymbolTable {
    const ElfW(Sym) * symbols = nullptr;
    const char* strings = nullptr;
    std::size_t string_size = 0;
    std::size_t symbol_count = 0;
    /// Load bias of the image; `address = bias + symbol.st_value`.
    std::uintptr_t bias = 0;
};

/// Build a symbol table view from the program headers `dl_iterate_phdr` reports.
Status load_symbol_table(const dl_phdr_info& info, ElfSymbolTable* out) noexcept;

/// Look up a *defined* symbol by exact (mangled) name. Linear scan: the table
/// is searched a handful of times at startup, never in a hot path, so we skip
/// building a hash index. If `size` is non-null it receives the symbol's `st_size`
/// (0 when the linker recorded none).
Status find_symbol(const ElfSymbolTable& table, const char* name, void** address,
                   std::size_t* size = nullptr) noexcept;

}  // namespace il
