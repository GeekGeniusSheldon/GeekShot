// The write-back diff's chunks (vk_memory.cpp wbd_split): a run of whole words is its words before the first 16-byte
// vector, the vectors 64 KB at most at a time, and the words after; once each, in order, every vector chunk aligned.
#include "check.h"
#include "std_all.h"
#include "cut/wbd_split.inc"

static void split(uint64_t at, uint64_t size) {
    CAPTURE(at);
    CAPTURE(size);
    uint64_t next = at, vec_bytes = 0;
    int before = 0, after = 0;
    bool vecs_seen = false, ok = true;
    wbd_split(at, size, [&](uint64_t a, uint64_t len, bool vecs) {
        ok &= a == next && len > 0 && a % 4 == 0 && len % 4 == 0;
        if (vecs) ok &= a % 16 == 0 && len % 16 == 0 && len <= (64u << 10) && !after, vecs_seen = true, vec_bytes += len;
        else ok &= len < 16, (vecs_seen ? after : before)++;
        next = a + len;
    });
    CHECK(ok);
    CHECK(next == at + size);
    CHECK((before + after <= 2 && after <= 1));
    CHECK((!vecs_seen || before <= 1));
    const uint64_t first = (at + 15) & ~15ull, last = (at + size) & ~15ull;
    CHECK(vec_bytes == (last > first ? last - first : 0));
}

TEST_CASE("chunks cover each run once, in order, vectors aligned and at most 64 KB") {
    for (uint64_t at = 0; at < 64; at += 4)
        for (uint64_t size = 4; size <= 300; size += 4) split(0x100000 + at, size);
    for (uint64_t at = 0; at < 32; at += 4)
        for (uint64_t size : {65532ull, 65536ull, 65540ull, 65552ull, 131072ull, 131084ull, (64ull << 20) + 12}) split(0x40000 + at, size);
}
