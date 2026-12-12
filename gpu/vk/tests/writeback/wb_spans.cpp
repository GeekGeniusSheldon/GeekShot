// A CPU read of GPU results waits for the write-backs over its own bytes, not every one over its 4 KB pages (vk_memory.cpp
// wb_pages_note, memory_writeback_value, RX_VK_WB_SPANS): the culling tables' double-buffer seam, full and partial notes,
// merges, and 2000 random steps against a per-byte model; =0 the page rule. Each case a process of its own (the switch).
#include "self_run.h"
#include "src_rules.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/page_marks.h"
#include "std_all.h"
#include <random>
#define MUST(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
using mkwvk::PageMarks;
constexpr uint64_t kPageShift = 12, kChunkPages = 64, kPages = 1024;
namespace {
#include "cut/wb_spans_code.inc"
struct Waits { uint64_t v, part, whole; };
Waits read(uint64_t guest, uint64_t size) {
    bool ever = false;
    uint64_t part = 0, whole = 0;
    const uint64_t v = memory_writeback_value(guest, size, &ever, &part, &whole);
    return {v, part, whole};
}
void note(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part) { wb_pages_note(lo, hi, value, part); }

// (two slots back to back, as the game's: 0x9b040 bytes each from page 16)
constexpr uint64_t kA = 16ull << kPageShift, kSize = 0x9b040, kB = kA + kSize;

int seam() {
    note(kA, kA + kSize, 5, 10);    // (last frame: slot A written in part 10)
    note(kB, kB + kSize, 7, 20);    // (this frame: slot B, part 20; its first page is A's last)
    const Waits a = read(kA, kSize), b = read(kB, kSize);
    MUST(a.part == 10 && a.v == 5);   // (A: its own write, not B's)
    MUST(b.part == 20 && b.v == 7);
    return 0;
}
int own() {
    note(kA, kA + kSize, 5, 10);
    note(kB, kB + kSize, 7, 20);
    const uint64_t seam_page = kB & ~0xfffull;
    note(seam_page + 0x10, seam_page + 0x30, 9, 30);   // (a later write over A's bytes on the seam page)
    MUST(read(kA, kSize).part == 30);
    MUST(read(kA, 0x100).part == 10);   // (A's first bytes: not on that page)
    return 0;
}
int base() {
    const uint64_t pg = 40ull << kPageShift;
    note(pg, pg + 0x1000, 3, 5);            // (the whole page, part 5)
    note(pg + 0x800, pg + 0x2000, 4, 8);    // (its upper half and the next page, part 8: a record on the page)
    MUST(read(pg, 0x100).part == 5);       // (the lower bytes: the full-page note)
    MUST(read(pg + 0x900, 0x10).part == 8);
    MUST(read(pg, 0x1000).part == 8);      // (the whole page: the newest)
    return 0;
}
int full() {
    note(kA, kA + kSize, 5, 10);
    note(kB, kB + kSize, 7, 20);
    const uint64_t seam_page = kB & ~0xfffull;
    note(seam_page, seam_page + 0x1000, 11, 40);   // (the whole seam page again)
    MUST(read(kA, kSize).part == 40);
    return 0;
}
int samepart() {
    const uint64_t pg = 80ull << kPageShift;
    note(pg + 0x100, pg + 0x200, 50, 60);   // (a partial note)
    note(pg, pg + 0x1000, 50, 60);          // (then the whole page, in the same part: equal value and part)
    note(pg + 0x300, pg + 0x380, 50, 60);   // (and another partial one)
    MUST(read(pg + 0x800, 0x10).part == 60);   // (bytes only the whole-page note wrote: waited for)
    MUST(read(pg + 0x800, 0x10).v == 50);
    const uint64_t pg2 = 90ull << kPageShift;
    note(pg2, pg2 + 0x1000, 3, 5);
    note(pg2 + 0x800, pg2 + 0x2000, 7, 9);
    note(pg2, pg2 + 0x1000, 7, 9);          // (the whole page again, same submission and part as the partial one)
    MUST(read(pg2, 0x100).part == 9);
    return 0;
}
int within() {
    const uint64_t pg = 110ull << kPageShift;
    note(pg + 0x40, pg + 0x2000, 4, 4);       // (a record on page 110)
    note(pg + 0x400, pg + 0x500, 6, 6);       // (a note within page 110, over other bytes)
    MUST(read(pg + 0x40, 0x20).part == 4);   // (the read's bytes: last written in part 4)
    MUST(read(pg + 0x400, 0x20).part == 6);
    return 0;
}
int interior() {
    // (a big note over a page with a record: the record goes stale, the read waits for the big note)
    const uint64_t pg = 100ull << kPageShift;
    note(pg + 0x40, pg + 0x2000, 4, 4);     // (partial on page 100: a record there)
    note(pg - 0x2000, pg + 0x3000, 8, 8);   // (pages 98-102 whole: 100 an interior page of it)
    MUST(read(pg, 0x20).part == 8);
    return 0;
}
int merge() {
    const uint64_t pg = 60ull << kPageShift;
    // (12 notes from the page before into page 61, each ending earlier on it: prefixes, newest shortest, merged past 4)
    const uint64_t T = pg + 0x1000;
    for (uint64_t i = 0; i < 12; i++) note(pg + 0x800, T + 0x1000 - 0x100 * (i + 1), 100 + i, 200 + i);
    for (uint64_t j = 0; j < 15; j++) {
        uint64_t want = 0;   // (the newest note over [T + 0x100 j, + 0x80))
        for (uint64_t i = 0; i < 12; i++)
            if (T + 0x1000 - 0x100 * (i + 1) > T + 0x100 * j) want = 200 + i;
        const Waits w = read(T + 0x100 * j, 0x80);
        MUST(w.part >= want);   // (merged ones wait for more, never for less)
    }
    return 0;
}
int model() {
    // (pages 100..115, every byte's newest note in an exact model; parts and values rise as the renderer's do)
    constexpr uint64_t lo0 = 100ull << kPageShift, n = 16ull << kPageShift;
    std::vector<uint64_t> bv(n, 0), bp(n, 0);
    std::vector<uint64_t> pv(16, 0), pp(16, 0);   // (the page rule's: each page's newest note)
    std::mt19937_64 rng(1234);
    uint64_t seq = 0;
    for (int step = 0; step < 2000; step++) {
        if (rng() % 3) {
            const uint64_t a = rng() % n, len = 1 + rng() % (rng() % 2 ? 0x300 : 0x3000);
            const uint64_t b = std::min(n, a + len);
            seq++;
            const uint64_t value = seq, part = (rng() % 8) ? seq : 0;   // (a few in place: part 0)
            note(lo0 + a, lo0 + b, value, part);
            for (uint64_t i = a; i < b; i++) bv[i] = value, bp[i] = part;
            for (uint64_t p = a >> kPageShift; p <= (b - 1) >> kPageShift; p++) pv[p] = value, pp[p] = part;
        } else {
            const uint64_t a = rng() % n, len = 1 + rng() % 0x2000, b = std::min(n, a + len);
            const Waits w = read(lo0 + a, b - a);
            // (each byte's newest write is waited for: by a part or a whole submission at least as new, as the GPU's
            // timeline finishes them in order; here parts and values are one count, as the renderer's both rise with time)
            uint64_t ev = 0, pgv = 0;
            for (uint64_t i = a; i < b; i++) {
                ev = std::max(ev, bv[i]);
                if (bv[i]) MUST(std::max(w.part, w.whole) >= bv[i]);
            }
            for (uint64_t p = a >> kPageShift; p <= (b - 1) >> kPageShift; p++) pgv = std::max(pgv, pv[p]);
            MUST(w.v >= ev);   // (the read's value: at least its bytes' newest)
            MUST(w.v <= pgv);   // (no later submission than the page rule's; a part may be older than its whole)
        }
    }
    return 0;
}
int off() {
    note(kA, kA + kSize, 5, 10);
    note(kB, kB + kSize, 7, 20);
    MUST(read(kA, kSize).part == 20);   // (the page rule: B's part on the shared page)
    return 0;
}


static int run_case(const char* c) {
    const std::pair<const char*, int (*)()> cases[] = {{"seam", seam}, {"own", own}, {"base", base}, {"full", full}, {"samepart", samepart},
                                                       {"interior", interior}, {"within", within}, {"merge", merge}, {"model", model}, {"off", off}};
    for (auto [name, f] : cases)
        if (!std::strcmp(c, name)) return f();
    return 2;
}
LS_SELF_MAIN(run_case)

TEST_CASE("each case, spans on; the model and the page rule with RX_VK_WB_SPANS=0") {
    for (const char* c : {"seam", "own", "base", "full", "samepart", "interior", "within", "merge", "model"}) {
        CAPTURE(c);
        ScopedEnv e("RX_VK_WB_SPANS", nullptr);
        CHECK(run_self(c).status == 0);
    }
    ScopedEnv off("RX_VK_WB_SPANS", "0");
    CHECK(run_self("model").status == 0);
    CHECK(run_self("off").status == 0);
}

TEST_CASE("every page note goes through wb_pages_note, its extents before the page's value") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string note = src_block(mem, "void wb_pages_note(");
    CHECK(src_count(note, "wb_edge_note(") == 3);
    src_in_order(note, {"wb_full_pages(", "wb_edge_note(", "wb_pages.set("});
    CHECK(src_count(mem, "wb_pages.set(") == 1);
}
