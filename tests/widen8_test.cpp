// (longshot, Widen8) gpu/vk/widen8.h and the shader's own code (gpu/vk/shaders/widen8_pair.glsl, compiled here as C++) on the CPU,
// against NVN's 8-bit indices (restart on: 0xFF a restart; off: vertex 255) and MoltenVK's widening (MVKCmdDraw.mm
// convertUint8IndexBuffer: its kernel convertUint8Indices, 0xFF to 0xFFFF whatever the draw's state, Metal restarting there on its
// public build; and the private build's convertUint8IndicesRaw), modelled from their source:
// - every 8-bit value zero-extended, at_draw(); the shader's words and census for every count from 1 to 300 and larger ones, at every
//   byte of a window's first word, the windows' reads inside their range and its writes inside dst_bytes(n);
// - primitive restart on and off (0xFF wherever it falls), base vertex and first index: the vertices a restart-off draw fetches from
//   LS's widened indices equal NVN's, for direct draws and for indirect records (first index, count, vertex offset); MoltenVK's own
//   differ; a restart-on draw, bound 8-bit, gets NVN's from MoltenVK's widening;
// - widen8::Table: the pass instance, the binding, the draws between that may write memory;
// - buffers updated after the widening: a timeline of CPU writes before the submit, GPU writes (a dispatch: the pass ends), memory-
//   writing draws in a pass, new passes and draws with restart on and off, some bound elsewhere than the pool in place: every draw's
//   fetched vertices compared with NVN's (index8_raw on) or MoltenVK's widening at the draw (index8_raw off).
#include "../gpu/vk/widen8.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0, checks = 0;
#define CHECK(c, ...)                                                                                                                 \
    do {                                                                                                                              \
        checks++;                                                                                                                     \
        if (!(c)) {                                                                                                                   \
            failures++;                                                                                                               \
            if (failures <= 30) {                                                                                                     \
                std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                      \
                std::printf(__VA_ARGS__);                                                                                             \
                std::printf("\n");                                                                                                    \
            }                                                                                                                         \
        }                                                                                                                             \
    } while (0)

// ---- the shader's own code, compiled as C++ ----
namespace shader {
using uint = uint32_t;
struct Binding {   // (a storage buffer as the shader sees it: words from a window's start, every access checked against its range)
    uint8_t* base = nullptr;
    uint64_t range = 0;
    bool writable = false, bad = false;
    uint64_t most = 0;   // (the highest byte written, +1)
};
struct Ref {
    Binding* b;
    uint32_t i;
    bool ok() const { return (uint64_t)i * 4 + 4 <= b->range; }
    operator uint32_t() const {
        if (!ok()) {
            b->bad = true;
            return 0xDEADBEEFu;
        }
        uint32_t v;
        std::memcpy(&v, b->base + (uint64_t)i * 4, 4);
        return v;
    }
    Ref& operator=(uint32_t v) {
        if (!ok() || !b->writable) {
            b->bad = true;
            return *this;
        }
        std::memcpy(b->base + (uint64_t)i * 4, &v, 4);
        if ((uint64_t)i * 4 + 4 > b->most) b->most = (uint64_t)i * 4 + 4;
        return *this;
    }
};
struct Words {
    Binding b;
    Ref operator[](uint32_t i) { return Ref{&b, i}; }
};
Words src_words, dst_words, census_words;
widen8::Push pc;
uint atomicAdd(Ref r, uint v) {   // (one invocation at a time here)
    const uint old = r;
    r = old + v;
    return old;
}
#include "../gpu/vk/shaders/widen8_pair.glsl"
}   // namespace shader

namespace {

// ---- MoltenVK's widening (convertUint8Indices / convertUint8IndicesRaw), from its source; NVN's and Metal's fetch ----
uint16_t mvk_kernel(uint8_t idx, bool raw) { return raw ? idx : idx == 0xFF ? 0xFFFF : idx; }
/// NVN's vertex for an 8-bit index: restart on and 0xFF, a restart (-1); else the index plus the vertex offset
int64_t nvn_vertex(uint8_t v, bool restart, int32_t vo) { return restart && v == 0xFF ? -1 : (int64_t)v + vo; }
/// Metal's vertex for a 16-bit index: a restart at 0xFFFF where its restart is on (the public build: always), else the index plus offset
int64_t metal_vertex(uint16_t x, bool metal_restart, int32_t vo) { return metal_restart && x == 0xFFFF ? -1 : (int64_t)x + vo; }

uint32_t rng_state = 0x9E3779B9u;
uint32_t rng() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}

/// One dispatch of the shader as widen8_before_pass records it: n indices at byte `at` of buf (a window from `at` aligned down to
/// `align`, its range whole words) into dst (dst_bytes(n) bound), zero-extended, its 0xFF added to census[0] (kCensusWords bound).
/// False: an access outside the bindings
bool dispatch(const std::vector<uint8_t>& buf, uint64_t at, uint32_t n, uint64_t align, uint8_t* dst, uint32_t* census) {
    const uint64_t base = at & ~(align - 1);
    const uint64_t range = ((at - base + n) + 3) & ~3ull;
    std::vector<uint8_t> window(range, 0);
    for (uint64_t i = 0; i < range && base + i < buf.size(); i++) window[i] = buf[base + i];
    shader::src_words.b = {window.data(), range, false, false, 0};
    shader::dst_words.b = {dst, widen8::dst_bytes(n), true, false, 0};
    shader::census_words.b = {reinterpret_cast<uint8_t*>(census), 4 * widen8::kCensusWords, true, false, 0};
    shader::pc = {(uint32_t)(at - base), n};
    for (uint32_t t = 0; t < widen8::groups(n) * widen8::kGroup; t++) shader::widen8_pair(t);
    return !shader::src_words.b.bad && !shader::dst_words.b.bad && !shader::census_words.b.bad &&
           shader::dst_words.b.most <= widen8::dst_bytes(n);
}
/// The GPU's run of the shader over n indices at byte `at` of a buffer: the 16-bit indices it leaves, and whether every access stayed
/// inside its bindings (and an odd count's last high half is 0)
std::vector<uint16_t> gpu_widen(const std::vector<uint8_t>& buf, uint64_t at, uint32_t n, uint64_t align, bool* ok,
                                uint32_t* census = nullptr) {
    uint32_t scratch[widen8::kCensusWords] = {};
    std::vector<uint8_t> out(widen8::dst_bytes(n) + 64, 0xCD);
    *ok = dispatch(buf, at, n, align, out.data(), census ? census : scratch) && out[widen8::dst_bytes(n)] == 0xCD;
    std::vector<uint16_t> r(n);
    for (uint32_t k = 0; k < n; k++) std::memcpy(&r[k], out.data() + 2 * k, 2);
    if (n % 2) {   // (an odd count's last word: its high half 0)
        uint16_t hi;
        std::memcpy(&hi, out.data() + 2 * n, 2);
        if (hi != 0) *ok = false;
    }
    return r;
}

void values() {
    for (int v = 0; v < 256; v++) {
        // (zero-extended: a restart-off draw fetches NVN's vertex on the public build (Metal restarting at 0xFFFF) and on the private one
        // (Metal's enable the draw's: off))
        for (bool priv : {false, true})
            CHECK(metal_vertex((uint16_t)v, !priv, 7) == nvn_vertex((uint8_t)v, false, 7),
                  "value %d, private API %d: zero-extended is not NVN's vertex with restart off", v, (int)priv);
        CHECK((uint16_t)v == mvk_kernel((uint8_t)v, true), "value %d: zero-extended is not convertUint8IndicesRaw's", v);
        // (restart on: bound 8-bit, MoltenVK's public widening and Metal's restart give NVN's vertex)
        CHECK(metal_vertex(mvk_kernel((uint8_t)v, false), true, 7) == nvn_vertex((uint8_t)v, true, 7),
              "restart on, value %d: MoltenVK's widening is not NVN's", v);
    }
    CHECK(metal_vertex(mvk_kernel(0xFF, false), true, 7) != nvn_vertex(0xFF, false, 7),
          "MoltenVK's public widening of 0xFF with restart off is a restart, NVN's vertex 255 (the finding)");
    CHECK(widen8::at_draw(true, false, false) && !widen8::at_draw(true, false, true) && !widen8::at_draw(true, true, false) &&
              !widen8::at_draw(false, false, false),
          "at_draw: a restart-off draw no range serves, index8_raw on");
    CHECK(widen8::dst_bytes(1) == 4 && widen8::dst_bytes(2) == 4 && widen8::dst_bytes(3) == 8 && widen8::dst_bytes(6) == 12, "dst_bytes");
    CHECK(widen8::groups(1) == 1 && widen8::groups(128) == 1 && widen8::groups(129) == 2 && widen8::groups(1u << 20) == 8192, "groups");
}

void shader_words() {
    const uint64_t aligns[] = {4, 16, 64, 256};
    std::vector<uint32_t> counts;
    for (uint32_t n = 1; n <= 300; n++) counts.push_back(n);
    for (uint32_t n : {511u, 512u, 513u, 4095u, 4097u, 65539u, 1u << 20}) counts.push_back(n);
    for (uint32_t n : counts)
        for (uint64_t align : aligns) {
            const uint64_t shifts[] = {0, 1, 2, 3, 5, 7, align - 1};
            for (uint64_t shift : shifts) {
                if (n > 4097 && (align != 16 || shift > 3)) continue;   // (the large counts once a shift)
                const uint64_t at = 4096 + shift;
                std::vector<uint8_t> buf(at + n + 8192);
                for (auto& b : buf) b = (uint8_t)rng();
                for (uint32_t k = 0; k < n; k += 7) buf[at + k] = 0xFF;   // (0xFF throughout, the first and last too)
                buf[at + n - 1] = 0xFF;
                uint32_t ff = 0;
                for (uint32_t k = 0; k < n; k++) ff += buf[at + k] == 0xFF;
                bool ok = false;
                uint32_t census[widen8::kCensusWords] = {};
                const std::vector<uint16_t> w = gpu_widen(buf, at, n, align, &ok, census);
                CHECK(ok, "n %u align %llu shift %llu: an access outside the bindings", n, (unsigned long long)align,
                      (unsigned long long)shift);
                bool same = true;
                for (uint32_t k = 0; k < n && same; k++) same = w[k] == buf[at + k];
                CHECK(same, "n %u align %llu shift %llu: not zero-extended", n, (unsigned long long)align, (unsigned long long)shift);
                CHECK(census[0] == ff, "n %u: census %u, the range holds %u 0xFF", n, census[0], ff);
            }
        }
}

/// The vertices a draw fetches from 16-bit indices: idx[first + i] for i < count, a restart (16-bit 0xFFFF, Metal's on the public build)
/// as -1, the rest plus vertexOffset
std::vector<int64_t> fetched(const std::vector<uint16_t>& idx, uint32_t first, uint32_t count, int32_t vertex_offset) {
    std::vector<int64_t> v;
    for (uint32_t i = 0; i < count; i++) {
        const uint16_t x = first + i < idx.size() ? idx[first + i] : 0xBEEF;   // (past the buffer: as the model reads nothing there)
        v.push_back(metal_vertex(x, true, vertex_offset));
    }
    return v;
}
/// NVN's vertices for the same draw from its 8-bit indices at `at`
std::vector<int64_t> nvn_fetched(const std::vector<uint8_t>& bytes, uint64_t at, uint32_t first, uint32_t count, int32_t vertex_offset,
                                 bool restart) {
    std::vector<int64_t> v;
    for (uint32_t i = 0; i < count; i++) v.push_back(nvn_vertex(bytes[at + first + i], restart, vertex_offset));
    return v;
}
/// MoltenVK's own widening of n indices at `at` (a draw bound 8-bit)
std::vector<uint16_t> mvk_widen(const std::vector<uint8_t>& bytes, uint64_t at, uint32_t n) {
    std::vector<uint16_t> w(n);
    for (uint32_t k = 0; k < n; k++) w[k] = mvk_kernel(bytes[at + k], false);
    return w;
}

void draws() {
    // (a pool buffer of 64 KiB, a draw's binding at its offset: MoltenVK widens the bound size (direct: the draw's count, bound with its
    // size) or to the buffer's end (indirect, no size), into a temporary, and draws temporary[firstIndex + i]; LS widens a restart-off
    // draw's same bytes zero-extended and the draw binds them at offset 0 with the same firstIndex; a restart-on draw binds its 8-bit
    // indices)
    std::vector<uint8_t> pool(65536);
    int differs = 0;
    for (int round = 0; round < 400; round++) {
        for (auto& b : pool) b = (uint8_t)(rng() % 7 == 0 ? 0xFF : rng());
        const uint64_t offset = rng() % 60000;
        // direct: firstIndex 0 (draw() records 0; the game's offset is in the bound address), base vertex the draw's
        const uint32_t count = 1 + rng() % 4000;
        if (offset + count > pool.size()) continue;
        const int32_t base_vertex = (int32_t)(rng() % 100000) - 50000;
        const bool restart = rng() % 2 == 0;
        const std::vector<uint16_t> mvk = mvk_widen(pool, offset, count);
        const std::vector<int64_t> nvn = nvn_fetched(pool, offset, 0, count, base_vertex, restart);
        if (restart) {
            CHECK(fetched(mvk, 0, count, base_vertex) == nvn, "restart on: MoltenVK's widening is NVN's");
        } else {
            bool ok = false;
            const std::vector<uint16_t> ls = gpu_widen(pool, offset, count, 16, &ok);
            CHECK(ok && fetched(ls, 0, count, base_vertex) == nvn, "direct draw at %llu, count %u, base vertex %d: not NVN's vertices",
                  (unsigned long long)offset, count, base_vertex);
            differs += fetched(mvk, 0, count, base_vertex) != nvn;   // (MoltenVK's own widening: other vertices where restart is off)
        }
        // indirect: records with their own first index, count and vertex offset over the extent to the buffer's end
        const uint32_t extent = (uint32_t)(pool.size() - offset);
        const bool irestart = rng() % 2 == 0;
        bool ok = true;
        const std::vector<uint16_t> all = irestart ? mvk_widen(pool, offset, extent) : gpu_widen(pool, offset, extent, 16, &ok);
        CHECK(ok, "indirect extent %u: an access outside the bindings", extent);
        for (int r = 0; r < 8; r++) {
            const uint32_t first = rng() % extent, n = 1 + rng() % std::min<uint32_t>(3000, extent - first);
            const int32_t vo = (int32_t)(rng() % 2000) - 1000;
            CHECK(fetched(all, first, n, vo) == nvn_fetched(pool, offset, first, n, vo, irestart),
                  "indirect record first %u count %u offset %d restart %d", first, n, vo, (int)irestart);
        }
    }
    CHECK(differs > 0, "MoltenVK's widening draws NVN's vertices in every round: the restart-off draws met no 0xFF");
    // (a strip: restart on, bound 8-bit, the 0xFF positions restarts wherever they are; off, widened by LS, vertex 255)
    std::vector<uint8_t> strip = {0, 1, 2, 3, 0xFF, 4, 5, 6, 0xFF, 0xFF, 7, 8, 9, 0xFF};
    std::vector<int64_t> want = {10, 11, 12, 13, -1, 14, 15, 16, -1, -1, 17, 18, 19, -1};
    CHECK(fetched(mvk_widen(strip, 0, (uint32_t)strip.size()), 0, (uint32_t)strip.size(), 10) == want, "a strip's restarts");
    bool ok = false;
    const std::vector<uint16_t> z = gpu_widen(strip, 0, (uint32_t)strip.size(), 4, &ok);
    want = {10, 11, 12, 13, 265, 14, 15, 16, 265, 265, 17, 18, 19, 265};
    CHECK(ok && fetched(z, 0, (uint32_t)strip.size(), 10) == want, "a strip with restart off: vertex 255");
}

void table() {
    widen8::Table t;
    CHECK(!t.live(1, 7) && !t.find(1, 7, 0x1000, 6, false, 5, 64), "an empty table finds nothing");
    t.begin(3, 7);
    CHECK(!t.live(3, 7), "a table without ranges is not live");
    t.ranges.push_back({0x1000, 6, false, 5, 64, 9, 512});
    t.ranges.push_back({0x2000, 777, true, 5, 4096, 9, 2048});
    CHECK(t.live(3, 7) && !t.live(4, 7) && !t.live(3, 8), "live: its pass instance and command buffer only");
    const widen8::Range* r = t.find(3, 7, 0x1000, 6, false, 5, 64);
    CHECK(r && r->dst_buffer == 9 && r->dst_offset == 512, "a direct draw finds its range");
    CHECK(!t.find(4, 7, 0x1000, 6, false, 5, 64), "another pass instance does not");
    CHECK(!t.find(3, 8, 0x1000, 6, false, 5, 64), "another command buffer does not");
    CHECK(!t.find(3, 7, 0x1000, 7, false, 5, 64), "another count does not");
    CHECK(!t.find(3, 7, 0x1000, 6, false, 6, 64) && !t.find(3, 7, 0x1000, 6, false, 5, 128), "another binding does not");
    CHECK(!t.find(3, 7, 0x1000, 6, true, 5, 64), "an indirect draw at a direct draw's range does not");
    const widen8::Range* ri = t.find(3, 7, 0x2000, 0, true, 5, 4096);
    CHECK(ri && ri->dst_offset == 2048 && ri->count == 777, "an indirect draw finds its extent");
    t.drawn(true);   // (a first draw that may write memory: it may still use its own range)
    CHECK(t.find(3, 7, 0x1000, 6, false, 5, 64), "a draw's own memory writes do not stop its own range");
    t.drawn(false);   // (the next draw: the one before it may write memory)
    CHECK(!t.find(3, 7, 0x1000, 6, false, 5, 64) && !t.find(3, 7, 0x2000, 0, true, 5, 4096), "after a memory-writing draw: none");
    t.drawn(false);
    CHECK(!t.find(3, 7, 0x1000, 6, false, 5, 64), "and none for the rest of the pass");
    t.begin(4, 7);
    CHECK(!t.live(4, 7) && t.ranges.empty() && !t.writes && !t.last_writes, "begin: a new pass instance starts empty");
    t.ranges.push_back({0x1000, 6, false, 5, 64, 9, 16});
    t.drawn(false), t.drawn(false), t.drawn(false);
    CHECK(t.find(4, 7, 0x1000, 6, false, 5, 64), "draws that write no memory keep the ranges");
}

/// Buffers updated after the widening: one guest buffer and a scripted command stream, LS as vk_draw.cpp records it. A restart-off
/// 8-bit draw no range of the open pass serves asks for its own (index8_raw on: widen8_before_draw, its pass ended and begun again for
/// it), widened zero-extended from its own binding from the guest bytes the GPU has at the new pass's start, after the full barrier
/// (widen8_before_pass); a restart-off draw binds a range only through Table::find, else its 8-bit indices, which MoltenVK widens at the
/// draw (0xFF to 0xFFFF, Metal restarting there); a restart-on draw binds its 8-bit indices. Every draw must fetch NVN's vertices
/// (index8_raw on), or MoltenVK's widening at the draw (off)
struct Event {
    enum Kind { Pass, Draw8, DrawWrites, GpuWrite, CpuWrite } kind;
    uint64_t at = 0;
    uint32_t n = 0;
    uint8_t value = 0;
    bool restart = false;     // (Draw8: the draw's primitive restart)
    bool elsewhere = false;   // (Draw8: bound elsewhere than the pool in place, a gathered extent or a mirror: another binding)
};
struct Seen {
    int at_draw = 0, split = 0;   // (restart-off draws bound from a range widened at the draw; passes ended for one)
};
void timeline_run(bool raw, Seen& seen) {
    for (int round = 0; round < 300; round++) {
        std::vector<uint8_t> guest(4096);
        for (auto& b : guest) b = (uint8_t)(rng() % 5 == 0 ? 0xFF : rng());
        std::vector<Event> ev;
        const uint64_t ranges[3][2] = {{64, 6}, {640, 30}, {2000, 9}};
        for (int i = 0; i < 40; i++) {
            const int k = rng() % 10;
            const auto& rg = ranges[rng() % 3];
            if (k == 0) ev.push_back({Event::Pass});
            else if (k == 1) ev.push_back({Event::DrawWrites, rg[0], (uint32_t)rg[1], (uint8_t)rng()});
            else if (k == 2) ev.push_back({Event::GpuWrite, rg[0] + rng() % rg[1], 1, (uint8_t)rng()});
            else if (k == 3) ev.push_back({Event::CpuWrite, rg[0] + rng() % rg[1], 1, (uint8_t)rng()});
            else ev.push_back({Event::Draw8, rg[0], (uint32_t)rg[1], 0, rng() % 2 == 0, rng() % 8 == 0});
        }
        // (the CPU's writes land before the submit: every model reads them; a GPU write is a dispatch or copy, which ends LS's pass; a
        // draw that writes memory writes its range, ordered for later passes by a barrier and, inside one, as the API leaves it)
        std::vector<uint8_t> g = guest;
        for (const Event& e : ev)
            if (e.kind == Event::CpuWrite) g[e.at] = e.value;
        std::vector<std::vector<int64_t>> out_ref, out_ls;
        widen8::Table t;
        uint64_t serial = 0;
        bool open = false;
        std::vector<std::vector<uint16_t>> arena;   // (by slot: what Range::dst_offset gives)
        struct Ask {
            uint64_t serial = 0, at = 0, src = 0;
            uint32_t n = 0;
        } ask;
        const auto src_of = [](const Event& e) -> uint64_t { return e.elsewhere ? 6 : 5; };
        const auto begin_pass = [&]() {   // (widen8_before_pass: the range of the draw that asked for this pass, from the GPU's bytes now)
            t.begin(++serial, 1);
            if (ask.serial == serial) {
                bool ok = false;
                arena.push_back(gpu_widen(g, ask.at, ask.n, 4, &ok));
                CHECK(ok, "round %d: a widening outside its bindings", round);
                t.ranges.push_back({ask.at, ask.n, false, ask.src, ask.at, 9, arena.size() - 1});
            }
            ask = {};
            open = true;
        };
        for (const Event& e : ev) {
            if (e.kind == Event::Pass || e.kind == Event::GpuWrite) {
                open = false;
                if (e.kind == Event::GpuWrite) g[e.at] = e.value;
                continue;
            }
            if (e.kind == Event::CpuWrite) continue;
            if (e.kind == Event::Draw8) {   // (widen8_before_draw: before begin_pass)
                const bool served = open && !t.last_writes && t.find(serial, 1, e.at, e.n, false, src_of(e), e.at);
                if (widen8::at_draw(raw, e.restart, served)) {
                    if (open) open = false, seen.split++;
                    ask = {serial + 1, e.at, src_of(e), e.n};
                }
            }
            if (!open) begin_pass();
            if (e.kind == Event::DrawWrites) {
                t.drawn(true);
                for (uint32_t k = 0; k < e.n; k++) g[e.at + k] = (uint8_t)(e.value + k);
                continue;
            }
            t.drawn(false);
            std::vector<int64_t> ref;
            for (uint32_t k = 0; k < e.n; k++)
                ref.push_back(raw ? nvn_vertex(g[e.at + k], e.restart, 3) : metal_vertex(mvk_kernel(g[e.at + k], false), true, 3));
            out_ref.push_back(ref);
            // (widen8_range: a restart-off draw with index8_raw on, through Table::find)
            const widen8::Range* r = raw && !e.restart ? t.find(serial, 1, e.at, e.n, false, src_of(e), e.at) : nullptr;
            std::vector<uint16_t> l(e.n);
            if (r) {
                l = arena[r->dst_offset];
                seen.at_draw++;
            } else {
                l = mvk_widen(g, e.at, e.n);   // (bound 8-bit: MoltenVK widens it)
            }
            out_ls.push_back(fetched(l, 0, e.n, 3));
        }
        CHECK(out_ref == out_ls, "round %d (index8_raw %d): a draw fetched other vertices than %s", round, (int)raw,
              raw ? "NVN's" : "MoltenVK's widening at the draw gives");
    }
}
void timeline() {
    Seen on, off;
    timeline_run(true, on);     // (index8_raw on: the default on MoltenVK)
    timeline_run(false, off);   // (index8_raw off: MoltenVK's values, as before)
    CHECK(on.at_draw > 0 && on.split > 0, "index8_raw on: restart-off draws widened at the draw %d (%d passes ended)", on.at_draw, on.split);
    CHECK(off.at_draw == 0 && off.split == 0, "index8_raw off: none widened at the draw");
}

} // namespace

int main() {
    values();
    shader_words();
    draws();
    table();
    timeline();
    std::printf("widen8: %d checks, %d failures\n", checks, failures);
    if (failures) return 1;
    std::printf("ALL PASS\n");
    return 0;
}
