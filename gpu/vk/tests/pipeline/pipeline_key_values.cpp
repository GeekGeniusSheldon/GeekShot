// A graphics pipeline's key keeps its value: keys are on players' disks (state list, predicted keys, notes), and a key one bit
// off is a pipeline rebuilt at every player's next start. draw_key.h (included first: it compiles alone) and vk_draw.cpp's
// key_inputs/pipeline_key (cut) are held to a restatement here and to keys pinned when the key moved to draw_key.h.
#include "gpu/vk/draw_key.h"
#include "check.h"
#include "source_text.h"
#include "gpu/render/rx_nvn.h"
#include <array>
#include <random>

namespace mkwvk {
struct NvnState {   // (the fields the key reads)
    nvn_blend_st blend[8]{};
    nvn_color_st color{};
    nvn_chmask_st chmask{0xffffffffu};
    nvn_ms_st ms{};
    nvn_poly_st poly{};
    uint32_t vattr[16]{};
    int nvattr = 0;
    nvn_vs_st vstream[16]{};
    bool depth_clamp = false;
};
static_assert(sizeof(nvn_blend_st) == 8, "a target's blend state is the 8 bytes the key mixes");
}
namespace Shader {
struct Info {
    struct { uint32_t mask = 0; bool Generic(int i) const { return (mask >> i & 1) != 0; } } loads;
    std::array<bool, 8> stores_frag_color{};
    std::array<uint8_t, 8> frag_color_components{};
};
}
namespace mkwvk {
struct Stage { VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT; Shader::Info info; };
struct Program { uint64_t key = 0, variant = 0; bool mesh = false, fallback = false; std::vector<Stage> stages; };
struct Texture;
#include "cut/key_targets.inc"
;
struct { bool eds3_blend = false, eds3_polygon = false, eds3_clamp = false, eds3_a2c = false; } dev;
#include "cut/key_draw.inc"
}
using namespace mkwvk;

struct Case {   // (an ordinary program's draw into one RGBA8 target with D24S8, every dynamic state)
    uint64_t key = 0x0123456789ABCDEF, variant = 0xFEDCBA9876543210;
    bool mesh = false, fallback = false, fragment = true;
    uint32_t loads = 0x0007;
    std::array<bool, 8> stores{true};
    std::array<uint8_t, 8> comps{0xF};
    std::array<uint32_t, 16> vattr{0x00000125, 0x00018225, 0x0802001D}, divisor{};
    int nvattr = 3;
    std::array<uint64_t, 8> blend{0x0000000C0CC89A08};
    uint32_t blend_en = 1, chmask = 0xFFFFFFFF, poly_mode = 2, depth_clamp = 0, a2c = 0;
    int n = 1;
    std::array<int, 8> formats{37};
    int depth = 129, samples = 1, topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    bool eds3_blend = true, eds3_polygon = true, eds3_clamp = true, eds3_a2c = true;
};

static uint64_t ref_mix(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h * 0xFF51AFD7ED558CCDull; }
static int ref_class(int t) { return t == 0 ? 0 : (t == 1 || t == 2 || t == 6 || t == 7) ? 1 : t == 10 ? 3 : 2; }
static uint64_t ref_mask(const Case& c, int i) {
    if (!c.fragment || i >= 8 || !c.stores[i]) return 0;
    return (c.chmask >> (4 * i)) & 0xF & (c.comps[i] ? c.comps[i] : 0xF);
}
static uint64_t ref_key(const Case& c) {
    if (c.n < 0 || c.n > 8) return 0;
    uint64_t key = ref_mix(ref_mix(c.key, c.variant), (uint64_t)ref_class(c.topo) << 8 | (uint64_t)c.samples);
    if (!c.mesh && !c.fallback) {
        for (int i = 0; i < 16; i++)
            if (c.loads >> i & 1) key = ref_mix(key, (uint64_t)c.vattr[i] << 8 | (i < c.nvattr ? 1 : 0));
        for (int i = 0; i < 16; i++) key = ref_mix(key, c.divisor[i]);
    }
    for (int i = 0; i < c.n; i++) {
        key = ref_mix(key, (uint64_t)c.formats[i]);
        if (!c.eds3_blend) key = ref_mix(key, c.blend_en >> i & 1 ? c.blend[i] : 0);
    }
    key = ref_mix(key, (uint64_t)c.depth);
    if (!c.eds3_blend) {
        uint64_t wm = 0;
        for (int i = 0; i < c.n; i++) wm |= ref_mask(c, i) << (4 * i);
        key = ref_mix(key, wm << 8 | c.blend_en);
    }
    if (!c.eds3_polygon) key = ref_mix(key, c.poly_mode);
    if (!c.eds3_clamp) key = ref_mix(key, c.depth_clamp);
    if (!c.eds3_a2c) key = ref_mix(key, c.a2c);
    return key;
}

static uint64_t header_key(const Case& c) {   // (draw_key.h's, from the inputs key_inputs is to read)
    KeyInputs k;
    k.prog = c.key, k.variant = c.variant, k.topo_class = ref_class(c.topo), k.samples = c.samples;
    k.vertex_input = !c.mesh && !c.fallback, k.loads = c.loads;
    for (int i = 0; i < 16; i++) k.vattr[i] = c.vattr[i], k.divisor[i] = c.divisor[i];
    for (int i = 0; i < 8; i++) k.color_format[i] = c.formats[i], k.blend[i] = c.blend[i];
    uint64_t wm = 0;
    if (!c.eds3_blend)
        for (int i = 0; i < std::max(0, std::min(c.n, 8)); i++) wm |= ref_mask(c, i) << (4 * i);
    k.nvattr = c.nvattr, k.n = c.n, k.depth_format = c.depth, k.blend_en = c.blend_en, k.write_masks = wm;
    k.poly_mode = c.poly_mode, k.depth_clamp = c.depth_clamp, k.a2c = c.a2c;
    k.eds3_blend = c.eds3_blend, k.eds3_polygon = c.eds3_polygon, k.eds3_clamp = c.eds3_clamp, k.eds3_a2c = c.eds3_a2c;
    return pipeline_key(k);
}

static uint64_t draw_key(const Case& c) {   // (vk_draw.cpp's, from a program, a state, targets and a device)
    Program p;
    p.key = c.key, p.variant = c.variant, p.mesh = c.mesh, p.fallback = c.fallback;
    if (c.mesh) p.stages.push_back(Stage{VK_SHADER_STAGE_MESH_BIT_EXT, {}});
    if (c.fallback) p.stages.push_back(Stage{VK_SHADER_STAGE_COMPUTE_BIT, {}});
    Stage v;
    v.info.loads.mask = c.loads;   // (a mesh program has none in the game: the key must not read it)
    p.stages.push_back(v);
    if (c.fragment) {
        Stage f{VK_SHADER_STAGE_FRAGMENT_BIT, {}};
        f.info.stores_frag_color = c.stores, f.info.frag_color_components = c.comps;
        p.stages.push_back(f);
    }
    NvnState s;
    for (int i = 0; i < 16; i++) s.vattr[i] = c.vattr[i], s.vstream[i].divisor = c.divisor[i], s.vstream[i].stride = 16;
    std::memcpy(s.blend, c.blend.data(), sizeof s.blend);
    s.nvattr = c.nvattr, s.color.blend_en = c.blend_en, s.chmask.mask = c.chmask, s.poly.mode = c.poly_mode;
    s.depth_clamp = c.depth_clamp, s.ms.a2c = (uint8_t)c.a2c;
    Targets at;
    for (int i = 0; i < 8; i++) at.color_format[i] = (VkFormat)c.formats[i];
    at.n = c.n, at.depth_format = (VkFormat)c.depth, at.samples = (VkSampleCountFlagBits)c.samples;
    dev.eds3_blend = c.eds3_blend, dev.eds3_polygon = c.eds3_polygon, dev.eds3_clamp = c.eds3_clamp, dev.eds3_a2c = c.eds3_a2c;
    return pipeline_key(p, s, at, (VkPrimitiveTopology)c.topo);
}

static std::vector<std::pair<Case, uint64_t>> pinned() {
    std::vector<std::pair<Case, uint64_t>> out;
    out.push_back({Case{}, 0x37F544B111B166C4});
    Case c;
    c.eds3_blend = c.eds3_polygon = c.eds3_clamp = c.eds3_a2c = false, c.depth_clamp = 1, c.a2c = 1, c.chmask = 0xFFFFFF7F;
    out.push_back({c, 0x71016158448EB905});
    c = Case{};
    c.mesh = true, c.n = 3, c.formats = {97, 37, 122}, c.stores = {true, true, true}, c.comps = {0xF, 0x7, 0}, c.depth = 126, c.samples = 4;
    c.eds3_blend = false, c.blend_en = 5, c.blend = {0x11, 0x22, 0x33};
    out.push_back({c, 0xDF1809A5234809DC});
    c = Case{};
    c.n = 0, c.formats = {}, c.depth = 130, c.topo = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, c.divisor = {0, 1};
    out.push_back({c, 0x86829E887C91ADE7});
    return out;
}

static std::vector<Case> made_up() {   // (every branch of the key, many times, from a fixed seed)
    std::mt19937_64 r(1340);
    auto pick = [&](std::initializer_list<uint64_t> l) { return *(l.begin() + r() % l.size()); };
    auto chance = [&](double p) { return (r() % 1000) < p * 1000; };
    std::vector<Case> out;
    for (int i = 0; i < 160; i++) {
        Case c;
        const int kind = (int)(r() % 4);
        c.key = r(), c.variant = r(), c.mesh = kind == 2, c.fallback = kind == 3, c.fragment = chance(0.9), c.loads = r() & 0xFFFF;
        for (int k = 0; k < 8; k++) c.stores[k] = chance(0.7), c.comps[k] = (uint8_t)pick({0, 0xF, 0x7, 0x1, 0x8, 0x10, 0xF3});
        for (int k = 0; k < 16; k++) c.vattr[k] = (uint32_t)r(), c.divisor[k] = (uint32_t)pick({0, 0, 1, 2, 0xFFFFFFFF});
        c.nvattr = (int)(r() % 17), c.n = (int)pick({0, 1, 1, 2, 3, 4, 8});
        for (int k = 0; k < 8; k++)
            c.blend[k] = r() & ((1ull << 37) - 1), c.formats[k] = k < c.n ? (int)pick({0, 9, 37, 43, 44, 50, 64, 97, 109, 122}) : 0;
        c.blend_en = r() & 0xFF, c.chmask = (uint32_t)r(), c.poly_mode = r() % 4, c.depth_clamp = r() % 2, c.a2c = (uint32_t)pick({0, 1, 1, 0xFF});
        c.depth = (int)pick({0, 124, 126, 129, 130}), c.samples = (int)pick({1, 1, 4, 8}), c.topo = (int)(r() % 11);
        c.eds3_blend = chance(0.5), c.eds3_polygon = chance(0.5), c.eds3_clamp = chance(0.5), c.eds3_a2c = chance(0.5);
        if (i < 4) c.eds3_blend = c.eds3_polygon = c.eds3_clamp = c.eds3_a2c = i % 2 == 0;   // (the devices at the two ends)
        out.push_back(c);
    }
    return out;
}

TEST_CASE("the keys on players' disks: restated, from draw_key.h alone and from a draw") {
    CHECK(mix(0, 0) == 0x2E72B4654E79D8D1);
    CHECK(mix(1, 2) == 0x02305A38913298DE);
    CHECK(mix(0x0123456789ABCDEF, 0xFEDCBA9876543210) == 0x1DD0346BF10E3683);
    std::vector<Case> cases;
    for (const auto& [c, want] : pinned()) {
        CHECK(ref_key(c) == want);
        cases.push_back(c);
    }
    for (const Case& c : made_up()) cases.push_back(c);
    for (size_t i = 0; i < cases.size(); i++) {
        CAPTURE(i);
        const uint64_t want = ref_key(cases[i]);
        CHECK(header_key(cases[i]) == want);
        CHECK(draw_key(cases[i]) == want);
    }
    KeyInputs k;
    for (int n : {9, -1}) {
        k.n = n;
        CHECK(pipeline_key(k) == 0);
    }   // (more colour targets than a pipeline has, or fewer than none)
    Case c;
    for (int n : {9, -1}) {
        c.n = n;
        CHECK(draw_key(c) == 0);
    }
}

TEST_CASE("the NVN to Vulkan maps that moved with the key") {
    VkPrimitiveTopology t = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    const std::pair<int, VkPrimitiveTopology> topologies[] = {
        {NVN_DRAW_PRIMITIVE_POINTS, VK_PRIMITIVE_TOPOLOGY_POINT_LIST}, {NVN_DRAW_PRIMITIVE_TRIANGLES, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        {NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}, {NVN_DRAW_PRIMITIVE_POLYGON, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN},
        {NVN_DRAW_PRIMITIVE_QUADS, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST}, {NVN_DRAW_PRIMITIVE_PATCHES, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST},
        {NVN_DRAW_PRIMITIVE_LINE_STRIP_ADJACENCY, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY}};
    for (const auto& [nvn, vk] : topologies) CHECK((topology(nvn, t) && t == vk));
    t = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    CHECK((!topology(NVN_DRAW_PRIMITIVE_LINE_LOOP, t) && !topology(NVN_DRAW_PRIMITIVE_QUAD_STRIP, t)));
    CHECK((!topology(-1, t) && !topology(1000, t) && t == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM));
    CHECK((topology_class(VK_PRIMITIVE_TOPOLOGY_POINT_LIST) == 0 && topology_class(VK_PRIMITIVE_TOPOLOGY_LINE_STRIP) == 1));
    CHECK((topology_class(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) == 2 && topology_class(VK_PRIMITIVE_TOPOLOGY_PATCH_LIST) == 3));
    CHECK((blend_factor(NVN_BLEND_FUNC_ZERO) == VK_BLEND_FACTOR_ZERO && blend_factor(NVN_BLEND_FUNC_ONE) == VK_BLEND_FACTOR_ONE));
    CHECK(blend_factor(NVN_BLEND_FUNC_SRC_ALPHA) == VK_BLEND_FACTOR_SRC_ALPHA);
    CHECK(blend_factor(NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA) == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    CHECK(blend_factor(NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA) == VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA);
    CHECK((blend_factor(0) == VK_BLEND_FACTOR_ONE && blend_factor(0x7F) == VK_BLEND_FACTOR_ONE));
    CHECK((blend_op(NVN_BLEND_EQUATION_SUB) == VK_BLEND_OP_SUBTRACT && blend_op(NVN_BLEND_EQUATION_MAX) == VK_BLEND_OP_MAX));
    CHECK((blend_op(NVN_BLEND_EQUATION_REVERSE_SUB) == VK_BLEND_OP_REVERSE_SUBTRACT && blend_op(NVN_BLEND_EQUATION_MIN) == VK_BLEND_OP_MIN));
    CHECK((blend_op(0) == VK_BLEND_OP_ADD && blend_op(7) == VK_BLEND_OP_ADD));
    const std::pair<int, VkFormat> formats[] = {{0x01, VK_FORMAT_R8_UNORM}, {0x04, VK_FORMAT_R8_SINT}, {0x05, VK_FORMAT_R16_SFLOAT},
        {0x0A, VK_FORMAT_R32_SFLOAT}, {0x16, VK_FORMAT_R32G32_SFLOAT}, {0x22, VK_FORMAT_R32G32B32_SFLOAT}, {0x25, VK_FORMAT_R8G8B8A8_UNORM},
        {0x30, VK_FORMAT_R32G32B32A32_SINT}, {0x51, VK_FORMAT_R8_UINT}, {0x52, VK_FORMAT_R8_SINT}, {0x67, VK_FORMAT_R32G32B32A32_UINT},
        {0x68, VK_FORMAT_R32G32B32A32_SINT}, {NVN_FORMAT_RGB10A2, VK_FORMAT_A2B10G10R10_UNORM_PACK32}, {NVN_FORMAT_BGRA8, VK_FORMAT_B8G8R8A8_UNORM},
        {0, VK_FORMAT_UNDEFINED}};
    for (const auto& [nvn, vk] : formats) CHECK(vertex_format(nvn) == vk);
    CHECK((compare_op(1) == VK_COMPARE_OP_NEVER && compare_op(8) == VK_COMPARE_OP_ALWAYS && compare_op(4) == VK_COMPARE_OP_LESS_OR_EQUAL));
    CHECK((compare_op(0) == VK_COMPARE_OP_ALWAYS && compare_op(9) == VK_COMPARE_OP_ALWAYS));
    CHECK((stencil_op(1) == VK_STENCIL_OP_KEEP && stencil_op(8) == VK_STENCIL_OP_DECREMENT_AND_WRAP));
    CHECK((stencil_op(0) == VK_STENCIL_OP_KEEP && stencil_op(9) == VK_STENCIL_OP_KEEP));
}

TEST_CASE("draw_key.h is the one place of the arithmetic") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), key_h = read_repo_file("gpu/vk/draw_key.h");
    for (const char* fn : {"uint64_t mix(uint64_t h, uint64_t v) {", "uint64_t pipeline_key(const KeyInputs& k) {"})
        CHECK_MESSAGE((!src_has(draw, fn) && src_count(key_h, fn) == 1), fn);
    const std::string wrapper = src_block(draw, "uint64_t pipeline_key(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo) {");
    CHECK((src_has(wrapper, "return pipeline_key(key_inputs(p, s, at, topo));") && !src_has(wrapper, "mix(")));
    CHECK(!src_has(src_block(draw, "KeyInputs key_inputs("), "mix("));
}
