// (Ported from #2755's lamp loop, GPL.)
// Ray-traced shadows for the lamps nearby (vk_rt.h, RX_VK_RT bit 16): the game lights its lanterns (spot lights), torches and the
// fairy (point lights) from a table of lights with no shadow for any, and the lit colour is where they can be taken back out.
//
// THE LIGHTS. Every lit draw reads the same two buffers: the fragment stage's storage buffer 1 (98368 bytes, 96 bytes a light) and
// its uniform buffer 0x4240 bytes long (the light block vk_rt_gi.cpp's probe_light_block reads, whose float at 0x380 is the
// exposure). A record, in floats: [4] the kind (100 a point light, 1 a spot; others are skipped), [8..10] the colour before the
// exposure, [11] one over the reach, [12..14] the place, [15] a spot's cone's inner cosine, [16..18] the falloff's constant, linear
// and square terms, [19] the cone's outer cosine, [20..22] a spot's direction, [23] the cone's power, [25] the near distance (a
// point light's radius; the next record's second float). The lights nearest the camera (by how far their reach ends from it, none
// further than 60 units) go to the pass, 8 at most. The table reads empty for some frames (cause unknown), so the last list that
// had a light stands for 30 frames. It is read on this thread, at the first lit draw of the frame, as the submission being
// recorded had it (memory_read_as_submitted).
//
// THE PASS (shaders/rt_lamps.comp), once a frame, at the scene's size, after the last lit draw and before the fog's composite
// (the world's lighting composite, program_is_world_composite; where a map has none, the first draw to another target after the lit ones, as vk_rt_gi.cpp's
// capture): a ray query a lamp a pixel against the scene's top level, then the light of the lamps whose ray was stopped is taken
// out of the lit colour (B10G11R11, or Native HDR's RGBA16F: linear). The trace joins each frame's rays to the frames before's through the frame before's
// view-projection, and the apply pass writes the result, smoothed over the pixel's neighbours at its depth.
//
// Switches: RX_VK_RT_LAMPS=0 turns the pass off; RX_VK_RT_LOG=1 logs the lights taken (every 600 frames) and the pass's first runs.
// Off and free without the bit: the hook is one load.
#include "vk_builtin_spv.h"
#include "vk_rt.h"
#include "vk_program_hooks.h"   // (program_is_world_composite: the game side tells which program)

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

#include "vk_gprof.h"   // (RX_VK_PASS_TIMING: a span per pass, so the report names them)
#include "vk_shader.h"
#include "vk_texture.h"

#include "shaders/rt_lamps_alpha_comp_spv.h"
#include "shaders/rt_lamps_alpha_rgba_comp_spv.h"
#include "shaders/rt_lamps_apply_comp_spv.h"
#include "shaders/rt_lamps_apply_rgba_comp_spv.h"
#include "shaders/rt_lamps_omm_comp_spv.h"
#include "shaders/rt_lamps_omm_rgba_comp_spv.h"
#include "shaders/rt_lamps_plain_comp_spv.h"
#include "shaders/rt_lamps_plain_rgba_comp_spv.h"
#include "vk_rt_hit.h"   // (the cut-outs' bits, where the device has no micromaps)
#include "vk_work.h"     // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt {
namespace {

constexpr int kMaxLamps = 8;                         // (lights the pass takes)
constexpr int kTable = 256;                         // (records read: the table's size in the game)
constexpr float kReachLimit = 60.0f;                // (a light whose reach ends further than this from the camera is left out)
constexpr uint64_t kHold = 30;                      // (frames the last non-empty list stands for when the table reads empty)
constexpr float kSkin = 0.12f;                      // (a character's own skin nearer than this, world units, does not shadow it)
constexpr float kBlend = 0.2f;                      // (the share of a frame that joins the history)
constexpr float kBlendMoved = 0.5f;                 // (and when a lamp moved: the fairy, a swinging lantern)
constexpr float kMoved = 0.02f;                     // (how far a lamp moved since the frame before, world units, to count as moved)
constexpr uint32_t kLightBlock = 0x4240;            // (the fragment stage's light block, bytes)
constexpr uint32_t kTableBytes = 98368;             // (the fragment stage's storage buffer 1, bytes)
constexpr uint32_t kRingSlots = 16, kRingStride = 1024;   // (a slot a frame, in turn: a frame's is read after later ones are written)

/// shaders/rt_lamps.comp's Params (std140)
struct Params {
    float inv_view_proj[16], view_proj[16], prev_view_proj[16];
    float eye[4];
    int32_t size_frame[4];
    float tune[4];
    float lamps[kMaxLamps * 20];
};
static_assert(sizeof(Params) <= kRingStride, "rt_lamps.comp's Params");

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

struct Pipe {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool tried = false;
};

/// A view of one of the game's textures (the scene's depth or lit colour), kept while it is the same image and no texture went
struct GameView {
    VkImage image = VK_NULL_HANDLE;
    uint32_t level = 0, layer = 0;
    uint64_t gen = 0;
    VkImageView view = VK_NULL_HANDLE;
};

struct State {
    std::mutex mu;
    // the lights
    float table[(kTable + 1) * 24];        // (the game's table, read: one record more for the last one's near distance)
    float list[kMaxLamps * 20]{};             // (this frame's list, as the pass takes it)
    int count = 0;
    float held[kMaxLamps * 20]{};             // (the last list with a light in it)
    int held_count = 0;
    uint64_t held_frame = 0;
    float previous[kMaxLamps * 3]{};          // (the places of the frame before's list)
    int previous_count = 0;
    bool moved = false;
    // the frame
    uint64_t frame = ~0ull;
    int reads = 0;                         // (tries this frame)
    bool listed = false;                   // (a list with a light in it was read this frame)
    bool lit_seen = false, done = false, fog_seen = false, fog_before = false;
    Texture* lit = nullptr;                // (this frame's lit draws' target)
    uint32_t lit_level = 0, lit_layer = 0;
    uint64_t lit_gen = 0;
    // the pass
    Pipe trace[2], apply[2];   // (a build for each scene format, rt_scene_format.h: made when the lit colour first has it)
    VkSampler point = VK_NULL_HANDLE;
    VkBuffer ring = VK_NULL_HANDLE;
    VmaAllocation ring_memory = nullptr;
    uint8_t* ring_at = nullptr;
    uint32_t slot = 0;
    Image history[2];
    uint32_t turn = 0;                     // (history[turn] is this frame's)
    uint64_t history_frame = 0, cut_seen = 0;
    GameView depth_view, lit_view;
    struct Dead { uint64_t frame; std::function<void()> free; };
    std::vector<Dead> dead;                // (what work in flight may still use: freed a few frames on)
    bool failed = false;
    uint64_t runs = 0, log_frame = 0;
    bool told = false, told_storage = false;   // (the log lines said once)
};
State& st() {
    static State& s = *new State;
    return s;
}

bool killed() {
    static const bool off = [] {
        const char* e = getenv("RX_VK_RT_LAMPS");
        return e && atoi(e) == 0;
    }();
    return off;
}

void later(State& k, std::function<void()> f) { k.dead.push_back({texture_frame_no(), std::move(f)}); }
void free_dead(State& k) {
    const uint64_t now = texture_frame_no();
    for (size_t i = 0; i < k.dead.size();) {
        if (retired_done(k.dead[i].frame, now)) {
            k.dead[i].free();
            k.dead[i] = std::move(k.dead.back());
            k.dead.pop_back();
        } else {
            i++;
        }
    }
}

// ---- the lights --------------------------------------------------------------------------------------------------------

/// The lit draw's light table into k.list / k.count, when it has a light the camera may see lit (k.mu held). false: unreadable
bool read_lights(State& k, const NvnState& s) {
    uint64_t block = 0;
    for (int i = 0; i < 8; i++)
        if (s.ubo[1][i].addr && s.ubo[1][i].size == kLightBlock) block = s.ubo[1][i].addr;
    float exposure = 0.0f;
    if (!block || !memory_read_as_submitted(s.ssbo[1][1].addr, k.table, sizeof k.table) ||
        !memory_read_as_submitted(block + 0x380, &exposure, 4) || !(exposure > 0.0f && exposure < 1e3f))
        return false;
    const View& v = view();
    std::vector<std::pair<float, int>> found;
    for (int i = 0; i < kTable; i++) {
        const float* f = k.table + i * 24;
        uint32_t type;
        std::memcpy(&type, f + 4, 4);
        if (type != 100 && type != 1) continue;
        bool fine = true;
        for (int c = 8; c < 26; c++) fine = fine && std::fabs(f[c]) < 1e6f;   // (finite too)
        if (!fine || !(f[11] > 1e-3f) || f[8] < 0.0f || f[9] < 0.0f || f[10] < 0.0f || !(f[8] + f[9] + f[10] > 0.0f)) continue;
        const float away = std::sqrt((f[12] - v.eye[0]) * (f[12] - v.eye[0]) + (f[13] - v.eye[1]) * (f[13] - v.eye[1]) +
                                     (f[14] - v.eye[2]) * (f[14] - v.eye[2]));
        if (away - 1.0f / f[11] < kReachLimit) found.push_back({away - 1.0f / f[11], i});
    }
    std::sort(found.begin(), found.end());
    if (found.size() > (size_t)kMaxLamps) found.resize(kMaxLamps);
    float out_list[kMaxLamps * 20]{};
    for (size_t i = 0; i < found.size(); i++) {
        const float* f = k.table + found[i].second * 24;
        uint32_t type;
        std::memcpy(&type, f + 4, 4);
        float* o = out_list + i * 20;
        o[0] = f[12], o[1] = f[13], o[2] = f[14], o[3] = f[11];
        for (int c = 0; c < 3; c++) o[4 + c] = f[8 + c] * exposure;
        o[7] = std::max(f[25], 0.0f);
        o[8] = f[20], o[9] = f[21], o[10] = f[22], o[11] = type == 1 ? 1.0f : 0.0f;
        o[12] = f[15], o[13] = f[19], o[14] = std::clamp(f[23], 0.0f, 64.0f), o[15] = 0.0f;
        o[16] = f[16], o[17] = f[17], o[18] = f[18], o[19] = 0.0f;
    }
    if (log_on() && texture_frame_no() % 600 == 0)
        for (size_t i = 0; i < found.size(); i++) {
            const float* o = out_list + i * 20;
            logf("vk: rt lamps: light %zu %s at %.2f %.2f %.2f reach %.2f near %.2f colour %.2f %.2f %.2f, camera %.1f %.1f %.1f", i,
                 o[11] > 0.5f ? "spot" : "point", o[0], o[1], o[2], 1.0f / o[3], o[7], o[4], o[5], o[6], v.eye[0], v.eye[1], v.eye[2]);
        }
    k.listed = !found.empty();
    if (!k.listed) return true;
    // (a lamp that moved since the frame before: its shadow's history is not this frame's)
    k.moved = (int)found.size() != k.previous_count;
    for (size_t i = 0; i < found.size() && !k.moved; i++) {
        bool near_one = false;
        for (int j = 0; j < k.previous_count; j++) {
            const float dx = out_list[i * 20] - k.previous[j * 3], dy = out_list[i * 20 + 1] - k.previous[j * 3 + 1],
                        dz = out_list[i * 20 + 2] - k.previous[j * 3 + 2];
            near_one = near_one || dx * dx + dy * dy + dz * dz < kMoved * kMoved;
        }
        k.moved = !near_one;
    }
    k.previous_count = (int)found.size();
    for (size_t i = 0; i < found.size(); i++) std::memcpy(k.previous + i * 3, out_list + i * 20, 12);
    std::memcpy(k.held, out_list, sizeof out_list);
    k.held_count = (int)found.size(), k.held_frame = texture_frame_no();
    return true;
}

/// This frame's list: the one read, or the last that had a light while it is recent (k.mu held)
void choose_list(State& k) {
    const uint64_t now = texture_frame_no();
    k.count = 0;
    if (k.held_count && now - k.held_frame <= kHold) {
        std::memcpy(k.list, k.held, sizeof k.list);
        k.count = k.held_count;
        if (k.held_frame != now) {
            static int told = 0;
            if (told++ < 20)
                logf("vk: rt lamps: f%llu: the table read empty, the list of f%llu stands (%d lights)", (unsigned long long)now,
                     (unsigned long long)k.held_frame, k.held_count);
        }
    }
}

// ---- the pass's pipelines, images and views -----------------------------------------------------------------------------

bool make_pipe(Pipe& p, const uint32_t* code, size_t bytes, const VkDescriptorType* types, uint32_t n) {
    if (p.pipeline) return true;
    if (p.tried) return false;
    p.tried = true;
    VkDescriptorSetLayoutBinding b[9]{};
    for (uint32_t i = 0; i < n; i++) b[i] = {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = n, li.pBindings = b;
    TempSetLayout held;   // (gone when this returns: the pipeline layout keeps what it needs of it)
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &held.set) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &held.set;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &p.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = bytes, mi.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return unmake(p.layout), false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = p.layout;
    if (shared_compute_pipeline(&ci, &p.pipeline) != VK_SUCCESS) p.pipeline = VK_NULL_HANDLE;
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (!p.pipeline) unmake(p.layout);
    return p.pipeline != VK_NULL_HANDLE;
}

/// Everything that does not depend on the scene's size, the pipelines for the lit colour's format `f` (k.mu held)
bool make_once(State& k, SceneFormat f) {
    if (k.trace[f].pipeline && k.apply[f].pipeline && k.ring) return true;
    const bool rgba = f == kSceneRGBA16F;
    constexpr VkDescriptorType U = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, A = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                               B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const VkDescriptorType trace[9] = {U, S, I, S, I, A, B, B, B}, apply[3] = {U, S, I};
    bool traced;
    if (scene_alpha())   // (no micromaps and RX_VK_RT_ALPHA: the cut-outs' bits are tested in the rays, with the table and the bits as two more buffers)
        traced = rgba ? make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_ALPHA_RGBA_COMP_SPV), trace, 9)
                      : make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_ALPHA_COMP_SPV), trace, 9);
    else if (scene_cuts())
        traced = rgba ? make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_OMM_RGBA_COMP_SPV), trace, 7)
                      : make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_OMM_COMP_SPV), trace, 7);
    else
        traced = rgba ? make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_PLAIN_RGBA_COMP_SPV), trace, 7)
                      : make_pipe(k.trace[f], BUILTIN_SPV_ARGS(RT_LAMPS_PLAIN_COMP_SPV), trace, 7);
    if (!traced || !(rgba ? make_pipe(k.apply[f], BUILTIN_SPV_ARGS(RT_LAMPS_APPLY_RGBA_COMP_SPV), apply, 3)
                          : make_pipe(k.apply[f], BUILTIN_SPV_ARGS(RT_LAMPS_APPLY_COMP_SPV), apply, 3)))
        return false;
    if (!k.point) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev.device, &si, nullptr, &k.point) != VK_SUCCESS) return k.point = VK_NULL_HANDLE, false;
    }
    if (!k.ring) {
        void* at = nullptr;
        if (!create_buffer((uint64_t)kRingSlots * kRingStride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, k.ring, k.ring_memory, &at) || !at)
            return k.ring = VK_NULL_HANDLE, false;
        k.ring_at = (uint8_t*)at;
    }
    return true;
}

void let_go(State& k, Image& im) {
    if (!im.image) return;
    const Image old = im;
    later(k, [old] {
        vkDestroyImageView(dev.device, old.view, nullptr);
        destroy_image(old.image, old.memory);
    });
    im = Image{};
}

/// An image of ours at the scene's size, cleared (a pixel with no history reads 0 in its alpha) and in the general layout (k.mu held)
bool make_history(VkCommandBuffer cmd, State& k, uint32_t w, uint32_t h) {
    if (k.history[0].image && k.history[0].width == w && k.history[0].height == h) return true;
    // (Dynamic resolution moved the size: the old history is scaled into the new images below, so the shadows do not start again)
    const bool had = k.history[0].image && k.history[1].image && k.history_frame;
    const Image old[2] = {k.history[0], k.history[1]};
    let_go(k, k.history[0]), let_go(k, k.history[1]);
    if (!had) k.history_frame = 0;
    for (Image& im : k.history) {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType = VK_IMAGE_TYPE_2D, ic.format = VK_FORMAT_R16G16B16A16_SFLOAT, ic.extent = {w, h, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
        ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
        ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (!create_image(ic, im.image, im.memory)) return let_go(k, k.history[0]), let_go(k, k.history[1]), false;
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = ic.format;
        vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) {
            destroy_image(im.image, im.memory);
            im = Image{};
            return let_go(k, k.history[0]), let_go(k, k.history[1]), false;
        }
        im.width = w, im.height = h;
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};   // (UNDEFINED -> GENERAL, once)
        b.srcStageMask = VK_PIPELINE_STAGE_2_NONE, b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = im.image, b.subresourceRange = vc.subresourceRange;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &di);
        const VkClearColorValue zero{};
        vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &vc.subresourceRange);
    }
    if (had)   // (nearest: a pixel with no history reads 0 in its alpha, which a mix of two would turn into a half)
        for (int i = 0; i < 2; i++)
            rt_resample(cmd, old[i].image, old[i].width, old[i].height, k.history[i].image, w, h, VK_FILTER_NEAREST);
    logf("vk: rt lamps: history images for a scene of %ux%u%s", w, h, had ? ", the history scaled over" : "");
    return true;
}

/// A view of a game texture (its depth, or its colour as the lit draws made it)
VkImageView game_view(State& k, GameView& gv, const Texture* t, VkImageAspectFlags aspect, uint32_t level, uint32_t layer) {
    const uint64_t gen = texture_destroy_generation();
    if (gv.view && gv.gen == gen && gv.image == t->image && gv.level == level && gv.layer == layer) return gv.view;
    if (const VkImageView old = gv.view) later(k, [old] { vkDestroyImageView(dev.device, old, nullptr); });
    gv = GameView{};
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t->image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = t->format;
    vc.subresourceRange = {aspect, level, 1, layer, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &gv.view) != VK_SUCCESS) return gv.view = VK_NULL_HANDLE;
    gv.image = t->image, gv.level = level, gv.layer = layer, gv.gen = gen;
    return gv.view;
}

struct Writes {
    VkWriteDescriptorSet w[9]{};
    VkDescriptorImageInfo image[9]{};
    VkDescriptorBufferInfo buffer[4]{};
    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    uint32_t n = 0, buffers = 0;
    VkWriteDescriptorSet& next(VkDescriptorType type) {
        VkWriteDescriptorSet& x = w[n];
        x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, x.dstBinding = n, x.descriptorCount = 1, x.descriptorType = type;
        return n++, x;
    }
    void bind_buffer(VkDescriptorType type, VkBuffer b, VkDeviceSize offset, VkDeviceSize bytes) {
        buffer[buffers] = {b, offset, bytes};
        next(type).pBufferInfo = &buffer[buffers++];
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
    void structure(VkAccelerationStructureKHR a) {
        tlas = a, as.accelerationStructureCount = 1, as.pAccelerationStructures = &tlas;
        next(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR).pNext = &as;
    }
    template <size_t N> void run(VkCommandBuffer cmd, const char (&what)[N], const Pipe& p, uint32_t width, uint32_t height) {
        rt_mark(cmd, what);   // (RX_VK_CHECKPOINTS: the pass named in a lost device's report)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, n, w);
        vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    }
};

/// The pass over the lit colour `color` (k.mu held; nothing recorded when it cannot run: the game's own light stands)
void run_pass(VkCommandBuffer cmd, State& k, Texture* color, uint32_t level, uint32_t layer) {
    k.done = true;
    const View& v = view();
    const uint64_t now = texture_frame_no();
    choose_list(k);
    if (!k.count || !scene_supported() || !dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return;
    if (!v.valid || v.frame != now || !v.depth || !v.depth->image || v.width < 64 || v.height < 64) return;
    if (!is_depth_format(v.depth->format) || !(v.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return;
    const SceneFormat f = color ? scene_format(color->format) : kSceneNone;   // (B10G11R11, or Native HDR's RGBA16F)
    if (!color || !color->image || f == kSceneNone ||
        std::max(1u, color->width >> level) != v.width || std::max(1u, color->height >> level) != v.height)
        return;
    if (!(color->usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
        if (!k.told_storage) k.told_storage = true, logf("vk: rt lamps: the lit colour is not a storage image: no lamp shadows");
        return;
    }
    if (k.failed) return;
    struct Disturbed {   // (from here commands are recorded: the game's programs push their descriptors again after)
        ~Disturbed() { descriptors_disturbed(); }
    } disturbed;
    end_pass(cmd);
    if (!make_once(k, f) || !make_history(cmd, k, v.width, v.height)) {
        k.failed = true;
        logf("vk: rt lamps: its pipelines or images were not made: off");
        return;
    }
    // (the top level, with its builds recorded here, and the materials the pass reads)
    const VkAccelerationStructureKHR tlas = scene_tlas(cmd);
    VkDeviceSize materials_size = 0;
    const VkBuffer materials = tlas ? scene_materials(&materials_size) : VK_NULL_HANDLE;
    const bool alpha = scene_alpha();
    if (!tlas || !materials || (alpha && (!hit::table() || !hit::bits()))) return;
    const VkImageView depth = game_view(k, k.depth_view, v.depth, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0);
    const VkImageView lit = game_view(k, k.lit_view, color, VK_IMAGE_ASPECT_COLOR_BIT, level, layer);
    if (!depth || !lit) return;

    const bool history = k.history_frame && now - k.history_frame <= 2 && k.cut_seen == v.cut_epoch;
    k.cut_seen = v.cut_epoch;
    k.turn ^= 1u;
    Params q{};
    std::memcpy(q.inv_view_proj, v.inv_view_proj, sizeof q.inv_view_proj);
    std::memcpy(q.view_proj, v.view_proj, sizeof q.view_proj);
    std::memcpy(q.prev_view_proj, v.prev_view_proj, sizeof q.prev_view_proj);
    for (int i = 0; i < 3; i++) q.eye[i] = v.eye[i];
    q.size_frame[0] = (int32_t)v.width, q.size_frame[1] = (int32_t)v.height, q.size_frame[2] = (int32_t)(now & 0xffff),
    q.size_frame[3] = k.count;
    q.tune[0] = kSkin, q.tune[1] = k.moved ? kBlendMoved : kBlend, q.tune[2] = history ? 1.0f : 0.0f;
    std::memcpy(q.lamps, k.list, sizeof q.lamps);
    k.slot = (k.slot + 1) % kRingSlots;
    const uint64_t at = (uint64_t)k.slot * kRingStride;
    std::memcpy(k.ring_at + at, &q, sizeof q);
    flush_mapped_range(k.ring_memory, at, kRingStride);

    full_barrier(cmd);   // (the lit draws, the depth pre-pass and the frame before's passes)
    {
        GprofSpan timed(cmd, "rt lamps: rays");
        Writes w;
        w.bind_buffer(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, k.ring, at, sizeof(Params));
        w.sampled(k.point, depth);
        w.stored(lit);
        w.sampled(k.point, k.history[k.turn ^ 1u].view);
        w.stored(k.history[k.turn].view);
        w.structure(tlas);
        w.bind_buffer(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, materials, 0, materials_size);
        if (alpha) w.bind_buffer(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, hit::table(), 0, VK_WHOLE_SIZE),
                   w.bind_buffer(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, hit::bits(), 0, VK_WHOLE_SIZE);
        w.run(cmd, "rt lamps: rays", k.trace[f], v.width, v.height);
    }
    full_barrier(cmd);
    {
        GprofSpan timed(cmd, "rt lamps: over the lit colour");
        Writes w;
        w.bind_buffer(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, k.ring, at, sizeof(Params));
        w.sampled(k.point, k.history[k.turn].view);
        w.stored(lit);
        w.run(cmd, "rt lamps: over the lit colour", k.apply[f], v.width, v.height);
    }
    texture_written(color, "rt lamps");
    full_barrier(cmd);   // (the draws after it: the fog's composite)
    k.history_frame = now;
    if (k.runs++ < 3 || (log_on() && now - k.log_frame >= 600)) {
        k.log_frame = now;
        logf("vk: rt lamps: frame %llu: %ux%u %s, %d lights%s%s", (unsigned long long)now, v.width, v.height,
             f == kSceneRGBA16F ? "RGBA16F" : "B10G11R11", k.count,
             alpha ? ", cut-outs by their bits" : scene_cuts() ? "" : ", cut-outs whole", history ? "" : " (no history)");
    }
}

/// (k.mu held) a new frame
void new_frame(State& k, uint64_t now) {
    k.frame = now;
    k.fog_before = k.fog_seen;
    k.reads = 0, k.listed = false, k.lit_seen = k.done = k.fog_seen = false;
    k.lit = nullptr;
    free_dead(k);
}

bool scene_sized(const DrawTargets& at) {
    const View& v = view();
    return at.n && at.color[0] && scene_color(at.color_format[0]) && v.valid &&
           v.frame == texture_frame_no() && at.width == v.width && at.height == v.height;
}

} // namespace

/// Before a draw is recorded: a lit draw into the scene gives the frame's lights and the target the pass goes over; the fog's
/// composite (or, where a map has none, the first draw to another target after the lit ones) is where the pass runs
void lamps_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs&, const DrawTargets& at) {
    if (!(mode() & kLamps) || killed()) return;
    State& k = st();
    std::lock_guard lk(k.mu);
    const uint64_t now = texture_frame_no();
    if (k.frame != now) new_frame(k, now);
    if (k.done) return;
    const bool sized = scene_sized(at);
    if (sized && at.depth && s.ssbo[1][1].size == kTableBytes) {   // (a lit draw: the only ones that bind the light table)
        k.lit_seen = true, k.lit = at.color[0], k.lit_level = at.color_level[0], k.lit_layer = at.color_layer[0];
        k.lit_gen = texture_destroy_generation();
        if (!k.listed && k.reads < 3) {
            k.reads++;
            if (!read_lights(k, s) && !k.told) k.told = true, logf("vk: rt lamps: the light table or the exposure could not be read");
        }
        return;
    }
    if (!k.lit_seen) return;
    const bool on_lit = sized && at.color[0] == k.lit;
    if (on_lit && program_is_world_composite(p.key)) {
        k.fog_seen = true;
        run_pass(cmd, k, at.color[0], at.color_level[0], at.color_layer[0]);
    } else if (!on_lit && !k.fog_before && k.lit && k.lit_gen == texture_destroy_generation()) {
        // (a map with no fog composite: the game has left the scene's target, the opaque world is lit)
        if (log_on()) {   // (a pass here runs after any water and translucents drawn into the scene's colour: with the depth of what lies under them)
            static int told = 0;
            if (told++ < 6)
                logf("vk: rt lamps: frame %llu: no fog composite: the pass runs at the first draw (program %016llx) outside the scene's colour",
                     (unsigned long long)now, (unsigned long long)p.key);
        }
        run_pass(cmd, k, k.lit, k.lit_level, k.lit_layer);
    }
}

} // namespace mkwvk::rt
