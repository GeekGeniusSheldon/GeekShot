// vk_draw.cpp upscale_picture: the native gameplay picture before the HUD, found for FSR 3.1's frame generation, DLSS FG
// through NGX (#1075), ReShade, the mods' effects and world layer, and Sharpness, with its size, format and use guards.
#include "check.h"
#include <atomic>
using VkFormat = unsigned;
constexpr VkFormat VK_FORMAT_UNDEFINED = 0, SCENE = 1, MOVIE = 2, PSYCHO = 3;
constexpr unsigned VK_IMAGE_VIEW_TYPE_2D = 1;
enum class ViewUse { Sample, Storage };
struct Texture {
    uint32_t width, height;
    VkFormat format;
    bool astc = false, bc = false;
    Texture(uint32_t w, uint32_t h, VkFormat f) : width(w), height(h), format(f) {}
};
struct Descriptor { unsigned handle; VkFormat format; };
struct StageInfo {
    bool uses_cooperative_matrix;
    std::vector<Descriptor> texture_descriptors, image_descriptors;
};
struct Stage { StageInfo info; };
struct Program { uint64_t key; std::vector<Stage> stages; };
struct NvnState {};
namespace fsr3fi {
static bool enabled = true;
static bool frames_wanted() { return enabled; }
}
static bool dlss_takes = false, fx_on = false, world_on = false, sharpen_now = false, swap_rb = false;
static bool framegen_hud_wanted() { return fsr3fi::frames_wanted() || dlss_takes; }
namespace reshade { static std::atomic<bool> enabled{false}; }
static bool fx_any() { return fx_on; }
static bool world_layer_any() { return world_on; }
static bool sharpen_on() { return sharpen_now; }
static bool vrs_debug_overlay_on() { return false; }
struct nvn_tex { int format; };
struct nvn_view {};
constexpr int NVN_SCENE = 7;
static bool texture_sampled_moves_rgb(const Texture* tex, const nvn_tex* t, const nvn_view*) { return tex && t && swap_rb; }
static bool texture_of(int id, nvn_tex* t, nvn_view*, bool* has_view) {
    *t = {id == 1 ? NVN_SCENE : 0};
    *has_view = false;
    return id == 1;
}
static int view_nvn_format(const nvn_tex* t, const nvn_view* v) { return v ? -1 : t->format; }
static VkFormat view_format_of(VkFormat image, bool, bool, int view_nvn, ViewUse, VkFormat) {
    return view_nvn == NVN_SCENE ? image : VK_FORMAT_UNDEFINED;
}
static Texture in_tex{1920, 1080, SCENE}, out_tex{1920, 1080, SCENE};
static uint32_t output_level = 0;
static uint32_t handle_of(const NvnState&, const Stage&, const Descriptor& d, int) { return d.handle; }
static VkFormat image_format(unsigned) { return SCENE; }
static bool temporal_colour_pair(VkFormat in, VkFormat out) { return in == SCENE && out == SCENE; }
static bool temporal_sharpen_pair(VkFormat in, VkFormat out) { return temporal_colour_pair(in, out) || (in == PSYCHO && out == PSYCHO); }
static void texture_view_of(uint32_t handle, unsigned, ViewUse use, VkFormat, Texture** texture, uint32_t* level = nullptr) {
    if (use == ViewUse::Sample && handle == 1) *texture = &in_tex;
    if (use == ViewUse::Storage && handle == 2) *texture = &out_tex, *level = output_level;
}
#include "cut/fsr3fi_hud_capture.inc"
static void expect(const char* what, const Program& program, Texture* wanted, bool alone = false) {
    CAPTURE(what);
    uint32_t level = 0;
    bool sharpen_only = false;
    CHECK(upscale_picture(NvnState{}, program, &level, nullptr, nullptr, &sharpen_only) == wanted);
    if (wanted) {
        CHECK(level == output_level);
        CHECK(sharpen_only == alone);
    }
}

TEST_CASE("the gameplay picture and who it is found for") {
    const Program full{0x9dc98871eb7fc101ull, {{StageInfo{true, {{1, SCENE}}, {{2, SCENE}}}}}};
    const Program inferred{0x123ull, {{StageInfo{true, {{1, SCENE}}, {{2, SCENE}}}}}};
    expect("the known gameplay dispatch", full, &out_tex);
    expect("an inferred equal-size dispatch", inferred, nullptr);
    out_tex.height = 1079;
    expect("equal widths, other heights", full, nullptr);
    out_tex = {1919, 1080, SCENE};
    expect("a smaller output", full, nullptr);
    out_tex = {3840, 2160, SCENE};
    output_level = 1;
    expect("the output mip's size", full, &out_tex);
    output_level = 0;
    in_tex = {1440, 810, SCENE};
    out_tex = {1920, 1080, SCENE};
    expect("a scaled gameplay dispatch", inferred, &out_tex);
    out_tex.format = MOVIE;
    expect("a non-scene image", full, nullptr);
    out_tex.format = SCENE;
    fsr3fi::enabled = false;
    expect("frame generation off", full, nullptr);
    dlss_takes = true;
    expect("DLSS FG through NGX (#1075)", full, &out_tex);
    dlss_takes = false;
    reshade::enabled = true;
    expect("ReShade", full, &out_tex);
    reshade::enabled = false;
    fx_on = true;
    expect("a mod's screen effect", full, &out_tex);
    fx_on = false;
    sharpen_now = true;
    expect("Sharpness", full, &out_tex);
    in_tex.format = out_tex.format = PSYCHO;
    expect("Sharpness alone on the game upscaler's RGBA16F", full, &out_tex, true);
    fsr3fi::enabled = fx_on = world_on = true;
    expect("RGBA16F: only Sharpness and the world layer take it", full, &out_tex, true);
    sharpen_now = world_on = false;
    expect("RGBA16F: not for the effects or frame generation", full, nullptr);
    world_on = true;
    expect("RGBA16F: the world layer without Sharpness", full, &out_tex, true);
    fsr3fi::enabled = fx_on = false;
    in_tex.format = out_tex.format = SCENE;
    expect("a mod's world layer", full, &out_tex);
    Texture* scene = nullptr;
    VkFormat scene_format = VK_FORMAT_UNDEFINED;
    uint32_t level = 0;
    bool sharpen_only = true, swizzled = true;
    CHECK(upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only) == &out_tex);
    CHECK(!sharpen_only);
    CHECK(scene == &in_tex);
    CHECK(scene_format == SCENE);
    CHECK(upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only, &swizzled) == &out_tex);
    CHECK(!swizzled);
    swap_rb = true;
    CHECK(upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only, &swizzled) == &out_tex);
    CHECK(swizzled);
}
