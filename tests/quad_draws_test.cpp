// (longshot, IndirectQuads) gpu/vk/quad_draws.h on the CPU: the two triangles a quad becomes, on a device that provokes the last
// vertex and, rotated, on one that provokes the first (Apple without VK_EXT_provoking_vertex). Both forms must be the same triangles
// (the same corners, the same edges, the same split along c0-c2), each with the same winding, and each provoking the same corner on
// its device. Then an indirect quad draw: the GPU path's own shader code (shaders/quad_draws_record.glsl, the C it shares with
// quad_draws.comp) run thread by thread through the windows quad_draws.h plans, as vk_draw.cpp quad_rewrite binds them, for indexed
// (8-, 16-, 32-bit) and non-indexed records, every phase of firstIndex, counts from 0 to past maxDrawCount and none, strides, offsets,
// alignments, ranges and group limits that split the dispatches: what each record draws (its vertices in order, its instances) must be
// what the direct path draws for the same record (quad_draws::triangles), the records past the count all zero and never read, quads
// past the index extent or the pattern counted in the census, every access inside its window. tests/test_quad_draws.py runs it.
#include "../gpu/vk/quad_draws.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
int failures = 0;
long long checks = 0;
void expect(bool ok, const std::string& what) {
    ++checks;
    if (!ok && ++failures <= 20) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

/// Twice the signed area of corners a, b, c of a quad laid out counter-clockwise (any convex quad: the sign is the winding)
long long winding(uint32_t a, uint32_t b, uint32_t c) {
    static const long long x[4] = {0, 5, 4, -1}, y[4] = {0, -1, 4, 3};
    return (x[b] - x[a]) * (y[c] - y[a]) - (x[c] - x[a]) * (y[b] - y[a]);
}

void pattern_checks() {
    const uint32_t* last = quad_draws::corners(false);
    const uint32_t* first = quad_draws::corners(true);
    expect(last == quad_draws::kLastVertex && first == quad_draws::kFirstVertex, "corners: the two forms");
    // the triangles LS has always drawn: {c0, c1, c2}, {c0, c2, c3}
    const uint32_t drawn[6] = {0, 1, 2, 0, 2, 3};
    expect(std::equal(last, last + 6, drawn), "the last-vertex form is {0,1,2, 0,2,3}");
    for (uint32_t t = 0; t < 2; t++) {
        const std::string tri = "triangle " + std::to_string(t);
        std::array<uint32_t, 3> a{last[3 * t], last[3 * t + 1], last[3 * t + 2]}, b{first[3 * t], first[3 * t + 1], first[3 * t + 2]};
        // the same corners, and a rotation of the same order (so the same edges and winding)
        bool rotation = false;
        for (uint32_t r = 0; r < 3; r++) rotation |= a[0] == b[r] && a[1] == b[(r + 1) % 3] && a[2] == b[(r + 2) % 3];
        expect(rotation, tri + ": the rotated triangle is a rotation of the drawn one");
        expect(winding(a[0], a[1], a[2]) > 0 && winding(b[0], b[1], b[2]) > 0, tri + ": both keep the quad's winding");
        expect(quad_draws::provoking(first, t, true) == quad_draws::provoking(last, t, false),
               tri + ": the rotated form, first vertex provoking, provokes the corner the drawn form does with the last");
        for (uint32_t k = 0; k < 3; k++) expect(a[k] < 4 && b[k] < 4, tri + ": corners of the quad");
    }
    expect(quad_draws::provoking(last, 0, false) == 2 && quad_draws::provoking(last, 1, false) == 3,
           "the drawn triangles provoke c2 and c3 under the last-vertex convention");
    // the gate: Apple only, and only where the device provokes the first vertex
    expect(quad_draws::rotated(true, false) && !quad_draws::rotated(true, true) && !quad_draws::rotated(false, false) &&
           !quad_draws::rotated(false, true), "rotated: Apple without the extension only");
}

void triangle_checks() {
    // a direct draw's indices: first + 4q + corner, every corner of every quad; 3 vertices past the last whole quad are never read
    for (bool rotate : {false, true})
        for (uint32_t quads : {0u, 1u, 2u, 7u, 1000u}) {
            const uint32_t* c = quad_draws::corners(rotate);
            const uint32_t first = 0xFFFFFF00u;   // (wraps: the 32-bit sum, as the vertex index is)
            std::vector<uint32_t> out(6 * (size_t)quads + 1, 0xA5A5A5A5u);
            uint32_t most = 0;
            quad_draws::triangles(quads, c, [&](uint32_t i) { most = std::max(most, i + 1); return first + i; }, out.data());
            bool ok = out[6 * (size_t)quads] == 0xA5A5A5A5u && most <= 4 * quads;
            for (uint32_t q = 0; q < quads; q++)
                for (uint32_t k = 0; k < 6; k++) ok &= out[6 * (size_t)q + k] == first + 4 * q + c[k];
            expect(ok, "triangles: " + std::to_string(quads) + " quads" + (rotate ? " rotated" : ""));
        }
}
}   // namespace

// ---- the shader's own code (shaders/quad_draws_record.glsl), compiled as C++ ----
namespace shader {
using uint = uint32_t;
struct Binding {   // (a storage buffer as the shader sees it: words from a window's start, every access checked against its range)
    uint8_t* base = nullptr;
    uint64_t range = 0;
    bool writable = false;
    std::vector<uint64_t>* reads = nullptr;   // (byte offsets read, from the window's start)
    bool bad = false;
};
struct Ref {
    Binding* b;
    uint32_t i;
    bool ok() const { return (uint64_t)i * 4 + 4 <= b->range; }
    uint32_t get() const {
        if (!ok()) {
            b->bad = true;
            return 0xDEADBEEFu;
        }
        if (b->reads) b->reads->push_back((uint64_t)i * 4);
        uint32_t v;
        std::memcpy(&v, b->base + (uint64_t)i * 4, 4);
        return v;
    }
    operator uint32_t() const { return get(); }
    Ref& operator=(uint32_t v) {
        if (!ok() || !b->writable) {
            b->bad = true;
            return *this;
        }
        std::memcpy(b->base + (uint64_t)i * 4, &v, 4);
        return *this;
    }
    Ref& operator=(const Ref& o) { return *this = o.get(); }
};
struct Words {
    Binding b;
    Ref operator[](uint32_t i) { return Ref{&b, i}; }
};
Words src_words, count_words, dst_words, state_words, census_words;
quad_draws::Push pc;
uint min(uint a, uint b) { return a < b ? a : b; }
uint max(uint a, uint b) { return a > b ? a : b; }
int bitCount(uint v) { return __builtin_popcount(v); }
// (one thread at a time: the GPU's atomics, in the order the CPU runs the threads)
uint atomicAdd(Ref r, uint v) { const uint o = r.get(); r = o + v; return o; }
uint atomicOr(Ref r, uint v) { const uint o = r.get(); r = o | v; return o; }
uint atomicMin(Ref r, uint v) { const uint o = r.get(); r = min(o, v); return o; }
uint atomicMax(Ref r, uint v) { const uint o = r.get(); r = max(o, v); return o; }
#include "../gpu/vk/shaders/quad_draws_record.glsl"
}   // namespace shader

namespace {
uint32_t rng_state = 0x9E3779B9u;
uint32_t rnd() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}
void put(std::vector<uint8_t>& b, uint64_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
uint32_t get(const std::vector<uint8_t>& b, uint64_t at) {
    uint32_t v;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

/// One indirect quad draw as the GPU sees it: the game's records (and count, and indices), the device's limits
struct Draw {
    bool indexed = false, has_count = false, rotate = false;
    uint32_t unit = 2, stride = 20, max_draws = 1, count = 0, pattern_quads = 16;
    uint64_t src_at = 0, count_at = 0, index_at = 0, index_bytes = 0, align = 16, max_range = 1ull << 32;
    uint32_t max_groups_x = 1u << 30, max_groups_y = 1u << 30;   // (MoltenVK's maxComputeWorkGroupCount)
    std::vector<uint8_t> game, count_buf, indices;
};
struct Result {
    std::vector<uint8_t> records;   // (maxDrawCount records, 20 bytes each)
    std::vector<uint8_t> triangles;
    uint32_t census[quad_draws::kCensusWords] = {};
    bool planned = false, bad = false, read_past_count = false;
};

/// quad_rewrite's dispatches, each run thread by thread through the windows vk_draw.cpp binds
Result rewrite(const Draw& dr) {
    Result res;
    const uint32_t read = quad_draws::record_in(dr.indexed), corners_packed = quad_draws::packed(quad_draws::corners(dr.rotate));
    const uint64_t dst_at = dr.align * 2;
    quad_draws::Expansion e{};
    if (dr.indexed && !quad_draws::expansion(dr.index_bytes, dr.unit, dr.max_draws, dr.align, dr.max_range, dr.max_groups_x,
                                             dr.max_groups_y, e))
        return res;
    // the arena: guard bytes, the records, guard bytes, the state (aligned), guard bytes
    const uint64_t records_end = dst_at + (uint64_t)dr.max_draws * quad_draws::kRecordOut;
    const uint64_t state_at = (records_end + dr.align - 1) & ~(dr.align - 1);
    const uint64_t state_bytes = dr.indexed ? 4 * quad_draws::state_words(e.slots, e.pieces) : 0;
    std::vector<uint8_t> arena(state_at + state_bytes + 64, 0xA5);
    if (dr.indexed) {   // (vk_draw.cpp's fills)
        put(arena, state_at, 0);
        for (uint32_t k = 0; k < 4; k++) put(arena, state_at + 4 + 4 * k, 0xFFFFFFFFu), put(arena, state_at + 20 + 4 * k, 0);
    }
    std::vector<uint8_t> census(4 * quad_draws::kCensusWords, 0);
    std::vector<uint8_t> tri(dr.indexed ? e.out_bytes : 0, 0x5A);
    std::vector<uint8_t> count = dr.count_buf;
    const count_draws::Window none{0, 4 * quad_draws::kCensusWords, 0};
    const count_draws::Window cw = dr.has_count ? count_draws::window(dr.count_at, 4, dr.align) : none;
    const count_draws::Window sw = dr.indexed ? count_draws::window(state_at, state_bytes, dr.align) : none;
    shader::pc = {};
    shader::pc.stride_words = dr.stride / 4, shader::pc.count_word = cw.word, shader::pc.has_count = dr.has_count;
    shader::pc.corners = corners_packed, shader::pc.pattern_quads = dr.pattern_quads, shader::pc.positions = e.positions;
    shader::pc.unit = dr.unit, shader::pc.out16 = e.out_unit == 2, shader::pc.slot_entries = e.slot_entries;
    shader::pc.slots = e.slots, shader::pc.piece_quads = e.piece_quads, shader::pc.pieces = e.pieces;
    shader::pc.max_groups = dr.max_groups_x, shader::pc.state_word = sw.word;
    const uint32_t drawn = dr.has_count ? get(count, dr.count_at) : 0xFFFFFFFFu;
    std::vector<uint64_t> reads;
    bool bad = false;
    const auto bind_common = [&]() {
        shader::count_words.b = {dr.has_count ? count.data() + cw.offset : census.data(), cw.range, false, nullptr, false};
        shader::state_words.b = {dr.indexed ? arena.data() + sw.offset : census.data(), sw.range, true, nullptr, false};
        shader::census_words.b = {census.data(), census.size(), true, nullptr, false};
    };
    const auto settle = [&]() {
        bad |= shader::src_words.b.bad || shader::count_words.b.bad || shader::dst_words.b.bad || shader::state_words.b.bad ||
               shader::census_words.b.bad;
    };
    const auto records = [&](uint32_t mode) {
        shader::pc.mode = mode;
        res.planned = quad_draws::each_chunk(dr.src_at, dr.stride, dr.max_draws, read, quad_draws::kRecordOut, dst_at, dr.align,
                                             dr.max_range, dr.max_groups_x, [&](const quad_draws::Chunk& c) {
            bad |= c.src.range > dr.max_range || c.dst.range > dr.max_range || c.src.offset % dr.align || c.dst.offset % dr.align ||
                   quad_draws::groups(c) > dr.max_groups_x || c.dst.offset + c.dst.range > records_end;
            reads.clear();
            shader::src_words.b = {const_cast<uint8_t*>(dr.game.data()) + c.src.offset, c.src.range, false, &reads, false};
            shader::dst_words.b = {arena.data() + c.dst.offset, c.dst.range, true, nullptr, false};
            bind_common();
            shader::pc.first = c.first, shader::pc.n = c.n, shader::pc.src_word = c.src.word, shader::pc.dst_word = c.dst.word;
            for (uint32_t t = 0; t < quad_draws::groups(c) * quad_draws::kGroup; t++) {
                if (mode == quad_draws::kPlainRecords) shader::quad_plain_record(t);
                else if (mode == quad_draws::kIndexedSpans) shader::quad_indexed_span(t);
                else shader::quad_indexed_record(t);
            }
            settle();
            for (uint64_t at : reads) {   // (no record at or past the count is read, none past maxDrawCount)
                const uint64_t byte = c.src.offset + at;
                if (byte < dr.src_at) continue;
                const uint64_t r = (byte - dr.src_at) / dr.stride;
                if (r >= drawn && r < dr.max_draws) res.read_past_count = true;
                if (r >= dr.max_draws) bad = true;
            }
        });
    };
    if (!dr.indexed) {
        records(quad_draws::kPlainRecords);
    } else {
        records(quad_draws::kIndexedSpans);
        records(quad_draws::kIndexedRecords);
        shader::pc.mode = quad_draws::kExpand, shader::pc.n = 0, shader::pc.src_word = 0;
        for (uint32_t s = 0; s < e.slots; s++)
            for (uint32_t j = 0; j < e.pieces; j++) {
                const count_draws::Window iw = quad_draws::index_window(e, dr.unit, dr.index_at, dr.index_bytes, j, dr.align);
                const count_draws::Window ow = quad_draws::out_window(e, s, j, dr.align);
                bad |= iw.range > dr.max_range || ow.range > dr.max_range || iw.offset % dr.align || ow.offset % dr.align ||
                       iw.offset + iw.range > dr.indices.size() || ow.offset + ow.range > tri.size();
                shader::src_words.b = {const_cast<uint8_t*>(dr.indices.data()) + iw.offset, iw.range, false, nullptr, false};
                shader::dst_words.b = {tri.data() + ow.offset, ow.range, true, nullptr, false};
                bind_common();
                shader::pc.first = j, shader::pc.slot = s;
                shader::pc.index_byte = quad_draws::index_byte(e, dr.unit, dr.index_at, j, dr.align), shader::pc.dst_word = ow.word;
                // (vkCmdDispatchIndirect from the state, as mode 2 wrote it)
                const uint64_t at = state_at + quad_draws::args_byte(s, j, e.pieces);
                const uint32_t x = get(arena, at), y = get(arena, at + 4), z = get(arena, at + 8);
                bad |= x > dr.max_groups_x || y > dr.max_groups_y || z != 1;
                if (!x || !y) continue;
                for (uint64_t t = 0; t < (uint64_t)x * y * quad_draws::kGroup; t++) shader::quad_expand((uint32_t)t);
                settle();
            }
    }
    res.records.assign(arena.begin() + dst_at, arena.begin() + records_end);
    for (uint64_t i = 0; i < dst_at; i++) bad |= arena[i] != 0xA5;
    for (uint64_t i = records_end; i < state_at; i++) bad |= arena[i] != 0xA5;
    for (uint64_t i = state_at + state_bytes; i < arena.size(); i++) bad |= arena[i] != 0xA5;
    res.triangles = tri;
    for (uint32_t w = 0; w < quad_draws::kCensusWords; w++) res.census[w] = get(census, 4 * w);
    res.bad = bad;
    return res;
}

/// The vertex indices record i of the rewritten draw makes, in order (the indexed draw over the pattern or the triangles)
std::vector<uint32_t> drawn_vertices(const Draw& dr, const Result& res, uint32_t i, const std::vector<uint32_t>& pattern,
                                     uint32_t* instances, uint32_t* first_instance) {
    const uint64_t at = (uint64_t)i * quad_draws::kRecordOut;
    const uint32_t count = get(res.records, at), inst = get(res.records, at + 4), first = get(res.records, at + 8),
                   offset = get(res.records, at + 12), fi = get(res.records, at + 16);
    *instances = inst, *first_instance = fi;
    std::vector<uint32_t> v;
    if (!inst) return v;
    const uint32_t ou = dr.unit == 1 ? 2 : 4;
    for (uint32_t k = 0; k < count; k++) {
        const uint64_t e = (uint64_t)first + k;
        uint32_t index = 0xBAD0BAD0u;
        if (!dr.indexed) {
            if (e < pattern.size()) index = pattern[e];
        } else if ((e + 1) * ou <= res.triangles.size()) {
            if (ou == 2) {
                uint16_t h;
                std::memcpy(&h, res.triangles.data() + e * 2, 2);
                index = h;
            } else {
                index = get(res.triangles, e * 4);
            }
        }
        v.push_back(index + offset);   // (the 32-bit sum, as the vertex index is)
    }
    return v;
}

/// What the game's record i draws, as the direct path draws a quad draw (quad_draws::triangles), with the quads past the extent
/// (indexed) or the pattern (not) left out as the rewrite leaves them, and the census those add
std::vector<uint32_t> direct_vertices(const Draw& dr, uint32_t i, uint32_t* instances, uint32_t* first_instance, uint32_t census[4]) {
    std::vector<uint32_t> v;
    *instances = 0, *first_instance = 0;
    const uint32_t drawn = dr.has_count ? get(dr.count_buf, dr.count_at) : 0xFFFFFFFFu;
    if (i >= drawn) return v;
    const uint64_t at = dr.src_at + (uint64_t)i * dr.stride;
    const uint32_t* c = quad_draws::corners(dr.rotate);
    if (!dr.indexed) {
        const uint32_t vc = get(dr.game, at), inst = get(dr.game, at + 4), fv = get(dr.game, at + 8), fi = get(dr.game, at + 12);
        if (vc / 4 > dr.pattern_quads) {
            if (inst) census[0]++, census[1] = std::max(census[1], vc / 4);
            return v;
        }
        *instances = inst, *first_instance = fi;
        if (!inst) return v;
        v.resize(6 * (size_t)(vc / 4));
        quad_draws::triangles(vc / 4, c, [&](uint32_t k) { return fv + k; }, v.data());
        return v;
    }
    const uint32_t n = get(dr.game, at), inst = get(dr.game, at + 4), f = get(dr.game, at + 8), vo = get(dr.game, at + 12),
                   fi = get(dr.game, at + 16);
    if (!inst) return v;
    const uint64_t k_pos = std::min<uint64_t>(dr.index_bytes / dr.unit, quad_draws::most_positions(std::min(dr.max_draws, 4u)));
    uint32_t quads = 0;
    while (quads < n / 4 && (uint64_t)f + 4ull * quads + 3 < k_pos) quads++;
    if (quads < n / 4) census[2]++, census[3] += n / 4 - quads;
    if (!quads) return v;
    *instances = inst, *first_instance = fi;
    v.resize(6 * (size_t)quads);
    quad_draws::triangles(quads, c, [&](uint32_t k) {
        uint32_t x = 0;
        std::memcpy(&x, dr.indices.data() + dr.index_at + ((uint64_t)f + k) * dr.unit, dr.unit);
        return x + vo;
    }, v.data());
    return v;
}

std::string name(const Draw& dr) {
    char b[320];
    std::snprintf(b, sizeof b, "%s unit %u stride %u max %u count %s%u src_at %llu index_at %llu index_bytes %llu align %llu range %llu "
                  "groups %u/%u pattern %u%s", dr.indexed ? "indexed" : "plain", dr.unit, dr.stride, dr.max_draws,
                  dr.has_count ? "" : "none/", dr.count, (unsigned long long)dr.src_at, (unsigned long long)dr.index_at,
                  (unsigned long long)dr.index_bytes, (unsigned long long)dr.align, (unsigned long long)dr.max_range, dr.max_groups_x,
                  dr.max_groups_y, dr.pattern_quads, dr.rotate ? " rotated" : "");
    return b;
}

long long draws_checked = 0, records_checked = 0, records_drawing = 0;
void run(const Draw& dr) {
    const std::string what = name(dr);
    const Result res = rewrite(dr);
    ++draws_checked;
    expect(res.planned, what + ": planned");
    if (!res.planned) return;
    expect(!res.bad, what + ": every access inside its window, every window aligned and in range, nothing else written");
    expect(!res.read_past_count, what + ": no record at or past the count read");
    std::vector<uint32_t> pattern(6 * (size_t)dr.pattern_quads);
    if (!dr.indexed) quad_draws::pattern(dr.pattern_quads, quad_draws::corners(dr.rotate), pattern.data());
    uint32_t census[4] = {};
    const uint32_t drawn = dr.has_count ? dr.count : 0xFFFFFFFFu;
    for (uint32_t i = 0; i < dr.max_draws; i++) {
        uint32_t inst_a = 0, fi_a = 0, inst_b = 0, fi_b = 0;
        const std::vector<uint32_t> a = drawn_vertices(dr, res, i, pattern, &inst_a, &fi_a);
        const std::vector<uint32_t> b = direct_vertices(dr, i, &inst_b, &fi_b, census);
        const std::string rec = what + ": record " + std::to_string(i);
        ++records_checked, records_drawing += !b.empty() && inst_b;
        expect(a == b, rec + ": the same vertices, in order, as the direct path's triangles");
        if (!b.empty()) expect(inst_a == inst_b && fi_a == fi_b, rec + ": the same instances");
        if (i >= drawn) {
            bool zero = true;
            for (uint32_t k = 0; k < quad_draws::kRecordOut; k++) zero &= res.records[(size_t)i * quad_draws::kRecordOut + k] == 0;
            expect(zero, rec + ": past the count, all zero");
        }
    }
    for (uint32_t w = 0; w < 4; w++) expect(res.census[w] == census[w], what + ": census word " + std::to_string(w));
}

void fill_records(Draw& dr, uint32_t max_n) {
    dr.game.assign(dr.src_at + (uint64_t)(dr.max_draws + 2) * dr.stride + 8, 0);
    for (auto& x : dr.game) x = (uint8_t)rnd();
    const uint64_t positions = dr.indexed ? dr.index_bytes / dr.unit : 0;
    for (uint32_t r = 0; r < dr.max_draws + 2; r++) {
        const uint64_t at = dr.src_at + (uint64_t)r * dr.stride;
        const uint32_t n = rnd() % 9 == 0 ? rnd() % 4 : rnd() % (max_n + 1);
        put(dr.game, at, n);
        put(dr.game, at + 4, rnd() % 6 == 0 ? 0 : 1 + rnd() % 3);
        if (dr.indexed) {   // (firstIndex: any phase, mostly inside the extent, near or past its end sometimes; vertex offsets negative too)
            uint32_t f = positions ? (uint32_t)(rnd() % (positions + 8)) : 0;
            if (rnd() % 11 == 0) f = 0xFFFFFFF0u + rnd() % 16;
            put(dr.game, at + 8, f);
            put(dr.game, at + 12, rnd() % 5 == 0 ? 0xFFFFFF00u + rnd() % 256 : rnd() % 1000);
            put(dr.game, at + 16, rnd() % 4);
        } else {   // (firstVertex: wrapping too)
            put(dr.game, at + 8, rnd() % 7 == 0 ? 0xFFFFFFF0u + rnd() % 16 : rnd() % 100000);
            put(dr.game, at + 12, rnd() % 4);
        }
    }
}

void plain_cases() {
    for (bool rotate : {false, true})
        for (uint32_t stride : {16u, 20u, 32u})
            for (uint32_t max_draws : {1u, 2u, 3u, 5u, 16u, 65u})
                for (int counted = 0; counted < 2; counted++) {
                    const uint32_t counts = counted ? max_draws + 3 : 1;
                    for (uint32_t ci = 0; ci < counts; ci++) {
                        Draw dr;
                        dr.rotate = rotate, dr.stride = stride, dr.max_draws = max_draws, dr.pattern_quads = 16;
                        dr.src_at = 4 * (rnd() % 64), dr.align = 16u << (rnd() % 3);
                        if (rnd() % 4 == 0) dr.max_range = dr.align + 2 * stride + 20, dr.max_groups_x = 1;   // (several chunks)
                        dr.has_count = counted, dr.count = ci == max_draws + 2 ? 0xFFFFFFFFu : ci;
                        dr.count_at = 4 * (rnd() % 16);
                        dr.count_buf.assign(dr.count_at + 16, 0xEE);
                        put(dr.count_buf, dr.count_at, dr.count);
                        fill_records(dr, 4 * dr.pattern_quads + 8);   // (some past the pattern)
                        run(dr);
                    }
                }
}

void indexed_cases() {
    for (bool rotate : {false, true})
        for (uint32_t unit : {1u, 2u, 4u})
            for (uint32_t max_draws : {1u, 2u, 3u, 4u, 7u, 33u})
                for (uint64_t positions : {4ull, 5ull, 7ull, 37ull, 64ull, 403ull})
                    for (int counted = 0; counted < 2; counted++)
                        for (int split = 0; split < 3; split++) {
                            Draw dr;
                            dr.indexed = true, dr.rotate = rotate, dr.unit = unit, dr.max_draws = max_draws;
                            dr.stride = 20 + 4 * (rnd() % 3);
                            dr.src_at = 4 * (rnd() % 64), dr.align = 16u << (rnd() % 3);
                            dr.index_at = unit * (rnd() % 50);   // (the extent's first index: on its unit, off the alignment)
                            dr.index_bytes = positions * unit + rnd() % unit;
                            dr.indices.assign(dr.index_at + dr.index_bytes + 64, 0);
                            for (auto& x : dr.indices) x = (uint8_t)rnd();
                            if (split == 1) {   // (pieces and chunks: ranges a few quads wide, one workgroup a dispatch's x)
                                dr.max_range = dr.align + 3ull * unit + 3 + 4ull * unit * (1 + rnd() % 5);
                                dr.max_range = std::max<uint64_t>(dr.max_range, dr.align + 6ull * (unit == 1 ? 2 : 4));
                                dr.max_range = std::max<uint64_t>(dr.max_range, dr.align + dr.stride + 20);
                                dr.max_groups_x = 1;
                            } else if (split == 2) {
                                dr.max_groups_x = 1;   // (an expansion's workgroups in y)
                            }
                            const uint32_t counts = counted ? std::min(max_draws + 3, 12u) : 1;
                            for (uint32_t ci = 0; ci < counts; ci++) {
                                Draw c = dr;
                                c.has_count = counted, c.count = counted && ci == counts - 1 ? 0xFFFFFFFFu : ci;
                                c.count_at = 4 * (rnd() % 16);
                                c.count_buf.assign(c.count_at + 16, 0xEE);
                                put(c.count_buf, c.count_at, c.count);
                                fill_records(c, (uint32_t)positions + 9);
                                run(c);
                            }
                        }
    // large draws: one record over the whole extent, one over thousands of quads at phase 3, workgroups split in y
    for (uint32_t unit : {1u, 2u, 4u}) {
        Draw dr;
        dr.indexed = true, dr.unit = unit, dr.max_draws = 2, dr.stride = 20, dr.align = 64, dr.index_at = unit * 3;
        dr.index_bytes = 70001ull * unit;
        dr.max_groups_x = 7;
        dr.indices.assign(dr.index_at + dr.index_bytes + 64, 0);
        for (auto& x : dr.indices) x = (uint8_t)rnd();
        dr.game.assign(64, 0);
        put(dr.game, 0, 70001), put(dr.game, 4, 2), put(dr.game, 8, 0), put(dr.game, 12, 5), put(dr.game, 16, 1);
        put(dr.game, 20, 4 * 3001 + 2), put(dr.game, 24, 1), put(dr.game, 28, 4 * 7000 + 3), put(dr.game, 32, 0), put(dr.game, 36, 0);
        run(dr);
    }
}

void plan_checks() {
    quad_draws::Expansion e;
    // (MoltenVK's limits, 2^30 workgroups in x and in y: 2^66 threads, past a 64-bit product. Found by QD-01's plan)
    expect(quad_draws::expansion(4096, 2, 8, 16, 0xFFFFFFFFull, 1u << 30, 1u << 30, e) && e.pieces == 1 && e.piece_quads == 512,
           "expansion: MoltenVK's 2^30 x 2^30 workgroups saturate, one piece");
    expect(quad_draws::expansion(4096, 2, 8, 16, 0xFFFFFFFFull, 0xFFFFFFFFu, 0xFFFFFFFFu, e) && e.pieces == 1,
           "expansion: the largest workgroup limits saturate, one piece");
    expect(quad_draws::expansion(4096, 2, 1, 16, 1ull << 32, 65535, 65535, e) && e.slots == 1 && e.positions == 2048 && e.quads == 512 &&
           e.slot_entries == 3072 && e.out_unit == 4 && e.pieces == 1 && e.out_bytes == 3072ull * 4, "expansion: one record, one slot");
    expect(quad_draws::expansion(4096, 1, 9, 16, 1ull << 32, 65535, 65535, e) && e.slots == 4 && e.out_unit == 2 &&
           e.out_bytes == 4ull * 6 * 1024 * 2, "expansion: four slots at most, 16-bit triangles for 8-bit indices");
    expect(!quad_draws::expansion(3 * 2, 2, 1, 16, 1ull << 32, 65535, 65535, e), "expansion: fewer than 4 positions hold no quad");
    expect(quad_draws::expansion(1ull << 40, 4, 4, 16, 1ull << 32, 65535, 65535, e) &&
           (uint64_t)e.slots * e.slot_entries <= 0xFFFFFFFFull, "expansion: every index addressable by a 32-bit firstIndex + count");
    expect(quad_draws::pattern_quads(0, 0) == quad_draws::kPatternStep &&
           quad_draws::pattern_quads(4ull * 70000, 0) == 2 * quad_draws::kPatternStep &&
           quad_draws::pattern_quads(0, 70000) == 2 * quad_draws::kPatternStep &&
           quad_draws::pattern_quads(1ull << 40, 0) == quad_draws::kMostPatternQuads,
           "pattern_quads: the streams' quads or the most asked, in steps, at most a 32-bit index count's");
    expect(quad_draws::packed(quad_draws::corners(false)) == (0u | 1u << 2 | 2u << 4 | 0u << 6 | 2u << 8 | 3u << 10),
           "packed: 2 bits a corner");
    std::vector<uint32_t> p(6 * 3);
    quad_draws::pattern(3, quad_draws::corners(true), p.data());
    expect(p[6] == 4 + 2 && p[7] == 4 && p[8] == 5 && p[9] == 4 + 3 && p[17] == 8 + 2, "pattern: quad q's corner k is 4q + c[k]");
}
}   // namespace

int main() {
    pattern_checks();
    triangle_checks();
    plan_checks();
    plain_cases();
    indexed_cases();
    std::printf("quad_draws_test: %lld indirect draws, %lld records (%lld drawing), %lld checks, %d failures\n", draws_checked,
                records_checked, records_drawing, checks, failures);
    return failures ? 1 : 0;
}
