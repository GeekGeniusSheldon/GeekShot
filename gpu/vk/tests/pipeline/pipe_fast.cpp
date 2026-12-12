// RX_VK_PIPE_FAST (pipe_fast.h, taken whole as a cut for its mutants): the EDS3-aware 256x2 L1 pipeline cache and its
// direct key, bit-exact with draw_key.h's pipeline_key over vk_draw.cpp's key inputs (cut); ABA on Program*, MRU eviction.
#include "check.h"
#include "std_all.h"
#include "src_rules.h"
#include "draw_key.h"
#include "cut/pipe_fast_header.inc"
namespace Shader {
struct LoadsMask {
    uint16_t mask = 0;
    bool Generic(size_t i) const { return i < 16 && ((mask >> i) & 1u) != 0; }
};
struct Info {
    LoadsMask loads{};
    bool stores_frag_color[8]{};
    uint8_t frag_color_components[8]{};
};
} // namespace Shader
namespace mkwvk {
#include "cut/pipe_fast_nvn_types.inc"
struct Stage {
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    Shader::Info info{};
};
struct Program {
    uint64_t key = 0;
    uint64_t variant = 0;
    bool mesh = false;
    bool fallback = false;
    std::vector<Stage> stages{};
};
struct NvnState {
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
struct Targets {
    VkFormat color_format[8]{};
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    int n = 0;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};
struct Device {
    bool eds3_blend = false;
    bool eds3_polygon = false;
    bool eds3_clamp = false;
    bool eds3_a2c = false;
};
Device dev;
struct PipeEntry {
    uint64_t id = 0;
    bool ready = false;
};
#include "cut/pipe_fast_key.inc"
} // namespace mkwvk
using namespace mkwvk;
#define EXPECT(x) CHECK_MESSAGE((x), #x)
static uint64_t xorshift64(uint64_t& s) {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1Dull;
}
static Program make_program(uint64_t key, uint64_t var, bool mesh, bool fallback, uint16_t vloads,
                            uint8_t stores_mask, const uint8_t comps[8]) {
    Program p;
    p.key = key;
    p.variant = var;
    p.mesh = mesh;
    p.fallback = fallback;
    if (!mesh) {
        Stage vs;
        vs.vk_stage = fallback ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        vs.info.loads.mask = vloads;
        p.stages.push_back(vs);
    } else {
        Stage ms;
        ms.vk_stage = VK_SHADER_STAGE_MESH_BIT_EXT;
        p.stages.push_back(ms);
    }
    Stage fs;
    fs.vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    for (int i = 0; i < 8; i++) {
        fs.info.stores_frag_color[i] = ((stores_mask >> i) & 1u) != 0;
        fs.info.frag_color_components[i] = comps ? comps[i] : 0xFu;
    }
    p.stages.push_back(fs);
    return p;
}

TEST_CASE("compute_pipeline_key == draw_key.h pipeline_key across the EDS3 combinations, mesh, fallback and targets") {
    static constexpr VkPrimitiveTopology topos[] = {
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        VK_PRIMITIVE_TOPOLOGY_PATCH_LIST,
    };
    static constexpr VkSampleCountFlagBits samples[] = {
        VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_2_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT,
    };
    static constexpr VkFormat fmts[] = {
        VK_FORMAT_UNDEFINED, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_R32_UINT,
    };
    pipe_fast::StateT<PipeEntry> st;
    uint64_t rng = 0x123456789abcdef0ull;
    const uint8_t comps[8]{0xFu, 0x7u, 0x3u, 0x0u, 0xAu, 0x5u, 0xCu, 0xFu};
    for (int eds = 0; eds < 16; eds++) {
        dev.eds3_blend = (eds & 1) != 0;
        dev.eds3_polygon = (eds & 2) != 0;
        dev.eds3_clamp = (eds & 4) != 0;
        dev.eds3_a2c = (eds & 8) != 0;
        const uint8_t eds_mask = pipe_fast::make_eds_mask(dev.eds3_blend, dev.eds3_polygon, dev.eds3_clamp, dev.eds3_a2c);
        for (int mode = 0; mode < 3; mode++) {
            const bool mesh = (mode == 1);
            const bool fb = (mode == 2);
            const uint16_t vloads = (uint16_t)(xorshift64(rng) & 0xFFFFu);
            Program p = make_program(xorshift64(rng), xorshift64(rng), mesh, fb, vloads, 0xDBu, comps);
            for (int n = -1; n <= 9; n++) {
                NvnState s{};
                s.nvattr = (int)(xorshift64(rng) % 20);
                for (int i = 0; i < 16; i++) {
                    s.vattr[i] = (uint32_t)xorshift64(rng);
                    s.vstream[i].divisor = (uint32_t)(xorshift64(rng) % 5);
                }
                s.color.blend_en = (uint32_t)(xorshift64(rng) & 0xFFu);
                s.chmask.mask = (uint32_t)xorshift64(rng);
                s.poly.mode = (uint32_t)(xorshift64(rng) & 3u);
                s.depth_clamp = (xorshift64(rng) & 1u) != 0;
                s.ms.a2c = (uint8_t)(xorshift64(rng) & 0xFFu);
                for (int i = 0; i < 8; i++) {
                    uint64_t b = xorshift64(rng);
                    std::memcpy(&s.blend[i], &b, 8);
                }
                Targets at{};
                at.n = n;
                at.samples = samples[xorshift64(rng) % 4];
                at.depth_format = (xorshift64(rng) & 1u) ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_D24_UNORM_S8_UINT;
                for (int i = 0; i < 8 && i < n; i++) {
                    at.color_format[i] = fmts[xorshift64(rng) % 6];
                }
                const VkPrimitiveTopology topo = topos[xorshift64(rng) % 4];
                const int topo_c = topology_class(topo);
                const uint64_t want = pipeline_key(p, s, at, topo);
                const uint64_t got = pipe_fast::compute_pipeline_key(st, p, s, at, topo_c, eds_mask);
                EXPECT(got == want);
            }
        }
    }
}

TEST_CASE("dynamic state under EDS3 keeps the L1 entry; what the key holds misses it") {
    const uint8_t comps[8]{0x7u, 0xFu, 0x0u, 0xFu, 0xFu, 0xFu, 0xFu, 0xFu};
    Program gfx = make_program(0x1111ull, 0x2222ull, false, false, 0x0005u, 0x03u, comps);
    Program mesh = make_program(0x3333ull, 0x4444ull, true, false, 0xFFFFu, 0xFFu, comps);
    Program fb = make_program(0x5555ull, 0x6666ull, false, true, 0xFFFFu, 0xFFu, comps);
    NvnState s{};
    s.nvattr = 3;
    s.vattr[0] = 0x101u;
    s.vattr[1] = 0x202u;
    s.vattr[2] = 0x303u;
    s.vstream[0].divisor = 1;
    s.vstream[14].divisor = 2;
    s.color.blend_en = 0x82u; // target 1 enabled, target 0 disabled, bit 7 set (> n)
    s.chmask.mask = 0x0000FF77u;
    s.poly.mode = 1;
    s.depth_clamp = false;
    s.ms.a2c = 1;
    uint64_t b0 = 0xAAAABBBBCCCCDDDDull, b1 = 0x1111222233334444ull;
    std::memcpy(&s.blend[0], &b0, 8);
    std::memcpy(&s.blend[1], &b1, 8);
    Targets at{};
    at.n = 2;
    at.samples = VK_SAMPLE_COUNT_1_BIT;
    at.color_format[0] = VK_FORMAT_R8G8B8A8_UNORM;
    at.color_format[1] = VK_FORMAT_R16G16B16A16_SFLOAT;
    at.depth_format = VK_FORMAT_D32_SFLOAT;
    {
        dev.eds3_blend = dev.eds3_polygon = dev.eds3_clamp = dev.eds3_a2c = true;
        const uint8_t eds = pipe_fast::make_eds_mask(true, true, true, true);
        pipe_fast::StateT<PipeEntry> st;
        PipeEntry pe{1, true};
        uint16_t vl = 0;
        uint32_t fwm = 0;
        const uint64_t k0 = pipe_fast::compute_pipeline_key(st, gfx, s, at, 2, eds, &vl, &fwm);
        EXPECT(vl == 0x0005u);
        pipe_fast::store(st, &pe, gfx, s, at, 2, eds, vl, fwm);
        EXPECT(pipe_fast::lookup(st, gfx, s, at, 2, eds) == &pe);
        NvnState s2 = s;
        s2.vattr[1] = 0x999999u;       // inactive in vloads_mask
        s2.nvattr = 10;                // still >= all active bits (0, 2)
        s2.color.blend_en = 0xFFu;     // dynamic under eds3_blend
        s2.chmask.mask = 0u;           // dynamic under eds3_blend
        std::memset(s2.blend, 0x5A, sizeof s2.blend);
        s2.poly.mode = 2;              // dynamic under eds3_polygon
        s2.depth_clamp = true;         // dynamic under eds3_clamp
        s2.ms.a2c = 0;                 // dynamic under eds3_a2c
        Targets at2 = at;
        at2.color_format[2] = VK_FORMAT_R32_SFLOAT; // index >= n (unused)
        EXPECT(pipe_fast::compute_pipeline_key(st, gfx, s2, at2, 2, eds) == k0);
        EXPECT(pipe_fast::lookup(st, gfx, s2, at2, 2, eds) == &pe);
        NvnState s3 = s;
        s3.vattr[2] ^= 1u;
        EXPECT(pipe_fast::lookup(st, gfx, s3, at, 2, eds) == nullptr);
        NvnState s4 = s;
        s4.nvattr = 2;
        EXPECT(pipe_fast::lookup(st, gfx, s4, at, 2, eds) == nullptr);
        NvnState s5 = s;
        s5.vstream[15].divisor = 7;
        EXPECT(pipe_fast::lookup(st, gfx, s5, at, 2, eds) == nullptr);
        Targets at3 = at;
        const uint32_t gfx_set = pipe_fast::l1_set_index(
            (uint64_t)(uintptr_t)&gfx, gfx.key, gfx.variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
            (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u);
        uint32_t col_df = (uint32_t)VK_FORMAT_D16_UNORM;
        while (col_df == (uint32_t)at.depth_format ||
               pipe_fast::l1_set_index(
                   (uint64_t)(uintptr_t)&gfx, gfx.key, gfx.variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
                   col_df, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u) != gfx_set) {
            col_df++;
        }
        at3.depth_format = (VkFormat)col_df;
        EXPECT(pipe_fast::lookup(st, gfx, s, at3, 2, eds) == nullptr);
    }
    for (Program* mp : {&mesh, &fb}) {
        dev.eds3_blend = dev.eds3_polygon = dev.eds3_clamp = dev.eds3_a2c = true;
        const uint8_t eds = pipe_fast::make_eds_mask(true, true, true, true);
        pipe_fast::StateT<PipeEntry> st;
        PipeEntry pe{2, true};
        uint16_t vl = 0;
        uint32_t fwm = 0;
        const uint64_t km = pipe_fast::compute_pipeline_key(st, *mp, s, at, 2, eds, &vl, &fwm);
        EXPECT(vl == 0u);
        pipe_fast::store(st, &pe, *mp, s, at, 2, eds, vl, fwm);
        NvnState sm = s;
        sm.nvattr = 0;
        for (int i = 0; i < 16; i++) {
            sm.vattr[i] ^= 0xDEADBEEFu;
            sm.vstream[i].divisor = (uint32_t)(i + 3);
        }
        EXPECT(pipe_fast::compute_pipeline_key(st, *mp, sm, at, 2, eds) == km);
        EXPECT(pipe_fast::lookup(st, *mp, sm, at, 2, eds) == &pe);
    }
    {
        dev.eds3_blend = dev.eds3_polygon = dev.eds3_clamp = dev.eds3_a2c = false;
        const uint8_t eds = pipe_fast::make_eds_mask(false, false, false, false);
        pipe_fast::StateT<PipeEntry> st;
        PipeEntry pe{3, true};
        uint16_t vl = 0;
        uint32_t fwm = 0;
        const uint64_t kb = pipe_fast::compute_pipeline_key(st, gfx, s, at, 2, eds, &vl, &fwm);
        pipe_fast::store(st, &pe, gfx, s, at, 2, eds, vl, fwm);
        EXPECT(pipe_fast::lookup(st, gfx, s, at, 2, eds) == &pe);
        NvnState sb = s;
        std::memset(&sb.blend[0], 0x12, 8);
        std::memset(&sb.blend[2], 0x34, 8);
        sb.chmask.mask |= 0xFFFF0008u; // target 0 alpha (unwritten by shader), targets 4..7 (>= n)
        EXPECT(pipe_fast::compute_pipeline_key(st, gfx, sb, at, 2, eds) == kb);
        EXPECT(pipe_fast::lookup(st, gfx, sb, at, 2, eds) == &pe);
        NvnState sb1 = s;
        uint64_t b1_new = b1 ^ 1ull;
        std::memcpy(&sb1.blend[1], &b1_new, 8);
        EXPECT(pipe_fast::lookup(st, gfx, sb1, at, 2, eds) == nullptr);
        NvnState sb2 = s;
        sb2.color.blend_en ^= 0x40u;
        EXPECT(pipe_fast::lookup(st, gfx, sb2, at, 2, eds) == nullptr);
        NvnState sb3 = s;
        sb3.chmask.mask ^= 0x1u;
        EXPECT(pipe_fast::lookup(st, gfx, sb3, at, 2, eds) == nullptr);
        NvnState sb4 = s;
        sb4.poly.mode ^= 1u;
        EXPECT(pipe_fast::lookup(st, gfx, sb4, at, 2, eds) == nullptr);
        NvnState sb5 = s;
        sb5.depth_clamp = !sb5.depth_clamp;
        EXPECT(pipe_fast::lookup(st, gfx, sb5, at, 2, eds) == nullptr);
        NvnState sb6 = s;
        sb6.ms.a2c ^= 1u;
        EXPECT(pipe_fast::lookup(st, gfx, sb6, at, 2, eds) == nullptr);
    }
}

TEST_CASE("a reused Program address with another key or variant misses; 2-way MRU eviction") {
    const uint8_t eds = pipe_fast::make_eds_mask(true, true, true, true);
    const uint8_t comps[8]{0xFu, 0xFu, 0xFu, 0xFu, 0xFu, 0xFu, 0xFu, 0xFu};
    pipe_fast::StateT<PipeEntry> st;
    NvnState s{};
    Targets at{};
    at.n = 1;
    at.samples = VK_SAMPLE_COUNT_1_BIT;
    at.color_format[0] = VK_FORMAT_R8G8B8A8_UNORM;
    Program p = make_program(0x1000ull, 0x1ull, false, false, 0x0001u, 0x01u, comps);
    PipeEntry pe_a{10, true};
    uint16_t vl = 0;
    uint32_t fwm = 0;
    (void)pipe_fast::compute_pipeline_key(st, p, s, at, 2, eds, &vl, &fwm);
    EXPECT(vl == 0x0001u);
    pipe_fast::store(st, &pe_a, p, s, at, 2, eds, vl, fwm);
    EXPECT(pipe_fast::lookup(st, p, s, at, 2, eds) == &pe_a);
    const uint32_t s_a = pipe_fast::l1_set_index(
        (uint64_t)(uintptr_t)&p, p.key, p.variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
        (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u);
    uint64_t colliding_var = 0x2ull;
    while (pipe_fast::l1_set_index(
               (uint64_t)(uintptr_t)&p, p.key, colliding_var, 2, (uint32_t)at.samples, (uint8_t)at.n,
               (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u) != s_a) {
        colliding_var++;
    }
    p.variant = colliding_var;
    EXPECT(pipe_fast::lookup(st, p, s, at, 2, eds) == nullptr);
    p.stages[0].info.loads.mask = 0x0003u;
    (void)pipe_fast::compute_pipeline_key(st, p, s, at, 2, eds, &vl, &fwm);
    EXPECT(vl == 0x0003u); // LoadsEntry missed due to variant change!
    uint64_t colliding_key = 0x2000ull;
    p.variant = 0x1ull;
    while (pipe_fast::l1_set_index(
               (uint64_t)(uintptr_t)&p, colliding_key, p.variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
               (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u) != s_a) {
        colliding_key++;
    }
    p.key = colliding_key;
    EXPECT(pipe_fast::lookup(st, p, s, at, 2, eds) == nullptr);
    (void)pipe_fast::compute_pipeline_key(st, p, s, at, 2, eds, &vl, &fwm);
    EXPECT(vl == 0x0003u); // LoadsEntry missed due to key change!
    Program pa = make_program(0xAA00ull, 1ull, false, false, 0x1u, 1u, comps);
    const uint32_t target_set = pipe_fast::l1_set_index(
        (uint64_t)(uintptr_t)&pa, pa.key, pa.variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
        (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u);
    std::vector<std::unique_ptr<Program>> pool;
    for (uint64_t k = 1; pool.size() < 2; k++) {
        auto cand = std::make_unique<Program>(make_program(0xCC0000ull + k, 1ull, false, false, 0x1u, 1u, comps));
        const uint32_t set = pipe_fast::l1_set_index(
            (uint64_t)(uintptr_t)cand.get(), cand->key, cand->variant, 2, (uint32_t)at.samples, (uint8_t)at.n,
            (uint32_t)at.depth_format, eds, 1u, (uint32_t)at.color_format[0], 0u, 0u, 0u, 0u);
        if (set == target_set) pool.push_back(std::move(cand));
    }
    Program& pb = *pool[0];
    Program& pc = *pool[1];
    PipeEntry pe1{101, true}, pe2{102, true}, pe3{103, true};
    pipe_fast::store(st, &pe1, pa, s, at, 2, eds, 0x1u, 0xFu);
    pipe_fast::store(st, &pe2, pb, s, at, 2, eds, 0x1u, 0xFu);
    EXPECT(pipe_fast::lookup(st, pb, s, at, 2, eds) == &pe2);
    EXPECT(pipe_fast::lookup(st, pa, s, at, 2, eds) == &pe1);
    pipe_fast::store(st, &pe3, pc, s, at, 2, eds, 0x1u, 0xFu);
    EXPECT(pipe_fast::lookup(st, pa, s, at, 2, eds) == &pe1);
    EXPECT(pipe_fast::lookup(st, pc, s, at, 2, eds) == &pe3);
    EXPECT(pipe_fast::lookup(st, pb, s, at, 2, eds) == nullptr);
}

TEST_CASE("wiring: the switch, graphics_pipeline's lookup, compute and store, its close") {
    CHECK(src_has(read_repo_file("gpu/vk/switches.def"), "SW(RX_VK_PIPE_FAST,"));
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "#include \"pipe_fast.h\""));
    CHECK(src_has(src_block(draw, "void draw_begin_recording("), "pipe_fast_begin_recording();"));
    src_has_all(src_block(draw, "PipeEntry* graphics_pipeline("), {"mkwvk::pipe_fast::lookup(", "mkwvk::pipe_fast::compute_pipeline_key(",
                "mkwvk::pipe_fast::store(", "pipe_fast_check_record("});
    CHECK(src_has(read_repo_file("gpu/vk/vk_draw.h"), "void pipe_fast_close();"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_main.cpp"), "pipe_fast_close();"));
}
