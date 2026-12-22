// Ray-traced global illumination (vk_rt.h, RX_VK_RT bit 4): one bounce of diffuse light, gathered each frame
// from the scene's depth and the frame before's lit colour, and added inside the game's own lighting programs.
//
// THE WAY IN (docs/dev/reference/ray-tracing.md has the research). The game is a forward renderer with no G-buffer; its diffuse ambient is, per pixel,
//     ambient = baked SH probe of the object * the light mask's occlusion + a sky/ground hemisphere term
// times the albedo, in every lit program. The bounce light goes in at that sum: the fragment module's SPIR-V is given two
// texture lookups there (rt_gi_spirv.h) when the module is made from the program cache (gi_patch_fragment, called from
// vk_progcache.cpp):
//     ambient = max(ambient * scale + added, 0)
// so what the rays found is multiplied by the material's own albedo and by nothing else. The textures are in descriptor
// set 1 of those programs (gi_set_layout, gi_bind_set): this frame's results for draws into the scene, a white and a
// black texel for any other target. Nothing of the shader translator is touched, so its stamp and every kept program stay.
//
// THE FRAME. Before the first lit draw into the scene's colour (the depth pre-pass is complete by then), at half its size:
//   rt_gi_trace.comp     position and normal from the depth; kRays cosine-weighted rays a pixel, each a ray query
//                        against rt::scene_tlas and a march against the depth buffer, the nearer hit
//                        counting; a hit's radiance is the frame before's lit colour there, or, off the screen, what that
//                        place shone with when the camera last saw it (rt_gi_cache.comp)
//   rt_gi_temporal.comp  added to the history, found through the two cameras, rejected by depth and normal
//   rt_gi_atrous.comp    kFilter a-trous steps along each surface
//   (blits)              the filtered light and covered share over regions of the picture: the levels of an image
//   rt_gi_upsample.comp  to the scene's size, by each pixel's own plane: the scale, and the added light
// and before the fog's composite (the world's lighting composite; or when the game leaves the scene's target, where there is no fog):
//   rt_gi_capture.comp   the lit colour kept for the next frame's rays, with blurred levels for hits off the screen
//   rt_gi_cache.comp     what the screen shows, remembered by its place, for the rays that end off the screen
//   rt_gi_apply.comp     only for RX_VK_RT_DEBUG's pictures
//
// ENERGY (docs/dev/reference/ray-tracing.md has the measurements). The game's ambient is baked: one SH probe an object, holding the light that
// reaches the object from its surroundings, the bounce the bake saw and the lights it was baked with. What the probe cannot
// hold is how that light is spread from pixel to pixel and what colour it has there, and that is what the rays know. So the
// ambient is SCALED by it. B / a is what the things round a pixel shine with (a: the covered share of its hemisphere), and L
// the same over the region of the picture round it; over its covered share the ambient takes their ratio, channel by channel:
//     scale = 1 + kStrength * (B / L - a)          (held between 1 and 2.5: rt_gi_upsample.comp)
// and the bounce itself is ADDED on top of that (times add, which the area's row sets): plain to see, and the game's light
// only ever gains. Neither term can darken a pixel: the scale's floor is 1 and the added term is never below 0. It counts
// twice what the baked probe holds of that bounce, which is what makes it visible. Pre-fog scene colour off -> on: Kokiri's
// spawn +11 %, Kakariko's gate +5 %, the Deku Tree +17 to +30 %, Dodongo's Cavern +27 %. An add of 0 would be the scale alone,
// which keeps the game's level within -1.5 to +2.5 %.
//
// SWITCHES: RX_VK_RT_DEBUG=gi|gi_raw|gi_normal|gi_frames|gi_hits|gi_scale|gi_added draws a picture instead of the scene
// (rt_gi_apply.comp); RX_VK_RT_LOG=1 logs the game's light block every 120 frames and the light mask's last program.
// Off and free without the bit: no module is changed, no set made, and each hook is one load.
#include "vk_builtin_spv.h"
#include "vk_rt.h"
#include "vk_program_hooks.h"   // (program_is_world_composite: the game side tells which program)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "rt_gi_spirv.h"
#include "vk_gprof.h"   // (RX_VK_PASS_TIMING: a span per pass, so the report names them)
#include "settings/options.h"
#include "vk_shader.h"
#include "vk_texture.h"

#include "shaders/rt_gi_apply_comp_spv.h"
#include "shaders/rt_gi_apply_rgba_comp_spv.h"
#include "shaders/rt_gi_atrous_comp_spv.h"
#include "shaders/rt_gi_cache_comp_spv.h"
#include "shaders/rt_gi_capture_comp_spv.h"
#include "shaders/rt_gi_temporal_comp_spv.h"
#include "shaders/rt_gi_trace_full_comp_spv.h"
#include "shaders/rt_gi_trace_rq_comp_spv.h"
#include "vk_rt_di.h"    // (the lantern lights: added to the term below)
#include "vk_rt_hit.h"   // (the cut-outs' bits, where the device has no micromaps)
#include "shaders/rt_gi_upsample_comp_spv.h"

#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt {
namespace {


// (1 ray and the 3 x 3 filter: the passes 0.94 ms at 4K on an RTX 5090, Kokiri, against 1.68 with 2 rays and 5 x 5;
// the change a frame where the same surface is seen stays within the run's spread)
constexpr int kRays = 1;                  // (rays a half-size pixel a frame)
constexpr int kSteps = 16;                // (steps a ray of the depth-buffer march)
constexpr int kFilter = 4;                // (a-trous steps)
constexpr float kStrength = 1.0f;         // (how far the ambient follows the rays' distribution)
constexpr float kReplace = 0.0f;          // (share of its regional mean taken off the light that is added)
constexpr float kOcclude = 0.0f;          // (share of the game's own ambient taken off by the covered share of the hemisphere)
constexpr int kRegion = 7;                // (the level of the half-size picture whose region the light is compared with: a texel about 1/15 of its width)
constexpr float kNearReach = 0.0f;        // (hits nearer than this, metres, are not counted as covered)
// (a hit nearer than this, world units, counts for nothing, neither light nor cover, fading in by twice it: the rays of a
// clump (hair cards, fronds) end on the clump a few centimetres off and brought back its own sunlit colour, which over a
// dimmer region lit Link's hair bright orange in specks. Short enough that a corner's contact bounce stays)
constexpr float kSelfReach = 0.15f;
constexpr float kHistory = 32.0f;         // (the longest temporal history, frames)
constexpr float kThickness = 0.05f;       // (how thick the depth-buffer march takes a surface to be, as a share of its depth)
constexpr float kCeiling = 8.0f;          // (a hit's radiance is held under this, scene units: fireflies from lamps' cores)
constexpr float kFallback = 0.5f;         // (weight of the guess for hits the frame before did not show)
// (the remembered light is forgotten a slice a frame, the whole of it in this many frames: a place seen again is
// written again at once, one out of view falls back to the screen's guess, so a door opened since or another hour
// does not linger)
constexpr int kForget = 1800;
// (how wide the range the history is held to round this frame's rays is, times its default: two deviations, never
// under a quarter of their mean)
constexpr float kHold = 1.0f;

struct Tune {
    // (what the area's row sets: the ambient's added light times this, and the rays' length in metres)
    static constexpr float kAdd = 2.0f, kLength = 8.0f;
    float add = kAdd;
    float length = kLength;
    int debug = -1;   // (rt_gi_apply.comp's pc.view)
    static int view_of(const char* name) {
        static const char* const names[] = {"gi", "gi_raw", "gi_normal", "gi_frames", "gi_hits", "gi_scale", "gi_added"};
        for (int i = 0; i < 7; i++)
            if (!strcmp(name, names[i])) return i;
        return -1;
    }
    Tune() { debug = view_of(debug_view()); }
};
Tune& tune_now() {
    static Tune t;
    return t;
}
const Tune& tune() { return tune_now(); }

/// Strength and ray length by the game's map, as the Reddit build was tuned by area. The renderer is not told the map (the
/// host knows it (its current map), but gives the back end no call for it: vk_api.h would need one, and the executable a
/// build), so area_by_mask tells the kind of place. Matched by its start, so _Child and _Adult share a row; a map not listed
/// keeps the defaults. Measured rows (linear scene colour before the fog, on over off): Kokiri +11 % at 2; the Deku Tree +26 %
/// at 2 and +16 % at 1, no overbright seen, 1.5 kept it nearer the outdoors' gain; Kakariko +3 % at 1. The others are not measured.
/// Kakariko's row is Kokiri's, as area_by_mask gives it (the village shares the forest's combine).
void area_set(Tune& t, const char* map) {
    static const struct { const char* map; float add, length; bool measured; } rows[] = {
        {"KokiriForest", 2.0f, 8.0f, true},    {"InsideTheDekuTree", 1.5f, 8.0f, true}, {"KakarikoVillage", 2.0f, 8.0f, false},
        {"HyruleField", 2.0f, 12.0f, false},  {"LinkHouse", 1.5f, 6.0f, false}, {"DeathMountainTrail", 2.0f, 8.0f, true},
    };
    for (const auto& r : rows)
        if (!strncmp(map, r.map, strlen(r.map))) {
            t.add = r.add, t.length = r.length;
            logf("vk: rt gi: area %s: add %.1f, rays %.0f m%s", map, r.add, r.length, r.measured ? "" : " (not measured)");
            return;
        }
}

/// The area told from inside the renderer (no call added to vk_api.h for it): the program that draws
/// last into the light mask before the lighting, the mask's combine, is another one in each kind of place (Kokiri Forest
/// d8180bd8c6ecc77b, Hyrule Field 590952439f58fc96, Inside the Deku Tree 02ae25f1d5797f30: docs/dev/reference/ray-tracing.md). Its key picks
/// the row; one not listed is logged once, for the table, and takes the defaults.
/// Learnt by teleporting (RX_VK_MESH_SHADERS=compute): it tells the KIND of place, not the map. Kakariko Village
/// keeps Kokiri's d818.. (so the village takes the forest's row: both sunlit ground under cover), Lake Hylia has the
/// field's 5909.., and the Deku Tree's entrance gave 4e7f9b152519b671 on one visit and 02ae.. on another: both are its row
void area_by_mask(Tune& t, uint64_t key) {
    static const struct { uint64_t key; const char* map; } rows[] = {
        {0xd8180bd8c6ecc77bull, "KokiriForest"}, {0x590952439f58fc96ull, "HyruleField"}, {0x02ae25f1d5797f30ull, "InsideTheDekuTree"},
        {0x4e7f9b152519b671ull, "InsideTheDekuTree"},   // (also Zora's Domain and Dodongo's Cavern: the same kind)
        {0xa3dbbb6cb2054ed3ull, "DeathMountainTrail"},  // (a rock canyon in full sun: Kokiri's numbers, +11 % measured)
    };
    if (log_on()) logf("vk: rt gi: the light mask's last program is now %016llx", (unsigned long long)key);
    for (const auto& r : rows)
        if (r.key == key) return area_set(t, r.map);
    // (a kind of place not in the table: the defaults, not the last area's)
    const Tune fresh;
    t.add = fresh.add, t.length = fresh.length;
    logf("vk: rt gi: no area row for it: add %.1f, rays %.0f m", t.add, t.length);
}

bool gi_on() { return (mode() & kGI) != 0; }

/// rt_gi_*.comp's frame block (std140; the matrices row major, as rt::View has them)
struct FrameBlock {
    float inv_view_proj[16], view_proj[16], prev_view_proj[16];
    float eye[4], size[4], half_size[4], ray[4], tune[4], depth_k[4], more[4], sun[4];
    int32_t count[4];
};
constexpr uint64_t kCells = 1u << 20;   // (16 MB: cells of half a metre, what the camera has seen)
constexpr uint32_t kBlockSlots = 16, kBlockStride = 512;   // (a slot a frame, in turn: a frame's is read after later ones are written)
static_assert(sizeof(FrameBlock) <= kBlockStride);

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;     // (all its levels)
    VkImageView level0 = VK_NULL_HANDLE;   // (the first alone, to store into; the same view when it has one level)
    uint32_t width = 0, height = 0, levels = 0;
};
struct Pipe {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
};

struct State {
    std::mutex mu;
    // made once
    bool tried = false, ready = false;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;   // (the lighting programs' set 1: two combined image samplers)
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set_none = VK_NULL_HANDLE, set_light = VK_NULL_HANDLE;
    std::vector<std::pair<VkDescriptorSet, uint64_t>> dead_sets;   // (let_go_set: spare once no recording names them)
    std::vector<VkDescriptorSet> spare_sets;                        // (written again by make_set before one is allocated)
    VkSampler nearest = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    Pipe trace_rq, temporal, atrous, upsample, capture, cache;
    int kept_format = kSceneNone;   // (the scene format the lit colour was last kept from: logged when it changes)
    Pipe apply[2];   // (the debug pictures over the lit colour: a build for each scene format, rt_scene_format.h)
    VkBuffer cells = VK_NULL_HANDLE;   // (rt_gi_cache.comp's memory: kCells vec4)
    VmaAllocation cells_memory = nullptr;
    uint64_t block_offset = 0;         // (this frame's block, for the passes after the lighting)
    uint64_t forget_at = 0;            // (the next slot of the cells the rolling forget clears)
    VkBuffer block = VK_NULL_HANDLE;
    VmaAllocation block_memory = nullptr;
    uint8_t* block_at = nullptr;
    uint32_t block_slot = 0;
    Image none_scale, none_added;       // (1 x 1, white and black: what the lit programs sample when they do not draw the scene)
    // the scene's size
    uint32_t width = 0, height = 0;     // (the scene's; the passes' is half, rounded up)
    Image radiance, gbuf[2], raw, history[2], frames[2], filtered[2], mean, light, added;   // (light: the scale)
    VkImageView final_light = VK_NULL_HANDLE;   // (the filter's last result this frame, for the debug pictures)
    uint32_t turn = 0;                  // (gbuf[turn], history[turn] and frames[turn] are this frame's)
    std::vector<std::pair<Image, uint64_t>> dead;   // (images of another size, and the frame they were let go at)
    // views of the game's textures (the scene's depth and colour), dropped when a texture goes
    std::map<std::tuple<VkImage, uint32_t, uint32_t, uint32_t>, VkImageView> views;
    std::vector<std::pair<VkImageView, uint64_t>> dead_views;
    uint64_t views_gen = 0;
    // the frame
    uint64_t frame = ~0ull;
    bool computed = false, light_ok = false, captured = false, lit_started = false, fog_seen = false, fog_before = false;
    Texture* scene = nullptr;           // (the scene's colour target: where the frame before's lit draws went)
    uint32_t scene_id = 0;
    Texture* lit = nullptr;             // (this frame's lit draws' target, for the capture)
    uint32_t lit_level = 0, lit_layer = 0;
    uint64_t lit_gen = 0;
    struct Vote { Texture* tex; uint32_t id; int draws; } votes[4]{};
    uint64_t mask_key = 0, area_key = 0;   // (the last program that drew into the light mask this frame; the one the area was taken from)
    uint64_t cut_seen = 0;             // (View::cut_epoch as the last frame took it)
    bool clear_cells = false;          // (the remembered light is cleared at the next capture: a cut)
    uint64_t computed_frame = 0, captured_frame = 0;   // (the last frames those were done at: is there a frame before?)
    // the log
    std::atomic<int64_t> patched{0}, modules{0};
    int told = 0;
};
State& st() {
    static State& s = *new State;
    return s;
}

void barrier_new(VkCommandBuffer cmd, VkImage image, uint32_t levels) {
    VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    ib.srcStageMask = VK_PIPELINE_STAGE_2_NONE, ib.srcAccessMask = VK_ACCESS_2_NONE;
    ib.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    ib.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = image, ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &ib;
    vkCmdPipelineBarrier2(cmd, &di);
}

/// An image of ours: in the general layout from the start (as every image of the replay), and black (or of fill)
bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t width, uint32_t height, uint32_t levels, float fill = 0.0f) {
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {width, height, 1}, ic.mipLevels = levels, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(ic, im.image, im.memory)) return false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) return false;
    im.level0 = im.view;
    if (levels > 1) {
        vc.subresourceRange.levelCount = 1;
        if (vkCreateImageView(dev.device, &vc, nullptr, &im.level0) != VK_SUCCESS) return false;
    }
    im.width = width, im.height = height, im.levels = levels;
    barrier_new(cmd, im.image, levels);
    const VkClearColorValue colour{{fill, fill, fill, fill}};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &colour, 1, &all);
    // (its own barrier: the clear before any pass or lit draw samples or writes it, the first frame's included. full_barrier
    // leaves one out with nothing drawn since the last)
    VkMemoryBarrier2 m{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    m.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT, m.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    m.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1, d.pMemoryBarriers = &m;
    vkCmdPipelineBarrier2(cmd, &d);
    return true;
}
/// A set_light replaced (a new size, or the added light's image made): a spare for make_set once no recording names it, when the
/// images are destroyed, 8 presents on. Never used again, every size Dynamic resolution moved to took two more of the pool's
/// 4096 sets, and with the pool spent no set was made and the images were made again every frame
void let_go_set(State& k, VkDescriptorSet& set) {
    if (set) k.dead_sets.push_back({set, texture_frame_no()});
    set = VK_NULL_HANDLE;
}
void let_go(State& k, Image& im) {
    if (im.image) k.dead.push_back({im, texture_frame_no()});
    im = Image{};
}
/// (once a frame) what was let go 8 presents ago is destroyed: every recording that named it is done
void free_dead(State& k) {
    const uint64_t now = texture_frame_no();
    for (size_t i = 0; i < k.dead.size();) {
        if (!retired_done(k.dead[i].second, now)) { i++; continue; }
        const Image& im = k.dead[i].first;
        if (im.level0 && im.level0 != im.view) vkDestroyImageView(dev.device, im.level0, nullptr);
        if (im.view) vkDestroyImageView(dev.device, im.view, nullptr);
        destroy_image(im.image, im.memory);
        k.dead.erase(k.dead.begin() + (ptrdiff_t)i);
    }
    for (size_t i = 0; i < k.dead_sets.size();) {
        if (!retired_done(k.dead_sets[i].second, now)) { i++; continue; }
        k.spare_sets.push_back(k.dead_sets[i].first);
        k.dead_sets.erase(k.dead_sets.begin() + (ptrdiff_t)i);
    }
    for (size_t i = 0; i < k.dead_views.size();) {
        if (!retired_done(k.dead_views[i].second, now)) { i++; continue; }
        vkDestroyImageView(dev.device, k.dead_views[i].first, nullptr);
        k.dead_views.erase(k.dead_views.begin() + (ptrdiff_t)i);
    }
}

/// A view of one of the game's textures (its depth or colour, one level and layer). Kept by the image's handle, so they all
/// go when any texture does: a handle may then be another image's
VkImageView game_view(State& k, const Texture* tex, VkImageAspectFlags aspect, uint32_t level, uint32_t layer) {
    const uint64_t gen = texture_destroy_generation();
    if (gen != k.views_gen) {
        for (const auto& v : k.views) k.dead_views.push_back({v.second, texture_frame_no()});
        k.views.clear(), k.views_gen = gen;
    }
    VkImageView& v = k.views[{tex->image, (uint32_t)aspect, level, layer}];
    if (!v) {
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image = tex->image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = tex->format;
        vc.subresourceRange = {aspect, level, 1, layer, 1};
        if (vkCreateImageView(dev.device, &vc, nullptr, &v) != VK_SUCCESS) v = VK_NULL_HANDLE;
    }
    return v;
}

bool make_pipe(Pipe& p, const uint32_t* code, size_t bytes, const std::vector<VkDescriptorType>& bindings, uint32_t push) {
    std::vector<VkDescriptorSetLayoutBinding> b;
    for (size_t i = 0; i < bindings.size(); i++) b.push_back({(uint32_t)i, bindings[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = (uint32_t)b.size(), li.pBindings = b.data();
    TempSetLayout held;   // (gone when this returns: the pipeline layout keeps what it needs of it)
    VkDescriptorSetLayout& set = held.set;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) != VK_SUCCESS) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &set;
    if (push) pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &p.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = bytes, mi.pCode = code;
    VkShaderModule m{};
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return unmake(p.layout), false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = p.layout;
    if (shared_compute_pipeline(&ci, &p.pipeline) != VK_SUCCESS) p.pipeline = VK_NULL_HANDLE;
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (!p.pipeline) unmake(p.layout);
    return p.pipeline != VK_NULL_HANDLE;
}

/// The lighting programs' set 1 (k.mu held): made on its own, as a program's layout may be made before any draw
bool make_set_layout(State& k) {
    if (k.set_layout) return true;
    const VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 2, li.pBindings = b;
    return vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &k.set_layout) == VK_SUCCESS;
}

VkDescriptorSet make_set(State& k, VkImageView scale, VkImageView added) {
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!k.spare_sets.empty()) {   // (one no recording names any more: let_go_set, free_dead)
        set = k.spare_sets.back();
        k.spare_sets.pop_back();
    } else {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = k.pool, ai.descriptorSetCount = 1, ai.pSetLayouts = &k.set_layout;
        if (vkAllocateDescriptorSets(dev.device, &ai, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    const VkDescriptorImageInfo info[2] = {{k.linear, scale, VK_IMAGE_LAYOUT_GENERAL}, {k.linear, added, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstSet = set, w[i].dstBinding = i, w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[i].pImageInfo = &info[i];
    }
    vkUpdateDescriptorSets(dev.device, 2, w, 0, nullptr);
    return set;
}

/// Everything that does not depend on the scene's size (k.mu held; outside a pass: the black texel is cleared here)
bool make_once(VkCommandBuffer cmd, State& k) {
    if (k.tried) return k.ready;
    k.tried = true;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return logf("vk: rt gi: no push descriptors: off"), false;
    if (!make_set_layout(k)) return false;
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sc.maxLod = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.nearest) != VK_SUCCESS) return false;
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR, sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.linear) != VK_SUCCESS) return false;
    // (a set for the black texel and one or two for the size the scene takes, made again as Dynamic resolution moves it: a set in a
    // recording is never written again, and one replaced is written again once no recording names it, let_go_set)
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pc.maxSets = 4096, pc.poolSizeCount = 1, pc.pPoolSizes = &size;
    if (vkCreateDescriptorPool(dev.device, &pc, nullptr, &k.pool) != VK_SUCCESS) return false;
    void* at = nullptr;
    if (!create_buffer((uint64_t)kBlockSlots * kBlockStride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, k.block, k.block_memory, &at) || !at)
        return false;
    k.block_at = (uint8_t*)at;
    const VkDescriptorType U = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                           I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const bool ok = make_pipe(k.temporal, BUILTIN_SPV_ARGS(RT_GI_TEMPORAL_COMP_SPV), {U, S, S, S, S, I, S, I}, 0) &&
                    make_pipe(k.atrous, BUILTIN_SPV_ARGS(RT_GI_ATROUS_COMP_SPV), {U, S, S, I}, 8) &&
                    make_pipe(k.upsample, BUILTIN_SPV_ARGS(RT_GI_UPSAMPLE_COMP_SPV), {U, S, S, S, I, S, I}, 0) &&
                    make_pipe(k.capture, BUILTIN_SPV_ARGS(RT_GI_CAPTURE_COMP_SPV), {S, I}, 12) &&
                    make_pipe(k.apply[kSceneB10G11R11], BUILTIN_SPV_ARGS(RT_GI_APPLY_COMP_SPV), {S, S, S, I}, 24) &&
                    make_pipe(k.apply[kSceneRGBA16F], BUILTIN_SPV_ARGS(RT_GI_APPLY_RGBA_COMP_SPV), {S, S, S, I}, 24);
    if (!ok) return logf("vk: rt gi: a pipeline was not made: off"), false;
    {   // (the remembered light: zeros, so no cell is anyone's yet)
        void* at_cells = nullptr;
        if (!create_buffer(kCells * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, k.cells, k.cells_memory,
                           &at_cells) ||
            !make_pipe(k.cache, BUILTIN_SPV_ARGS(RT_GI_CACHE_COMP_SPV), {U, S, S, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}, 0))
            return logf("vk: rt gi: the remembered light's buffer or pass was not made: off"), false;
        vkCmdFillBuffer(cmd, k.cells, 0, VK_WHOLE_SIZE, 0);
    }
    // (the full module, with the cards cut by their alpha, the world out of view and a hit's own face, only where the device
    // has opacity micromaps and position fetch: a module that declares those extensions is not made elsewhere)
    const bool full = scene_cuts() && scene_position_fetch();
    // (no micromaps and RX_VK_RT_ALPHA: the build that tests the cut-outs' bits in its rays, with two more buffers: the table and the bits)
    size_t alpha_words = 0;
    const uint32_t* alpha_code = scene_alpha() ? hit::gi_shader(scene_position_fetch(), &alpha_words) : nullptr;
    std::vector<VkDescriptorType> rq_bindings = {U, S, S, S, I, I, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    if (alpha_code) rq_bindings.insert(rq_bindings.end(), 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    if (!scene_supported() ||
        !make_pipe(k.trace_rq, alpha_code ? alpha_code : full ? BUILTIN_SPV(RT_GI_TRACE_FULL_COMP_SPV).code : BUILTIN_SPV(RT_GI_TRACE_RQ_COMP_SPV).code,
                   alpha_code ? alpha_words * 4 : full ? BUILTIN_SPV(RT_GI_TRACE_FULL_COMP_SPV).size : BUILTIN_SPV(RT_GI_TRACE_RQ_COMP_SPV).size, rq_bindings, 0))
        return logf("vk: rt gi: the ray query pipeline was not made: off"), false;
    if (!make_image(cmd, k.none_scale, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1, 1.0f) ||
        !make_image(cmd, k.none_added, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1))
        return false;
    k.set_none = make_set(k, k.none_scale.view, k.none_added.view);
    if (!k.set_none) return false;
    const Tune& t = tune();
    logf("vk: rt gi: on: %d rays a half-size pixel, %.1f m, the ambient scaled by the light over its regional mean (strength %.2f), "
         "%.2f of it added, history %.0f frames, %d filter steps, in the lighting programs%s",
         kRays, t.length, kStrength, t.add, kHistory, kFilter, t.debug >= 0 ? ", a debug picture" : "");
    return k.ready = true;
}

/// The images of the scene's size (k.mu held; outside a pass)
void make_levels(VkCommandBuffer cmd, const Image& im);

bool make_sized(VkCommandBuffer cmd, State& k, uint32_t width, uint32_t height) {
    if (k.width == width && k.height == height && k.light.image) return true;
    // (Dynamic resolution moved the size: what the passes remember is scaled into the new images below, so the light does not start
    // again. The old images are let go (destroyed once the GPU is done with them) after being copied from)
    const bool had = k.width && k.light.image && k.history[0].image && k.history[1].image && k.frames[0].image && k.frames[1].image &&
                     k.gbuf[0].image && k.gbuf[1].image && k.radiance.image;
    const Image old_history[2] = {k.history[0], k.history[1]}, old_frames[2] = {k.frames[0], k.frames[1]},
                old_gbuf[2] = {k.gbuf[0], k.gbuf[1]}, old_radiance = k.radiance;
    const uint32_t old_width = k.width, old_height = k.height;
    for (Image* im : {&k.radiance, &k.gbuf[0], &k.gbuf[1], &k.raw, &k.history[0], &k.history[1], &k.frames[0], &k.frames[1],
                      &k.filtered[0], &k.filtered[1], &k.mean, &k.light, &k.added})
        let_go(k, *im);
    k.width = k.height = 0;
    let_go_set(k, k.set_light);
    const uint32_t hw = (width + 1) / 2, hh = (height + 1) / 2;
    uint32_t levels = 1, all_levels = 1;   // (the lit colour's: 8 at most; the mean's: down to one texel, the whole picture's)
    while (levels < 8 && (std::min(hw, hh) >> levels) > 0) levels++;
    while ((std::max(hw, hh) >> all_levels) > 0) all_levels++;
    const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
    const bool ok = make_image(cmd, k.radiance, half, hw, hh, levels) &&
                    make_image(cmd, k.gbuf[0], VK_FORMAT_R32G32B32A32_SFLOAT, hw, hh, 1) &&
                    make_image(cmd, k.gbuf[1], VK_FORMAT_R32G32B32A32_SFLOAT, hw, hh, 1) && make_image(cmd, k.raw, half, hw, hh, 1) &&
                    make_image(cmd, k.history[0], half, hw, hh, 1) && make_image(cmd, k.history[1], half, hw, hh, 1) &&
                    make_image(cmd, k.frames[0], VK_FORMAT_R16_SFLOAT, hw, hh, 1) &&
                    make_image(cmd, k.frames[1], VK_FORMAT_R16_SFLOAT, hw, hh, 1) &&
                    make_image(cmd, k.filtered[0], half, hw, hh, 1) && make_image(cmd, k.filtered[1], half, hw, hh, 1) &&
                    make_image(cmd, k.mean, half, hw, hh, all_levels) &&
                    make_image(cmd, k.light, half, width, height, 1, 1.0f);
    if (!ok) return logf("vk: rt gi: its images were not made (%ux%u)", width, height), false;
    k.set_light = make_set(k, k.light.view, k.none_added.view);
    if (!k.set_light) return false;
    k.width = width, k.height = height;
    if (had) {   // (the history, the ages, the normals and depths and the kept lit colour, scaled: the frame before's light is still its own)
        for (int i = 0; i < 2; i++) {
            rt_resample(cmd, old_history[i].image, old_history[i].width, old_history[i].height, k.history[i].image, hw, hh, VK_FILTER_LINEAR);
            rt_resample(cmd, old_frames[i].image, old_frames[i].width, old_frames[i].height, k.frames[i].image, hw, hh, VK_FILTER_NEAREST);
            rt_resample(cmd, old_gbuf[i].image, old_gbuf[i].width, old_gbuf[i].height, k.gbuf[i].image, hw, hh, VK_FILTER_NEAREST);
        }
        rt_resample(cmd, old_radiance.image, old_radiance.width, old_radiance.height, k.radiance.image, hw, hh, VK_FILTER_LINEAR);
        make_levels(cmd, k.radiance);
        full_barrier(cmd);
    } else {
        k.computed_frame = k.captured_frame = 0;   // (nothing to carry over: no frame before)
    }
    logf("vk: rt gi: images for a scene of %ux%u (the passes at %ux%u), from %ux%u: %s", width, height, hw, hh, old_width, old_height,
         had ? "history, ages, normals and the kept lit colour scaled over" : "fresh, no history");
    return true;
}

struct Writes {
    VkWriteDescriptorSet w[12]{};
    VkDescriptorImageInfo image[12]{};
    VkDescriptorBufferInfo buffer{};
    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    uint32_t n = 0;
    VkWriteDescriptorSet& next(VkDescriptorType type) {
        VkWriteDescriptorSet& x = w[n];
        x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, x.dstBinding = n, x.descriptorCount = 1, x.descriptorType = type;
        return n++, x;
    }
    void block(VkBuffer b, uint64_t offset) {
        buffer = {b, offset, sizeof(FrameBlock)};
        next(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = &buffer;
    }
    void sampled(VkSampler s, VkImageView v) {
        image[n] = {s, v, VK_IMAGE_LAYOUT_GENERAL};
        const uint32_t at = n;
        next(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER).pImageInfo = &image[at];
    }
    void stored(VkImageView v) {
        image[n] = {VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL};
        const uint32_t at = n;
        next(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &image[at];
    }
    VkDescriptorBufferInfo kept{};
    void cells(VkBuffer b) {
        kept = {b, 0, VK_WHOLE_SIZE};
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &kept;
    }
    VkDescriptorBufferInfo alpha_table{}, alpha_bits{};   // (rt::hit's, for the ray pass of a device with no micromaps)
    void alpha(VkBuffer table, VkBuffer bits) {
        alpha_table = {table, 0, VK_WHOLE_SIZE}, alpha_bits = {bits, 0, VK_WHOLE_SIZE};
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &alpha_table;
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &alpha_bits;
    }
    VkDescriptorBufferInfo records{};
    void materials(VkBuffer b, VkDeviceSize size) {
        records = {b, 0, size};
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &records;
    }
    void structure(VkAccelerationStructureKHR a) {
        tlas = a, as.accelerationStructureCount = 1, as.pAccelerationStructures = &tlas;
        next(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR).pNext = &as;
    }
    template <size_t N> void run(VkCommandBuffer cmd, const char (&what)[N], const Pipe& p, uint32_t width, uint32_t height, const void* push = nullptr, uint32_t push_size = 0) {
        rt_mark(cmd, what);   // (RX_VK_CHECKPOINTS: the pass named in a lost device's report)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, n, w);
        if (push_size) vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push);
        vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    }
};

/// An image's upper levels, each a blit of the one below (its level 0 just written)
void make_levels(VkCommandBuffer cmd, const Image& im) {
    for (uint32_t l = 1; l < im.levels; l++) {
        full_barrier(cmd);
        VkImageBlit b{};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
        b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
        b.srcOffsets[1] = {(int32_t)std::max(1u, im.width >> (l - 1)), (int32_t)std::max(1u, im.height >> (l - 1)), 1};
        b.dstOffsets[1] = {(int32_t)std::max(1u, im.width >> l), (int32_t)std::max(1u, im.height >> l), 1};
        vkCmdBlitImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, im.image, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
    }
}

/// This frame's light (k.mu held): the four passes, before the first lit draw into the scene. false: none this frame (the
/// lit programs then sample the black texel, and the picture is the game's own)
bool compute(VkCommandBuffer cmd, State& k) {
    const View& v = view();
    const uint64_t now = texture_frame_no();
    if (!v.valid || v.frame != now || !v.depth || !v.depth->image || v.width < 64 || v.height < 64) return false;
    if (!is_depth_format(v.depth->format) || !(v.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    struct Disturbed {   // (from here commands are recorded: the game's programs push their descriptors again after)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    if (!make_once(cmd, k) || !make_sized(cmd, k, v.width, v.height)) return false;
    const VkImageView depth = game_view(k, v.depth, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0);
    if (!depth) return false;
    const Tune& t = tune();
    const uint32_t hw = k.raw.width, hh = k.raw.height;
    // (a frame before to look at: the passes ran and the lit colour was kept in one of the two frames before this one)
    const bool before = k.computed_frame && now - k.computed_frame <= 2 && k.captured_frame && now - k.captured_frame <= 2;
    FrameBlock fb{};
    std::memcpy(fb.inv_view_proj, v.inv_view_proj, sizeof fb.inv_view_proj);
    std::memcpy(fb.view_proj, v.view_proj, sizeof fb.view_proj);
    std::memcpy(fb.prev_view_proj, v.prev_view_proj, sizeof fb.prev_view_proj);
    for (int i = 0; i < 3; i++) fb.eye[i] = v.eye[i];
    fb.eye[3] = kHold;
    fb.size[0] = (float)v.width, fb.size[1] = (float)v.height, fb.size[2] = 1.0f / (float)v.width, fb.size[3] = 1.0f / (float)v.height;
    fb.half_size[0] = (float)hw, fb.half_size[1] = (float)hh, fb.half_size[2] = 1.0f / (float)hw, fb.half_size[3] = 1.0f / (float)hh;
    fb.ray[0] = t.length, fb.ray[1] = kThickness, fb.ray[2] = kCeiling, fb.ray[3] = kFallback;
    fb.tune[0] = kStrength, fb.tune[1] = kHistory, fb.tune[2] = before ? 1.0f : 0.0f, fb.tune[3] = kReplace;
    fb.depth_k[0] = v.proj[10], fb.depth_k[1] = v.proj[11], fb.depth_k[2] = kNearReach, fb.depth_k[3] = kOcclude;
    fb.count[0] = kRays, fb.count[1] = kSteps, fb.count[2] = (int32_t)(now & 0xffff), fb.count[3] = 1;   // (count[3]: the remembered light for hits off the screen)
    for (int i = 0; i < 3; i++) fb.sun[i] = v.sun[i];
    fb.sun[3] = v.sun_known ? 1.0f : 0.0f;
    fb.more[0] = t.add, fb.more[1] = (float)std::min(kRegion, (int)k.mean.levels - 1), fb.more[2] = (float)(k.mean.levels - 1);
    fb.more[3] = kSelfReach;
    if ((t.add > 0.0f || di::wants_added()) && !k.added.image) {   // (the added light's image: made when it is first asked for, and its set with it)
        if (make_image(cmd, k.added, VK_FORMAT_R16G16B16A16_SFLOAT, v.width, v.height, 1)) {
            if (const VkDescriptorSet set = make_set(k, k.light.view, k.added.view)) let_go_set(k, k.set_light), k.set_light = set;
        } else {
            fb.more[0] = 0.0f;
        }
    }
    k.block_slot = (k.block_slot + 1) % kBlockSlots;
    const uint64_t block_at = (uint64_t)k.block_slot * kBlockStride;
    std::memcpy(k.block_at + block_at, &fb, sizeof fb);
    flush_mapped_range(k.block_memory, block_at, sizeof fb);   // (host-visible memory need not be coherent: a no-op where it is)
    k.block_offset = block_at;

    // (the top level, when the scene part has one this frame: its builds are recorded here, before the barrier. None yet, or no
    // materials: no light this frame, the game's own)
    const VkAccelerationStructureKHR tlas = scene_tlas(cmd);
    VkDeviceSize materials_size = 0;
    const VkBuffer materials = tlas ? scene_materials(&materials_size) : VK_NULL_HANDLE;
    if (!tlas || !materials) return false;
    k.turn ^= 1u;
    const uint32_t cur = k.turn, old = cur ^ 1u;
    full_barrier(cmd);   // (the depth pre-pass's writes, and the frame before's passes)
    {
        GprofSpan timed(cmd, "rt gi: rays (top level + depth)");
        Writes w;
        w.block(k.block, block_at);
        w.sampled(k.nearest, depth);
        w.sampled(k.linear, k.radiance.view);
        w.sampled(k.nearest, k.gbuf[old].view);
        w.stored(k.gbuf[cur].view);
        w.stored(k.raw.view);
        w.structure(tlas), w.materials(materials, materials_size), w.cells(k.cells);
        if (scene_alpha()) w.alpha(hit::table(), hit::bits());
        w.run(cmd, "rt gi: rays", k.trace_rq, hw, hh);
    }
    full_barrier(cmd);
    {
        GprofSpan timed(cmd, "rt gi: history");
        Writes w;
        w.block(k.block, block_at);
        w.sampled(k.nearest, k.raw.view);
        w.sampled(k.nearest, k.gbuf[cur].view);
        w.sampled(k.nearest, k.gbuf[old].view);
        w.sampled(k.nearest, k.history[old].view);
        w.stored(k.history[cur].view);
        w.sampled(k.nearest, k.frames[old].view);
        w.stored(k.frames[cur].view);
        w.run(cmd, "rt gi: history", k.temporal, hw, hh);
    }
    full_barrier(cmd);
    const Image* last = &k.history[cur];
    VkImageView filtered = last->view;
    for (int i = 0; i < kFilter; i++) {
        {
            GprofSpan timed(cmd, "rt gi: filter");
            Writes w;
            w.block(k.block, block_at);
            w.sampled(k.nearest, filtered);
            w.sampled(k.nearest, k.gbuf[cur].view);
            w.stored(k.filtered[i & 1].view);
            const int32_t step[2] = {1 << i, 1};   // (the step, and the kernel's radius: 3 x 3 taps)
            w.run(cmd, "rt gi: filter", k.atrous, hw, hh, step, sizeof step);
        }
        full_barrier(cmd);   // (each step reads the one before)
        last = &k.filtered[i & 1], filtered = last->view;
    }
    k.final_light = filtered;
    {   // (the light and the covered share over regions of the picture: the filter's result, and the levels above it)
        GprofSpan timed(cmd, "rt gi: the regions");
        VkImageBlit b{};
        b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = b.dstOffsets[1] = {(int32_t)hw, (int32_t)hh, 1};
        vkCmdBlitImage(cmd, last->image, VK_IMAGE_LAYOUT_GENERAL, k.mean.image, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
        make_levels(cmd, k.mean);
        full_barrier(cmd);
    }
    {
        GprofSpan timed(cmd, "rt gi: to the scene's size");
        Writes w;
        w.block(k.block, block_at);
        w.sampled(k.nearest, filtered);
        w.sampled(k.nearest, k.gbuf[cur].view);
        w.sampled(k.nearest, depth);
        w.stored(k.light.view);
        w.sampled(k.linear, k.mean.view);
        w.stored(k.added.image ? k.added.view : k.raw.view);   // (not written without the added light: any image of ours)
        w.run(cmd, "rt gi: to the scene's size", k.upsample, v.width, v.height);
    }
    full_barrier(cmd);   // (before the lit draws sample it)
    di::inject(cmd, {&v, depth, k.added.image, k.added.view, fb.more[0] > 0.0f});   // (the lantern lights, added to the added image: vk_rt_di.cpp)
    k.computed_frame = now;
    if (k.told < 3) {
        k.told++;
        logf("vk: rt gi: frame %llu: %ux%u, rays against the top level%s", (unsigned long long)now, hw, hh,
             before ? "" : " (no frame before: no light yet)");
    }
    return true;
}

/// The lit scene kept for the next frame's rays, and what goes over the lit colour (k.mu held; before the fog's composite)
void capture(VkCommandBuffer cmd, State& k, Texture* color, uint32_t level, uint32_t layer) {
    k.captured = true;
    if (!k.ready || !k.light.image || !color || !color->image || !scene_color(color->format)) return;   // (B10G11R11, or Native HDR's RGBA16F)
    if (std::max(1u, color->width >> level) != k.width || std::max(1u, color->height >> level) != k.height) return;
    if (!(color->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return;
    if (const SceneFormat f = scene_format(color->format); f != k.kept_format) {
        k.kept_format = f;
        logf("vk: rt gi: the lit colour kept from a %s scene", f == kSceneRGBA16F ? "RGBA16F (Native HDR)" : "B10G11R11");
    }
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    const VkImageView scene = game_view(k, color, VK_IMAGE_ASPECT_COLOR_BIT, level, layer);
    if (!scene) return;
    const Tune& t = tune();
    const uint32_t hw = k.radiance.width, hh = k.radiance.height;
    full_barrier(cmd);   // (the lit draws)
    {
        GprofSpan timed(cmd, "rt gi: the lit colour kept");
        Writes w;
        w.sampled(k.nearest, scene);
        w.stored(k.radiance.level0);
        const struct { int32_t size[2]; float ceiling; } pc{{(int32_t)hw, (int32_t)hh}, kCeiling * 4.0f};
        w.run(cmd, "rt gi: the lit colour kept", k.capture, hw, hh, &pc, sizeof pc);
    }
    make_levels(cmd, k.radiance);
    k.captured_frame = texture_frame_no();
    if (k.light_ok) {   // (what the screen shows, remembered by its place: rt_gi_cache.comp. This frame's block and gbuf)
        if (k.clear_cells) {
            full_barrier(cmd);
            vkCmdFillBuffer(cmd, k.cells, 0, VK_WHOLE_SIZE, 0);
            k.clear_cells = false;
        }
        if (kForget > 0) {   // (a slice of the cells cleared: their tag 0 matches no cell, so they read as never seen)
            const uint64_t slice = std::max<uint64_t>(1, (kCells + kForget - 1) / kForget);
            if (k.forget_at >= kCells) k.forget_at = 0;
            const uint64_t n = std::min(slice, kCells - k.forget_at);
            full_barrier(cmd);
            vkCmdFillBuffer(cmd, k.cells, k.forget_at * 16, n * 16, 0);
            k.forget_at += n;
        }
        full_barrier(cmd);
        GprofSpan timed(cmd, "rt gi: the light remembered");
        Writes w;
        w.block(k.block, k.block_offset);
        w.sampled(k.nearest, k.radiance.level0);
        w.sampled(k.nearest, k.gbuf[k.turn].view);
        w.cells(k.cells);
        w.run(cmd, "rt gi: the light remembered", k.cache, (hw + 1) / 2, (hh + 1) / 2);   // (every other half-size texel each way: rt_gi_cache.comp)
    }
    // (over the lit colour: the debug pictures)
    if (t.debug >= 0 && k.light_ok && (color->usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
        full_barrier(cmd);
        Writes w;
        w.sampled(k.nearest, t.debug == 6 ? (k.added.image ? k.added.view : k.none_added.view) : k.light.view);
        w.sampled(k.nearest, t.debug == 1 || t.debug == 4 ? k.raw.view : t.debug == 3 ? k.frames[k.turn].view : k.final_light);
        w.sampled(k.nearest, k.gbuf[k.turn].view);
        w.stored(scene);
        // (grey: the albedo a lit colour of middle brightness is taken to have)
        const struct { int32_t size[2]; int32_t mode, view; float gain, grey; } pc{
            {(int32_t)k.width, (int32_t)k.height}, 1, t.debug, 1.0f,
            t.debug == 3 ? kHistory : t.debug == 5 ? 0.05f : 0.5f};
        w.run(cmd, "rt gi: the debug picture", k.apply[scene_format(color->format)], k.width, k.height, &pc, sizeof pc);
        texture_written(color);   // (no reason: the lit draw that drew it noted its page map on this thread)
    }
    full_barrier(cmd);
}

/// (k.mu held) a new frame: last frame's votes say which target is the scene's colour
void new_frame(State& k, uint64_t now) {
    k.frame = now;
    if (view().cut_epoch != k.cut_seen) {   // (a cut: the frame before is another place's or time's, and so are the remembered cells)
        k.cut_seen = view().cut_epoch;
        k.computed_frame = k.captured_frame = 0;
        k.clear_cells = true;
    }
    State::Vote best{};
    for (const State::Vote& v : k.votes)
        if (v.draws > best.draws) best = v;
    if (best.tex) k.scene = best.tex, k.scene_id = best.id;
    for (State::Vote& v : k.votes) v = {};
    k.fog_before = k.fog_seen;
    k.computed = k.light_ok = k.captured = k.lit_started = k.fog_seen = false;
    k.lit = nullptr;
    free_dead(k);
}

/// With RX_VK_RT_LOG, every 120 frames: the fragment stage's light block of the first lit draw (the 0x4240
/// byte one: docs/dev/reference/ray-tracing.md), logged: the sun's direction and what stands beside it, the ambient's blend, the hemisphere's
/// two colours. For reading what the game lights a map with
void probe_light_block(const NvnState& s, const Program& p) {
    if (!log_on() || texture_frame_no() % 120) return;
    for (int i = 0; i < 8; i++) {
        const nvn_p_bind_buf& b = s.ubo[1][i];
        if (!b.addr || b.size != 0x4240) continue;
        float f[0x4c0 / 4];
        if (!memory_read_as_submitted(b.addr, f, sizeof f)) return;
        std::string line;
        char t[40];
        const auto words = [&](uint32_t from, uint32_t count) {
            snprintf(t, sizeof t, " [%#x]", from), line += t;
            for (uint32_t w = 0; w < count; w++) snprintf(t, sizeof t, " %.4g", f[from / 4 + w]), line += t;
        };
        words(0x140, 28), words(0x440, 4), words(0x480, 16);
        logf("vk: rt gi: probe frame %llu, program %016llx, fragment buffer %d:%s", (unsigned long long)texture_frame_no(),
             (unsigned long long)p.key, i, line.c_str());
        return;
    }
}

bool scene_sized(const DrawTargets& at) {
    const View& v = view();
    return at.n && at.color[0] && scene_color(at.color_format[0]) && v.valid &&
           v.frame == texture_frame_no() && at.width == v.width && at.height == v.height;
}

} // namespace

// ---- the way in: the lit programs' fragment modules, their set 1, and what is bound there ------------------------------

bool gi_patch_fragment(std::vector<uint32_t>& spirv) {
    // (the set is bound by push descriptors: a device without them, or without ray tracing, patches no module)
    if (!scene_supported() || !dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return false;
    // (a patched module samples set 1: without its layout no pipeline of the program could be made, so none is patched)
    if (!gi_set_layout()) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) logf("vk: rt gi: its set layout was not made: no lit program gets the bounce light's term");
        return false;
    }
    State& k = st();
    k.modules++;
    std::vector<uint32_t> out;
    if (!rt_gi_spirv::patch(spirv, out)) return false;
    spirv.swap(out);
    const int64_t n = ++k.patched;
    if (n == 1 || n == 100 || n % 2000 == 0)
        logf("vk: rt gi: the bounce light's term added to %lld fragment modules (of %lld read from the program cache or translated)",
             (long long)n, (long long)k.modules.load());
    return true;
}

int gi_state() {
    const State& k = st();
    return k.tried ? (k.ready ? 1 : 2) : 0;
}

VkDescriptorSetLayout gi_set_layout() {
    State& k = st();
    std::lock_guard lk(k.mu);
    return make_set_layout(k) ? k.set_layout : VK_NULL_HANDLE;
}

void gi_bind_set(VkCommandBuffer cmd, const Program& p, const DrawTargets& at, bool blended) {
    State& k = st();
    // (no lock: set_none is made before the first draw is recorded (gi_before_draw), and the frame's flags are the
    // recording thread's own)
    VkDescriptorSet set = k.set_none;
    // (the row off, and a variant with it still drawn with: the frame's flags are an old frame's)
    if (gi_on() && k.light_ok && k.set_light && scene_sized(at) && at.color[0] == k.scene && at.color[0]->id == k.scene_id) {
        set = k.set_light;
        if (blended) {   // (the water: its pixels' light is the bed's, the depth having no water; with the bed in shade the stream went dark and opaque)
            set = k.set_none;
            if (log_on()) {
                static std::atomic<int> told{0};
                if (told.load() < 8 && told++ < 8)
                    logf("vk: rt gi: frame %llu: the blended lit program %016llx draws with the game's own ambient (no scale, no added light)",
                         (unsigned long long)texture_frame_no(), (unsigned long long)p.key);
            }
        }
    }
    if (!set) return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, rt_gi_spirv::kSet, 1, &set, 0, nullptr);
}

// ---- the hooks ---------------------------------------------------------------------------------------------------------


/// Before a draw is recorded (the pass may be open: ended here when something is recorded). The frame's light is made
/// before the first lit draw into the scene's colour; the lit colour is kept before the fog's composite
void gi_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs&, const DrawTargets& at) {
    if (!gi_on()) return;
    State& k = st();
    std::lock_guard lk(k.mu);
    const uint64_t now = texture_frame_no();
    if (k.frame != now) new_frame(k, now);
    if (!k.tried) {   // (the black texel and the sets, before any lit program draws)
        struct Disturbed {
            ~Disturbed() { descriptors_disturbed(); }
        } disturbed;
        end_pass(cmd);
        make_once(cmd, k);
    }
    if (!k.ready) return;
    const bool lit = p.rt_gi;
    const bool sized = scene_sized(at);
    {   // (the light mask: the RGBA8 target of the scene's size)
        const View& v = view();
        if (at.n && at.color[0] && at.color_format[0] == VK_FORMAT_R8G8B8A8_UNORM && v.valid && v.frame == now &&
            at.width == v.width && at.height == v.height)
            k.mask_key = p.key;
    }
    if (sized && p.rt_gi) {   // (which full-size target the lit draws go to: the scene's colour, for the next frame)
        for (State::Vote& v : k.votes)
            if (v.tex == at.color[0] || !v.tex) {
                v.tex = at.color[0], v.id = at.color[0]->id, v.draws++;
                break;
            }
    }
    const bool scene = sized && at.color[0] == k.scene && at.color[0]->id == k.scene_id;
    if (scene) {
        if (lit && !k.computed) {
            k.computed = true;
            if (k.mask_key && k.mask_key != k.area_key) k.area_key = k.mask_key, area_by_mask(tune_now(), k.mask_key);
            k.light_ok = compute(cmd, k);
            probe_light_block(s, p);
        }
        if (lit && k.computed) {
            k.lit_started = true, k.lit = at.color[0], k.lit_level = at.color_level[0], k.lit_layer = at.color_layer[0];
            k.lit_gen = texture_destroy_generation();
        }
        if (program_is_world_composite(p.key)) {
            k.fog_seen = true;
            if (k.lit_started && !k.captured) capture(cmd, k, at.color[0], at.color_level[0], at.color_layer[0]);
        }
    } else if (k.lit_started && !k.captured && !k.fog_before && k.lit && k.lit_gen == texture_destroy_generation()) {
        // (a map with no fog composite: the game has left the scene's target, the opaque world is lit)
        capture(cmd, k, k.lit, k.lit_level, k.lit_layer);
    }
}


} // namespace mkwvk::rt
