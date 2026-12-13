// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// proc_maps.cpp - see proc_maps.h.
#include "infinityloader/proc_maps.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "infinityloader/log.h"

namespace il {

namespace {

/// Parse lowercase hexadecimal at `*p` (bounded by `end`), advancing `*p`. False if no digit.
bool parse_hex(const char** p, const char* end, std::uintptr_t* value) noexcept {
    std::uintptr_t v = 0;
    const char* s = *p;
    bool any = false;
    for (; s < end; ++s) {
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

}  // namespace

bool parse_maps_line(const char* line, std::size_t length, Mapping* out) noexcept {
    const char* p = line;
    const char* end = line + length;
    Mapping m{};
    if (!parse_hex(&p, end, &m.start) || p == end || *p != '-') return false;
    ++p;
    if (!parse_hex(&p, end, &m.end) || p == end || *p != ' ') return false;
    ++p;
    if (end - p < 4) return false;  // "rwxp": three permission letters and the sharing flag
    m.prot = 0;
    if (p[0] == 'r') m.prot |= PROT_READ;
    if (p[1] == 'w') m.prot |= PROT_WRITE;
    if (p[2] == 'x') m.prot |= PROT_EXEC;
    if (m.end <= m.start) return false;
    *out = m;
    return true;
}

Status read_mappings(int fd, MappingVisitor visit, void* context,
                     std::size_t chunk_bytes) noexcept {
    char chunk[4096];
    char line[128];  // the interesting prefix of a line is < 50 characters
    if (chunk_bytes == 0) chunk_bytes = 1;
    if (chunk_bytes > sizeof chunk) chunk_bytes = sizeof chunk;
    std::size_t line_len = 0;
    bool line_done = false;  // this line was already evaluated; skip the rest of it
    bool stop = false;

    // Evaluate the buffered line; sets `stop` if the visitor asked to stop.
    auto evaluate = [&]() noexcept {
        Mapping m{};
        if (parse_maps_line(line, line_len, &m)) stop = !visit(context, m);
    };

    for (;;) {
        const ssize_t n = read(fd, chunk, chunk_bytes);
        if (n < 0) {
            if (errno == EINTR) continue;
            IL_LOGE("reading the memory map failed: errno=%d (%s)", errno, std::strerror(errno));
            return Status::SystemError;
        }
        if (n == 0) break;
        for (ssize_t i = 0; i < n && !stop; ++i) {
            const char c = chunk[i];
            if (c == '\n') {
                if (!line_done) evaluate();
                line_len = 0;
                line_done = false;
            } else if (!line_done) {
                line[line_len++] = c;
                if (line_len == sizeof line) {  // over-long line: use its prefix, drop the rest
                    evaluate();
                    line_done = true;
                }
            }
        }
        if (stop) return Status::Ok;
    }
    if (line_len > 0 && !line_done) evaluate();  // last line without a trailing newline
    return Status::Ok;
}

Status read_self_mappings(MappingVisitor visit, void* context) noexcept {
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        IL_LOGE("cannot open /proc/self/maps: errno=%d (%s)", errno, std::strerror(errno));
        return Status::SystemError;
    }
    const Status st = read_mappings(fd, visit, context);
    close(fd);
    return st;
}

}  // namespace il
