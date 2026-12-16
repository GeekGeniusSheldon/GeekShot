// (longshot, CountDraws) gpu/vk/count_draws.h's dispatch plan and the rewrite shader's own code (shaders/count_draws_record.glsl,
// the C it shares with count_draws.comp) run on the CPU, as the GPU runs them: chunk by chunk, workgroup by workgroup, through
// windows of the game's buffer, its count and the arena exactly as vk_draw.cpp binds them. For indexed and non-indexed records, record
// strides from the record's own size up, offsets on and off the storage alignment, counts in their own buffer at several offsets,
// maxDrawCount from 1 to 130 and every count from 0 to past it (with the clamp), plus ranges and group limits small enough to split
// the dispatch: the arena's records are the game's under min(count, maxDrawCount) and zero (no instance: nothing drawn) from there to
// maxDrawCount; what is drawn, by draw index, is what the count draw draws; no record at or past the count is read; nothing outside
// the windows is read or written; nothing past the arena's records is written. (MeshCountDraws) The same for the mesh fallback's count
// draws (count_draws::mesh(): NVN's records of strides 8, 12, 16 and 20, the count at each word of them): the arena's records are
// {count, 1, 1} under the count and {0, 0, 0} past it, so each dispatches the workgroups the record's native draw would. The count
// draws' records come out byte for byte as before the generalization (Layout plain). tests/test_count_draws.py builds and runs it.
#include "../gpu/vk/count_draws.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
}   // namespace

// ---- the shader's own code, compiled as C++ ----
namespace shader {
using uint = uint32_t;
struct Binding {   // (a storage buffer as the shader sees it: words from a window's start, every access checked against its range)
    uint8_t* base = nullptr;
    uint64_t range = 0;
    bool writable = false;
    const char* name = "";
    std::vector<uint64_t>* reads = nullptr;   // (byte offsets read, from the window's start)
    bool bad = false;
};
struct Ref {
    Binding* b;
    uint32_t i;
    bool ok() const { return (uint64_t)i * 4 + 4 <= b->range; }
    operator uint32_t() const {
        if (!ok()) { b->bad = true; return 0xDEADBEEFu; }
        if (b->reads) b->reads->push_back((uint64_t)i * 4);
        uint32_t v;
        std::memcpy(&v, b->base + (uint64_t)i * 4, 4);
        return v;
    }
    Ref& operator=(uint32_t v) {
        if (!ok() || !b->writable) { b->bad = true; return *this; }
        std::memcpy(b->base + (uint64_t)i * 4, &v, 4);
        return *this;
    }
    Ref& operator=(const Ref& o) { return *this = (uint32_t)o; }
};
struct Words {
    Binding b;
    Ref operator[](uint32_t i) { return Ref{&b, i}; }
};
Words src_words, count_words, dst_words;
count_draws::Push pc;
#include "../gpu/vk/shaders/count_draws_record.glsl"
}   // namespace shader

namespace {
struct Case {
    bool mesh;                  // (count_draws::mesh(): a record's count word, then {count, 1, 1}; else count_draws::plain)
    bool indexed;
    uint32_t word;              // (the mesh layout's count word in the game's record)
    uint32_t stride, max_draws;
    uint64_t src_at, count_at, align, max_range;
    uint32_t max_groups;
};
uint32_t rng_state = 0x12345678u;
uint32_t rnd() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}
std::string name(const Case& c, uint32_t count) {
    char b[256];
    std::snprintf(b, sizeof b, "%s word %u stride %u max %u src_at %llu count_at %llu align %llu range %llu groups %u count %u",
                  c.mesh ? "mesh" : c.indexed ? "indexed" : "plain", c.word, c.stride, c.max_draws, (unsigned long long)c.src_at,
                  (unsigned long long)c.count_at, (unsigned long long)c.align, (unsigned long long)c.max_range, c.max_groups, count);
    return b;
}

void run(const Case& c, uint32_t count) {
    const std::string what = name(c, count);
    const count_draws::Layout l = c.mesh ? count_draws::mesh() : count_draws::plain(c.indexed);
    const uint32_t read = l.read(), record = l.record(), at_word = c.mesh ? 4 * c.word : 0;
    // the game's buffer: the records and 3 more past maxDrawCount, every word random, instanceCount 0 (plain) or count 0 (mesh) in
    // every fifth record (a record the game culled itself), the padding between records random too
    const uint64_t game_bytes = c.src_at + (uint64_t)(c.max_draws + 3) * c.stride;
    std::vector<uint8_t> game(game_bytes);
    for (auto& x : game) x = (uint8_t)rnd();
    for (uint32_t r = 0; r < c.max_draws + 3; r++) {
        uint32_t live = r % 5 == 4 ? 0 : 1 + rnd() % 7;
        std::memcpy(game.data() + c.src_at + (uint64_t)r * c.stride + (c.mesh ? at_word : 4), &live, 4);
    }
    std::vector<uint8_t> count_buf(c.count_at + 16);
    for (auto& x : count_buf) x = (uint8_t)rnd();
    std::memcpy(count_buf.data() + c.count_at, &count, 4);
    // the arena: the records at an aligned offset, guard bytes on both sides
    const uint64_t dst_at = c.align * 3;
    std::vector<uint8_t> arena(dst_at + (uint64_t)c.max_draws * record + 256, 0xA5);
    const count_draws::Window cw = count_draws::window(c.count_at, 4, c.align);
    expect(cw.offset % c.align == 0 && cw.offset + cw.range <= count_buf.size() && cw.word * 4 + cw.offset == c.count_at, what + ": count window");
    std::vector<uint64_t> reads;
    uint32_t chunks = 0, next_first = 0;
    const uint64_t src_at = c.src_at + at_word;   // (where the first word read of record 0 lies)
    const bool planned = count_draws::each_chunk(src_at, c.stride, c.max_draws, read, record, dst_at, c.align, c.max_range,
                                                 c.max_groups, [&](const count_draws::Chunk& k) {
        ++chunks;
        expect(k.first == next_first && k.n > 0, what + ": chunks in order, none empty");
        next_first = k.first + k.n;
        expect(k.src.offset % c.align == 0 && k.dst.offset % c.align == 0, what + ": windows on the storage alignment");
        expect(k.src.range <= c.max_range && k.dst.range <= c.max_range && cw.range <= c.max_range, what + ": windows within the range");
        expect(k.src.offset + k.src.range <= src_at + (uint64_t)(c.max_draws - 1) * c.stride + read, what + ": source window within the bound records");
        expect(k.dst.offset + k.dst.range <= dst_at + (uint64_t)c.max_draws * record, what + ": destination window within the arena's records");
        expect(count_draws::groups(k) <= c.max_groups, what + ": workgroups within the limit");
        shader::src_words.b = {game.data() + k.src.offset, k.src.range, false, "src", &reads, false};
        shader::count_words.b = {count_buf.data() + cw.offset, cw.range, false, "count", nullptr, false};
        shader::dst_words.b = {arena.data() + k.dst.offset, k.dst.range, true, "dst", nullptr, false};
        shader::pc = count_draws::push(k, c.stride, cw.word, l);
        const size_t before = reads.size();
        for (uint32_t g = 0; g < count_draws::groups(k); g++)
            for (uint32_t i = 0; i < count_draws::kGroup; i++) shader::count_draws_record(g * count_draws::kGroup + i);
        expect(!shader::src_words.b.bad && !shader::count_words.b.bad && !shader::dst_words.b.bad, what + ": every access inside its window");
        for (size_t q = before; q < reads.size(); q++) reads[q] += k.src.offset;   // (as offsets in the game's buffer)
    });
    expect(planned && next_first == c.max_draws && chunks > 0, what + ": every record in one chunk");
    const uint32_t drawn = count < c.max_draws ? count : c.max_draws;   // (the specification's: min(count, maxDrawCount))
    for (uint32_t r = 0; r < c.max_draws; r++) {
        const uint8_t* got = arena.data() + dst_at + (uint64_t)r * record;
        const uint8_t* want = game.data() + src_at + (uint64_t)r * c.stride;
        if (r < drawn) {
            expect(std::memcmp(got, want, read) == 0, what + ": record " + std::to_string(r) + " is the game's");
            for (uint32_t w = 0; w < l.ones; w++) {
                uint32_t v;
                std::memcpy(&v, got + read + 4 * w, 4);
                expect(v == 1, what + ": record " + std::to_string(r) + " has its ones");
            }
        } else {
            bool zero = true;
            for (uint32_t b = 0; b < record; b++) zero = zero && got[b] == 0;
            expect(zero, what + ": record " + std::to_string(r) + " past the count is zero");
        }
    }
    // what is drawn: by draw index, the records with instances (the count draw: records [0, drawn) of the game's buffer; the rewrite:
    // records [0, maxDrawCount) of the arena), word for word. A mesh record: the workgroups its dispatch runs (x * y * z), against
    // the native count draw's record r: its count under the count, nothing past it
    for (uint32_t r = 0; r < c.max_draws + 3; r++) {
        if (c.mesh) {
            uint64_t ref = 0, now = 0;
            if (r < drawn) {
                uint32_t v;
                std::memcpy(&v, game.data() + src_at + (uint64_t)r * c.stride, 4);
                ref = v;
            }
            if (r < c.max_draws) {
                uint32_t x, y, z;
                const uint8_t* rec = arena.data() + dst_at + (uint64_t)r * record;
                std::memcpy(&x, rec, 4), std::memcpy(&y, rec + 4, 4), std::memcpy(&z, rec + 8, 4);
                now = (uint64_t)x * y * z;
            }
            expect(ref == now, what + ": draw " + std::to_string(r) + " dispatches the native draw's workgroups");
            continue;
        }
        uint32_t ref_inst = 0, new_inst = 0;
        if (r < drawn) std::memcpy(&ref_inst, game.data() + c.src_at + (uint64_t)r * c.stride + 4, 4);
        if (r < c.max_draws) std::memcpy(&new_inst, arena.data() + dst_at + (uint64_t)r * record + 4, 4);
        expect((ref_inst != 0) == (new_inst != 0), what + ": draw " + std::to_string(r) + " drawn in both or neither");
        if (ref_inst && new_inst)
            expect(std::memcmp(game.data() + c.src_at + (uint64_t)r * c.stride, arena.data() + dst_at + (uint64_t)r * record, record) == 0,
                   what + ": draw " + std::to_string(r) + " the same");
    }
    // what is read: the words of records [0, drawn) and nothing else
    std::vector<uint8_t> read_mark(game.size(), 0);
    for (uint64_t at : reads) {
        const bool inside = at >= src_at && (at - src_at) / c.stride < drawn && (at - src_at) % c.stride < read;
        expect(inside, what + ": a read at " + std::to_string(at) + " lies in a record under the count");
        if (at < read_mark.size()) read_mark[at] = 1;
    }
    for (uint32_t r = 0; r < drawn; r++)
        for (uint32_t w = 0; w < read / 4; w++)
            expect(read_mark[src_at + (uint64_t)r * c.stride + w * 4] == 1, what + ": record " + std::to_string(r) + " read whole");
    for (uint64_t b = 0; b < dst_at; b++)
        if (arena[b] != 0xA5) { expect(false, what + ": a byte before the arena's records written"); break; }
    for (uint64_t b = dst_at + (uint64_t)c.max_draws * record; b < arena.size(); b++)
        if (arena[b] != 0xA5) { expect(false, what + ": a byte past the arena's records written"); break; }
}

std::vector<uint32_t> counts_for(uint32_t m) {
    std::vector<uint32_t> counts;
    if (m <= 16)
        for (uint32_t k = 0; k <= m + 2; k++) counts.push_back(k);
    else
        counts = {0u, 1u, m / 2, m - 1, m, m + 1};
    counts.push_back(0x7FFFFFFFu), counts.push_back(0xFFFFFFFFu);
    return counts;
}
}   // namespace

int main() {
    // the switch: the rewrite where the feature is missing, or forced; never otherwise
    expect(count_draws::rewrite(false, false) && count_draws::rewrite(false, true) && count_draws::rewrite(true, true) &&
           !count_draws::rewrite(true, false), "rewrite: on without drawIndirectCount or forced, off otherwise");
    expect(count_draws::record_bytes(false) == 16 && count_draws::record_bytes(true) == 20, "record sizes");
    expect(count_draws::plain(false).read() == 16 && count_draws::plain(false).record() == 16 && count_draws::plain(true).read() == 20 &&
           count_draws::plain(true).record() == 20 && count_draws::plain(true).ones == 0, "plain layouts: the record read is the record written");
    expect(count_draws::mesh().read() == 4 && count_draws::mesh().record() == 12 && count_draws::mesh().ones == 2,
           "the mesh layout: one word read, a VkDispatchIndirectCommand written");
    expect(count_draws::words(0, 20, 4) && !count_draws::words(2, 20, 4) && !count_draws::words(0, 22, 4) && !count_draws::words(0, 20, 6),
           "words: offsets and stride on 4-byte boundaries only");
    {
        const count_draws::Window w = count_draws::window(52, 40, 16);
        expect(w.offset == 48 && w.range == 44 && w.word == 1, "window(52, 40, 16)");
    }
    // nothing planned (and nothing given) for a range too small for one record, a stride under the bytes read, an unaligned offset
    {
        int given = 0;
        const auto f = [&](const count_draws::Chunk&) { ++given; };
        expect(!count_draws::each_chunk(0, 20, 4, 20, 20, 0, 16, 16 - 4 + 20 - 1, 65535, f), "a range under one record");
        expect(!count_draws::each_chunk(0, 16, 4, 20, 20, 0, 16, 1u << 30, 65535, f), "a stride under the record");
        expect(!count_draws::each_chunk(2, 20, 4, 20, 20, 0, 16, 1u << 30, 65535, f), "records off a 4-byte boundary");
        expect(!count_draws::each_chunk(0, 20, 0, 20, 20, 0, 16, 1u << 30, 65535, f), "no records");
        expect(!count_draws::each_chunk(0, 8, 4, 4, 12, 0, 16, 16 - 4 + 12 - 1, 65535, f), "a range under one written mesh record");
        expect(!count_draws::each_chunk(0, 0, 4, 4, 12, 0, 16, 1u << 30, 65535, f), "a mesh stride under the word read");
        expect(given == 0, "nothing given when nothing is planned");
    }
    const uint32_t maxes[] = {1, 2, 3, 5, 16, 63, 64, 65, 130};
    long long runs = 0, mesh_runs = 0;
    for (bool indexed : {false, true}) {
        const uint32_t record = count_draws::record_bytes(indexed);
        for (uint32_t stride : {record, record + 4, 32u, 64u, 260u})
            for (uint64_t src_at : {0ull, 4ull, 12ull, 20ull, 1000ull})
                for (uint64_t count_at : {0ull, 12ull})
                    for (uint64_t align : {4ull, 16ull, 64ull})
                        for (int small : {0, 1})
                            for (uint32_t groups : {65535u, 1u}) {
                                // (small: a range that holds three records' stride past the first, so the dispatch splits)
                                const uint64_t range = small ? align - 4 + record + 3ull * stride : 0xFFFFFFFFull;
                                for (uint32_t m : maxes) {
                                    if (groups == 1 && m > 64 && small) continue;   // (both splits are covered apart)
                                    const Case c{false, indexed, 0, stride, m, src_at, count_at, align, range, groups};
                                    for (uint32_t k : counts_for(m)) run(c, k), ++runs;
                                }
                            }
    }
    // (MeshCountDraws) NVN's mesh records: {count, first} at a stride of 8 (and wider), the count at the word
    // RX_VK_MESH_IND_COUNT_WORD names; the written record (12 bytes) is wider than the bytes read (4) and than a stride of 8
    for (uint32_t stride : {8u, 12u, 16u, 20u})
        for (uint32_t word = 0; word < 4 && 4 * word + 4 <= stride; word++)
            for (uint64_t src_at : {0ull, 4ull, 12ull, 1000ull})
                for (uint64_t count_at : {0ull, 12ull})
                    for (uint64_t align : {4ull, 16ull, 64ull})
                        for (int small : {0, 1})
                            for (uint32_t groups : {65535u, 1u}) {
                                // (small: a range that holds three written records past the first, so the dispatch splits)
                                const uint64_t range = small ? align - 4 + 12 + 3ull * 12 : 0xFFFFFFFFull;
                                for (uint32_t m : maxes) {
                                    if (groups == 1 && m > 64 && small) continue;
                                    const Case c{true, false, word, stride, m, src_at, count_at, align, range, groups};
                                    for (uint32_t k : counts_for(m)) run(c, k), ++runs, ++mesh_runs;
                                }
                            }
    std::printf("count_draws: %lld rewrites (%lld of mesh records), %lld checks, %d failures\n", runs, mesh_runs, checks, failures);
    return failures ? 1 : 0;
}
