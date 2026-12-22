// Ray-traced specular reflections (vk_rt.h, RX_VK_RT bit 8): water and smooth surfaces reflect the world and
// the characters, where the game's own reflection is one environment cube of the sky and the far terrain.
//
// THE WAY IN (docs/dev/reference/ray-tracing.md has the research). The game is a forward renderer with no G-buffer: the shading normal (normal map and
// all) and the roughness exist only inside the lit programs' fragment stage, and the water is not even in the depth buffer
// until it is drawn, after the fog. But every lit program, the water's too, ends with the same lookup,
//     specular = textureLod(cube, reflection vector, roughness * L[388])
// whose operands are all a ray needs. So the ray is traced right there: rt_refl_spirv.h links shaders/rt_refl_lookup.frag's
// function into the fragment module when it is made from the program cache (refl_patch_fragment, called from
// vk_progcache.cpp after gi's) and calls it with the lookup's result, vector and roughness; what it returns stands in the
// result's place, and the game weighs it by its own environment BRDF, F0 and occlusion as it did the cube's. One ray a lit
// pixel along its own vector: no noise, no history, nothing a frame late on the surface. Nothing of the shader translator is
// touched, so its stamp and every kept program stay as they are.
// What the function reads is a descriptor set of those programs (refl_set_layout, refl_bind_set: set 1, or 2 where gi's
// term took 1): the frame's block, the scene's top level, the kept picture, the instances' materials, a debug image. For
// a draw into anything but the scene's colour the block says "off" and the lookup is the game's.
//
// THE FRAME.
//   before the first lit draw into the scene's colour: rt::scene_tlas, and the frame's block (camera, sun, switches)
//   every lit pixel: rt_refl_lookup.frag (a ray query, a march against the kept depth, the hit's colour)
//   after the fog's composite (the world's lighting composite; or when the game leaves the scene's target, where there is no fog):
//     rt_refl_capture.comp  the lit colour and depth kept for the next frame's rays (the colour's levels: blits)
//   at the first dispatch after that (the exposure's): rt_refl_debug.comp, for RX_VK_RT_DEBUG's pictures only
//
// The numbers (a ray's reach 300 m, the roughness limits, the kept picture at half size, the rays' instance mask, ...) are
// constants below; the roughness limits follow the Reflections max roughness row (the setting rt_reflections_roughness).
// The kept picture's hits are lit flat from the scene's materials (no screen-space hits: the structure alone), and a ray the
// top level misses takes the game's cube.
//
// SWITCHES (both need RX_VK_RT's bit 8):
//   RX_VK_RT_DEBUG=refl|reflr|reflh|reflw|reflt|refln|reflv   a picture instead of the scene (shaders/rt_refl_debug.comp
//                                  names them: the traced term, roughness, hit kind, weight, distance, the normal, the
//                                  reflection vector). The lit programs then get a build of the lookup that stores what it
//                                  found (slower: not for timing)
//   RX_VK_RT_LOG=1                 the part's extra status line and light-block probe, logged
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

#include "rt_refl_spirv.h"
#include "vk_gprof.h"   // (RX_VK_PASS_TIMING: a span per pass, so the report names them)
#include "settings/settings.h"   // (settings_now().rt_reflections_roughness)
#include "vk_shader.h"
#include "vk_texture.h"

#include "shaders/rt_refl_capture_comp_spv.h"
#include "shaders/rt_refl_debug_comp_spv.h"
#include "shaders/rt_refl_debug_rgba_comp_spv.h"
#include "shaders/rt_refl_lookup_frag_spv.h"
#include "shaders/rt_refl_lookup_basic_frag_spv.h"
#include "shaders/rt_refl_lookup_basic_views_frag_spv.h"
#include "shaders/rt_refl_lookup_views_frag_spv.h"
#include "rt_di_policy.h"   // (the lantern lights ride on global illumination: the highlight needs both)
#include "vk_rt_emitters.h"   // (the lights in the grid)
#include "vk_rt_hit.h"   // (the cut-outs' bits, where the device has no micromaps)
#include "vk_rt_lights.h"   // (the grid's buffer)

#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt {
namespace {

constexpr uint32_t kLightBlock = 0x4240;           // (the fragment stage's light block, by its size: docs/dev/reference/ray-tracing.md)
constexpr uint32_t kSceneBlock = 0x3500;           // (the scene's block, fragment uniform buffer 0: docs/dev/reference/ray-tracing.md)

/// The tracing's numbers (one built-in value for every PC; the roughness limits follow the menu: apply_menu)
constexpr float kStrength = 1.0f;       // (the traced answer's share against the game's cube)
constexpr int kMetalRays = 2;           // (rays of a material-F0 pixel from roughness 0.2 on, spread over its cone: one mirror ray on rough armour drew hard blotches where hits met misses)
constexpr float kLength = 300.0f;       // (how far a ray goes, metres; its last fifth fades to the cube)
constexpr float kCone = 1.0f;           // (the roughness cone's width: the blur of a hit, the spread of several rays)
constexpr float kMarchStride = 6.0f;    // (the depth march's step on the kept picture, texels)
constexpr float kThickness = 0.03f;     // (how thick a kept-depth surface is taken to be, as a share of its depth)
constexpr float kSun = 2.0f;            // (sun factor of a hit lit flat off the kept picture, times the picture's mean light)
constexpr float kAmbient = 0.5f;        // (ambient factor of such a hit, times the picture's mean light)
constexpr float kCeiling = 64.0f;       // (the kept picture is held under this, scene units: a lamp's core in every blurred level)
constexpr int kRays = 1;                // (rays a pixel: the reflection vector itself, the roughness a blur of the kept picture)
constexpr int kShare = 2;               // (neighbours share rays: the 2 x 2 quad)
constexpr int kDither = 1;              // (the march's and cone's dither: a pattern fixed to the pixel, steady frame to frame)
constexpr int kKeptDivisor = 2;         // (the kept picture is the scene's size over this)
constexpr int kMask = (int)(kOpaque | kCutout | kSkinned | kFoliage | kCaster);   // (the rays' instance mask)
// (a hit this near the ray's start fades to the game's lookup: metres, and more a metre of the pixel's distance. A grazing ray
// over a floor meets the floor's own rims and seams within centimetres; lit flat in their material's mean they drew streaks)
constexpr float kClose = 0.1f, kCloseFar = 0.004f;
constexpr float kGlow = 1.0f;           // (a hit's emission, the scene's, times this)
// (a top level's hit lit flat is no brighter than this times the kept picture around its place: lit by the whole picture's
// mean, a sun-facing pebble at a shaded water's edge came out white under a bright canopy)
constexpr float kBound = 1.5f;
// (a gem's sphere map (the rupees' shine: a texture looked up by the view-space normal) traced instead: one mirror ray off the
// facet, its light brought to the map's mean. The gain, how much the map's colour tints the traced light, and the traced
// answer's share against the map's texel)
constexpr float kSheen = 1.0f, kSheenTint = 1.0f, kSheenShare = 1.0f;
// (the lantern lights' highlight, rt_refl_highlight: its gain over what a lobe of the light's irradiance gives, the most it adds to the lookup (over the decode's s), the share of it a blocked
// light loses, and the shadow rays a pixel may trace. RX_VK_RT_LANTERN_SPEC=0 turns it off)
constexpr float kLampGain = 1.0f, kLampMost = 64.0f, kLampBlocked = 1.0f;
constexpr int kLampRays = 3;

/// The roughness limits of ordinary surfaces and of the material-F0 class (armour and glass, but cloth too, which traced at
/// 0.65 with 2 rays for nothing visible): the Reflections max roughness row's step, set by apply_menu
struct Limits {
    float rough = 0.35f, metal_rough = 0.65f;
};
Limits& limits() {
    static Limits l;
    return l;
}

/// The debug picture asked for at the start (rt_refl_debug.comp's view number; 0: none)
int debug_id() {
    static const int id = [] {
        static const char* const names[] = {"refl", "reflr", "reflh", "reflw", "reflt", "refln", "reflv"};
        const char* name = debug_view();
        for (int i = 0; i < 7; i++)
            if (!strcmp(name, names[i])) return i + 1;
        return 0;
    }();
    return id;
}

bool refl_on() { return (mode() & kRefl) != 0; }

/// The rays' instance mask: without opacity micromaps the cut classes would hit as whole triangles, so they go
uint32_t ray_mask(int mask) {
    if (scene_cuts() || scene_alpha()) return (uint32_t)mask;
    const uint32_t m = (uint32_t)mask & ~(uint32_t)(kCutout | kFoliage | kCascade);
    return m ? m : (uint32_t)(kOpaque | kSkinned);
}

/// The Graphics tab's Reflections: max roughness row (the setting rt_reflections_roughness), once a frame: a change sets the
/// roughness limits of ordinary surfaces and of the material-F0 class
void apply_menu() {
    static int applied = -1;
    const int step = std::clamp(settings_now().rt_reflections_roughness, 0, 3);
    if (step == applied) return;
    static const float rough[4] = {0.2f, 0.35f, 0.5f, 1.0f}, metal[4] = {0.2f, 0.65f, 0.65f, 1.0f};
    Limits& t = limits();
    t.rough = rough[step], t.metal_rough = metal[step];
    if (applied >= 0) logf("vk: rt refl: max roughness %d (%.2f, metal and glass %.2f)", step, t.rough, t.metal_rough);
    applied = step;
}

/// rt_refl_lookup.frag's frame block (std140; the matrices row major, as rt::View has them)
struct FrameBlock {
    float inv_view_proj[16], prev_view_proj[16];
    float eye[4], size[4], sun[4], sun_light[4], ambient[4], decode[4], tune[4], march[4];
    int32_t flags[4], count[4];
    float close[4];
    float sheen[4];   // (rt_refl_sheen: the gain, the map's tint, the traced share)
    float lamp[4];    // (rt_refl_highlight: the gain (0: none this frame), the most it adds, the share a blocked light loses, the shadow rays a pixel)
};
// (a slot a frame, in turn: a frame's is read after later ones are written. Slot 0 stays zero: "off", for every draw that is
// not into the scene's colour)
constexpr uint32_t kBlockSlots = 17, kBlockStride = 512, kSets = 16;
struct Light {
    bool known = false;
    float decode[2]{}, sun[3]{}, ambient[3]{};
};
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
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;   // (the lit programs' set of ours: rt_refl_spirv::kBindings bindings)
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set_none = VK_NULL_HANDLE, sets[kSets]{};
    uint64_t set_frame[kSets]{};   // (the frame each set was last written in: written again once the GPU is done with it)
    VkSampler nearest = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    Pipe capture, debug[2];   // (debug: over the lit colour, a build for each scene format, rt_scene_format.h)
    VkBuffer block = VK_NULL_HANDLE;
    VmaAllocation block_memory = nullptr;
    uint8_t* block_at = nullptr;
    uint32_t block_slot = 0;
    Image none_color, none_depth;       // (1 x 1: what the set holds while there is no kept picture)
    // the scene's size
    uint32_t width = 0, height = 0;     // (the scene's; the kept picture's is that over kKeptDivisor)
    Image color, depth, found;          // (the kept colour and depth; the debug pictures' image, the scene's size, made when asked for)
    std::vector<std::pair<Image, uint64_t>> dead;   // (images of another size, and the frame they were let go at)
    // views of the game's textures (the scene's depth and colour), dropped when a texture goes
    std::map<std::tuple<VkImage, uint32_t, uint32_t, uint32_t>, VkImageView> views;
    std::vector<std::pair<VkImageView, uint64_t>> dead_views;
    uint64_t views_gen = 0;
    // the set a scene's draws bind: written again (the next of the ring) when what it names has changed
    uint32_t set_turn = 0;
    VkDescriptorSet set_scene = VK_NULL_HANDLE;
    struct Named {
        VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
        VkImageView color = VK_NULL_HANDLE, depth = VK_NULL_HANDLE, found = VK_NULL_HANDLE;
        VkBuffer materials = VK_NULL_HANDLE, alpha_table = VK_NULL_HANDLE, alpha_bits = VK_NULL_HANDLE;
        VkBuffer lights = VK_NULL_HANDLE;   // (the lantern lights' grid: null when the highlight is not wanted this frame)
        bool operator==(const Named&) const = default;
    } named;
    // the frame
    uint64_t frame = ~0ull;
    bool asked = false, prepared = false, captured = false, lit_started = false, fog_seen = false, fog_before = false, shown = false;
    uint32_t block_offset = 0;          // (this frame's slot of the block, for the set's dynamic offset)
    Texture* scene = nullptr;           // (the scene's colour target: where the frame before's lit draws went)
    uint32_t scene_id = 0;
    Texture* lit = nullptr;             // (this frame's lit draws' target and its depth, for the capture)
    Texture* lit_depth = nullptr;
    uint32_t lit_level = 0, lit_layer = 0, lit_depth_level = 0, lit_depth_layer = 0;
    uint64_t lit_gen = 0;
    struct Vote { Texture* tex; uint32_t id; int draws; } votes[4]{};
    Light light;                        // (what the game lights the area with, as last read from a lit draw's blocks)
    // the kept picture's camera
    uint64_t cut_seen = 0;              // (View::cut_epoch as the last frame took it)
    uint64_t kept_frame = 0;            // (the frame the picture was kept at; 0: none)
    float kept_view_proj[16]{};
    // the log
    std::atomic<int64_t> patched{0}, modules{0};
    int told = 0;
    const char* capture_why = "-";   // (why the last capture / debug picture was not made, for the status line)
    const char* show_why = "-";
    uint32_t lit_draws = 0, bound = 0;
};
State& st() {
    static State& s = *new State;
    return s;
}

/// The build that tests the cut-outs' bits in its rays (no micromaps: rt::scene_alpha()), with the hit's triangle where the device gives it
rt_refl_spirv::Lookup alpha_lookup(bool views) {
    size_t words = 0;
    const uint32_t* code = hit::refl_lookup(views, scene_position_fetch(), &words);
    return rt_refl_spirv::Lookup(code, words, views);
}

const rt_refl_spirv::Lookup& lookup() {
    // (with a debug picture asked for at the start, the build that stores them, under early fragment tests)
    static const bool views = debug_id() != 0;
    // (and the build with the opacity micromap and position fetch extensions only on a device where the scene has both)
    static const bool full = scene_cuts() && scene_position_fetch();
#define RT_REFL_BUILD(spv, early) rt_refl_spirv::Lookup(spv.code, spv.size / 4, early)
    static const rt_refl_spirv::Lookup lk = scene_alpha() ? alpha_lookup(views) : views ? (full ? RT_REFL_BUILD(BUILTIN_SPV(RT_REFL_LOOKUP_VIEWS_FRAG_SPV), true) : RT_REFL_BUILD(BUILTIN_SPV(RT_REFL_LOOKUP_BASIC_VIEWS_FRAG_SPV), true))
                                                  : (full ? RT_REFL_BUILD(BUILTIN_SPV(RT_REFL_LOOKUP_FRAG_SPV), false) : RT_REFL_BUILD(BUILTIN_SPV(RT_REFL_LOOKUP_BASIC_FRAG_SPV), false));
#undef RT_REFL_BUILD
    return lk;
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

/// An image of ours: in the general layout from the start (as every image of the replay), and black
bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t width, uint32_t height, uint32_t levels) {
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
    const VkClearColorValue black{};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
    return true;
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

/// The lit programs' set of ours (k.mu held): made on its own, as a program's layout may be made before any draw. Its
/// bindings are rt_refl_lookup.frag's
bool make_set_layout(State& k) {
    if (k.set_layout) return true;
    const VkShaderStageFlags f = VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkDescriptorSetLayoutBinding b[rt_refl_spirv::kBindings] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, f, nullptr},     {1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, f, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, f, nullptr},     {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, f, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, f, nullptr},             {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, f, nullptr},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, f, nullptr},             {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, f, nullptr},
        {8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, f, nullptr}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = rt_refl_spirv::kBindings, li.pBindings = b;
    return vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &k.set_layout) == VK_SUCCESS;
}

/// A set's bindings written. A null top level or materials buffer is the device's null descriptor (a ray then meets
/// nothing, a record reads zero): make_once refuses a device without it
void write_set(State& k, VkDescriptorSet set, const State::Named& n) {
    const VkDescriptorBufferInfo block{k.block, 0, sizeof(FrameBlock)};
    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    as.accelerationStructureCount = 1, as.pAccelerationStructures = &n.tlas;
    const VkDescriptorImageInfo color{k.linear, n.color, VK_IMAGE_LAYOUT_GENERAL}, depth{k.nearest, n.depth, VK_IMAGE_LAYOUT_GENERAL},
        found{VK_NULL_HANDLE, n.found, VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorBufferInfo materials{n.materials, 0, VK_WHOLE_SIZE}, alpha_table{n.alpha_table, 0, VK_WHOLE_SIZE},
                                 alpha_bits{n.alpha_bits, 0, VK_WHOLE_SIZE}, lights{n.lights, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[rt_refl_spirv::kBindings]{};
    const VkDescriptorType types[rt_refl_spirv::kBindings] = {
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    for (uint32_t i = 0; i < rt_refl_spirv::kBindings; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstSet = set, w[i].dstBinding = i, w[i].descriptorCount = 1;
        w[i].descriptorType = types[i];
    }
    w[0].pBufferInfo = &block, w[1].pNext = &as, w[2].pImageInfo = &color, w[3].pImageInfo = &depth, w[4].pBufferInfo = &materials;
    w[5].pImageInfo = &found, w[6].pBufferInfo = &alpha_table, w[7].pBufferInfo = &alpha_bits, w[8].pBufferInfo = &lights;
    vkUpdateDescriptorSets(dev.device, rt_refl_spirv::kBindings, w, 0, nullptr);
}

/// Everything that does not depend on the scene's size (k.mu held; outside a pass: the 1 x 1 images are cleared here)
bool make_once(VkCommandBuffer cmd, State& k) {
    if (k.tried) return k.ready;
    k.tried = true;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return logf("vk: rt refl: no push descriptors: off"), false;
    if (!dev.null_descriptor) return logf("vk: rt refl: no null descriptors on this device: off"), false;
    if (!make_set_layout(k)) return false;
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sc.maxLod = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.nearest) != VK_SUCCESS) return false;
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR, sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.linear) != VK_SUCCESS) return false;
    const uint32_t sets = kSets + 1;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, sets},
                                          {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, sets},
                                          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * sets},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * sets},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sets}};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pc.maxSets = sets, pc.poolSizeCount = 5, pc.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(dev.device, &pc, nullptr, &k.pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayout layouts[kSets + 1];
    VkDescriptorSet made[kSets + 1]{};
    for (VkDescriptorSetLayout& l : layouts) l = k.set_layout;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = k.pool, ai.descriptorSetCount = sets, ai.pSetLayouts = layouts;
    if (vkAllocateDescriptorSets(dev.device, &ai, made) != VK_SUCCESS) return false;
    k.set_none = made[kSets];
    for (uint32_t i = 0; i < kSets; i++) k.sets[i] = made[i];
    void* at = nullptr;
    if (!create_buffer((uint64_t)kBlockSlots * kBlockStride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, k.block, k.block_memory, &at) || !at)
        return false;
    k.block_at = (uint8_t*)at;
    std::memset(k.block_at, 0, (size_t)kBlockSlots * kBlockStride);
    flush_mapped(k.block_memory, (uint64_t)kBlockSlots * kBlockStride);
    const VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    if (!make_pipe(k.capture, BUILTIN_SPV_ARGS(RT_REFL_CAPTURE_COMP_SPV), {S, S, I, I}, 24) ||
        !make_pipe(k.debug[kSceneB10G11R11], BUILTIN_SPV_ARGS(RT_REFL_DEBUG_COMP_SPV), {S, I}, 16) ||
        !make_pipe(k.debug[kSceneRGBA16F], BUILTIN_SPV_ARGS(RT_REFL_DEBUG_RGBA_COMP_SPV), {S, I}, 16))
        return logf("vk: rt refl: a pipeline was not made: off"), false;
    if (!make_image(cmd, k.none_color, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1) || !make_image(cmd, k.none_depth, VK_FORMAT_R32_SFLOAT, 1, 1, 1))
        return false;
    State::Named none;
    none.color = none.found = k.none_color.view, none.depth = k.none_depth.view;
    write_set(k, k.set_none, none);
    logf("vk: rt refl: on: a ray a lit pixel under roughness %.2f, %.0f m, strength %.2f, %d ray%s, the "
         "kept picture at 1/%d, mask %d%s; the lookup is in %lld fragment modules (of %lld read from the program cache)",
         limits().rough, kLength, kStrength, kRays, kRays == 1 ? "" : "s", kKeptDivisor, (int)ray_mask(kMask), debug_id() ? ", a debug picture" : "",
         (long long)k.patched.load(), (long long)k.modules.load());
    return k.ready = true;
}

/// The images of the scene's size (k.mu held; outside a pass)
bool make_sized(VkCommandBuffer cmd, State& k, uint32_t width, uint32_t height) {
    const bool want_found = debug_id() != 0;
    if (k.width == width && k.height == height && k.color.image && (k.found.image || !want_found)) return true;
    if (k.width != width || k.height != height) {
        // (the kept picture is scaled into the new images below, not dropped: reflections would be gone for a frame at each move)
        const bool had = k.width && k.color.image && k.depth.image && k.kept_frame;
        const Image old_color = k.color, old_depth = k.depth;
        const uint32_t old_width = k.width, old_height = k.height;
        for (Image* im : {&k.color, &k.depth, &k.found}) let_go(k, *im);
        k.width = k.height = 0;
        if (!had) k.kept_frame = 0;
        const uint32_t cw = (width + kKeptDivisor - 1) / kKeptDivisor, ch = (height + kKeptDivisor - 1) / kKeptDivisor;
        uint32_t levels = 1;
        while (levels < 9 && (std::min(cw, ch) >> levels) > 0) levels++;
        if (!make_image(cmd, k.color, VK_FORMAT_R16G16B16A16_SFLOAT, cw, ch, levels) || !make_image(cmd, k.depth, VK_FORMAT_R32_SFLOAT, cw, ch, 1))
            return logf("vk: rt refl: its images were not made (%ux%u)", width, height), false;
        k.width = width, k.height = height;
        if (had) {
            rt_resample(cmd, old_color.image, old_color.width, old_color.height, k.color.image, cw, ch, VK_FILTER_LINEAR);
            rt_resample(cmd, old_depth.image, old_depth.width, old_depth.height, k.depth.image, cw, ch, VK_FILTER_NEAREST);
            for (uint32_t l = 1; l < k.color.levels; l++) {
                full_barrier(cmd, "barrier (rt refl: the kept picture's levels)");
                VkImageBlit b{};
                b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
                b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
                b.srcOffsets[1] = {(int32_t)std::max(1u, cw >> (l - 1)), (int32_t)std::max(1u, ch >> (l - 1)), 1};
                b.dstOffsets[1] = {(int32_t)std::max(1u, cw >> l), (int32_t)std::max(1u, ch >> l), 1};
                vkCmdBlitImage(cmd, k.color.image, VK_IMAGE_LAYOUT_GENERAL, k.color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
            }
            full_barrier(cmd, "barrier (rt refl: the kept picture scaled)");
        }
        logf("vk: rt refl: images for a scene of %ux%u (the kept picture %ux%u, %u levels), from %ux%u: %s", width, height, cw, ch, levels,
             old_width, old_height, had ? "the kept picture scaled over" : "no kept picture");
    }
    if (want_found && !k.found.image && !make_image(cmd, k.found, VK_FORMAT_R16G16B16A16_SFLOAT, width, height, 1)) return false;
    return true;
}

struct Writes {
    VkWriteDescriptorSet w[8]{};
    VkDescriptorImageInfo image[8]{};
    uint32_t n = 0;
    VkWriteDescriptorSet& next(VkDescriptorType type) {
        VkWriteDescriptorSet& x = w[n];
        x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, x.dstBinding = n, x.descriptorCount = 1, x.descriptorType = type;
        return n++, x;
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
    template <size_t N> void run(VkCommandBuffer cmd, const char (&what)[N], const Pipe& p, uint32_t width, uint32_t height, const void* push, uint32_t push_size) {
        rt_mark(cmd, what);   // (RX_VK_CHECKPOINTS: the pass named in a lost device's report)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, n, w);
        vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push);
        vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    }
};

/// What the game lights the scene with, from the draw's own uniform blocks: the cube's decode (the scene block's words 256,
/// 257), the hemisphere ambient's two colours (the light block's words 292.., 296..) and the sun's colour (its words 20..22; 16..18 are its direction).
/// For the hits the kept picture does not show. false: this draw has not both blocks (l is then left as it was: the
/// values are an area's, the same for every draw of it)
bool read_light(const NvnState& s, const Program& p, Light& l) {
    const nvn_p_bind_buf& scene = s.ubo[1][0];
    float decode[2]{};
    if (!scene.addr || scene.size != kSceneBlock || !memory_read_as_submitted(scene.addr + 0x400, decode, sizeof decode)) return false;
    if (!std::isfinite(decode[0]) || !std::isfinite(decode[1]) || decode[0] <= 0.0f || decode[0] > 1e6f) return false;
    for (int i = 0; i < 16; i++) {
        const nvn_p_bind_buf& b = s.ubo[1][i];
        if (!b.addr || b.size != kLightBlock) continue;
        float f[300]{};
        if (!memory_read_as_submitted(b.addr, f, sizeof f)) return false;
        l.decode[0] = decode[0], l.decode[1] = decode[1], l.known = true;
        for (int c = 0; c < 3; c++) {
            const float sun = f[20 + c], sky = f[292 + c], ground = f[296 + c];
            l.sun[c] = std::isfinite(sun) ? std::clamp(sun, 0.0f, 1000.0f) : 0.0f;
            l.ambient[c] = std::isfinite(sky) && std::isfinite(ground) ? std::clamp(0.5f * (sky + ground), 0.0f, 1000.0f) : 0.0f;
        }
        if (log_on() && texture_frame_no() % 120 == 0) {
            std::string line;
            char t[48];
            const auto words = [&](uint32_t from, uint32_t count) {
                snprintf(t, sizeof t, " [%u]", from), line += t;
                for (uint32_t w = 0; w < count; w++) snprintf(t, sizeof t, " %.4g", f[from + w]), line += t;
            };
            words(0, 32), words(84, 16), words(216, 12), words(240, 8), words(272, 4), words(288, 12);
            logf("vk: rt refl: probe frame %llu, program %016llx, light block in fragment buffer %d:%s; decode s %.5g k %.5g",
                 (unsigned long long)texture_frame_no(), (unsigned long long)p.key, i, line.c_str(), l.decode[0], l.decode[1]);
        }
        return true;
    }
    return false;
}

/// The lantern lights' grid for the highlight, current for this frame (outside a pass: prepare has ended it), or null: the row is off or has no global illumination to ride on, the
/// highlight's switch is 0, or the grid has no light. Logged once, with RX_VK_RT_LOG every 600 frames, what the highlight had
VkBuffer lamp_grid(VkCommandBuffer cmd) {
    static const bool killed = [] {
        const char* e = getenv("RX_VK_RT_LANTERN_SPEC");
        return e && *e == '0';
    }();
    static uint32_t frames = 0, with = 0;
    VkBuffer grid = VK_NULL_HANDLE;
    const bool wanted = !killed && rt_di::active(mode());
    if (wanted && emitters::in_grid() > 0) grid = lights::grid(cmd);
    frames++, with += grid ? 1u : 0u;
    static bool told = false;
    if (grid && !told) {
        told = true;
        logf("vk: rt refl: the lantern lights' highlight is on (RX_VK_RT_LANTERN_SPEC=0 turns it off): %u lights in the grid, gain %.2f, at most %.0f over the decode, %d shadow rays a pixel, "
             "a blocked light loses %.0f%% of it",
             emitters::in_grid(), static_cast<double>(kLampGain), static_cast<double>(kLampMost), kLampRays, static_cast<double>(kLampBlocked) * 100.0);
    }
    if (frames >= 600) {
        if (log_on() && wanted) logf("vk: rt refl: lantern highlight: %u of %u frames had the grid bound (%u lights now)", with, frames, emitters::in_grid());
        frames = with = 0;
    }
    return grid;
}

bool scene_sized(const DrawTargets& at) {
    const View& v = view();
    return at.n && at.color[0] && scene_color(at.color_format[0]) && v.valid &&
           v.frame == texture_frame_no() && at.width == v.width && at.height == v.height;
}

/// This frame's set and block (k.mu held), before the first lit draw into the scene. 1: made; 0: none this frame (the lit
/// programs then bind the "off" set, and the picture is the game's own); -1: not from this draw, a later one may do
int prepare(VkCommandBuffer cmd, State& k, const NvnState& s, const Program& p) {
    const View& v = view();
    const uint64_t now = texture_frame_no();
    if (!v.valid || v.frame != now || v.width < 64 || v.height < 64) return 0;
    read_light(s, p, k.light);
    if (!k.light.known) return -1;   // (no lit draw has shown the game's decode yet)
    const Light& light = k.light;
    struct Disturbed {   // (from here commands are recorded: the game's programs push their descriptors again after)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    if (!make_once(cmd, k) || !make_sized(cmd, k, v.width, v.height)) return 0;
    // (the top level: its builds are recorded here; it ends with a full barrier)
    State::Named n;
    n.tlas = scene_tlas(cmd);
    if (!n.tlas) return 0;
    const bool kept = k.kept_frame && now - k.kept_frame <= 2;
    n.color = k.color.view, n.depth = k.depth.view, n.materials = scene_materials();
    n.alpha_table = hit::table(), n.alpha_bits = hit::bits();   // (the cut-outs' bits, with scene_alpha(); null otherwise)
    n.lights = lamp_grid(cmd);   // (the lantern lights' grid, for the highlight; null: none this frame)
    n.found = debug_id() && k.found.image ? k.found.view : k.none_color.view;
    if (!(n == k.named) || !k.set_scene) {
        // (a set the GPU may still read is not written: a GPU 16 frames behind is not met, and then this frame goes without)
        const uint32_t turn = (k.set_turn + 1) % kSets;
        if (!frame_finished(k.set_frame[turn], now)) return 0;
        k.set_turn = turn, k.set_frame[turn] = now;
        k.set_scene = k.sets[k.set_turn], k.named = n;
        write_set(k, k.set_scene, n);
    }
    if (debug_id() && k.found.image) {   // (the debug pictures' image: where no lit program draws this frame, nothing)
        const VkClearColorValue none{};
        const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, k.found.image, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
        full_barrier(cmd, "barrier (rt refl: the debug image cleared)");
    }
    FrameBlock fb{};
    std::memcpy(fb.inv_view_proj, v.inv_view_proj, sizeof fb.inv_view_proj);
    std::memcpy(fb.prev_view_proj, kept ? k.kept_view_proj : v.view_proj, sizeof fb.prev_view_proj);
    for (int i = 0; i < 3; i++) {
        fb.eye[i] = v.eye[i], fb.sun[i] = v.sun[i];
        fb.sun_light[i] = kSun, fb.ambient[i] = kAmbient;
    }
    fb.eye[3] = 1.0f;
    fb.size[0] = (float)v.width, fb.size[1] = (float)v.height, fb.size[2] = 1.0f / (float)v.width, fb.size[3] = 1.0f / (float)v.height;
    fb.sun[3] = v.sun_known && v.sun_shadows ? 1.0f : 0.0f;
    fb.sun_light[3] = kept ? 1.0f : 0.0f;   // (the kept picture: 1 its light level only; 2, its colours too, is the shader's screen-space hits, not asked for)
    fb.ambient[3] = 1.0f;                   // (a self-lit hit takes its colour from the kept picture)
    fb.decode[0] = light.decode[0], fb.decode[1] = light.decode[1], fb.decode[2] = limits().metal_rough, fb.decode[3] = 0.2f;
    fb.tune[0] = kStrength, fb.tune[1] = limits().rough, fb.tune[2] = kLength, fb.tune[3] = kCone;
    // (a world unit across the view at depth 1, in texels of the kept picture: the projection's [1][1] is 1 / tan(half fov))
    fb.march[0] = 0.0f, fb.march[1] = kThickness, fb.march[2] = kMarchStride,   // (march[0] 0: no march against the kept depth)
    fb.march[3] = std::fabs(v.proj[5]) * 0.5f * (float)k.color.height;
    fb.flags[0] = debug_id(), fb.flags[1] = ray_mask(kMask), fb.flags[2] = (int32_t)(now & 0xffff), fb.flags[3] = kDither;
    fb.close[0] = kClose, fb.close[1] = kCloseFar, fb.close[2] = kGlow, fb.close[3] = kBound;
    fb.count[0] = kRays, fb.count[1] = kMetalRays, fb.count[2] = 0, fb.count[3] = kShare;
    fb.sheen[0] = kSheen, fb.sheen[1] = kSheenTint, fb.sheen[2] = kSheenShare, fb.sheen[3] = 0.0f;
    fb.lamp[0] = n.lights ? kLampGain : 0.0f, fb.lamp[1] = kLampMost, fb.lamp[2] = kLampBlocked, fb.lamp[3] = (float)kLampRays;
    k.block_slot = k.block_slot % (kBlockSlots - 1) + 1;   // (1 .. kBlockSlots - 1: slot 0 is "off")
    k.block_offset = k.block_slot * kBlockStride;
    std::memcpy(k.block_at + k.block_offset, &fb, sizeof fb);
    flush_mapped_range(k.block_memory, k.block_offset, sizeof fb);   // (host-visible memory need not be coherent: a no-op where it is)
    if (k.told < 3) {
        k.told++;
        logf("vk: rt refl: frame %llu: %ux%u, decode s %.4g k %.4g, sun %.3f %.3f %.3f (%s), ambient %.3f %.3f %.3f%s",
             (unsigned long long)now, v.width, v.height, light.decode[0], light.decode[1], fb.sun_light[0], fb.sun_light[1], fb.sun_light[2],
             fb.sun[3] != 0.0f ? "shadowed by a ray" : "not in this scene", fb.ambient[0], fb.ambient[1], fb.ambient[2],
             kept ? "" : " (no kept picture yet: hits are lit flat)");
    }
    return 1;
}

/// The lit scene kept for the next frame's rays (k.mu held): its colour with blurrier levels, its depth as a distance
void capture(VkCommandBuffer cmd, State& k) {
    k.captured = true;
    const View& v = view();
    Texture* color = k.lit;
    Texture* depth = k.lit_depth && k.lit_depth->image && is_depth_format(k.lit_depth->format) ? k.lit_depth : v.depth;
    uint32_t depth_level = depth == k.lit_depth ? k.lit_depth_level : 0, depth_layer = depth == k.lit_depth ? k.lit_depth_layer : 0;
    if (!k.ready || !k.color.image || !color || !color->image || !depth || !depth->image || k.lit_gen != texture_destroy_generation()) return (void)(k.capture_why = "check 1");
    // (B10G11R11, or Native HDR's RGBA16F: rt_scene_format.h)
    if (!scene_color(color->format) || !is_depth_format(depth->format)) return (void)(k.capture_why = "check 2");
    if (std::max(1u, color->width >> k.lit_level) != k.width || std::max(1u, color->height >> k.lit_level) != k.height) return (void)(k.capture_why = "check 3");
    if (std::max(1u, depth->width >> depth_level) != k.width || std::max(1u, depth->height >> depth_level) != k.height) {
        depth = v.depth, depth_level = depth_layer = 0;   // (a depth of another size: the pre-pass's)
        if (!depth || !depth->image || !is_depth_format(depth->format) || depth->width != k.width || depth->height != k.height) return (void)(k.capture_why = "check 4");
    }
    if (!(color->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !(depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return (void)(k.capture_why = "check 5");
    if (!v.valid || v.frame != texture_frame_no()) return (void)(k.capture_why = "check 6");
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    const VkImageView scene = game_view(k, color, VK_IMAGE_ASPECT_COLOR_BIT, k.lit_level, k.lit_layer);
    const VkImageView scene_depth = game_view(k, depth, VK_IMAGE_ASPECT_DEPTH_BIT, depth_level, depth_layer);
    if (!scene || !scene_depth) return (void)(k.capture_why = "check 7");
    const uint32_t cw = k.color.width, ch = k.color.height;
    full_barrier(cmd, "barrier (rt refl: before the picture is kept)");   // (the lit draws, the fog)
    {
        GprofSpan timed(cmd, "rt refl: the lit picture kept");
        Writes w;
        w.sampled(k.nearest, scene);
        w.sampled(k.nearest, scene_depth);
        w.stored(k.color.level0);
        w.stored(k.depth.view);
        const struct { int32_t size[2]; int32_t scale; float ceiling; float depth_k[2]; } pc{
            {(int32_t)cw, (int32_t)ch}, kKeptDivisor, kCeiling, {v.proj[10], v.proj[11]}};
        w.run(cmd, "rt refl: the lit picture kept", k.capture, cw, ch, &pc, sizeof pc);
        for (uint32_t l = 1; l < k.color.levels; l++) {   // (its levels: each a blit of the one below)
            full_barrier(cmd, "barrier (rt refl: the kept picture's levels)");
            VkImageBlit b{};
            b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
            b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
            b.srcOffsets[1] = {(int32_t)std::max(1u, cw >> (l - 1)), (int32_t)std::max(1u, ch >> (l - 1)), 1};
            b.dstOffsets[1] = {(int32_t)std::max(1u, cw >> l), (int32_t)std::max(1u, ch >> l), 1};
            vkCmdBlitImage(cmd, k.color.image, VK_IMAGE_LAYOUT_GENERAL, k.color.image, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
        }
    }
    full_barrier(cmd, "barrier (rt refl: the picture kept)");
    k.kept_frame = texture_frame_no(), k.capture_why = scene_format(color->format) == kSceneRGBA16F ? "kept (RGBA16F scene)" : "kept";
    std::memcpy(k.kept_view_proj, v.view_proj, sizeof k.kept_view_proj);
}

/// RX_VK_RT_DEBUG's picture over the scene's colour (k.mu held): what each lit pixel stored of its lookup this frame
void show(VkCommandBuffer cmd, State& k) {
    k.shown = true;
    Texture* color = k.lit;
    if (!k.prepared || !k.found.image || !color || !color->image || k.lit_gen != texture_destroy_generation()) return (void)(k.show_why = "check 1");
    const SceneFormat f = scene_format(color->format);   // (B10G11R11, or Native HDR's RGBA16F)
    if (f == kSceneNone || !(color->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return (void)(k.show_why = "check 2");
    if (std::max(1u, color->width >> k.lit_level) != k.width || std::max(1u, color->height >> k.lit_level) != k.height) return (void)(k.show_why = "check 3");
    struct Disturbed {
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    const VkImageView scene = game_view(k, color, VK_IMAGE_ASPECT_COLOR_BIT, k.lit_level, k.lit_layer);
    if (!scene) return (void)(k.show_why = "check 4");
    full_barrier(cmd, "barrier (rt refl: before the debug picture)");
    Writes w;
    w.sampled(k.nearest, k.found.view);
    w.stored(scene);
    const int view = debug_id();
    // (the roughness and the shares are 0..1: shown at a middle exposure's white; the radiance as it is)
    const struct { int32_t size[2]; float gain, dim; } pc{{(int32_t)k.width, (int32_t)k.height}, view == 1 ? 1.0f : 0.5f, view == 1 ? 0.0f : 0.15f};
    w.run(cmd, "rt refl: the debug picture", k.debug[f], k.width, k.height, &pc, sizeof pc);
    texture_written(color), k.show_why = "shown";
    full_barrier(cmd, "barrier (rt refl: the debug picture)");
}

/// (k.mu held) a new frame: last frame's votes say which target is the scene's colour
void new_frame(State& k, uint64_t now) {
    k.frame = now;
    if (view().cut_epoch != k.cut_seen) k.cut_seen = view().cut_epoch, k.kept_frame = 0;   // (a cut: the kept picture is another place's)
    State::Vote best{};
    for (const State::Vote& v : k.votes)
        if (v.draws > best.draws) best = v;
    if (best.tex) k.scene = best.tex, k.scene_id = best.id;
    for (State::Vote& v : k.votes) v = {};
    if (log_on() && now % 600 == 0)
        logf("vk: rt refl: status: prepared %d, %u lit draws into the scene (%u with the frame's set), fog %d (the world's composite told: %d), kept: %s, "
             "debug picture: %s, linked %lld of %lld modules", (int)k.prepared, k.lit_draws, k.bound, (int)k.fog_seen,
             (int)program_world_composite_told(), k.capture_why, k.show_why,
             (long long)k.patched.load(), (long long)k.modules.load());
    k.lit_draws = k.bound = 0;
    k.fog_before = k.fog_seen;
    k.asked = k.prepared = k.captured = k.lit_started = k.fog_seen = k.shown = false;
    k.lit = k.lit_depth = nullptr;
    free_dead(k);
    apply_menu();
}

} // namespace

// ---- the way in: the lit programs' fragment modules, their set, and what is bound there --------------------------------

uint32_t refl_patch_fragment(std::vector<uint32_t>& spirv, bool after_gi) {
    // (a patched module's set is bound by push descriptors, null where the frame has no light: a device without them patches none, so no
    // pipeline is made with a set nothing binds)
    if (!scene_supported() || !dev.push_descriptor || !dev.null_descriptor || !vkCmdPushDescriptorSetKHR) return 0;
    // (a patched module samples the lookup's set: without its layout no pipeline of the program could be made, so none is patched)
    if (!refl_set_layout()) {
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) logf("vk: rt refl: its set layout was not made: no lit program gets the traced lookup");
        return 0;
    }
    // (the lookup's pixels share rays through quad swaps: a device without them in fragment shaders gets no reflections)
    static const bool quads = [] {
        VkPhysicalDeviceSubgroupProperties sp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &sp;
        vkGetPhysicalDeviceProperties2(dev.physical, &p2);
        // (and ballots: a neighbour is shared with only when the quad's ballot has it live, rt_refl_lookup.frag)
        const bool ok = (sp.supportedOperations & VK_SUBGROUP_FEATURE_QUAD_BIT) && (sp.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) &&
                        (sp.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT);
        if (!ok) logf("vk: rt refl: the device has no quad and ballot subgroup operations in fragment shaders: off");
        return ok;
    }();
    if (!quads) return 0;
    State& k = st();
    k.modules++;
    const uint32_t set = after_gi ? 2u : 1u;
    std::vector<uint32_t> out;
    const char* why = "";
    if (!rt_refl_spirv::patch(spirv, out, lookup(), set, &why)) {
        static std::atomic<bool> told{false};
        if (!lookup().ok && !told.exchange(true)) logf("vk: rt refl: the lookup's module is not usable (%s): off", why);
        return 0;
    }
    spirv.swap(out);
    const int64_t n = ++k.patched;
    if (n == 1 || n == 100 || n % 4000 == 0)
        logf("vk: rt refl: the traced lookup linked into %lld fragment modules (of %lld read from the program cache)", (long long)n,
             (long long)k.modules.load());
    return set;
}

int refl_state() {
    const State& k = st();
    return k.tried ? (k.ready ? 1 : 2) : 0;
}

VkDescriptorSetLayout refl_set_layout() {
    State& k = st();
    std::lock_guard lk(k.mu);
    return make_set_layout(k) ? k.set_layout : VK_NULL_HANDLE;
}

void refl_bind_set(VkCommandBuffer cmd, const Program& p, const DrawTargets& at) {
    State& k = st();
    // (no lock: set_none is made before the first draw is recorded (refl_before_draw), and the frame's flags are the
    // recording thread's own)
    VkDescriptorSet set = k.set_none;
    uint32_t offset = 0;
    if (refl_on() && k.prepared && k.set_scene && scene_sized(at) && at.color[0] == k.scene && at.color[0]->id == k.scene_id)
        set = k.set_scene, offset = k.block_offset, k.bound++;
    if (!set) return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, p.rt_refl, 1, &set, 1, &offset);
}

// ---- the hooks ---------------------------------------------------------------------------------------------------------

/// Before a draw is recorded (the pass may be open: ended here when something is recorded). The frame's set is made before
/// the first lit draw into the scene's colour; the lit picture is kept once the fog's composite has drawn
void refl_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs&, const DrawTargets& at) {
    if (!refl_on()) return;
    State& k = st();
    std::lock_guard lk(k.mu);
    const uint64_t now = texture_frame_no();
    if (k.frame != now) new_frame(k, now);
    if (!k.tried) {   // (the "off" set, before any lit program draws)
        struct Disturbed {
            ~Disturbed() { descriptors_disturbed(); }
        } disturbed;
        end_pass(cmd);
        make_once(cmd, k);
    }
    if (!k.ready) return;
    const bool lit = p.rt_refl != 0;
    const bool sized = scene_sized(at);
    const bool fog = program_is_world_composite(p.key);   // (asked once a draw)
    if (sized && lit) {   // (which full-size target the lit draws go to: the scene's colour, for the next frame)
        for (State::Vote& v : k.votes)
            if (v.tex == at.color[0] || !v.tex) {
                v.tex = at.color[0], v.id = at.color[0]->id, v.draws++;
                break;
            }
    }
    // (the fog has drawn, and this draw is no longer its: the opaque scene is whole, the translucents and the water not yet in)
    if (k.fog_seen && !k.captured && !fog) capture(cmd, k);
    // (the debug picture: once the game goes on to its bloom, the first target an eighth of the scene's width or less after
    // the picture was kept. Everything is in the scene's colour by then, the water too, and nothing has read it yet: the
    // copy the tone map reads is drawn after the bloom)
    if (debug_id() && k.captured && !k.shown && at.n && at.width * 8 <= k.width) show(cmd, k);
    const bool scene = sized && at.color[0] == k.scene && at.color[0]->id == k.scene_id;
    if (scene) {
        if (lit && !k.asked) {
            const int made = prepare(cmd, k, s, p);
            if (made >= 0) k.asked = true, k.prepared = made > 0;
        }
        if (lit) k.lit_draws++;
        if ((lit && k.asked) || fog) {
            k.lit_started = true, k.lit = at.color[0], k.lit_level = at.color_level[0], k.lit_layer = at.color_layer[0];
            if (!k.captured) k.lit_depth = at.depth, k.lit_depth_level = at.depth_level, k.lit_depth_layer = at.depth_layer;
            k.lit_gen = texture_destroy_generation();
        }
        if (fog) k.fog_seen = true;
    } else if (k.lit_started && !k.captured && !k.fog_before && !k.fog_seen && k.lit) {
        // (a map with no fog composite: the game has left the scene's target, the opaque world is lit)
        capture(cmd, k);
    }
}

/// After a dispatch was recorded: the debug picture goes over the scene at the first one after the picture was kept (the
/// exposure's: everything is in the scene's colour by then, the water too, and the tone map has not read it yet)
void refl_after_dispatch(VkCommandBuffer cmd, const NvnState&, const Program&) {
    if (!refl_on() || !debug_id()) return;
    State& k = st();
    std::lock_guard lk(k.mu);
    if (k.frame != texture_frame_no() || !k.captured || k.shown) return;
    show(cmd, k);
}

} // namespace mkwvk::rt
