// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// Tests the dynamic-symbol-table reader and the resolver against a real, mapped ELF
// image: this very test executable. The executable is linked with -rdynamic, so the
// functions below are present in its dynamic symbol table and can be found by their
// (mangled or C) names, exactly the way we will find the game's functions.
#include <link.h>

#include <cstdint>
#include <cstring>

#include "check.h"
#include "infinityloader/elf_symbols.h"
#include "infinityloader/resolver.h"

// `extern "C"` gives these unmangled, stable names to look up.
extern "C" __attribute__((visibility("default"), noinline)) int il_test_exported_function(int x) {
    return x + 1;
}
extern "C" {
__attribute__((visibility("default"))) volatile int il_test_exported_object = 42;
}

namespace {

struct SelfContext {
    il::ElfSymbolTable table;
    bool ok = false;
};

// The first entry dl_iterate_phdr reports is always the main executable.
int first_entry(dl_phdr_info* info, std::size_t, void* data) {
    auto* ctx = static_cast<SelfContext*>(data);
    ctx->ok = il::load_symbol_table(*info, &ctx->table) == il::Status::Ok;
    return 1;
}

}  // namespace

int main() {
    using il::Status;

    SelfContext ctx;
    dl_iterate_phdr(first_entry, &ctx);
    CHECK(ctx.ok);
    CHECK(ctx.table.symbol_count > 2);

    void* addr = nullptr;
    CHECK(il::find_symbol(ctx.table, "il_test_exported_function", &addr) == Status::Ok);
    CHECK(addr == reinterpret_cast<void*>(&il_test_exported_function));

    addr = nullptr;
    CHECK(il::find_symbol(ctx.table, "il_test_exported_object", &addr) == Status::Ok);
    CHECK(addr == const_cast<int*>(&il_test_exported_object));

    CHECK(il::find_symbol(ctx.table, "il_no_such_symbol", &addr) == Status::NotFound);
    CHECK(il::find_symbol(ctx.table, "", &addr) == Status::NotFound);
    CHECK(il::find_symbol(ctx.table, nullptr, &addr) == Status::InvalidArgument);

    // Resolver: module lookup by suffix. libc is always mapped into a host process.
    std::uintptr_t base = 0;
    std::size_t size = 0;
    CHECK(il::find_module("no_such_library.so", &base, &size) == Status::NotFound);
    CHECK(il::find_module("", &base, &size) == Status::InvalidArgument);
    CHECK(il::find_module("libc.so.6", &base, &size) == Status::Ok);
    CHECK(base != 0 && size > 0);

    // Tier 1 against a real shared library: `strlen` is exported by libc.
    void* strlen_addr = nullptr;
    CHECK(il::resolve_symbol("libc.so.6", "strlen", &strlen_addr) == Status::Ok);
    CHECK(strlen_addr != nullptr);
    CHECK(il::resolve_symbol("libc.so.6", "il_definitely_not_in_libc", &strlen_addr) ==
          Status::NotFound);

    // Tier 2: pattern resolution inside libc. Take 8 bytes from the start of a
    // known function and require the resolver to find a match at or before it. The
    // function's own bytes may legitimately occur more than once (e.g. identical
    // stubs), so we accept NotFound-free outcomes Ok or Ambiguous - never NotFound.
    char text[64];
    const auto* bytes = static_cast<const std::uint8_t*>(strlen_addr);
    std::snprintf(text, sizeof text, "%02X %02X %02X %02X %02X %02X %02X %02X", bytes[0], bytes[1],
                  bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);
    void* found = nullptr;
    const Status st = il::resolve_pattern("libc.so.6", text, 0, &found);
    CHECK(st == Status::Ok || st == Status::Ambiguous);
    if (st == Status::Ok) CHECK(found == strlen_addr);
    CHECK(il::resolve_pattern("libc.so.6", "??", 0, &found) == Status::InvalidArgument);

    return TEST_MAIN_RETURN();
}
