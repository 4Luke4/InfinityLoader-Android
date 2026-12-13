// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// hook_backend_aarch64.cpp - inline hook backend for AArch64 (arm64-v8a).
//
// WHAT HAPPENS WHEN A HOOK IS INSTALLED (in this order)
//   1. VALIDATE. The target must be 4-byte aligned, its size known, and large enough for
//      the entry patch. The first instruction must not be a BTI landing pad, and no stolen
//      instruction may name x16/x17 (the hook engine's scratch registers, free only at entry).
//   2. PLAN THE PATCH. If the replacement is within +-128 MiB of the target a single
//      `b replacement` (4 bytes) suffices; otherwise `ldr x16,#8; br x16; .quad replacement`
//      (16 bytes). Only x16 (IP0) is touched - dead at a function's entry by AAPCS64.
//      A function shorter than the 16-byte form (an 8-byte `CChitin::IsTouchUI`, say) can only take
//      the 4-byte one; if the replacement is then out of reach the loader inserts a VENEER: a
//      16-byte absolute jump in a page it maps within reach of the target, and the `b` goes to the
//      veneer (veneer_placement.h, docs/adr/0007-short-function-veneer.md). Step (3) and the x16
//      check then run against the 4-byte patch, and the veneer page is only created once they have
//      passed.
//   3. PROVE IT IS SAFE TO OVERWRITE. Scan the whole function body: no direct branch may land
//      *inside* the bytes we are about to overwrite (except at their very first byte), and no
//      ADR/LDR-literal may refer to them. The classic way inline hooks crash is a loop whose
//      head sits in the overwritten prologue. Limits (also in ADR-0003): the scan cannot
//      follow indirect branches/jump tables, and it can over-reject when constants are
//      embedded in the function (it errs on the side of refusing).
//   4. BUILD THE TRAMPOLINE: the overwritten instructions, *relocated* (arm64_insn.h) so they
//      behave identically at their new address, followed by an absolute jump back to the first
//      byte after the patch. The replacement calls it through `*original`.
//   5. PUBLISH THE TRAMPOLINE W^X: write it into a fresh anonymous page mapped read+write,
//      then change that page to read+execute and flush the instruction cache. A page is
//      NEVER writable and executable at the same time, and a page that holds a live
//      trampoline is never made writable again (hence one page per hook; hooks are installed
//      once at start-up and number in the tens-hundreds, so this costs a few hundred KiB).
//   6. PATCH THE TARGET: add write permission to its page(s) WITHOUT removing execute (see
//      page_protection.h: SELinux forbids re-adding execute to a modified file mapping), store the
//      patch, restore the *original* protection (looked up in /proc/self/maps, not assumed) and
//      flush the icache.
//
// WHY THE INSTRUCTION CACHE MUST BE FLUSHED
//   AArch64 has separate instruction and data caches that are NOT kept coherent for
//   self-modifying code. After storing new instructions through the data side, software must
//   clean the data cache and invalidate the instruction cache (`__builtin___clear_cache`
//   emits the right `dc cvau` / `ic ivau` / `dsb` / `isb` sequence), otherwise a core may
//   keep executing the stale bytes.
//
// THREADING
//   install/remove take a mutex, which protects the bookkeeping only. Patching live code that
//   another thread may be executing is NOT atomic (the patch can be up to 16 bytes), so hooks
//   must be installed before the game starts its threads - the loader's constructor runs
//   before the engine initialises, see hook.h. The trampoline itself takes no locks and
//   makes no calls.
//
// WHAT IS VERIFIED, AND WHAT IS NOT (docs/adr/0003-aarch64-hook-backend.md, 0005)
//   Verified on one device (BG:EE 2.7.3.2, Android 14): the sequence in (6) works, and the earlier
//   "read+write, then back to read+execute" sequence crashed the game. NOT verified: other
//   devices/ROMs. If making a page writable is refused, the backend logs the exact errno and
//   returns Status::SystemError with the page untouched.
#include "infinityloader/hook.h"

#if defined(__aarch64__)

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>

#include "infinityloader/arm64_insn.h"
#include "infinityloader/log.h"
#include "infinityloader/page_protection.h"
#include "infinityloader/proc_maps.h"
#include "infinityloader/veneer_placement.h"

namespace il::backend {

namespace {

namespace a64 = ::il::arm64;

/// Bytes of the longest possible entry patch (the 4-word absolute jump).
constexpr std::size_t kMaxPatchBytes = a64::kAbsoluteJumpWords * a64::kInsnBytes;
/// Words of the largest trampoline: every stolen instruction expanded to its maximum, plus
/// the 4-word jump back.
constexpr std::size_t kMaxTrampolineWords =
    a64::kAbsoluteJumpWords * a64::kMaxRelocatedWords + a64::kAbsoluteJumpWords;
/// Capacity of the static hook table (no heap allocation, ever).
constexpr std::size_t kMaxHooks = 256;

struct Entry {
    bool used = false;
    std::uintptr_t target = 0;
    std::size_t patch_bytes = 0;
    std::uint8_t saved[kMaxPatchBytes] = {};  // original bytes of the target
    std::uint8_t patch[kMaxPatchBytes] = {};  // what we wrote, to detect foreign modification
    void* trampoline = nullptr;               // intentionally never unmapped (see remove())
    void* veneer = nullptr;                   // null unless the entry patch jumps via a veneer page
};

Entry g_hooks[kMaxHooks];
std::mutex g_lock;

std::size_t page_size() noexcept {
    static const std::size_t size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    return size;
}

// ---- /proc/self/maps ---------------------------------------------------------------

/// Parse a lowercase hexadecimal number at `*p`, advancing `*p`. Returns false if none.
bool parse_hex(const char** p, std::uintptr_t* value) noexcept {
    std::uintptr_t v = 0;
    const char* s = *p;
    bool any = false;
    for (;; ++s) {
        unsigned digit;
        if (*s >= '0' && *s <= '9')
            digit = static_cast<unsigned>(*s - '0');
        else if (*s >= 'a' && *s <= 'f')
            digit = static_cast<unsigned>(*s - 'a') + 10;
        else
            break;
        v = (v << 4) | digit;
        any = true;
    }
    *p = s;
    *value = v;
    return any;
}

/// Find the protection (PROT_*) of the mapping that contains `address`. Each line of
/// /proc/self/maps starts with "start-end perms ..." (see proc(5)); only that prefix matters.
/// The file is streamed in small chunks so that no allocation happens and a huge process
/// cannot overflow a buffer: a line longer than the line buffer is evaluated once, from its
/// (always short) prefix, and its remainder is discarded.
Status query_protection(std::uintptr_t address, int* prot) noexcept {
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        IL_LOGE("cannot open /proc/self/maps: errno=%d (%s)", errno, std::strerror(errno));
        return Status::SystemError;
    }
    char chunk[1024];
    char line[128];
    std::size_t line_len = 0;
    bool line_done = false;  // this line was already evaluated; skip until '\n'
    bool found = false;

    auto evaluate = [&]() noexcept {
        line[line_len] = '\0';
        const char* p = line;
        std::uintptr_t start = 0;
        std::uintptr_t end = 0;
        if (!parse_hex(&p, &start) || *p != '-') return;
        ++p;
        if (!parse_hex(&p, &end) || *p != ' ') return;
        ++p;
        if (address < start || address >= end) return;
        int result = 0;
        if (p[0] == 'r') result |= PROT_READ;
        if (p[1] == 'w') result |= PROT_WRITE;
        if (p[2] == 'x') result |= PROT_EXEC;
        *prot = result;
        found = true;
    };

    ssize_t n;
    while (!found && (n = read(fd, chunk, sizeof chunk)) > 0) {
        for (ssize_t i = 0; i < n && !found; ++i) {
            const char c = chunk[i];
            if (c == '\n') {
                if (!line_done) evaluate();
                line_len = 0;
                line_done = false;
            } else if (!line_done) {
                line[line_len++] = c;
                if (line_len + 1 == sizeof line) {
                    evaluate();
                    line_done = true;
                }
            }
        }
    }
    close(fd);
    if (!found) {
        IL_LOGE("address %p is not in any mapping of /proc/self/maps",
                reinterpret_cast<void*>(address));
        return Status::NotFound;
    }
    return Status::Ok;
}

// ---- Code patching -------------------------------------------------------------------

/// Overwrite `length` bytes of (executable) memory at `address` with `bytes`, preserving the
/// pages' original protection and flushing the instruction cache. See the file comment (6).
///
/// INVARIANT: a page that is executable on entry is executable at every instant of this function,
/// also on every failure path. The protection is only ever *widened* (add PROT_WRITE) and then
/// narrowed back, never changed to something that lacks PROT_EXEC. See page_protection.h for the
/// SELinux `execmod` reason; the practical consequence is that no error below can leave the game
/// with a non-executable code page (which crashed it on the first instruction fetch from there).
Status patch_code(std::uintptr_t address, const std::uint8_t* bytes, std::size_t length) noexcept {
    const std::size_t ps = page_size();
    const std::uintptr_t first_page = address & ~(ps - 1);
    const std::uintptr_t last_page = (address + length - 1) & ~(ps - 1);
    const std::size_t pages = (last_page - first_page) / ps + 1;
    constexpr std::size_t kMaxPages = 2;  // length <= 16 can straddle at most one boundary
    if (pages > kMaxPages) return Status::InvalidArgument;

    // Record every page's real protection BEFORE changing anything, so a failure half way
    // can still be rolled back exactly.
    int original[kMaxPages] = {};
    for (std::size_t i = 0; i < pages; ++i) {
        const Status st = query_protection(first_page + i * ps, &original[i]);
        if (st != Status::Ok) return st;
    }

    std::size_t made_writable = 0;
    Status result = Status::Ok;
    for (; made_writable < pages; ++made_writable) {
        // Add PROT_WRITE, keep whatever else the page has (notably PROT_EXEC).
        if (mprotect(reinterpret_cast<void*>(first_page + made_writable * ps), ps,
                     il::writable_protection(original[made_writable])) != 0) {
            IL_LOGE(
                "mprotect(+W) of %p failed: errno=%d (%s) - the OS/SELinux policy may forbid "
                "patching this mapping",
                reinterpret_cast<void*>(first_page + made_writable * ps), errno,
                std::strerror(errno));
            result = Status::SystemError;
            break;
        }
    }
    const bool wrote = result == Status::Ok;
    if (wrote) std::memcpy(reinterpret_cast<void*>(address), bytes, length);

    // Narrow back to the original protection (this only removes PROT_WRITE, so it never needs
    // the permission that was the problem). If it nevertheless fails, the page is left writable
    // AND executable: the engine keeps running, which is strictly better than a crash. A patch that
    // was written is live, so it is reported as installed (and flushed below) with a warning.
    for (std::size_t i = 0; i < made_writable; ++i) {
        if (mprotect(reinterpret_cast<void*>(first_page + i * ps), ps, original[i]) != 0) {
            if (wrote) {
                IL_LOGW("page %p stays writable after patching: errno=%d (%s)",
                        reinterpret_cast<void*>(first_page + i * ps), errno, std::strerror(errno));
            } else {
                IL_LOGE("rolling back protection of %p failed: errno=%d (%s)",
                        reinterpret_cast<void*>(first_page + i * ps), errno, std::strerror(errno));
            }
        }
    }
    if (wrote) {
        __builtin___clear_cache(reinterpret_cast<char*>(address),
                                reinterpret_cast<char*>(address + length));
    }
    return result;
}

/// A mapped page that is unmapped again when it goes out of scope, unless release()d. The veneer
/// is created in the middle of install(), which has many early returns; this guarantees that none
/// of them leaks an executable page that nothing points to.
class OwnedPage {
public:
    OwnedPage() = default;
    OwnedPage(const OwnedPage&) = delete;
    OwnedPage& operator=(const OwnedPage&) = delete;
    ~OwnedPage() {
        if (address_ != nullptr) munmap(address_, size_);
    }
    void reset(void* address, std::size_t size) noexcept {
        address_ = address;
        size_ = size;
    }
    void* get() const noexcept { return address_; }
    /// Give up ownership: the page stays mapped (it is now referenced by patched game code).
    void* release() noexcept {
        void* address = address_;
        address_ = nullptr;
        return address;
    }

private:
    void* address_ = nullptr;
    std::size_t size_ = 0;
};

/// How many different pages to try before giving up (see create_veneer).
constexpr int kVeneerAttempts = 3;

/// Feeds every mapping of /proc/self/maps to a Placer.
bool feed_placer(void* context, const Mapping& mapping) noexcept {
    static_cast<veneer::Placer*>(context)->feed({mapping.start, mapping.end});
    return true;
}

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
/// Returns Unsupported if no free page is within reach, SystemError if the OS refuses.
Status create_veneer(std::uintptr_t target, std::uintptr_t replacement, const char* name,
                     void** out) noexcept {
    const std::size_t ps = page_size();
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
        void* page = mmap(reinterpret_cast<void*>(where), ps, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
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
        OwnedPage owned;
        owned.reset(page, ps);
        std::uint32_t words[a64::kAbsoluteJumpWords];
        a64::encode_absolute_jump(replacement, words);
        std::memcpy(page, words, sizeof words);
        if (mprotect(page, ps, PROT_READ | PROT_EXEC) != 0) {
            IL_LOGE("hook '%s': mprotect(RX) of the veneer failed: errno=%d (%s)", name, errno,
                    std::strerror(errno));
            return Status::SystemError;  // `owned` unmaps the page
        }
        __builtin___clear_cache(static_cast<char*>(page), static_cast<char*>(page) + sizeof words);
        *out = owned.release();
        return Status::Ok;
    }
    IL_LOGE("hook '%s': could not map a veneer page near %p after %d attempts (last errno=%d)",
            name, reinterpret_cast<void*>(target), kVeneerAttempts, errno_seen);
    return Status::SystemError;
}

/// Why a candidate function cannot be hooked safely; evaluated over the whole body.
Status check_function_body(std::uintptr_t target, std::size_t size, std::size_t patch_bytes,
                           const char* name) noexcept {
    const auto* words = reinterpret_cast<const std::uint32_t*>(target);
    const std::size_t count = size / a64::kInsnBytes;
    const std::uintptr_t patch_end = target + patch_bytes;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uintptr_t pc = target + i * a64::kInsnBytes;
        std::uint64_t dest = 0;
        // A branch to target+0 re-enters through the hook (fine); a branch into
        // (target, patch_end) would execute the middle of our patch.
        if (a64::direct_branch_target(words[i], pc, &dest) && dest > target && dest < patch_end) {
            IL_LOGE("hook '%s': the branch at %p lands inside the %zu bytes to be overwritten (%p)",
                    name, reinterpret_cast<void*>(pc), patch_bytes, reinterpret_cast<void*>(dest));
            return Status::Unsupported;
        }
        if (a64::pc_relative_data_target(words[i], pc, &dest) && dest >= target &&
            dest < patch_end) {
            IL_LOGE("hook '%s': the instruction at %p reads the bytes to be overwritten (%p)", name,
                    reinterpret_cast<void*>(pc), reinterpret_cast<void*>(dest));
            return Status::Unsupported;
        }
    }
    return Status::Ok;
}

}  // namespace

Status install(const HookRequest& request, HookHandle* handle) noexcept {
    const auto target = reinterpret_cast<std::uintptr_t>(request.target);
    const auto replacement = reinterpret_cast<std::uintptr_t>(request.replacement);
    if ((target & 3) != 0 || (replacement & 3) != 0) {
        IL_LOGE("hook '%s': target %p / replacement %p are not 4-byte aligned", request.name,
                request.target, request.replacement);
        return Status::InvalidArgument;
    }

    // (2) plan the patch.
    std::uint32_t patch_words[a64::kAbsoluteJumpWords];
    std::size_t patch_count = 0;
    Status st = a64::encode_entry_patch(target, replacement, patch_words, &patch_count);
    if (st != Status::Ok) return st;

    // (2b) A target too short for the 16-byte form can only take the 4-byte `b`. If the replacement
    // is out of its reach, the entry patch will jump to a veneer placed near the target instead
    // (created below, after validation). From here on the patch is therefore ONE word long: the
    // checks (1), (3) and the x16 scan must judge the bytes that will really be overwritten.
    const bool needs_veneer = patch_count == a64::kAbsoluteJumpWords &&
                              request.target_size >= a64::kInsnBytes &&
                              request.target_size < kMaxPatchBytes;
    if (needs_veneer) patch_count = 1;
    const std::size_t patch_bytes = patch_count * a64::kInsnBytes;

    // (1) validate.
    if (request.target_size < patch_bytes) {
        IL_LOGE("hook '%s': target size %zu is unknown or smaller than the %zu-byte patch",
                request.name, request.target_size, patch_bytes);
        return Status::InvalidArgument;
    }
    const auto* original_words = reinterpret_cast<const std::uint32_t*>(target);
    if (a64::is_bti(original_words[0])) {
        IL_LOGE(
            "hook '%s': the function starts with a BTI landing pad, which this backend does "
            "not preserve",
            request.name);
        return Status::Unsupported;
    }

    // (3) prove the overwrite is safe.
    st = check_function_body(target, request.target_size, patch_bytes, request.name);
    if (st != Status::Ok) return st;

    // The entry patch and the trampoline's jump-back clobber x16, and relocation expansions use
    // x16/x17 as well. That is only invisible at a function's entry (both are dead there), so a
    // stolen instruction that itself sets/uses one of them would be corrupted.
    for (std::size_t i = 0; i < patch_count; ++i) {
        if (a64::may_clobber_scratch_register(original_words[i])) {
            IL_LOGE(
                "hook '%s': stolen instruction %zu (0x%08x) uses x16/x17, which the hook "
                "engine clobbers",
                request.name, i, original_words[i]);
            return Status::Unsupported;
        }
    }

    // (2c) Create the veneer now that the hook is known to be installable, and aim the patch at
    // it. `veneer` unmaps the page on every early return below until the patch is live.
    OwnedPage veneer;
    if (needs_veneer) {
        void* veneer_page = nullptr;
        st = create_veneer(target, replacement, request.name, &veneer_page);
        if (st != Status::Ok) return st;
        veneer.reset(veneer_page, page_size());
        st = a64::encode_b(target, reinterpret_cast<std::uintptr_t>(veneer_page), &patch_words[0]);
        if (st != Status::Ok) {  // cannot happen: the Placer keeps pages within 112 MiB
            IL_LOGE("hook '%s': the veneer at %p is not reachable by a 4-byte branch", request.name,
                    veneer_page);
            return Status::Unsupported;
        }
        IL_LOGI(
            "hook '%s': target is only %zu bytes and the replacement is out of reach: veneer at %p",
            request.name, request.target_size, veneer_page);
    }

    // (4) build the trampoline in a local buffer first.
    std::uint32_t buffer[kMaxTrampolineWords];
    std::size_t used = 0;
    const std::size_t ps = page_size();
    // The trampoline's address is only known after mmap; reserve the page first. A failed
    // build simply unmaps it again.
    void* page = mmap(nullptr, ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) {
        IL_LOGE("hook '%s': mmap of the trampoline page failed: errno=%d (%s)", request.name, errno,
                std::strerror(errno));
        return Status::SystemError;
    }
    const auto tramp = reinterpret_cast<std::uintptr_t>(page);
    for (std::size_t i = 0; i < patch_count; ++i) {
        std::size_t emitted = 0;
        st = a64::relocate(original_words[i], target + i * a64::kInsnBytes,
                           tramp + used * a64::kInsnBytes, buffer + used,
                           kMaxTrampolineWords - used, &emitted);
        if (st != Status::Ok) {
            IL_LOGE("hook '%s': cannot relocate instruction %zu (0x%08x): %s", request.name, i,
                    original_words[i], to_string(st));
            munmap(page, ps);
            return st;
        }
        used += emitted;
    }
    if (kMaxTrampolineWords - used < a64::kAbsoluteJumpWords) {
        munmap(page, ps);
        return Status::InvalidArgument;  // unreachable by construction of kMaxTrampolineWords
    }
    a64::encode_absolute_jump(target + patch_bytes, buffer + used);
    used += a64::kAbsoluteJumpWords;

    // (5) publish W^X: copy while RW, then flip to R+X and flush.
    std::memcpy(page, buffer, used * a64::kInsnBytes);
    if (mprotect(page, ps, PROT_READ | PROT_EXEC) != 0) {
        IL_LOGE("hook '%s': mprotect(RX) of the trampoline failed: errno=%d (%s)", request.name,
                errno, std::strerror(errno));
        munmap(page, ps);
        return Status::SystemError;
    }
    __builtin___clear_cache(static_cast<char*>(page),
                            static_cast<char*>(page) + used * a64::kInsnBytes);

    // Bookkeeping + (6) patch the target, under the lock so two installs cannot interleave.
    std::lock_guard<std::mutex> guard(g_lock);
    std::size_t slot = kMaxHooks;
    for (std::size_t i = 0; i < kMaxHooks; ++i) {
        if (!g_hooks[i].used) {
            if (slot == kMaxHooks) slot = i;
            continue;
        }
        const std::uintptr_t other = g_hooks[i].target;
        const std::uintptr_t other_end = other + g_hooks[i].patch_bytes;
        if (target < other_end && other < target + patch_bytes) {
            IL_LOGE("hook '%s': overlaps the existing hook at %p", request.name,
                    reinterpret_cast<void*>(other));
            munmap(page, ps);
            return Status::InvalidArgument;
        }
    }
    if (slot == kMaxHooks) {
        IL_LOGE("hook '%s': hook table full (%zu entries)", request.name, kMaxHooks);
        munmap(page, ps);
        return Status::SystemError;
    }

    Entry& entry = g_hooks[slot];
    std::memcpy(entry.saved, original_words, patch_bytes);
    std::memcpy(entry.patch, patch_words, patch_bytes);
    st = patch_code(target, entry.patch, patch_bytes);
    if (st != Status::Ok) {
        munmap(page, ps);
        return st;
    }
    entry.used = true;
    entry.target = target;
    entry.patch_bytes = patch_bytes;
    entry.trampoline = page;
    entry.veneer = veneer.release();  // the patched target now points at it: keep it mapped

    *request.original = page;
    *handle = static_cast<HookHandle>(slot + 1);
    IL_LOGI("hook '%s' installed at %p (%zu-byte patch, trampoline %p%s)", request.name,
            request.target, patch_bytes, page, entry.veneer != nullptr ? ", via veneer" : "");
    return Status::Ok;
}

Status remove(HookHandle handle) noexcept {
    std::lock_guard<std::mutex> guard(g_lock);
    if (handle == 0 || handle > kMaxHooks || !g_hooks[handle - 1].used) {
        return Status::InvalidArgument;
    }
    Entry& entry = g_hooks[handle - 1];
    // Refuse to "restore" over bytes someone else changed since: that would destroy their patch.
    if (std::memcmp(reinterpret_cast<const void*>(entry.target), entry.patch, entry.patch_bytes) !=
        0) {
        IL_LOGE("hook at %p was modified by someone else; refusing to restore",
                reinterpret_cast<void*>(entry.target));
        return Status::Corrupt;
    }
    const Status st = patch_code(entry.target, entry.saved, entry.patch_bytes);
    if (st != Status::Ok) return st;
    // The trampoline page (and a veneer page, if there is one) is deliberately NOT unmapped:
    // another thread may still be running inside it. A trampoline holds only relocated original
    // code and a jump back, a veneer only a jump to the replacement, so both stay correct.
    entry = Entry{};
    return Status::Ok;
}

}  // namespace il::backend

#endif  // __aarch64__
