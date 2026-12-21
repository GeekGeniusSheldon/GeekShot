// The sun's shadow maps' bias while the camera jitter is on (sun_jitter_bias.h): which maps get it, and vk_draw.cpp's own
// sun_bias_slope with dynamic_state's bias lines and both its fast paths (cut) over consecutive draws. Not modelled: the shadow it makes on the
// castle's wall. RX_VK_SUN_JITTER_BIAS is read once: its off side runs in a process of its own.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/draw_key.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/sun_jitter_bias.h"
typedef struct MkwVkJitter { uint32_t width, height, phases; } MkwVkJitter;
namespace mkwvk {
struct Texture {};
struct NvnState {
    struct { uint32_t offset_en; } poly{};
    float poly_offset[3]{};   // (slope, units, clamp)
};
struct Targets {
    int n = 0;
    Texture* depth = nullptr;
    VkFormat depth_format = VK_FORMAT_D16_UNORM;
    uint32_t width = 3072, height = 3072;
    uint64_t rt_serial = 1;
};
struct Info { std::vector<int> texture_descriptors; };
struct Stage { VkShaderStageFlagBits vk_stage; Info info; };
struct Program { uint64_t key = 1; std::vector<Stage> stages; };
uint64_t dyn_gen = 0;   // (the state's generation: 0 none, so only the packed state is compared)
uint64_t state_dyn_gen(const NvnState&) { return dyn_gen; }
uint64_t program_wm_sig(const Program&) { return 0; }
uint64_t texture_destroy_generation() { return 0; }
uint64_t frame_no = 100;
uint64_t texture_frame_no() { return frame_no; }
MkwVkJitter chain{}, fsr3{};
MkwVkJitter temporal_jitter_sample() { return chain; }
namespace fsr3_inputs { MkwVkJitter jitter_sample() { return fsr3; } }
namespace program_hooks {
struct Targets { uint32_t colors = 0; bool depth = false; uint32_t width = 0, height = 0; };
struct Bias { float constant, clamp, slope; bool on; };
struct Table {
    bool pipelines_by_program = false, matches = false;
    uint64_t generation = 1;
    std::vector<int> pipelines{1};
    bool bias(uint64_t, const Targets&, Bias&) const { return matches; }   // (a match adds nothing: sun_shadow_bias=0,0)
};
}  // namespace program_hooks
const program_hooks::Table* hooks_now = nullptr;
const program_hooks::Table* program_hooks_now() { return hooks_now; }
enum { FC_DYN_FAST, FC_DYN_FULL, FC_DYN_CALLS };
#define FINE_N(c, n) ((void)0)
#define FINE_X(c, n) ((void)0)
#include "cut/sun_fns.inc"
bool tie_bias_wanted(const NvnState&, const Targets&, const Program&, const program_hooks::Table*, bool) { return false; }
struct DynState { float bias[3]; VkBool32 bias_en; int n; VkColorComponentFlags wm[8]; };
#include "cut/tie_dyn_types.inc"
struct CmdBound { DynState dyn{}; bool dyn_valid = false; DynFast dyn_fast; } cb;
CmdBound& bound() { return cb; }
struct Pass { uint32_t wm_or = 0, wm_n = 0; } ps;
Pass& pass() { return ps; }
bool dump_on() { return false; }
#define MKWVK_IN_VK_DRAW   // (the draw path's own: it notes the generations)
#include "cut/sun_gen_hit.inc"
int gen_hits = 0;
int bias_calls = 0;
float bias_set[3] = {0, 0, 0};
VkBool32 enable_set = 0;
void vkCmdSetDepthBias(int, float c, float k, float sl) { bias_calls++, bias_set[0] = c, bias_set[1] = k, bias_set[2] = sl; }
void vkCmdSetDepthBiasEnable(int, VkBool32 v) { enable_set = v; }
void draw(const NvnState& s, const Targets& at, const Program& p, const program_hooks::Table* hooks = nullptr) {
    const int cmd = 1;
    const VkPrimitiveTopology topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const bool mesh = false;
    hooks_now = hooks;
    if (dynamic_state_gen_hit(s, at, topo, mesh, p)) {   // (asked first, as the draw path does)
        gen_hits++;
        return;
    }
    float df[kDynF] = {s.poly_offset[0], s.poly_offset[1], s.poly_offset[2]};   // (the packed state holds the game's bias and the size)
    uint32_t du[kDynU] = {s.poly.offset_en, at.width, at.height, (uint32_t)at.n};
    uint8_t db[160] = {};
    const int nb = 16;
    const bool pipeline_hooks = hooks != nullptr, tie = false;
    const uint64_t hooks_gen = hooks ? 1 : 0;
#include "cut/sun_state_head.inc"
    DynState d;
    std::memset(&d, 0, sizeof d);
#include "cut/sun_state_tail.inc"
}
}  // namespace mkwvk
using namespace mkwvk;
namespace sj = mkwvk::sun_jitter;
static Texture map_depth;
static Targets sun_map(uint32_t side = 3072) {
    Targets at;
    at.depth = &map_depth, at.width = at.height = side;
    return at;
}
static Program caster(bool cut_out) {
    Program p;
    p.stages.push_back({VK_SHADER_STAGE_VERTEX_BIT, {{1}}});   // (a vertex stage's texture is no cut-out)
    p.stages.push_back({VK_SHADER_STAGE_FRAGMENT_BIT, {}});
    if (cut_out) p.stages[1].info.texture_descriptors.push_back(1);
    return p;
}
static bool biased(float slope = 2.0f) { return enable_set == 1 && bias_set[0] == 0.0f && bias_set[1] == 0.0f && bias_set[2] == slope; }
static bool unbiased() { return enable_set == 0 && bias_set[0] == 0.0f && bias_set[2] == 0.0f; }
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static int run_case(const char* c) {
    const Program wall = caster(false), leaves = caster(true);
    const NvnState s;
    chain = {1707, 960, 18};   // (DLSS at 67 % of 1440p)
    draw(s, sun_map(), wall);
    if (!std::strcmp(c, "off")) {
        NEED(unbiased());
        return 0;
    }
    NEED(biased());
    const int n = bias_calls;
    draw(s, sun_map(), wall);
    NEED(biased() && bias_calls == n);   // (the fast path keeps it)
    draw(s, sun_map(), leaves);
    NEED(unbiased());                    // (the same packed state, a cut-out caster: taken back)
    draw(s, sun_map(), wall);
    NEED(biased());
    draw(s, sun_map(768), wall);
    NEED(unbiased());                    // (a character's map)
    NvnState own;
    own.poly.offset_en = 1, own.poly_offset[0] = 7.0f, own.poly_offset[1] = 0.2f;
    draw(own, sun_map(), wall);
    NEED(enable_set == 1 && bias_set[2] == 7.0f && bias_set[0] == 0.2f);   // (another light's own bias)
    own.poly_offset[0] = own.poly_offset[1] = 0.0f;
    draw(own, sun_map(), wall);
    NEED(biased());                      // (the game's 0,0: none of its own)
    program_hooks::Table mod;
    mod.matches = true;
    draw(s, sun_map(), wall, &mod);
    NEED(unbiased());                    // (a mod's choice stands, a zero one too)
    mod.matches = false;
    draw(s, sun_map(), wall, &mod);
    NEED(biased());
    chain = {}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(unbiased());                    // (Upscaler Off)
    fsr3 = {1707, 960, 18}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(biased());                      // (FSR 3.1's own inputs)
    fsr3 = {854, 480, 64}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(biased(4.0f));                  // (the same packed state, half the lines: twice the slope)
    fsr3 = {1707, 960, 18}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(biased());
    Targets eye = sun_map(1080);
    eye.depth_format = VK_FORMAT_D32_SFLOAT;
    draw(s, eye, wall);
    NEED(unbiased());                    // (a headset's square scene depth)
    dyn_gen = 7;                         // (from here the state's generation stands: the fast path that packs nothing)
    draw(s, sun_map(), wall);
    NEED(biased() && gen_hits == 0);
    draw(s, sun_map(), wall);
    NEED(biased() && gen_hits == 1);
    draw(s, sun_map(), leaves);
    NEED(unbiased() && gen_hits == 1);   // (the program alone changed: not a hit)
    draw(s, sun_map(), leaves);
    NEED(unbiased() && gen_hits == 2);
    draw(s, sun_map(), wall);
    NEED(biased() && gen_hits == 2);
    fsr3 = {854, 480, 64}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(biased(4.0f) && gen_hits == 2);   // (the height alone changed: not a hit)
    draw(s, sun_map(), wall);
    NEED(biased(4.0f) && gen_hits == 3);
    fsr3 = {1707, 960, 18}, frame_no++;
    draw(s, sun_map(), wall);
    NEED(biased() && gen_hits == 3);
    return 0;
}

TEST_CASE("a sun map is 16-bit depth alone, square and past the characters' maps") {
    CHECK(sj::sun_map(0, true, 3072, 3072));
    CHECK(sj::sun_map(0, true, 769, 769));
    CHECK(!sj::sun_map(0, true, 768, 768));     // (a character's)
    CHECK(!sj::sun_map(0, true, 2560, 1440));   // (the scene's depth pass)
    CHECK(!sj::sun_map(1, true, 3072, 3072));
    CHECK(!sj::sun_map(0, false, 1080, 1080));  // (a headset's scene, 32-bit depth, or no depth)
}

TEST_CASE("the slope follows the internal height") {
    CHECK(sj::slope(960) == 2.0f);
    CHECK(sj::slope(480) == 4.0f);
    CHECK(sj::slope(1920) == 1.0f);
    CHECK(sj::slope(240) == sj::kSlopeMax);
    CHECK(sj::slope(0) == sj::kSlopeMax);
}

TEST_CASE("dynamic_state's bias over the sun map's draws, the switch on and off") {
    ScopedEnv on("RX_VK_SUN_JITTER_BIAS", nullptr);
    CHECK(run_self("on").status == 0);
    ScopedEnv off("RX_VK_SUN_JITTER_BIAS", "0");
    CHECK(run_self("off").status == 0);
}
LS_SELF_MAIN(run_case)
