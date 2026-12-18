// Adapted from llun’s 8-bit index tests in Longshot PR 3614.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
static int fails;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static struct { bool index_uint8 = false; } dev;
static uint64_t mem_rec_value = 0, mem_completed = 0;   // (the recording being made, and the GPU's progress)

static bool hidden;
static bool memory_u8_hidden(uint64_t at, uint64_t) { return hidden && at == 0x1080; }
// (RX_VK_ASYNC_DLSS notes the writes on every card, and the tail's copies are looked up again after each)
static bool tail_copies = false;
static int rebinds = 0;
static bool memory_tail_copies() { return tail_copies; }
#include "cut/u8_notes.inc"
void tail_rebind() { rebinds++; }

// (the notes kept apart and in order, as the lookups need them)
static bool apart() {
    for (size_t i = 1; i < u8_writes.size(); i++)
        if (u8_writes[i - 1].hi >= u8_writes[i].lo) return false;
    return true;
}

int main() {
    // (a card with 8-bit index buffers widens nothing: nothing noted)
    dev.index_uint8 = true;
    memory_u8_writes_note(0x1000, 0x100);
    CHECK(!(u8_writes_n.load() != 0) && !memory_u8_written(0x1000, 0x100) && rebinds == 0);
    // (but with the tail's copies: noted on it too, and the copies looked up again)
    tail_copies = true, mem_rec_value = 1;
    memory_u8_writes_note(0x1000, 0x100);
    CHECK(memory_u8_written(0x1000, 0x100) && rebinds == 1);
    tail_copies = false, mem_completed = 1, u8_writes.clear(), u8_writes_n = 0;
    dev.index_uint8 = false;

    // (noted while one thread records, seen while another does: with Threaded rendering off each submitting thread records
    // its own submissions, and a copy recorded on one writes what a draw recorded on another reads. BeanBot's L1 on #3614)
    mem_rec_value = 5;
    std::thread([] { memory_u8_writes_note(0x1000, 0x100); }).join();
    CHECK((u8_writes_n.load() != 0));
    CHECK(memory_u8_written(0x10ff, 1) && memory_u8_written(0xf00, 0x101));
    CHECK(!memory_u8_written(0x1100, 0x10) && !memory_u8_written(0xf00, 0x100));
    bool seen = false;
    std::thread([&] { seen = memory_u8_written(0x1080, 4); }).join();
    CHECK(seen);

    // (ranges that meet are one, under the later recording; apart ones stay apart)
    mem_rec_value = 7;
    memory_u8_writes_note(0x1100, 0x100);
    memory_u8_writes_note(0x3000, 0x10);
    CHECK(u8_writes.size() == 2 && apart());
    CHECK(memory_u8_written(0x11f0, 4) && memory_u8_written(0x3008, 1) && !memory_u8_written(0x1200, 0x1e00));
    mem_completed = 5;   // (the first recording done: the range met by the later one's write stays)
    CHECK(memory_u8_written(0x1000, 4));
    mem_completed = 7;
    hidden = true;
    CHECK(memory_u8_written(0x1080, 4));
    hidden = false;
    CHECK(!memory_u8_written(0x1080, 4));   // (both done: guest memory has the bytes)
    CHECK(!memory_u8_written(0x0, 0x4000));
    mem_rec_value = 8;
    memory_u8_writes_note(0x9000, 4);   // (a note lets the done ones go)
    CHECK(u8_writes.size() == 1 && memory_u8_written(0x9000, 4) && !memory_u8_written(0x1000, 0x3000));
    mem_rec_value = 9;
    memory_u8_writes_note(0x5000, 4);
    mem_rec_value = 10;
    memory_u8_writes_note(0x6000, 4);
    mem_completed = 9;   // (each goes with its own recording)
    CHECK(!memory_u8_written(0x5000, 4) && memory_u8_written(0x6000, 4) && !memory_u8_written(0x9000, 4));
    mem_rec_value = 11;   // (one that bridges two: all three one)
    memory_u8_writes_note(0x7000, 0x10);
    memory_u8_writes_note(0x7020, 0x10);
    memory_u8_writes_note(0x7010, 0x10);
    CHECK(apart() && memory_u8_written(0x7000, 0x30));
    size_t in_7000 = 0;
    for (const U8Write& w : u8_writes) in_7000 += w.lo < 0x7030 && 0x7000 < w.hi;
    CHECK(in_7000 == 1);
    const size_t before = u8_writes.size();
    memory_u8_writes_note(UINT64_MAX - 1, 4);   // (past the address space's end, or empty: nothing)
    memory_u8_writes_note(0x8000, 0);
    CHECK(u8_writes.size() == before);

    // (notes and lookups on two threads at once: every note seen once both are done, the notes still apart)
    mem_completed = 0, mem_rec_value = 20;
    std::atomic<bool> go{false};
    std::thread a([&] { while (!go) {} for (uint64_t i = 0; i < 2000; i++) memory_u8_writes_note(0x100000 + i * 0x40, 0x10); });
    std::thread b([&] { while (!go) {} for (uint64_t i = 0; i < 2000; i++) (void)memory_u8_written(0x100000 + i * 0x40, 0x10); });
    go = true;
    a.join(), b.join();
    bool all = true;
    for (uint64_t i = 0; i < 2000; i++) all = all && memory_u8_written(0x100000 + i * 0x40 + 0xf, 1);
    CHECK(all && apart() && !memory_u8_written(0x100010, 0x30));
    return fails ? 1 : 0;
}
