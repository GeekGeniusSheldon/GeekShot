// (longshot, MeshCountDraws, reports/2026-11-14-mesh-gap.md 3.1) A mesh count draw on the compute fallback, modelled on the CPU from
// the code that runs it: the dispatch records are made by the count draws' own shader (shaders/count_draws_record.glsl, count_draws.h
// mesh()), then for each record vk_draw.cpp fallback_record_count's header steps (record 0: the header's update; record i > 0: its
// draw command's vertex count and the mesh dispatch emptied, the allocator copied into its first vertex, the allocator kept), the
// record's mesh workgroups in a random order each taking records as emit_spirv_mesh.cpp MeshFallbackEpilogue takes them (one atomic
// add on the allocator, kept only if base <= fit and taken <= fit - base, the draw's vertex count grown by what fit), the header's
// draw command copied out as record i's, then one indirect draw of maxDrawCount commands whose vertex stage reads record firstVertex
// + v (EmitMeshFallbackVertexBody). For maxDrawCount up to 130 and every count from 0 to past it (with 0x7FFFFFFF and 0xFFFFFFFF),
// workgroup outputs from none to many, areas from roomy to tight:
//   - what is drawn, command by command, is what each record drawn alone draws (the single-draw fallback with the area to itself),
//     in record order, while the records fit the shared area; each record's draw covers only the records its own workgroups wrote;
//   - records at or past the count dispatch nothing and draw nothing; records past maxDrawCount are never read;
//   - once the shared area fills, what is drawn is a prefix of the same (every record drawn as alone up to the first that does not
//     fit, then only what fits), and the census (MESH_CENSUS_RECORDS_PAST and _GROUPS_UNFIT) counts exactly the records left out.
// tests/test_mesh_count_fallback.py builds and runs it.
#include "../gpu/vk/count_draws.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {
int failures = 0;
long long checks = 0;
void expect(bool ok, const std::string& what) {
    ++checks;
    if (!ok && ++failures <= 20) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}
uint32_t rng_state = 0x9e3779b9u;
uint32_t rnd() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}
}   // namespace

// ---- the count draws' shader, compiled as C++ (as tests/count_draws_test.cpp does, without its access checks) ----
namespace shader {
using uint = uint32_t;
struct Words {
    uint32_t* base = nullptr;
    uint32_t& operator[](uint32_t i) { return base[i]; }
};
Words src_words, count_words, dst_words;
count_draws::Push pc;
#include "../gpu/vk/shaders/count_draws_record.glsl"
}   // namespace shader

namespace {
// (emit_spirv.h: the header's words)
constexpr uint32_t kDrawWord = 0, kAllocWord = 4, kDispatchWord = 5;

struct Rec {   // (one record of the area: who wrote it)
    uint32_t record = 0, group = 0, index = 0;
    bool valid = false;
    bool operator<(const Rec& o) const { return std::tie(record, group, index) < std::tie(o.record, o.group, o.index); }
    bool operator==(const Rec& o) const { return record == o.record && group == o.group && index == o.index; }
};
struct Area {
    uint32_t header[16]{};
    std::vector<Rec> recs;
    uint64_t past = 0, unfit = 0;   // (the census: records past the area, workgroups whose records did not fit)
};

/// One mesh workgroup's epilogue (MeshFallbackEpilogue): `taken` records, its own index in the record's dispatch
void workgroup(Area& a, uint32_t fit, uint32_t record, uint32_t group, uint32_t taken) {
    if (!taken) return;
    const uint32_t base = a.header[kAllocWord];
    a.header[kAllocWord] += taken;
    const bool fits = base <= fit && taken <= fit - base;
    if (!fits) {
        a.past += taken, a.unfit++;
        return;
    }
    a.header[kDrawWord] += taken;
    for (uint32_t j = 0; j < taken; j++) a.recs[base + j] = {record, group, j, true};
}

/// What a draw command draws: the records it reads, in order (the vertex stage's record firstVertex + v, valid or culled)
std::vector<Rec> drawn(const Area& a, const uint32_t cmd[4]) {
    std::vector<Rec> out;
    for (uint32_t v = 0; v < cmd[0] * cmd[1]; v++) {
        const uint32_t at = cmd[2] + v;
        out.push_back(at < a.recs.size() ? a.recs[at] : Rec{});
    }
    return out;
}

struct Case {
    uint32_t max_draws, fit, groups_most, taken_most, stride, word;
};

void run(const Case& c, uint32_t count) {
    char what_c[160];
    std::snprintf(what_c, sizeof what_c, "max %u fit %u groups<=%u taken<=%u stride %u word %u count %u", c.max_draws, c.fit,
                  c.groups_most, c.taken_most, c.stride, c.word, count);
    const std::string what = what_c;
    // the game's records: {count, first, ...} at the stride, every word random but the count word; 3 more past maxDrawCount
    const uint32_t m = c.max_draws, words = c.stride / 4;
    std::vector<uint32_t> game((m + 3) * words);
    for (auto& w : game) w = rnd();
    std::vector<std::vector<uint32_t>> outputs(m + 3);   // (each record's workgroups: the records each takes)
    for (uint32_t r = 0; r < m + 3; r++) {
        const uint32_t g = r % 7 == 3 ? 0 : rnd() % (c.groups_most + 1);
        game[r * words + c.word] = g;
        for (uint32_t k = 0; k < g; k++) outputs[r].push_back(rnd() % 5 == 0 ? 0 : rnd() % (c.taken_most + 1));
    }
    uint32_t count_word = count;
    // the dispatch records, by the shader, one chunk
    std::vector<uint32_t> dispatch(m * 3, 0xA5A5A5A5u);
    shader::src_words.base = game.data(), shader::count_words.base = &count_word, shader::dst_words.base = dispatch.data();
    count_draws::Chunk chunk;
    chunk.first = 0, chunk.n = m, chunk.src.word = c.word, chunk.dst.word = 0;
    shader::pc = count_draws::push(chunk, c.stride, 0, count_draws::mesh());
    for (uint32_t i = 0; i < count_draws::groups(chunk) * count_draws::kGroup; i++) shader::count_draws_record(i);
    // the shared area: fallback_record_count's steps
    Area a;
    a.recs.assign(c.fit + 64, Rec{});
    const uint32_t header0[16] = {0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0};
    std::memcpy(a.header, header0, sizeof header0);
    std::vector<uint32_t> commands(m * 4, 0xDEADBEEFu);
    for (uint32_t i = 0; i < m; i++) {
        if (i) a.header[kDrawWord] = 0, a.header[kDispatchWord] = 0, a.header[2] = a.header[kAllocWord];
        const uint32_t x = dispatch[i * 3], y = dispatch[i * 3 + 1], z = dispatch[i * 3 + 2];
        const uint32_t groups = x * y * z;
        expect(groups == (i < count ? game[i * words + c.word] : 0u), what + ": record " + std::to_string(i) + " dispatches its count");
        std::vector<uint32_t> order(groups);
        for (uint32_t k = 0; k < groups; k++) order[k] = k;
        for (uint32_t k = groups; k > 1; k--) std::swap(order[k - 1], order[rnd() % k]);   // (the GPU's order)
        for (const uint32_t k : order) workgroup(a, c.fit, i, k, outputs[i][k]);
        std::memcpy(&commands[i * 4], a.header, 16);
    }
    // the reference: each record under min(count, maxDrawCount) drawn alone, in order, with the area to itself
    uint64_t total = 0;
    bool fits_all = true;
    std::vector<std::vector<Rec>> alone(m);
    for (uint32_t i = 0; i < m && i < count; i++) {
        for (uint32_t k = 0; k < outputs[i].size(); k++)
            for (uint32_t j = 0; j < outputs[i][k]; j++) alone[i].push_back({i, k, j, true});
        std::sort(alone[i].begin(), alone[i].end());
        total += alone[i].size();
    }
    fits_all = total <= c.fit;
    uint64_t left_out = 0, first_short = m;
    for (uint32_t i = 0; i < m; i++) {
        std::vector<Rec> got = drawn(a, &commands[i * 4]);
        for (const Rec& r : got) expect(r.valid && r.record == i, what + ": command " + std::to_string(i) + " draws only its record's");
        expect(commands[i * 4 + 1] == 1 && commands[i * 4 + 3] == 0, what + ": one instance, first instance 0");
        std::vector<Rec> sorted = got;
        std::sort(sorted.begin(), sorted.end());
        if (fits_all) {
            expect(sorted == alone[i], what + ": command " + std::to_string(i) + " draws what record " + std::to_string(i) + " draws alone");
        } else {
            expect(std::includes(alone[i].begin(), alone[i].end(), sorted.begin(), sorted.end()),
                   what + ": command " + std::to_string(i) + " draws part of what it draws alone");
            if (sorted.size() < alone[i].size() && first_short == m) first_short = i;
            if (first_short < i) expect(sorted.empty(), what + ": after the first record cut, nothing is drawn");
        }
        left_out += alone[i].size() - sorted.size();
        if (i >= count) expect(got.empty(), what + ": a record at or past the count draws nothing");
    }
    expect(a.past == left_out, what + ": the census counts exactly the records left out");
    expect(fits_all == (a.unfit == 0), what + ": the census says when the area filled");
}
}   // namespace

int main() {
    long long runs = 0;
    for (uint32_t m : {1u, 2u, 3u, 5u, 16u, 63u, 64u, 65u, 130u})
        for (uint32_t stride : {8u, 16u})
            for (uint32_t word : {0u, 1u})
                for (const auto& [groups_most, taken_most, fit] :
                     std::vector<std::tuple<uint32_t, uint32_t, uint32_t>>{{4, 12, 1u << 20}, {32, 90, 1u << 20}, {8, 30, 600},
                                                                           {3, 6, 40}, {1, 1, 1}, {0, 5, 16}}) {
                    const Case c{m, fit, groups_most, taken_most, stride, word};
                    std::vector<uint32_t> counts;
                    if (m <= 16)
                        for (uint32_t k = 0; k <= m + 2; k++) counts.push_back(k);
                    else
                        counts = {0u, 1u, m / 2, m - 1, m, m + 1};
                    counts.push_back(0x7FFFFFFFu), counts.push_back(0xFFFFFFFFu);
                    for (uint32_t k : counts) run(c, k), ++runs;
                }
    std::printf("mesh_count_fallback: %lld count draws, %lld checks, %d failures\n", runs, checks, failures);
    return failures ? 1 : 0;
}
