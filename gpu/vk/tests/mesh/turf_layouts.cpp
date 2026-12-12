// Actor turf keeps one of a patch's two alternate layouts, as the game's blade writer does (host_shaders/turf_population.comp's
// record loop, cut): an atlas record with bit 30 of its third word is the game's only while c3+0x60 has 0x20000, one with
// bit 29 only while it hasn't. With both drawn, the two blade sets overlap and the grass flashes (Lake Hylia, by the
// entrance to Zora's Domain, at any Turf level).
#include "check.h"
#include "std_all.h"
using uint = unsigned;

namespace {
struct vec2 {
    float x, y;
    vec2(float v) : x(v), y(v) {}
    vec2(float a, float b) : x(a), y(b) {}
};
vec2 fma(vec2 a, vec2 b, vec2 c) { return {a.x * b.x + c.x, a.y * b.y + c.y}; }
vec2 horizontal_bytes(uint word) { return {float(word & 255u), float((word >> 16) & 255u)}; }
uint footprint_bin(uint) { return 0; }

std::vector<uint> terrain;
struct {
    uint layout_word;
} pc;
struct {
    uint x = 64;
} gl_WorkGroupSize;
std::vector<uint> populated;  // each populated record's native patch index, in order
void populate_patch(vec2, uint, uint patch_index, uint, uint) { populated.push_back(patch_index); }

// Records' third words, made up: an ordinary patch's (other high bits set too), each layout's, and one in both.
constexpr uint plain = 0x18000155u, without_flag = 0x20000155u, with_flag = 0x40000155u, both = 0x60000155u;

std::vector<uint> populate(const std::vector<uint>& thirds, uint layout_word) {
    terrain.clear();
    for (uint third : thirds) terrain.insert(terrain.end(), {0x00400040u, 0x00800000u, third});
    pc.layout_word = layout_word;
    populated.clear();
    const uint records = 0, start = 0, tile = 7, ring_limit = 165;
    const uint count = uint(thirds.size());
    const float tile_size = 8.0f;
    const vec2 origin(-168.0f, 432.0f);
    // (each invocation of the tile's workgroup in turn: invocation i takes records i, i + 64, ...)
    for (uint gl_LocalInvocationIndex = 0; gl_LocalInvocationIndex < gl_WorkGroupSize.x; ++gl_LocalInvocationIndex) {
#include "cut/turf_record_loop.inc"
    }
    return populated;
}

// The host's read of the word (vk_draw.cpp turf_populate, cut): the pool producer's c3+0x60, the word the game's own
// pool producers test 0x20000 of. Every other word of every constant buffer holds `others`.
struct NvnState {};
struct Stage {};
uint32_t word_at_c3_60 = 0, others = 0;
uint32_t stage_cbuf_word(const NvnState&, const Stage&, uint32_t index, uint32_t offset) {
    return index == 3 && offset == 0x60 ? word_at_c3_60 : others;
}
uint32_t host_layout_word(uint32_t at_c3_60, uint32_t elsewhere) {
    word_at_c3_60 = at_c3_60;
    others = elsewhere;
    const NvnState s;
    const Stage stage;
    struct {
        uint32_t layout_word = 0xdeadbeefu;
    } controls;
#include "cut/turf_layout_read.inc"
    ;
    return controls.layout_word;
}
}  // namespace

TEST_CASE("of a patch's two layouts, only the one the game's flag picks is populated") {
    CHECK((populate({plain, without_flag, with_flag}, 0x00000000u) == std::vector<uint>{0, 1}));
    CHECK((populate({plain, without_flag, with_flag}, 0x00020000u) == std::vector<uint>{0, 2}));
    // (the word's other bits leave the choice alone)
    CHECK((populate({without_flag, with_flag}, 0xfffdffffu) == std::vector<uint>{0}));
    CHECK((populate({without_flag, with_flag}, 0x00020001u) == std::vector<uint>{1}));
}

TEST_CASE("a record in both layouts is never shown, and the patch indices stay the atlas's") {
    CHECK((populate({both, plain}, 0x00000000u) == std::vector<uint>{1}));
    CHECK((populate({both, plain}, 0x00020000u) == std::vector<uint>{1}));
    CHECK((populate({with_flag, with_flag, plain, without_flag}, 0x00000000u) == std::vector<uint>{2, 3}));
}

TEST_CASE("the host hands the shader the pool producer's c3+0x60, and the layout follows it") {
    const std::vector<uint> records{plain, without_flag, with_flag};
    CHECK((populate(records, host_layout_word(0x0000d00au, 0x00000000u)) == std::vector<uint>{0, 1}));
    CHECK((populate(records, host_layout_word(0x0002d00au, 0x00000000u)) == std::vector<uint>{0, 2}));
    // (0x20000 everywhere else, or nowhere else, changes nothing)
    CHECK((populate(records, host_layout_word(0x0000d00au, 0xffffffffu)) == std::vector<uint>{0, 1}));
    CHECK((populate(records, host_layout_word(0x00020000u, 0x00000000u)) == std::vector<uint>{0, 2}));
}
