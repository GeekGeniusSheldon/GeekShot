// The output effects' last passes have a pipeline in the format the HDR nits stage draws in (vk_effects.cpp make_output,
// nits_format, fx_output_run; docs/modding/gfx.md's nitsFormat). The stage draws all its effects in ONE format: full floats
// while a running effect of it asks for them, on a GPU that is not small. make_output once made that pipeline only for the
// effect that asked, so an effect with `hdr: true` alone beside Colour vision was drawn with a null one.
#include "check.h"
#include "game/game.h"
#include "gpu/vk/mod_gfx.h"
#include "std_all.h"

namespace {

// (Vulkan and vk_effects.cpp's types, as far as the cut code uses them)
typedef const void* VkPipeline;
typedef int VkShaderModule;
typedef int VkFormat;
#define VK_NULL_HANDLE nullptr
struct { void* device = nullptr; } dev;
void vkDestroyShaderModule(void*, VkShaderModule, const void*) {}
VkFormat out_format(int f) { return f; }

struct OutStep {
    GameOutStep out{};
    VkPipeline pipe[3]{};
};
struct Effect {
    MkwVkEffect e{};
    VkPipeline pipe = VK_NULL_HANDLE;
    std::vector<OutStep> steps;
    int hdr = 0;
    bool failed = false;
    std::string why;
};
struct State {
    std::vector<Effect> fx;
    std::set<uint64_t> player_off;
    int olayout = 0;
};
struct Taken {
    GameOutStep out{};
};
void logf(const char*, ...) {}

bool refuse32 = false;    // (the driver refuses RGBA32F pipelines)
bool small_now = false;   // (the GPU is small or integrated)
bool small_gpu() { return small_now; }
bool full_floats_here(State&) { return !small_gpu(); }
VkPipeline graphics(State&, VkShaderModule, int, VkFormat f) {
    static const char token = 0;
    return refuse32 && f == GAME_OUT_RGBA32F ? nullptr : &token;
}

/// make_output's loop for one pass: its pipelines, as the source makes them
bool make_pass(State& s, Effect& ef, int format, bool last) {
    VkShaderModule frag{};
    Taken t;
    t.out.format = format;
    OutStep st;
    st.out = t.out;
#include "cut/fx_nits_pipelines.inc"
    ef.steps.push_back(st);
    return true;
}

#include "cut/fx_nits_stage.inc"

/// The format fx_output_run binds an effect's last pass in, at that stage
int bound_format(State& s, int stage, int present) {
    struct { int present; } f{present};
    const int c = stage == MKWVK_FX_STAGE_NITS ? 1 : 0;
#include "cut/fx_nits_stage_format.inc"
    const bool last = true;
    OutStep st;
#include "cut/fx_nits_pass_format.inc"
    return fi;
}

Effect effect(uint64_t id, int hdr) {
    Effect ef;
    ef.e.id = id, ef.e.on = 1, ef.e.point = MKWVK_FX_OUTPUT, ef.hdr = hdr;
    return ef;
}

const std::string kHdr[] = {"SDR only", "hdr", "hdr in rgba32f"};
const std::string kPresent[] = {"SDR", "Expanded HDR", "Native HDR"};

/// Two effects of kinds a and b, the driver refusing the full-float pipeline of the `refused`th (0: of none): every way the
/// game presents, both stages, and each effect switched off or not
void two_effects(int a, int b, int refused) {
    State s;
    for (int hdr : {a, b}) {
        const int id = (int)s.fx.size() + 1;
        refuse32 = refused == id;
        Effect ef = effect((uint64_t)id, hdr);
        const bool made = make_pass(s, ef, GAME_OUT_RGBA16F, false) && make_pass(s, ef, GAME_OUT_RGBA16F, true);
        REQUIRE_MESSAGE(made, "an effect (", kHdr[hdr], ") is not made: ", ef.why);
        const bool unused = ef.steps.back().pipe[GAME_OUT_RGBA32F] && (small_now || !hdr);
        CHECK_MESSAGE(!unused, "an effect (", kHdr[hdr], ") makes a full-float pipeline it never draws with");
        s.fx.push_back(ef);
    }
    for (int off = 0; off < 4; off++)   // (a mask of the effects the player switched off)
        for (int present = MKWVK_FX_PRESENT_SDR; present <= MKWVK_FX_PRESENT_NATIVE; present++)
            for (int stage = MKWVK_FX_STAGE_SDR; stage <= MKWVK_FX_STAGE_NITS; stage++) {
                CAPTURE(off);
                CAPTURE(kPresent[present]);
                CAPTURE(stage);
                s.player_off.clear();
                for (int k = 0; k < 2; k++)
                    if (off >> k & 1) s.player_off.insert((uint64_t)k + 1);
                const int fi = bound_format(s, stage, present);
                bool asked = false, lost = false;
                for (const Effect& ef : s.fx) {
                    if (!runs(s, ef) || !in_stage(ef, stage, present)) continue;
                    asked |= ef.hdr == 2, lost |= refused == (int)ef.e.id;
                    CHECK_MESSAGE(ef.steps.back().pipe[fi], "the ", kHdr[ef.hdr], " effect's last pass is bound to a null pipeline");
                }
                CHECK(fi == (stage == MKWVK_FX_STAGE_SDR           ? GAME_OUT_RGBA8
                             : asked && !small_now && !lost ? GAME_OUT_RGBA32F
                                                            : GAME_OUT_RGBA16F));
            }
}

void every_pair(int refused) {
    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 3; b++) {
            CAPTURE(kHdr[a]);
            CAPTURE(kHdr[b]);
            two_effects(a, b, refused);
        }
}

}   // namespace

TEST_CASE("every effect an output stage runs has a pipeline in the stage's format") {
    small_now = false;
    SUBCASE("a big GPU") { every_pair(0); }
    SUBCASE("a small or integrated GPU") {
        small_now = true;
        every_pair(0);
    }
    SUBCASE("the driver refuses the first effect's full-float pipeline") { every_pair(1); }
    SUBCASE("the driver refuses the second effect's full-float pipeline") { every_pair(2); }
}

TEST_CASE("a pass before the last whose pipeline is refused fails its effect") {
    small_now = false, refuse32 = true;
    State s;
    Effect ef = effect(1, 1);
    CHECK(!make_pass(s, ef, GAME_OUT_RGBA32F, false));
}
