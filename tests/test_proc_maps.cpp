// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// test_proc_maps.cpp - the streaming /proc/self/maps reader (proc_maps.h).
//
// The reader is exercised over a pipe filled with synthetic text, read in chunks of 1, 3, 7 ...
// bytes, because the bugs that matter live at chunk boundaries: a line split across two reads,
// a line much longer than the line buffer, a last line without a trailing newline.
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "check.h"
#include "infinityloader/proc_maps.h"

namespace {

struct Collected {
    il::Mapping items[16];
    std::size_t count = 0;
    std::size_t stop_after = 16;
};

bool collect(void* context, const il::Mapping& m) {
    auto* c = static_cast<Collected*>(context);
    if (c->count < 16) c->items[c->count++] = m;
    return c->count < c->stop_after;
}

/// Feed `text` through a pipe (it fits the pipe buffer) and read it with `chunk` byte reads.
il::Status read_text(const std::string& text, std::size_t chunk, Collected* out) {
    int fds[2];
    CHECK(pipe(fds) == 0);
    CHECK(write(fds[1], text.data(), text.size()) == static_cast<ssize_t>(text.size()));
    close(fds[1]);
    const il::Status st = il::read_mappings(fds[0], collect, out, chunk);
    close(fds[0]);
    return st;
}

void test_parse_line() {
    il::Mapping m{};
    const char* a = "7549e00000-754a000000 r-xp 00000000 fd:00 1 /system/lib64/libfoo.so";
    CHECK(il::parse_maps_line(a, std::strlen(a), &m));
    CHECK(m.start == 0x7549e00000 && m.end == 0x754a000000);
    CHECK(m.prot == (PROT_READ | PROT_EXEC));
    const char* b = "1000-2000 rw-p 0 0:0 0";
    CHECK(il::parse_maps_line(b, std::strlen(b), &m) && m.prot == (PROT_READ | PROT_WRITE));
    const char* c = "1000-2000 ---p 0 0:0 0";
    CHECK(il::parse_maps_line(c, std::strlen(c), &m) && m.prot == 0);
    // Malformed or empty: rejected, never a crash and never a read past `length`.
    for (const char* bad : {"", "garbage", "1000", "1000-", "1000-2000", "1000-2000 rw",
                            "2000-1000 rw-p", "1000-1000 rw-p", "zz-10 rw-p"}) {
        CHECK(!il::parse_maps_line(bad, std::strlen(bad), &m));
    }
    // `length` is honoured even when more text follows in memory.
    CHECK(!il::parse_maps_line("1000-2000 rw-p", 9, &m));
}

void test_chunk_boundaries() {
    const std::string text =
        "1000-2000 r-xp 00000000 fd:00 1 /a\n"
        "3000-4000 rw-p 00000000 00:00 0 \n"
        "not a mapping line\n"
        "5000-6000 ---p 00000000 00:00 0 [anon:x]\n";
    for (std::size_t chunk : {1u, 2u, 3u, 7u, 35u, 36u, 100u, 4096u}) {
        Collected c;
        CHECK(read_text(text, chunk, &c) == il::Status::Ok);
        CHECK(c.count == 3);
        if (c.count == 3) {
            CHECK(c.items[0].start == 0x1000 && c.items[0].end == 0x2000);
            CHECK(c.items[1].start == 0x3000 && c.items[1].prot == (PROT_READ | PROT_WRITE));
            CHECK(c.items[2].start == 0x5000 && c.items[2].prot == 0);
        }
    }
}

void test_last_line_without_newline() {
    for (std::size_t chunk : {1u, 5u, 4096u}) {
        Collected c;
        CHECK(read_text("1000-2000 r--p 0 0:0 0\n7000-8000 r-xp 0 0:0 0", chunk, &c) ==
              il::Status::Ok);
        CHECK(c.count == 2 && c.items[1].start == 0x7000);
    }
}

void test_over_long_line_is_evaluated_from_its_prefix_once() {
    // A path far longer than the line buffer: the mapping is still reported exactly once and the
    // line after it is not damaged by the discarded remainder.
    const std::string text =
        "1000-2000 r-xp 00000000 fd:00 1 /" + std::string(1000, 'x') + "\n3000-4000 rw-p 0 0:0 0\n";
    for (std::size_t chunk : {1u, 13u, 4096u}) {
        Collected c;
        CHECK(read_text(text, chunk, &c) == il::Status::Ok);
        CHECK(c.count == 2);
        if (c.count == 2) CHECK(c.items[0].start == 0x1000 && c.items[1].start == 0x3000);
    }
}

void test_visitor_can_stop_early() {
    Collected c;
    c.stop_after = 1;
    CHECK(read_text("1000-2000 r--p 0 0:0 0\n3000-4000 r--p 0 0:0 0\n", 4096, &c) ==
          il::Status::Ok);
    CHECK(c.count == 1);
}

void test_empty_input_and_bad_descriptor() {
    Collected c;
    CHECK(read_text("", 4096, &c) == il::Status::Ok);
    CHECK(c.count == 0);
    CHECK(il::read_mappings(-1, collect, &c) == il::Status::SystemError);
}

void test_reads_this_process() {
    // The real file: the mapping that holds this very function must be listed as executable.
    struct Probe {
        std::uintptr_t address;
        bool found;
    } probe{reinterpret_cast<std::uintptr_t>(&test_reads_this_process), false};
    CHECK(il::read_self_mappings(
              [](void* ctx, const il::Mapping& m) {
                  auto* p = static_cast<Probe*>(ctx);
                  if (p->address >= m.start && p->address < m.end && (m.prot & PROT_EXEC) != 0)
                      p->found = true;
                  return true;
              },
              &probe) == il::Status::Ok);
    CHECK(probe.found);
}

}  // namespace

int main() {
    test_parse_line();
    test_chunk_boundaries();
    test_last_line_without_newline();
    test_over_long_line_is_evaluated_from_its_prefix_once();
    test_visitor_can_stop_early();
    test_empty_input_and_bad_descriptor();
    test_reads_this_process();
    return TEST_MAIN_RETURN();
}
