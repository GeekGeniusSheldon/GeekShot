// The lantern lights as direct light in the final picture (rt::kLanterns; vk_rt_di.h, rt_di_policy.h, shaders/rt_di.comp and rt_di_up.comp, docs/dev/reference/ray-tracing.md,
// Lantern lights). The lights made from the lanterns' bulbs (vk_rt_emitters.cpp) live in the light grid (rt_light_grid.h); this puts them in the picture the player sees.
//
// THE WAY IN is global illumination's: the lit programs take `ambient = max(ambient * scale + added, 0)` (rt_gi_spirv.h) and multiply it with the surface's own albedo; `added` is an image
// of the scene's size that vk_rt_gi.cpp makes (rt_gi_upsample.comp) and the programs sample. The pass of this file adds to that image, after global illumination's own filtering and
// upsampling (so that GI's temporal and a-trous filters never blur our shadows) and before the first lit draw samples it:
//   rt_di.comp     at half the scene's size: each texel's place and normal from the scene's depth, the lights of the grid cell it is in, rt_light_radiance times one shadow ray each,
//                  times rt_di_policy.h kInjectScale
//   rt_di_up.comp  to the scene's size by the plane-aware weights of rt_gi_upsample.comp, added to GI's added image
// The lit colour global illumination keeps for the next frame's rays has the term in it, so the light bounces too. No normal maps (the normal is the depth buffer's), no specular, and the
// light adds to what the game's baked glow around a lantern already shows (not solved). It needs global illumination: without its patched lit programs the term has no way in.
// Everything is made the first time the row is on and kept; it all runs on the replay thread, inside global illumination's compute.
#include "vk_rt_di.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "rt_di_policy.h"
#include "vk_builtin_spv.h"
#include "vk_gprof.h"        // (RX_VK_PASS_TIMING: a span per pass, so the report names them)
#include "vk_rt_emitters.h"  // (how many lights the grid holds)
#include "vk_rt_hit.h"       // (the cut-outs' bits, where the device has no micromaps)
#include "vk_rt_lights.h"
#include "vk_shader.h"
#include "vk_texture.h"

#include "shaders/rt_di_alpha_comp_spv.h"
#include "shaders/rt_di_comp_spv.h"
#include "shaders/rt_di_omm_comp_spv.h"
#include "shaders/rt_di_up_comp_spv.h"

#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt::di {
namespace {

constexpr uint32_t kLogEvery = 600;   // (frames between status lines)
constexpr VkDescriptorType kSampler = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kStorage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kBuffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                           kStructure = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

struct Pipe {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    bool tried = false;
};
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};

struct State {
    Pipe trace, up;
    VkSampler point = VK_NULL_HANDLE;
    bool sampler_tried = false;
    Image term, gbuf;                 // (the pass's size: the irradiance, and the normals and depths for the upsample)
    uint32_t width = 0, height = 0;   // (the scene's size the images were made for)
    std::vector<std::pair<Image, uint64_t>> dead;   // (images of another size, and the frame they were let go at)
    bool wrote = false;                // (the added image holds our term and may not be written by global illumination: cleared when we stop)
    // the frame, and the status line
    bool ran = false;                  // (inject was called this frame)
    rt_di::Why why = rt_di::Why::kNone;
    uint32_t frames = 0, added_frames = 0, lights = 0;
    bool told = false;
};
State& st() {
    static State& s = *new State;   // (made when the row is first on, kept for the run)
    return s;
}

/// Images let go are destroyed once the GPU is done with every recording that named them
void free_dead(State& k) {
    const uint64_t now = texture_frame_no();
    for (size_t i = 0; i < k.dead.size();) {
        if (!retired_done(k.dead[i].second, now)) {
            i++;
            continue;
        }
        const Image& im = k.dead[i].first;
        if (im.view) vkDestroyImageView(dev.device, im.view, nullptr);
        destroy_image(im.image, im.memory);
        k.dead.erase(k.dead.begin() + static_cast<ptrdiff_t>(i));
    }
}
void let_go(State& k, Image& im) {
    if (im.image) k.dead.push_back({im, texture_frame_no()});
    im = Image{};
}

/// An image of ours: in the general layout from the start (as every image of the replay), and cleared to 0 (vk_rt_gi.cpp make_image's way)
bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t width, uint32_t height) {
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {width, height, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!create_image(ic, im.image, im.memory)) return false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) return false;
    im.width = width, im.height = height;
    VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    ib.srcStageMask = VK_PIPELINE_STAGE_2_NONE, ib.srcAccessMask = VK_ACCESS_2_NONE;
    ib.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    ib.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = im.image, ib.subresourceRange = vc.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &ib;
    vkCmdPipelineBarrier2(cmd, &di);
    const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 0.0f}};
    vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &vc.subresourceRange);
    return true;
}

/// The images for a scene of this size (outside a pass)
bool make_images(VkCommandBuffer cmd, State& k, uint32_t width, uint32_t height) {
    if (k.width == width && k.height == height && k.term.image && k.gbuf.image) return true;
    let_go(k, k.term), let_go(k, k.gbuf);
    k.width = k.height = 0;
    const uint32_t tw = rt_di::size_of(width), th = rt_di::size_of(height);
    if (!make_image(cmd, k.term, VK_FORMAT_R16G16B16A16_SFLOAT, tw, th) || !make_image(cmd, k.gbuf, VK_FORMAT_R32G32B32A32_SFLOAT, tw, th)) {
        logf("vk: rt di: its images were not made (%ux%u)", width, height);
        let_go(k, k.term), let_go(k, k.gbuf);
        return false;
    }
    k.width = width, k.height = height;
    logf("vk: rt di: images for a scene of %ux%u: the pass at %ux%u", width, height, tw, th);
    return true;
}

/// One compute pipeline with push descriptors and push constants, tried once (vk_rt_gi.cpp make_pipe's way)
bool make_pipe(Pipe& p, const uint32_t* code, size_t bytes, const std::vector<VkDescriptorType>& bindings, uint32_t push, const char* what) {
    if (p.pipeline) return true;
    if (p.tried) return false;
    p.tried = true;
    std::vector<VkDescriptorSetLayoutBinding> b;
    for (size_t i = 0; i < bindings.size(); i++) b.push_back({static_cast<uint32_t>(i), bindings[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = static_cast<uint32_t>(b.size()), li.pBindings = b.data();
    TempSetLayout held;   // (gone when this returns: the pipeline layout keeps what it needs of it)
    VkDescriptorSetLayout& set = held.set;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) != VK_SUCCESS) return logf("vk: rt di: the %s's set layout was not made", what), false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &p.layout) != VK_SUCCESS) return logf("vk: rt di: the %s's layout was not made", what), false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = bytes, mi.pCode = code;
    VkShaderModule m{};
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return unmake(p.layout), logf("vk: rt di: the %s's module was not made", what), false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = p.layout;
    if (shared_compute_pipeline(&ci, &p.pipeline) != VK_SUCCESS) p.pipeline = VK_NULL_HANDLE;
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (!p.pipeline) unmake(p.layout), logf("vk: rt di: the %s pipeline was not made", what);
    return p.pipeline != VK_NULL_HANDLE;
}

/// The two pipelines. The first has three builds: the cut-outs' baked bits in the ray's loop where the device has no micromaps (two more buffers), with opacity micromaps, else the plain one
bool make_pipes(State& k) {
    if (!k.sampler_tried) {
        k.sampler_tried = true;
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev.device, &si, nullptr, &k.point) != VK_SUCCESS) k.point = VK_NULL_HANDLE;
    }
    if (!k.point) return false;
    // (the top level, the scene's depth, the term, the grid, the geometry: the order of rt_di.comp's bindings)
    const std::vector<VkDescriptorType> base = {kStructure, kSampler, kStorage, kBuffer, kStorage};
    bool ok;
    if (scene_alpha()) {
        std::vector<VkDescriptorType> b = base;
        b.push_back(kBuffer), b.push_back(kBuffer);
        ok = make_pipe(k.trace, BUILTIN_SPV_ARGS(RT_DI_ALPHA_COMP_SPV), b, 128, "lantern lights, cut-outs by their bits");
    } else if (scene_cuts()) {
        ok = make_pipe(k.trace, BUILTIN_SPV_ARGS(RT_DI_OMM_COMP_SPV), base, 128, "lantern lights");
    } else {
        ok = make_pipe(k.trace, BUILTIN_SPV_ARGS(RT_DI_COMP_SPV), base, 128, "lantern lights, no micromaps");
    }
    return ok && make_pipe(k.up, BUILTIN_SPV_ARGS(RT_DI_UP_COMP_SPV), {kSampler, kSampler, kSampler, kStorage}, 80, "lantern lights' upsample");
}

/// The descriptors of one dispatch, in the order the shader's bindings have them (vk_rt_gi.cpp's Writes)
struct Writes {
    VkWriteDescriptorSet w[8]{};
    VkDescriptorImageInfo image[8]{};
    VkDescriptorBufferInfo buffer[4]{};
    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    uint32_t n = 0, buffers = 0;
    VkWriteDescriptorSet& next(VkDescriptorType type) {
        VkWriteDescriptorSet& x = w[n];
        x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, x.dstBinding = n, x.descriptorCount = 1, x.descriptorType = type;
        return n++, x;
    }
    void sampled(VkSampler s, VkImageView v) {
        image[n] = {s, v, VK_IMAGE_LAYOUT_GENERAL};
        const uint32_t at = n;
        next(kSampler).pImageInfo = &image[at];
    }
    void stored(VkImageView v) {
        image[n] = {VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL};
        const uint32_t at = n;
        next(kStorage).pImageInfo = &image[at];
    }
    void storage_buffer(VkBuffer b) {
        buffer[buffers] = {b, 0, VK_WHOLE_SIZE};
        next(kBuffer).pBufferInfo = &buffer[buffers++];
    }
    void structure(VkAccelerationStructureKHR a) {
        tlas = a, as.accelerationStructureCount = 1, as.pAccelerationStructures = &tlas;
        next(kStructure).pNext = &as;
    }
    template <size_t N> void run(VkCommandBuffer cmd, const char (&what)[N], const Pipe& p, uint32_t width, uint32_t height, const void* push, uint32_t push_size) {
        rt_mark(cmd, what);   // (RX_VK_CHECKPOINTS: the pass named in a lost device's report)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, n, w);
        vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push);
        vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    }
};

/// The added image cleared when we wrote it and nothing will: global illumination does not write that image when its own added strength is 0, so what we left in it would stay lit
void clear_term(VkCommandBuffer cmd, State& k, const Frame& f) {
    if (!k.wrote || f.gi_added || !f.added_image) return;
    k.wrote = false;
    const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, f.added_image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
    full_barrier(cmd, "barrier (rt di: the added term cleared)");   // (the lit draws sample it next)
}

/// The two passes; why not, or kNone
rt_di::Why run(VkCommandBuffer cmd, State& k, const Frame& f) {
    using rt_di::Why;
    if (!scene_supported() || !dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return Why::kNoDevice;
    if (!f.view || !f.view->valid || !f.depth || !f.added_view || !f.added_image) return Why::kNoViews;
    const View& v = *f.view;
    if (!make_pipes(k)) return Why::kNoPipe;
    if (!make_images(cmd, k, v.width, v.height)) return Why::kNoImages;
    const VkAccelerationStructureKHR tlas = scene_tlas(cmd);   // (the frame's top level: global illumination asked for it already)
    if (!tlas) return Why::kNoTlas;
    const VkBuffer grid = lights::grid(cmd);   // (the frame's lights, uploaded into cmd when they changed)
    if (!grid) return Why::kNoGrid;
    k.lights = emitters::in_grid();
    if (!k.lights) return Why::kNoLights;
    const bool bits = scene_alpha();
    if (bits && (!hit::table() || !hit::bits())) return Why::kNoBits;
    {
        struct {
            float inv_vp[16], eye[4], bias[4], stop[4];
            int32_t size[2];
            uint32_t mask;
            int32_t div;
        } pc{};
        static_assert(sizeof pc == 128, "rt_di.comp's push constants");
        std::memcpy(pc.inv_vp, v.inv_view_proj, sizeof pc.inv_vp), std::memcpy(pc.eye, v.eye, 12);
        pc.bias[0] = rt_di::kBias, pc.bias[1] = rt_di::kBiasView, pc.bias[2] = rt_di::kBiasRay, pc.bias[3] = rt_di::kBiasMax;
        pc.stop[0] = rt_di::kEmitterMargin, pc.stop[1] = rt_di::kStop, pc.stop[2] = rt_di::kLength, pc.stop[3] = rt_di::kInjectScale;
        pc.size[0] = static_cast<int32_t>(v.width), pc.size[1] = static_cast<int32_t>(v.height);
        pc.mask = rt_di::ray_mask(scene_cuts(), scene_alpha()), pc.div = rt_di::kDiv;
        GprofSpan timed(cmd, "rt di: the lights' term");
        Writes w;
        w.structure(tlas);
        w.sampled(k.point, f.depth);
        w.stored(k.term.view);
        w.storage_buffer(grid);
        w.stored(k.gbuf.view);
        if (bits) w.storage_buffer(hit::table()), w.storage_buffer(hit::bits());
        w.run(cmd, "rt di: the lights' term", k.trace, k.term.width, k.term.height, &pc, sizeof pc);
    }
    full_barrier(cmd, "barrier (rt di: the term)");   // (the upsample reads it; global illumination's added image was written before)
    {
        struct {
            float inv_vp[16];
            int32_t size[2];
            int32_t div;
            int32_t gi_added;
        } pc{};
        static_assert(sizeof pc == 80, "rt_di_up.comp's push constants");
        std::memcpy(pc.inv_vp, v.inv_view_proj, sizeof pc.inv_vp);
        pc.size[0] = static_cast<int32_t>(v.width), pc.size[1] = static_cast<int32_t>(v.height), pc.div = rt_di::kDiv, pc.gi_added = f.gi_added ? 1 : 0;
        GprofSpan timed(cmd, "rt di: to the scene's size");
        Writes w;
        w.sampled(k.point, k.term.view);
        w.sampled(k.point, k.gbuf.view);
        w.sampled(k.point, f.depth);
        w.stored(f.added_view);
        w.run(cmd, "rt di: to the scene's size", k.up, v.width, v.height, &pc, sizeof pc);
    }
    full_barrier(cmd, "barrier (rt di: the added term)");   // (before the lit draws sample it)
    k.wrote = true;
    if (!k.told) {
        k.told = true;
        logf("vk: rt di: the lantern lights are in the picture: %u lights in the grid, the pass at half size (%ux%u), added to the global illumination's added term%s, strength x%.4f "
             "(pi: a white surface has the light's colour where it faces it)",
             k.lights, k.term.width, k.term.height, f.gi_added ? "" : " (its own strength is 0: the term alone)", static_cast<double>(rt_di::kInjectScale));
    }
    return Why::kNone;
}

}  // namespace

bool wanted() { return rt_di::active(mode()); }

void inject(VkCommandBuffer cmd, const Frame& frame) {
    static bool used = false;   // (the row was on once: its term may be in the added image still)
    if (!wanted()) {
        if (used) clear_term(cmd, st(), frame);
        return;
    }
    used = true;
    State& k = st();
    free_dead(k);
    k.ran = true;
    k.why = run(cmd, k, frame);
    if (k.why != rt_di::Why::kNone) clear_term(cmd, k, frame);
}

void present() {
    if (!wanted()) return;
    State& k = st();
    const rt_di::Why last = k.ran ? k.why : rt_di::Why::kNoGi;
    k.frames++;
    if (last == rt_di::Why::kNone) k.added_frames++;
    k.ran = false;
    if (k.frames < kLogEvery) return;
    if (log_on()) logf("%s", rt_di::status_line(k.width, k.height, k.lights, last, k.added_frames, k.frames).c_str());
    k.frames = k.added_frames = 0;
}

}  // namespace mkwvk::rt::di
