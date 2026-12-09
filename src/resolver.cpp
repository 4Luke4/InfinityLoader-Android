// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// resolver.cpp - locate modules, symbols and byte patterns in the running game.
#include "infinityloader/resolver.h"

#include <link.h>

#include <cstring>

#include "infinityloader/elf_symbols.h"
#include "infinityloader/log.h"

namespace il {

namespace {

/// Copy of the facts we need about a loaded module. `dl_phdr_info` itself is only
/// valid inside the dl_iterate_phdr callback, but the program headers it points to
/// live in the mapped image and stay valid as long as the module stays loaded.
struct ModuleInfo {
    std::uintptr_t bias = 0;
    const ElfW(Phdr) * phdr = nullptr;
    ElfW(Half) phnum = 0;
    bool found = false;
};

struct FindContext {
    const char* suffix;
    std::size_t suffix_len;
    ModuleInfo result;
};

bool ends_with(const char* text, const char* suffix, std::size_t suffix_len) noexcept {
    const std::size_t len = std::strlen(text);
    return len >= suffix_len && std::memcmp(text + len - suffix_len, suffix, suffix_len) == 0;
}

int find_callback(dl_phdr_info* info, std::size_t /*size*/, void* data) {
    auto* ctx = static_cast<FindContext*>(data);
    // The main executable reports an empty name; skip it.
    if (info->dlpi_name == nullptr || info->dlpi_name[0] == '\0') return 0;
    if (!ends_with(info->dlpi_name, ctx->suffix, ctx->suffix_len)) return 0;
    ctx->result.bias = info->dlpi_addr;
    ctx->result.phdr = info->dlpi_phdr;
    ctx->result.phnum = info->dlpi_phnum;
    ctx->result.found = true;
    return 1;  // non-zero stops the iteration
}

Status find_module_info(const char* suffix, ModuleInfo* out) noexcept {
    if (suffix == nullptr || suffix[0] == '\0' || out == nullptr) return Status::InvalidArgument;
    FindContext ctx{suffix, std::strlen(suffix), {}};
    dl_iterate_phdr(find_callback, &ctx);
    if (!ctx.result.found) return Status::NotFound;
    *out = ctx.result;
    return Status::Ok;
}

}  // namespace

Status find_module(const char* module_suffix, std::uintptr_t* base, std::size_t* size) noexcept {
    ModuleInfo module;
    Status st = find_module_info(module_suffix, &module);
    if (st != Status::Ok) return st;
    if (base == nullptr || size == nullptr) return Status::InvalidArgument;

    // The module spans from the lowest to the highest PT_LOAD segment.
    std::uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (ElfW(Half) i = 0; i < module.phnum; ++i) {
        const ElfW(Phdr) & ph = module.phdr[i];
        if (ph.p_type != PT_LOAD) continue;
        if (ph.p_vaddr < lo) lo = ph.p_vaddr;
        if (ph.p_vaddr + ph.p_memsz > hi) hi = ph.p_vaddr + ph.p_memsz;
    }
    if (lo == UINTPTR_MAX) return Status::Corrupt;
    *base = module.bias + lo;
    *size = hi - lo;
    return Status::Ok;
}

Status resolve_symbol(const char* module_suffix, const char* mangled_name, void** address,
                      std::size_t* size) noexcept {
    if (mangled_name == nullptr || address == nullptr) return Status::InvalidArgument;
    ModuleInfo module;
    Status st = find_module_info(module_suffix, &module);
    if (st != Status::Ok) return st;

    dl_phdr_info info{};
    info.dlpi_addr = module.bias;
    info.dlpi_phdr = module.phdr;
    info.dlpi_phnum = module.phnum;

    ElfSymbolTable table;
    st = load_symbol_table(info, &table);
    if (st != Status::Ok) return st;
    return find_symbol(table, mangled_name, address, size);
}

Status resolve_pattern(const char* module_suffix, std::string_view pattern_text,
                       std::ptrdiff_t offset_in_pattern, void** address) noexcept {
    if (address == nullptr) return Status::InvalidArgument;
    Pattern pattern;
    Status st = parse_pattern(pattern_text, &pattern);
    if (st != Status::Ok) return st;

    ModuleInfo module;
    st = find_module_info(module_suffix, &module);
    if (st != Status::Ok) return st;

    // Scan every executable PT_LOAD segment, counting matches across all of them
    // so uniqueness is a property of the whole module, not of one segment.
    std::size_t total_matches = 0;
    const std::uint8_t* match_address = nullptr;
    for (ElfW(Half) i = 0; i < module.phnum; ++i) {
        const ElfW(Phdr) & ph = module.phdr[i];
        if (ph.p_type != PT_LOAD || (ph.p_flags & PF_X) == 0) continue;
        const auto* segment = reinterpret_cast<const std::uint8_t*>(module.bias + ph.p_vaddr);
        std::size_t first = 0;
        // Ask for 2 matches: enough to detect ambiguity without scanning on.
        const std::size_t found = scan_pattern(segment, ph.p_filesz, pattern, 2, &first);
        if (found > 0 && total_matches == 0) match_address = segment + first;
        total_matches += found;
        if (total_matches > 1) break;
    }

    if (total_matches == 0) return Status::NotFound;
    if (total_matches > 1) {
        IL_LOGW("pattern is ambiguous in %s", module_suffix);
        return Status::Ambiguous;
    }
    *address = const_cast<std::uint8_t*>(match_address) + offset_in_pattern;
    return Status::Ok;
}

}  // namespace il
