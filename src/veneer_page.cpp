// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// veneer_page.cpp - see veneer_page.h.
#include "infinityloader/veneer_page.h"

#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "infinityloader/arm64_insn.h"
#include "infinityloader/log.h"
#include "infinityloader/proc_maps.h"
#include "infinityloader/veneer_placement.h"

namespace il {

namespace {

namespace a64 = ::il::arm64;

/// Production mapper: one anonymous private read+write page. MAP_FIXED_NOREPLACE makes the kernel
/// refuse an occupied address (EEXIST) instead of silently replacing the mapping underneath it.
void* default_map_page(void* address, std::size_t size) {
    return mmap(address, size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

/// Feeds every mapping of /proc/self/maps to a Placer.
bool feed_placer(void* context, const Mapping& mapping) noexcept {
    static_cast<veneer::Placer*>(context)->feed({mapping.start, mapping.end});
    return true;
}

}  // namespace

/// Map a page within reach of `target` that holds a veneer jumping to `replacement`.
///
/// THE VENEER is the 16-byte absolute jump (`ldr x16,#8; br x16; .quad replacement`). It is only
/// ever *entered* at its first word by the 4-byte `b` we patch into the target; x16 is dead there
/// (the same contract as the long entry patch). A `br x16` may land on a `bti c`, so the
/// replacement may start with one (the engine libraries have none, ADR-0001).
///
/// WHERE: the Placer picks the free page nearest the target from the maps. The kernel can still
/// refuse it (another thread mapped it since we read the file, or the address is outside the
/// user address space, which the maps do not show). Every refusal is fed back to the Placer as an
/// excluded page so that the next attempt picks a *different* one. MAP_FIXED_NOREPLACE makes the
/// kernel refuse an occupied address instead of silently replacing the mapping; kernels older than
/// 4.17 ignore the flag and treat the address as a hint, hence the explicit comparison.
///
/// W^X: written while read+write, then switched to read+execute for good.
///
/// See veneer_page.h for the contract.
Status create_veneer_page(std::uintptr_t target, std::uintptr_t replacement, const char* name,
                          void** out, MapPageFn map_page) noexcept {
    if (out == nullptr) return Status::InvalidArgument;
    const MapPageFn map = map_page != nullptr ? map_page : default_map_page;
    const std::size_t ps = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    std::uintptr_t refused[kVeneerAttempts] = {};
    int errno_seen = 0;
    for (int attempt = 0; attempt < kVeneerAttempts; ++attempt) {
        veneer::Placer placer(target, ps);
        for (int i = 0; i < attempt; ++i) placer.exclude(refused[i]);
        const Status read = read_self_mappings(feed_placer, &placer);
        if (read != Status::Ok) return read;
        std::uintptr_t where = 0;
        if (!placer.finish(&where)) {
            IL_LOGE("hook '%s': no free page within %zu MiB of %p for a veneer", name,
                    static_cast<std::size_t>(veneer::kMaxDistance >> 20),
                    reinterpret_cast<void*>(target));
            return Status::Unsupported;
        }
        void* page = map(reinterpret_cast<void*>(where), ps);
        if (page == MAP_FAILED) {
            errno_seen = errno;
            IL_LOGW("hook '%s': mmap of the veneer page at %p failed: errno=%d (%s)", name,
                    reinterpret_cast<void*>(where), errno_seen, std::strerror(errno_seen));
            refused[attempt] = where;
            continue;
        }
        if (page != reinterpret_cast<void*>(where)) {  // old kernel: the address was only a hint
            IL_LOGW("hook '%s': the kernel put the veneer page at %p, not %p; not used", name, page,
                    reinterpret_cast<void*>(where));
            munmap(page, ps);
            refused[attempt] = where;
            errno_seen = EEXIST;
            continue;
        }
        std::uint32_t words[a64::kAbsoluteJumpWords];
        a64::encode_absolute_jump(replacement, words);
        std::memcpy(page, words, sizeof words);
        if (mprotect(page, ps, PROT_READ | PROT_EXEC) != 0) {
            IL_LOGE("hook '%s': mprotect(RX) of the veneer failed: errno=%d (%s)", name, errno,
                    std::strerror(errno));
            munmap(page, ps);  // nothing may stay mapped on failure
            return Status::SystemError;
        }
        __builtin___clear_cache(static_cast<char*>(page), static_cast<char*>(page) + sizeof words);
        *out = page;
        return Status::Ok;
    }
    IL_LOGE("hook '%s': could not map a veneer page near %p after %d attempts (last errno=%d)",
            name, reinterpret_cast<void*>(target), kVeneerAttempts, errno_seen);
    return Status::SystemError;
}

}  // namespace il
