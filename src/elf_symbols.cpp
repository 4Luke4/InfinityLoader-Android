// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// elf_symbols.cpp - dynamic symbol table discovery for a mapped ELF image.
// See elf_symbols.h for the big picture.
#include "infinityloader/elf_symbols.h"

#include <cstddef>
#include <cstring>

namespace il {

namespace {

/// Dynamic-section pointers (DT_SYMTAB, ...) are *virtual addresses as stored in
/// the file*. Some loaders (glibc) rewrite them in memory to absolute addresses,
/// others (Android's linker, musl) leave them untouched. We must therefore accept
/// both forms. A real absolute address of a PIE image is always >= its load bias,
/// while an unrelocated file address is always < the bias (the bias is the image's
/// base, and file addresses start near zero). For a non-PIE image the bias is 0
/// and both forms coincide. So: "below the bias -> add the bias".
std::uintptr_t resolve_dynamic_pointer(std::uintptr_t value, std::uintptr_t bias) noexcept {
    return value < bias ? value + bias : value;
}

/// Number of symbols according to a classic SysV DT_HASH table:
///   word[0] = nbucket, word[1] = nchain, and nchain == number of symbols.
std::size_t count_from_sysv_hash(const std::uint32_t* hash) noexcept {
    return hash[1];
}

/// Number of symbols according to a DT_GNU_HASH table.
///
/// The GNU hash table only indexes symbols from `symoffset` upward (lower ones are
/// undefined imports and are not hashed), and it does not store a count. We
/// recover it: the highest bucket start points into a chain, and each chain ends
/// at an entry whose lowest bit is 1. Walking from the highest bucket start to
/// that terminator yields the index of the last symbol.
///
/// Layout (all 32-bit words unless noted):
///   [0] nbuckets  [1] symoffset  [2] bloom_size (in ElfW(Addr) words)  [3] bloom_shift
///   bloom[bloom_size] (ElfW(Addr) each)
///   buckets[nbuckets]
///   chain[]  (indexed by symbol index - symoffset)
std::size_t count_from_gnu_hash(const std::uint32_t* hash) noexcept {
    const std::uint32_t nbuckets = hash[0];
    const std::uint32_t symoffset = hash[1];
    const std::uint32_t bloom_size = hash[2];

    // The bloom filter is `bloom_size` words of ElfW(Addr) (8 bytes on 64-bit, 4 on 32-bit)
    // and the 32-bit bucket array starts right after it. Express the filter's length in
    // 32-bit words and step over it with ONE pointer type; converting an ElfW(Addr)*
    // result back to std::uint32_t* is what CodeQL flags (cpp/suspicious-pointer-scaling),
    // and so is adding a sizeof() to a pointer (cpp/suspicious-add-sizeof).
    constexpr std::size_t kWordsPerBloomEntry = sizeof(ElfW(Addr)) / sizeof(std::uint32_t);
    const std::uint32_t* bloom_start = hash + 4;
    const std::uint32_t* buckets =
        bloom_start + static_cast<std::size_t>(bloom_size) * kWordsPerBloomEntry;
    const std::uint32_t* chain = buckets + nbuckets;

    std::uint32_t highest = 0;
    for (std::uint32_t i = 0; i < nbuckets; ++i) {
        if (buckets[i] > highest) highest = buckets[i];
    }
    // No hashed symbols at all: only the unhashed prefix exists.
    if (highest < symoffset) return symoffset;

    std::uint32_t index = highest;
    while ((chain[index - symoffset] & 1u) == 0) ++index;
    return static_cast<std::size_t>(index) + 1;
}

/// Bounds-checked C-string comparison against the string table. Returns false if
/// `offset` is outside the table or the string is not NUL-terminated inside it, so
/// a corrupt table can never make us read out of bounds.
bool name_equals(const ElfSymbolTable& table, std::uint32_t offset, const char* wanted) noexcept {
    if (offset >= table.string_size) return false;
    const char* candidate = table.strings + offset;
    const std::size_t room = table.string_size - offset;
    const void* terminator = std::memchr(candidate, '\0', room);
    if (terminator == nullptr) return false;
    return std::strcmp(candidate, wanted) == 0;
}

}  // namespace

Status load_symbol_table(const dl_phdr_info& info, ElfSymbolTable* out) noexcept {
    if (out == nullptr || info.dlpi_phdr == nullptr) return Status::InvalidArgument;
    *out = ElfSymbolTable{};
    const std::uintptr_t bias = info.dlpi_addr;

    // Step 1: locate PT_DYNAMIC among the program headers.
    const ElfW(Dyn)* dynamic = nullptr;
    for (ElfW(Half) i = 0; i < info.dlpi_phnum; ++i) {
        const ElfW(Phdr) & ph = info.dlpi_phdr[i];
        if (ph.p_type == PT_DYNAMIC) {
            dynamic = reinterpret_cast<const ElfW(Dyn)*>(bias + ph.p_vaddr);
            break;
        }
    }
    if (dynamic == nullptr) return Status::NotFound;

    // Step 2: collect the tags we need.
    std::uintptr_t symtab = 0, strtab = 0, strsz = 0, sysv_hash = 0, gnu_hash = 0, syment = 0;
    for (const ElfW(Dyn)* d = dynamic; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_SYMTAB:
                symtab = d->d_un.d_ptr;
                break;
            case DT_STRTAB:
                strtab = d->d_un.d_ptr;
                break;
            // d_val is *signed* in bionic's 32-bit Elf32_Dyn but unsigned in Elf64_Dyn, so
            // convert explicitly (found by the armeabi-v7a CI build, -Wsign-conversion).
            case DT_STRSZ:
                strsz = static_cast<std::uintptr_t>(d->d_un.d_val);
                break;
            case DT_SYMENT:
                syment = static_cast<std::uintptr_t>(d->d_un.d_val);
                break;
            case DT_HASH:
                sysv_hash = d->d_un.d_ptr;
                break;
            case DT_GNU_HASH:
                gnu_hash = d->d_un.d_ptr;
                break;
            default:
                break;
        }
    }
    if (symtab == 0 || strtab == 0 || strsz == 0) return Status::NotFound;
    // The ABI fixes the symbol entry size; anything else means we misparsed.
    if (syment != 0 && syment != sizeof(ElfW(Sym))) return Status::Corrupt;

    // Step 3: derive the symbol count from whichever hash table exists.
    std::size_t count = 0;
    if (gnu_hash != 0) {
        count = count_from_gnu_hash(
            reinterpret_cast<const std::uint32_t*>(resolve_dynamic_pointer(gnu_hash, bias)));
    } else if (sysv_hash != 0) {
        count = count_from_sysv_hash(
            reinterpret_cast<const std::uint32_t*>(resolve_dynamic_pointer(sysv_hash, bias)));
    } else {
        // Without a hash table the length is unknowable; refuse to guess.
        return Status::Unsupported;
    }

    out->symbols = reinterpret_cast<const ElfW(Sym)*>(resolve_dynamic_pointer(symtab, bias));
    out->strings = reinterpret_cast<const char*>(resolve_dynamic_pointer(strtab, bias));
    out->string_size = strsz;
    out->symbol_count = count;
    out->bias = bias;
    return Status::Ok;
}

Status find_symbol(const ElfSymbolTable& table, const char* name, void** address,
                   std::size_t* size) noexcept {
    if (name == nullptr || address == nullptr || table.symbols == nullptr) {
        return Status::InvalidArgument;
    }
    for (std::size_t i = 1; i < table.symbol_count; ++i) {  // index 0 is the null symbol
        const ElfW(Sym) & sym = table.symbols[i];
        // Skip imports (SHN_UNDEF): they have no address in this image.
        if (sym.st_shndx == SHN_UNDEF) continue;
        // Skip symbols that are not code or data (sections, files, TLS ...).
        const unsigned type = ELF64_ST_TYPE(sym.st_info);  // same bit layout for ELF32
        if (type != STT_FUNC && type != STT_OBJECT && type != STT_GNU_IFUNC) continue;
        if (!name_equals(table, sym.st_name, name)) continue;
        *address = reinterpret_cast<void*>(table.bias + sym.st_value);
        if (size != nullptr) *size = static_cast<std::size_t>(sym.st_size);
        return Status::Ok;
    }
    return Status::NotFound;
}

}  // namespace il
