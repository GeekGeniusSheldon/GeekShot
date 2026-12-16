// Authored game-free fixture for gpu/vk/mode_census.h (tests/test_mode_census.py): the polygon-mode and restart-off counts
// vk_draw.cpp keeps. No Vulkan, no device, no game data: guest memory is a vector of authored indices behind a reader shaped as
// memory_read_as_submitted. One case a run, by name.
#include "mode_census.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace mode_census;

static unsigned checks;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}
static void check_line(const std::string& got, const std::string& want, const char* what) {
    if (got != want) std::fprintf(stderr, "got:  %s\nwant: %s\n", got.c_str(), want.c_str());
    check(got == want, what);
}

// ---- guest memory: authored bytes at kBase, a reader that counts its calls and can fail at an address ----
constexpr uint64_t kBase = 0x10000000ull;
struct Guest {
    std::vector<uint8_t> bytes;
    uint64_t fail_at = ~0ull;   // (a read reaching this address fails: the end of what the CPU can read)
    int reads = 0;
    uint64_t bytes_read = 0;
    bool read(uint64_t gpu, void* dst, uint64_t n) {
        reads++;
        if (gpu < kBase || gpu + n > kBase + bytes.size() || gpu + n > fail_at) return false;
        std::memcpy(dst, bytes.data() + (gpu - kBase), n);
        bytes_read += n;
        return true;
    }
    auto reader() {
        return [this](uint64_t gpu, void* dst, uint64_t n) { return read(gpu, dst, n); };
    }
};
template <class T>
static Guest guest_of(const std::vector<T>& v) {
    Guest g;
    g.bytes.resize(v.size() * sizeof(T));
    if (!v.empty()) std::memcpy(g.bytes.data(), v.data(), g.bytes.size());
    return g;
}
static IndexedDraw strip(int itype, uint32_t count, uint64_t prog = 0x1111) {
    IndexedDraw d;
    d.indexed = true, d.topo = 4, d.itype = itype, d.ibuf = kBase, d.count = count, d.prog = prog;   // (TRIANGLE_STRIP, restart off)
    return d;
}

static void case_modes() {
    check(mode_of(0) == kPoint && mode_of(1) == kLine && mode_of(2) == kFill, "NVN's POINT 0, LINE 1, FILL 2");
    check(mode_of(3) == kFill && mode_of(0xFFFFFFFFu) == kFill, "past LINE is FILL, as build_graphics and dynamic_state map it");
    for (int t = 0; t <= 10; t++)
        check(strip_or_fan(t) == (t == 2 || t == 4 || t == 5 || t == 7 || t == 9), "strips and fans by VkPrimitiveTopology");
    check(index_unit(0) == 1 && index_unit(1) == 2 && index_unit(2) == 4 && index_unit(3) == 4, "index widths as draw() binds them");
    check(all_ones(0) == 0xFFu && all_ones(1) == 0xFFFFu && all_ones(2) == 0xFFFFFFFFu && all_ones(3) == 0xFFFFFFFFu, "all-ones by width");
}

// Every draw that is not an indexed strip or fan with restart off, direct or indirect: no read, no count at all
static void case_gate() {
    int gated = 0, gated_direct = 0, gated_indirect = 0;
    Census c;
    DrawCounts* mine = c.join();
    for (int topo = 0; topo <= 10; topo++)
        for (int bits = 0; bits < 16; bits++) {
            std::vector<uint16_t> idx = {0, 1, 0xFFFF, 2};
            Guest g = guest_of(idx);
            IndexedDraw d = strip(1, 4);
            d.topo = topo, d.indexed = bits & 1, d.mesh = bits & 2, d.restart = bits & 4, d.indirect = bits & 8;
            const Totals before = c.totals();
            c.restart(*mine, d, g.reader());
            const Totals after = c.totals();
            const bool asks = restart_off_strip(d.indexed, d.mesh, topo, d.restart);
            check(asks == (d.indexed && !d.mesh && !d.restart && (topo == 2 || topo == 4 || topo == 5 || topo == 7 || topo == 9)),
                  "restart_off_strip: indexed, not mesh, restart off, a strip or fan");
            if (!asks) {
                check(g.reads == 0, "a draw that is no restart question reads nothing");
                check(std::memcmp(&before, &after, sizeof before) == 0, "and counts nothing");
                continue;
            }
            gated++;
            check(after.restart_off == before.restart_off + 1, "a restart-off strip or fan counted");
            if (d.indirect) {
                gated_indirect++;
                check(g.reads == 0, "an indirect draw's indices are not read: its range is the GPU's");
                check(after.indirect == before.indirect + 1 && after.scanned == before.scanned, "counted as not scanned (indirect)");
            } else {
                gated_direct++;
                check(g.reads == 1 && g.bytes_read == 8, "a direct one's indices read, all of them");
                check(after.scanned == before.scanned + 1 && after.all_ones == before.all_ones + 1, "scanned, 0xFFFF found");
            }
        }
    const Totals t = c.totals();
    check(gated == 10 && gated_direct == 5 && gated_indirect == 5, "five topologies, direct and indirect");
    check(t.restart_off == 10 && t.scanned == 5 && t.all_ones == 5 && t.all_ones_width[1] == 5 && t.indirect == 5 && t.unreadable == 0,
          "the totals");
}

static void case_scan16() {
    std::vector<uint16_t> idx(5000);
    for (size_t i = 0; i < idx.size(); i++) idx[i] = (uint16_t)(i * 13 % 0xFFFF);   // (every value but 0xFFFF)
    uint64_t first = 0;
    {
        Guest g = guest_of(idx);
        check(scan_indices(kBase, idx.size(), 1, g.reader(), &first) == Scan::None, "16-bit: no 0xFFFF");
        check(g.reads == 3 && g.bytes_read == 10000, "5000 indices in 4096-byte pieces: 3 reads, every byte");
    }
    for (const size_t at : {(size_t)0, (size_t)2047, (size_t)2048, (size_t)4999}) {   // (first, each side of a piece's end, last)
        std::vector<uint16_t> v = idx;
        v[at] = 0xFFFF;
        Guest g = guest_of(v);
        check(scan_indices(kBase, v.size(), 1, g.reader(), &first) == Scan::AllOnes && first == at, "16-bit: 0xFFFF found where it is");
    }
    {   // (0x00FF then 0xFF00: the bytes FF FF lie across two indices, neither of them all-ones)
        std::vector<uint16_t> v = {1, 0xFF00, 0x00FF, 2};
        Guest g = guest_of(v);
        check(scan_indices(kBase, v.size(), 1, g.reader(), &first) == Scan::None, "16-bit: FF FF across two indices is not 0xFFFF");
    }
    {   // (count drawn, not the buffer: an all-ones past the draw's count is not drawn)
        std::vector<uint16_t> v = {1, 2, 3, 0xFFFF};
        Guest g = guest_of(v);
        check(scan_indices(kBase, 3, 1, g.reader(), &first) == Scan::None && g.bytes_read == 6, "16-bit: only the count drawn");
    }
    {
        Guest g;
        check(scan_indices(kBase, 0, 1, g.reader(), &first) == Scan::None && g.reads == 0, "no indices: nothing read");
    }
}

static void case_scan8() {
    uint64_t first = 0;
    std::vector<uint8_t> v(9000);
    for (size_t i = 0; i < v.size(); i++) v[i] = (uint8_t)(i % 0xFF);   // (0 .. 0xFE)
    {
        Guest g = guest_of(v);
        check(scan_indices(kBase, v.size(), 0, g.reader(), &first) == Scan::None, "8-bit: no 0xFF");
    }
    v[8191] = 0xFF;
    Guest g = guest_of(v);
    check(scan_indices(kBase, v.size(), 0, g.reader(), &first) == Scan::AllOnes && first == 8191, "8-bit: 0xFF found");
    check(g.reads == 2, "8-bit: stops at the piece that holds it");
}

static void case_scan32() {
    uint64_t first = 0;
    {
        std::vector<uint32_t> v = {0, 0x0000FFFFu, 0xFFFFFFFEu, 0xFFFF0000u, 7};   // (16-bit all-ones in a 32-bit index is a vertex)
        Guest g = guest_of(v);
        check(scan_indices(kBase, v.size(), 2, g.reader(), &first) == Scan::None, "32-bit: 0xFFFF and near misses are vertices");
    }
    for (const int itype : {2, 3}) {   // (any type past short is drawn as 32-bit)
        std::vector<uint32_t> v(3000, 5);
        v[1024] = 0xFFFFFFFFu;
        Guest g = guest_of(v);
        check(scan_indices(kBase, v.size(), itype, g.reader(), &first) == Scan::AllOnes && first == 1024, "32-bit: 0xFFFFFFFF found");
    }
}

// All of a large draw's indices are read, however many: the one all-ones value at the very end of 2^20 is found
static void case_large() {
    std::vector<uint16_t> v(1u << 20);
    for (size_t i = 0; i < v.size(); i++) v[i] = (uint16_t)(i % 60000);
    v.back() = 0xFFFF;
    Guest g = guest_of(v);
    uint64_t first = 0;
    check(scan_indices(kBase, v.size(), 1, g.reader(), &first) == Scan::AllOnes && first == v.size() - 1, "found at the last of 2^20");
    check(g.reads == 512 && g.bytes_read == (2u << 20), "every byte read, in 512 pieces: no cap");
    Census c;
    DrawCounts* mine = c.join();
    Guest g2 = guest_of(v);
    c.restart(*mine, strip(1, (uint32_t)v.size(), 0xABCD), g2.reader());
    const Totals t = c.totals();
    check(t.scanned == 1 && t.all_ones == 1 && t.all_ones_width[1] == 1, "counted as scanned and holding it");
}

// A range the CPU cannot read, from its start or part way: not scanned, never taken as holding no all-ones value
static void case_unreadable() {
    Census c;
    DrawCounts* mine = c.join();
    std::vector<uint16_t> v(4000, 3);
    for (const uint64_t fail : {kBase, kBase + 4096 + 2}) {
        Guest g = guest_of(v);
        g.fail_at = fail;
        uint64_t first = 0;
        check(scan_indices(kBase, v.size(), 1, g.reader(), &first) == Scan::Unreadable, "a failed read: unreadable");
        Guest g2 = guest_of(v);
        g2.fail_at = fail;
        c.restart(*mine, strip(1, (uint32_t)v.size()), g2.reader());
    }
    {   // (a count past the buffer: the read past its end fails)
        Guest g = guest_of(v);
        c.restart(*mine, strip(1, 5000), g.reader());
    }
    const Totals t = c.totals();
    check(t.restart_off == 3 && t.unreadable == 3 && t.scanned == 0 && t.all_ones == 0, "three not scanned, none scanned");
}

static void case_pipelines() {
    Census c;
    int keys_asked = 0;
    for (int i = 0; i < 100; i++) c.pipeline(kFill, 0xF000 + i, 4, [&] { return keys_asked++, 0ull; });
    for (int i = 0; i < 10; i++) c.pipeline(kLine, 0x1000 + i, 4, [&, i] { return keys_asked++, 0xAA00ull + i; });
    for (int i = 0; i < 3; i++) c.pipeline(kPoint, 0x2000 + i, 0, [&, i] { return keys_asked++, 0xBB00ull + i; });
    check(keys_asked == 11, "a pipeline key worked out only for the LINE and POINT ones named (8 + 3)");
    const Totals t = c.totals();
    check(t.pipes[kFill] == 100 && t.pipes[kLine] == 10 && t.pipes[kPoint] == 3, "every pipeline counted by mode");
    const std::vector<std::string> r = c.report("at close", true);
    check(r.size() == 3, "counts, the named pipelines, restart");
    check_line(r[0],
               "vk: polygon modes (at close; NVN's, baked into each pipeline: no dynamic polygon mode): graphics pipelines built "
               "FILL 100, LINE 10, POINT 3; draws FILL 0, LINE 0, POINT 0",
               "the counts line");
    std::string want = "vk: polygon modes (at close): the first pipelines (program/pipeline key/topology) LINE:";
    char b[64];
    for (int i = 0; i < 8; i++) snprintf(b, sizeof b, " %016llx/%016llx/4", 0x1000ull + i, 0xAA00ull + i), want += b;
    want += "; POINT:";
    for (int i = 0; i < 3; i++) snprintf(b, sizeof b, " %016llx/%016llx/0", 0x2000ull + i, 0xBB00ull + i), want += b;
    want += "; the first programs drawn LINE: none; POINT: none";
    check_line(r[1], want, "the first LINE and POINT pipelines, 8 at most");
}

// Draws counted on four threads at once, each its own counts: the sums are exact
static void case_threads() {
    Census c;
    constexpr int kThreads = 4, kDraws = 200000;
    std::vector<std::thread> ts;
    for (int t = 0; t < kThreads; t++)
        ts.emplace_back([&c, t] {
            DrawCounts* mine = c.join();
            for (int i = 0; i < kDraws; i++) {
                const int mode = i % 100 == 0 ? kLine : i % 1000 == 1 ? kPoint : kFill;
                c.draw(*mine, mode, 0x3000 + (uint64_t)(t * 4 + i % 3));
            }
        });
    for (std::thread& t : ts) t.join();
    const Totals t = c.totals();
    check(t.draws[kLine] == kThreads * kDraws / 100, "LINE draws, every one");
    check(t.draws[kPoint] == kThreads * kDraws / 1000, "POINT draws, every one");
    check(t.draws[kFill] == (int64_t)kThreads * kDraws - t.draws[kLine] - t.draws[kPoint], "FILL draws, every one");
    const std::vector<std::string> r = c.report("at present 600", false);
    check(r.size() == 3, "counts, the named programs, restart");
    check(r[0].find("set per draw: dynamic polygon mode") != std::string::npos, "a dynamic device's wording");
    check(r[1].find("the first programs drawn LINE:") != std::string::npos, "programs drawn LINE named");
    const size_t at = r[1].find("drawn LINE:"), end = r[1].find("; POINT:", at);
    int named = 0;
    for (size_t p = r[1].find(" 0000", at); p != std::string::npos && p < end; p = r[1].find(" 0000", p + 1)) named++;
    check(named == 8, "eight distinct programs drawn LINE named, no repeat");
}

static void case_report() {
    Census c;
    const std::vector<std::string> zero = c.report("at present 120", true);
    check(zero.size() == 2, "nothing to name: the two count lines alone");
    check_line(zero[0],
               "vk: polygon modes (at present 120; NVN's, baked into each pipeline: no dynamic polygon mode): graphics pipelines "
               "built FILL 0, LINE 0, POINT 0; draws FILL 0, LINE 0, POINT 0",
               "zero counts, polygon modes");
    check_line(zero[1],
               "vk: primitive restart off (at present 120): 0 indexed strip or fan draws; 0 scanned on the CPU, 0 holding the "
               "all-ones index (8-bit 0, 16-bit 0, 32-bit 0); not scanned: 0 indirect (their indices are read on the GPU), 0 "
               "unreadable on the CPU",
               "zero counts, restart");
    DrawCounts* mine = c.join();
    std::vector<uint8_t> b8 = {1, 0xFF, 2};
    std::vector<uint32_t> b32 = {0xFFFFFFFFu, 4};
    std::vector<uint16_t> b16 = {9, 8, 7};
    Guest g8 = guest_of(b8), g32 = guest_of(b32), g16 = guest_of(b16);
    IndexedDraw d8 = strip(0, 3, 0xA8), d32 = strip(2, 2, 0xA32), d16 = strip(1, 3, 0xA16);
    d8.topo = 5, d32.topo = 2;
    c.restart(*mine, d8, g8.reader());
    c.restart(*mine, d32, g32.reader());
    c.restart(*mine, d16, g16.reader());
    IndexedDraw ind = strip(1, 100);
    ind.indirect = true;
    c.restart(*mine, ind, g16.reader());
    c.draw(*mine, kFill, 1);
    const std::vector<std::string> r = c.report("at close", true);
    check(r.size() == 3, "no LINE or POINT: counts, restart, the hits");
    check_line(r[1],
               "vk: primitive restart off (at close): 4 indexed strip or fan draws; 3 scanned on the CPU, 2 holding the all-ones "
               "index (8-bit 1, 16-bit 0, 32-bit 1); not scanned: 1 indirect (their indices are read on the GPU), 0 unreadable on the CPU",
               "restart counts");
    check_line(r[2],
               "vk: primitive restart off (at close): the first draws holding the all-ones index (program/topology/index bits/count/first "
               "at): 00000000000000a8/5/8/3/1 0000000000000a32/2/32/2/0",
               "the hits named");
}

int main(int argc, char** argv) {
    const std::string which = argc > 1 ? argv[1] : "";
    struct Case {
        const char* name;
        void (*run)();
    } cases[] = {{"modes", case_modes},         {"gate", case_gate},           {"scan16", case_scan16},
                 {"scan8", case_scan8},         {"scan32", case_scan32},       {"large", case_large},
                 {"unreadable", case_unreadable}, {"pipelines", case_pipelines}, {"threads", case_threads},
                 {"report", case_report}};
    for (const Case& c : cases)
        if (which == c.name) {
            c.run();
            std::printf("ok %s (%u checks)\n", c.name, checks);
            return 0;
        }
    std::fprintf(stderr, "no case %s\n", which.c_str());
    return 2;
}
