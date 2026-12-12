// Off and MAKO Scaler's stretch (vk_temporal.cpp) with the RGBA16F scene: the typed output pipeline at 100% and scaled, a
// network only with the same frame's scene, never a packed and RGBA mix, a failed pipeline retried; MAKO's own pipeline
// with the Sharpness row, and the linear stretch when it cannot be made. Fake Vulkan.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include "gpu/vk/upscaler_rows.h"
namespace ur = mkwvk::upscaler_rows;
using VkFormat = int;
using VkPipeline = int;
using VkPipelineLayout = int;
using VkDescriptorType = int;
using VkCommandBuffer = int;
using VkImageView = int;
inline constexpr int VK_NULL_HANDLE = 0, VK_FORMAT_UNDEFINED = 0;
constexpr int VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122, VK_FORMAT_R16G16B16A16_SFLOAT = 97;
constexpr int VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER = 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE = 2, VK_IMAGE_LAYOUT_GENERAL = 1,
              VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET = 1, VK_PIPELINE_BIND_POINT_COMPUTE = 1, VK_SHADER_STAGE_COMPUTE_BIT = 1;
struct VkDescriptorImageInfo { int sampler = 0, imageView = 0, imageLayout = 0; };
struct VkWriteDescriptorSet { int sType = 0, dstBinding = 0, descriptorCount = 0, descriptorType = 0; const VkDescriptorImageInfo* pImageInfo = nullptr; };
struct Texture { int format = 122; uint32_t width = 1000, height = 600; };
struct Camera { bool valid = true; uint64_t frame = 10; uint32_t width = 1000, height = 600; };
struct State {
    std::mutex mu;
    Camera cam;
    int stretch_rgba = 0, stretch_rgba_set = 0, stretch_rgba_layout = 0, out = 11, out_layout = 12, linear = 13;
    int mako[2] = {41, 42}, mako_layout[2] = {51, 52};
    const Texture* mako_picture = nullptr;
    uint64_t mako_frame = 0;
} state;
static State& st() { return state; }
static bool mako_makes = true, tone = true, pipelines = true, rgba_pipeline = true;
static bool make_mako(bool) { return mako_makes; }
static int mode = ur::OFF, enabled = -1;
static int temporal_mode() { return mode == ur::OFF || mode == ur::MAKO ? ur::GAME : mode; }
[[maybe_unused]] static int temporal_row() { return mode; }
static bool temporal_spatial() { return mode == ur::OFF || mode == ur::MAKO; }
struct LsSettings { int sharpness = 0; } settings;
static const LsSettings& settings_now() { return settings; }
static float pushed_sharpness = -1;
static size_t pushed_size = 0;
static bool scene_rgba16f() { return tone; }
[[maybe_unused]] static int env_switch(const char*) { return enabled; }
namespace upscale_route { enum class Route { Network, StandIn, Blit, Engine, Stretch }; }
static void route_drawn(upscale_route::Route, int, uint32_t, uint32_t, uint32_t, uint32_t) {}
static uint64_t texture_frame_no() { return 10; }
static int dispatches, bound_pipe, bound_layout, disturbed, creates;
static uint32_t groups_x, groups_y;
const uint32_t DLSS_OUT_RGBA_COMP_SPV[] = {0x07230203};
#define BUILTIN_SPV_ARGS(words) words, sizeof words
static bool make_pipeline(const uint32_t* code, size_t, const int*, int, int, int& set, int& layout, int& pipe, const void* specialization = nullptr) {
    CHECK((code == DLSS_OUT_RGBA_COMP_SPV && specialization == nullptr));   // (the default kSquare: decoded once)
    ++creates;
    if (!rgba_pipeline) return false;
    set = 20, layout = 21, pipe = 22;
    return true;
}
[[maybe_unused]] static bool make_pipelines() { return pipelines; }
static void note_output(Texture*, uint32_t) {}
static void descriptors_disturbed() { ++disturbed; }
static void full_barrier(int) {}
template <class... T> void logf(const char*, T...) {}
static void vkCmdBindPipeline(int, int, int pipe) { bound_pipe = pipe; }
static void vkCmdPushDescriptorSetKHR(int, int, int layout, int, int, const VkWriteDescriptorSet* w) {
    bound_layout = layout;
    CHECK((w[0].pImageInfo->sampler == 13 && w[0].pImageInfo->imageView == 31 && w[1].pImageInfo->imageView == 32));
}
static void vkCmdPushConstants(int, int layout, int, int, size_t size, const void* data) {
    CHECK(layout == bound_layout);
    pushed_size = size, pushed_sharpness = size == 12 ? ((const float*)data)[2] : -1;
}
static void vkCmdDispatch(int, uint32_t x, uint32_t y, int) { ++dispatches, groups_x = x, groups_y = y; }
#include "cut/rs_off.inc"
static bool run(Texture& in, Texture& out, bool known = true, uint32_t level = 0) {   // (as temporal_upscale for Off)
    if (temporal_mode() != ur::GAME || !temporal_spatial()) return false;
    return stretch(1, 123, known, &in, 31, &out, 32, level);
}

TEST_CASE("Off's and MAKO's stretch with the RGBA16F scene") {
    Texture in{97, 1000, 600}, out{97, 1000, 600};
    CHECK(run(in, out));   // (100%: no network)
    CHECK((bound_pipe == 22 && bound_layout == 21 && creates == 1 && groups_x == 125 && groups_y == 75 && disturbed == 1));
    out.width = 1500, out.height = 900, state.cam = {true, 10, 1000, 600};
    CHECK(run(in, out, false));   // (scaled: a network of the same frame's scene)
    CHECK((groups_x == 188 && groups_y == 113));
    out.width = 3000, out.height = 1800;
    CHECK(run(in, out, true, 1));   // (a mip output)
    const int before = dispatches;
    for (const Camera cam : {Camera{false, 10, 1000, 600}, Camera{true, 8, 1000, 600}, Camera{true, 10, 999, 600}}) {
        state.cam = cam;
        CHECK_FALSE(run(in, out, false));
    }
    out.width = 1000, out.height = 600;
    CHECK_FALSE(run(in, out, false));   // (unknown same-size compute is no network)
    out.width = 999;
    CHECK_FALSE(run(in, out));
    out.width = 1000, out.format = 122;
    CHECK_FALSE(run(in, out));   // (never packed and RGBA mixed)
    in.format = 122, out.format = 97;
    CHECK_FALSE(run(in, out));
    in.format = 97, tone = false;
    CHECK_FALSE(run(in, out));
    tone = true;
    for (const int m : {(int)ur::GAME, (int)ur::FSR3}) {
        mode = m;
        CHECK_FALSE(run(in, out));
    }
    mode = ur::OFF, in.format = out.format = 44;
    CHECK_FALSE(run(in, out));
    CHECK(dispatches == before);
    in.format = out.format = 97, state.stretch_rgba = 0, rgba_pipeline = false;
    CHECK_FALSE(run(in, out));
    CHECK(dispatches == before);
    rgba_pipeline = true;
    CHECK(run(in, out));   // (a failed pipeline is tried again)
    in.format = out.format = 122;
    CHECK(run(in, out));
    CHECK((bound_pipe == 11 && bound_layout == 12 && pushed_size == 8));
    CHECK_FALSE(temporal_mako_drew(&out));   // (Off's picture is sharpened by the Sharpness pass, not MAKO's)
    mode = ur::MAKO, settings.sharpness = 80;
    CHECK(run(in, out));
    CHECK((bound_pipe == 41 && bound_layout == 51 && pushed_size == 12 && pushed_sharpness > 0.79f && pushed_sharpness < 0.81f));
    CHECK((!temporal_mako_drew(&in) && temporal_mako_drew(&out) && !temporal_mako_drew(&out)));   // (once, that picture)
    in.format = out.format = 97;
    CHECK(run(in, out));
    CHECK((bound_pipe == 42 && bound_layout == 52 && temporal_mako_drew(&out)));
    mako_makes = false, in.format = out.format = 122;   // (MAKO's shader not made: the linear stretch, still sharpened)
    CHECK(run(in, out));
    CHECK((bound_pipe == 11 && pushed_size == 8 && !temporal_mako_drew(&out)));
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_temporal.cpp"), "bool temporal_upscale("),
                  "if (mode == ur::GAME) return temporal_spatial() && stretch("));
}
