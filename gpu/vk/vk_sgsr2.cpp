// (longshot) Snapdragon GSR 2 on the temporal chain; see vk_sgsr2.h. Three dispatches over the chain's inputs:
//  - convert, at the render size: the colour tone mapped and packed as YCoCg, and the motion and depth of the nearest of
//    each 3x3 pixels;
//  - activate, at the render size: what of the history is disoccluded, and how the luma has moved over the frames;
//  - upscale, at the output size: the history clamped to this frame's neighbourhood and blended with it, into the next
//    history and the chain's output.
// The history (the output size) and the luma history (the render size) are pairs, swapped each frame. A change of the
// render size alone (the dynamic resolution) makes the render size's images again and keeps the picture's history.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>

#include "vk_sgsr2.h"
#include "vk_draw.h"       // (extern_guarded_compute, extern_guarded_shader_module)
#include "vk_gprof.h"      // (RX_VK_PASS_TIMING: a span per pass)
#include "vk_internal.h"
#include "settings/options.h"       // (scene_rgba16f)
#include "vk_reactive.h"   // (where the transparent things are: the convert pass's alpha mask)
#include "vk_temporal.h"

#include "vk_builtin_spv.h"   // (RX_VK_SHADER_DIR)
#include "shaders/sgsr2_activate_comp_spv.h"
#include "shaders/sgsr2_convert_comp_spv.h"
#include "shaders/sgsr2_upscale_comp_spv.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
namespace {

/// The passes' push constants (each shader's Params)
struct Params {
    uint32_t render_size[2];
    uint32_t display_size[2];
    float render_size_rcp[2];
    float display_size_rcp[2];
    float jitter[2];
    float pre_exposure;
    float tan_half_fov_x;   // (tan(vertical fov / 2) * render width / render height)
    uint32_t reset;
};
static_assert(sizeof(Params) == 52, "sgsr2_*.comp's Params");

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
};

/// A pass: its sampled textures first, then its storage images, in binding order
struct Pass {
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};
enum { CONVERT, ACTIVATE, UPSCALE, kPasses };

/// With the chain's lock held, on the recording thread (vk_temporal.h TemporalEngine)
struct State {
    bool tried = false, ok = false;
    Pass passes[kPasses];
    VkSampler point = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    Image ycocg, motion_depth, motion_clip, luma[2];   // (the render size)
    Image history[2];                                  // (the output size)
    Image no_reactive;                                 // (1x1, zero: for a frame with no reactive mask)
    uint64_t masked = 0;                               // (frames drawn with one)
    uint32_t rw = 0, rh = 0, ow = 0, oh = 0, parity = 0;
    uint64_t drawn = 0;
};
State& st() {
    static State& s = *new State;   // (never destroyed: as the chain's own state)
    return s;
}

void drop(Image& im) {
    if (!im.image) return;
    const Image old = im;
    temporal_later([old] {
        if (old.view) vkDestroyImageView(dev.device, old.view, nullptr);
        destroy_image(old.image, old.memory);
    });
    im = {};
}

/// An image in GENERAL, cleared to zero (a history read before its first write must not hold a NaN)
bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t w, uint32_t h) {
    drop(im);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = format, ci.extent = {w, h, 1}, ci.mipLevels = 1, ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT, ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    // (R8 only sampled: not a storage format on every device)
    ci.usage = (format == VK_FORMAT_R8_UNORM ? 0 : VK_IMAGE_USAGE_STORAGE_BIT) | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!create_image(ci, im.image, im.memory, false)) return im = {}, false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vi, nullptr, &im.view) != VK_SUCCESS) {
        destroy_image(im.image, im.memory);
        return im = {}, false;
    }
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image, b.subresourceRange = vi.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    const VkClearColorValue zero{};
    vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &vi.subresourceRange);
    return true;
}

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage, b.srcAccessMask = src;
    b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1, di.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

bool make_pass(Pass& p, uint32_t textures, uint32_t storage, const uint32_t* code, size_t size) {
    VkDescriptorSetLayoutBinding b[8]{};
    const uint32_t n = textures + storage;
    for (uint32_t i = 0; i < n; i++)
        b[i] = {i, i < textures ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = n, li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &p.set) != VK_SUCCESS) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Params)};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &p.set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &p.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = size, mi.pCode = code;
    VkShaderModule m{};
    IntelDriverGate gate;
    if (extern_guarded_shader_module(&mi, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = p.layout;
    const bool ok = extern_guarded_compute(VK_NULL_HANDLE, &ci, &p.pipeline) == VK_SUCCESS;
    vkDestroyShaderModule(dev.device, m, nullptr);
    return ok;
}

bool make_passes() {
    State& s = st();
    if (s.tried) return s.ok;
    s.tried = true;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(dev.device, &si, nullptr, &s.point) != VK_SUCCESS) return false;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    if (vkCreateSampler(dev.device, &si, nullptr, &s.linear) != VK_SUCCESS) return false;
    s.ok = make_pass(s.passes[CONVERT], 4, 2, BUILTIN_SPV_ARGS(SGSR2_CONVERT_COMP_SPV)) &&
           make_pass(s.passes[ACTIVATE], 3, 2, BUILTIN_SPV_ARGS(SGSR2_ACTIVATE_COMP_SPV)) &&
           make_pass(s.passes[UPSCALE], 3, 2, BUILTIN_SPV_ARGS(SGSR2_UPSCALE_COMP_SPV));
    logf("vk: sgsr2: %s", s.ok ? "its passes are ready" : "its passes could not be made");
    return s.ok;
}

/// One sampled texture of a pass: its view and the sampler it is read with
struct Sampled {
    VkImageView view;
    bool linear;
};
void run(VkCommandBuffer cmd, int pass, std::initializer_list<Sampled> in, const VkImageView (&out)[2], const Params& params,
         uint32_t w, uint32_t h, const char* name) {
    State& s = st();
    VkDescriptorImageInfo info[6];
    VkWriteDescriptorSet write[6];
    const uint32_t textures = (uint32_t)in.size(), n = textures + 2;
    for (uint32_t i = 0; i < n; i++) {
        info[i] = i < textures ? VkDescriptorImageInfo{in.begin()[i].linear ? s.linear : s.point, in.begin()[i].view,
                                                       VK_IMAGE_LAYOUT_GENERAL}
                               : VkDescriptorImageInfo{VK_NULL_HANDLE, out[i - textures], VK_IMAGE_LAYOUT_GENERAL};
        write[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write[i].dstBinding = i, write[i].descriptorCount = 1, write[i].pImageInfo = &info[i];
        write[i].descriptorType = i < textures ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    const Pass& p = s.passes[pass];
    const bool timed = gprof_begin(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, n, write);
    vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof params, &params);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
    if (timed) gprof_end(cmd, name);
    // (what the next pass, or the chain's output pass, reads)
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);
}

void release() {
    State& s = st();
    for (Image* im : {&s.ycocg, &s.motion_depth, &s.motion_clip, &s.luma[0], &s.luma[1], &s.history[0], &s.history[1], &s.no_reactive})
        drop(*im);
    s.rw = s.rh = s.ow = s.oh = 0;
}

int prepare(VkCommandBuffer cmd, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, bool, uint32_t* in_w, uint32_t* in_h,
            const char** why) {
    State& s = st();
    // (the inputs exactly the render size: the passes gather by the texture's own coordinates)
    *in_w = rw, *in_h = rh;
    if (!make_passes()) {
        *why = "its passes could not be made";
        return -1;
    }
    const bool render = s.rw != rw || s.rh != rh, display = s.ow != ow || s.oh != oh;
    if (!render && !display) return 1;
    bool made = true;
    if (render) {
        made = make_image(cmd, s.ycocg, VK_FORMAT_R32_UINT, rw, rh) &&
               make_image(cmd, s.motion_depth, VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh) &&
               make_image(cmd, s.motion_clip, VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh) &&
               make_image(cmd, s.luma[0], VK_FORMAT_R32_UINT, rw, rh) &&
               make_image(cmd, s.luma[1], VK_FORMAT_R32_UINT, rw, rh);
    }
    if (made && display)
        made = make_image(cmd, s.history[0], VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh) &&
               make_image(cmd, s.history[1], VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh);
    if (made && !s.no_reactive.image) made = make_image(cmd, s.no_reactive, VK_FORMAT_R8_UNORM, 1, 1);
    barrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);   // (the clears)
    if (!made) {
        release();
        *why = "its images could not be made at this size";
        return 0;
    }
    s.rw = rw, s.rh = rh, s.ow = ow, s.oh = oh;
    logf("vk: sgsr2: %ux%u -> %ux%u", rw, rh, ow, oh);
    return display ? 2 : 1;
}

// (a mod's RGBA16F scene with Native HDR: the chain gives linear light, past 1, and takes it back; the passes' own
// compression, c / (1 + max), takes any range)
bool hdr() { return scene_rgba16f(); }

bool evaluate(VkCommandBuffer cmd, const TemporalFrame& f) {
    State& s = st();
    if (!f.color.view || !f.depth.view || !f.motion.view || !f.output.view || f.output.format != VK_FORMAT_R16G16B16A16_SFLOAT ||
        f.render_w != s.rw || f.render_h != s.rh || f.output.width != s.ow || f.output.height != s.oh)
        return false;
    Params p{};
    p.render_size[0] = s.rw, p.render_size[1] = s.rh;
    p.display_size[0] = s.ow, p.display_size[1] = s.oh;
    p.render_size_rcp[0] = 1.0f / (float)s.rw, p.render_size_rcp[1] = 1.0f / (float)s.rh;
    p.display_size_rcp[0] = 1.0f / (float)s.ow, p.display_size_rcp[1] = 1.0f / (float)s.oh;
    p.jitter[0] = f.jitter[0], p.jitter[1] = f.jitter[1];
    p.pre_exposure = 1.0f;   // (the chain's colour is tone mapped already)
    p.tan_half_fov_x = std::tan(f.fov_y * 0.5f) * (float)s.rw / (float)s.rh;
    p.reset = f.reset ? 1 : 0;
    const uint32_t now = s.parity, before = now ^ 1u;
    s.parity = before;
    // (what the scene's transparent draws changed: water, particles, glows. None when nothing was blended this frame)
    VkImageView blended = s.no_reactive.view;
    if (reactive::Mask m; reactive::mask(cmd, s.rw, s.rh, f.color.width, f.color.height, f.color.view, m))
        blended = m.view, s.masked++;
    run(cmd, CONVERT, {{f.color.view, false}, {f.depth.view, false}, {f.motion.view, false}, {blended, false}},
        {s.ycocg.view, s.motion_depth.view}, p, s.rw, s.rh, "sgsr2 convert");
    run(cmd, ACTIVATE, {{s.luma[before].view, false}, {s.motion_depth.view, false}, {s.ycocg.view, false}},
        {s.motion_clip.view, s.luma[now].view}, p, s.rw, s.rh, "sgsr2 activate");
    run(cmd, UPSCALE, {{s.history[before].view, true}, {s.motion_clip.view, true}, {s.ycocg.view, false}},
        {s.history[now].view, f.output.view}, p, s.ow, s.oh, "sgsr2 upscale");
    if (++s.drawn == 2 || s.drawn % 600 == 0)
        logf("vk: sgsr2: %llu frames drawn, %ux%u -> %ux%u, jitter %+.3f %+.3f px of %u phases, %llu with a reactive mask",
             (unsigned long long)s.drawn, s.rw, s.rh, s.ow, s.oh, f.jitter[0], f.jitter[1], f.jitter_phases,
             (unsigned long long)s.masked);
    return true;
}

uint64_t memory() {
    const State& s = st();
    uint64_t sum = 0;
    for (const Image* im : {&s.ycocg, &s.motion_depth, &s.motion_clip, &s.luma[0], &s.luma[1], &s.history[0], &s.history[1], &s.no_reactive})
        if (im->image) sum += allocation_size(im->memory);
    return sum;
}

// (fsr_depth: the chain gives the depth reversed, 1 at the near plane, whichever way the projection has it, which is what
// sgsr2_convert.comp takes)
const TemporalEngine kEngine{.name = "Snapdragon GSR 2", .short_name = "GSR 2", .start = sgsr2_supported,
                             .prepare = prepare, .evaluate = evaluate, .release = release, .memory = memory,
                             .hdr = hdr, .fsr_depth = true};
} // namespace

bool sgsr2_supported() { return dev.device && dev.push_descriptor && vkCmdPushDescriptorSetKHR; }

const TemporalEngine* sgsr2_engine() { return &kEngine; }

} // namespace mkwvk
