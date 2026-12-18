// (longshot) The Sharpness row over the 3D scene: what it does is vk_sharpen.h, its math shaders/sharpen.comp. The picture is
// copied (RCAS reads each pixel's neighbours) and the sharpened one written over it, in its own format.
#include "vk_sharpen.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "vk_draw.h"
#include "vk_gprof.h"
#include "settings/options.h"       // (settings_now)
#include "vk_temporal.h"   // (the scene's camera and depth)
#include "vk_texture.h"
#include "world_depth.h"

#include "vk_builtin_spv.h"
#include "shaders/sharpen_comp_spv.h"
#include "shaders/sharpen_rgba_comp_spv.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

namespace {

constexpr uint64_t kIdleFrames = 300;

struct Push {
    float model[4];
    float jitter[2];
    int32_t size[2];
    float amount, sky;
    int32_t deep;
};
static_assert(sizeof(Push) == 44);

struct Dead {
    uint64_t frame, value;
    std::function<void()> free;
};

struct State {
    std::mutex mu;
    bool tried = false, made = false;   // (what both formats' shaders share)
    bool pipe_tried[2]{};
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe[2]{};   // [RGBA16F]
    VkSampler point = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;   // (the picture as the upscaler wrote it)
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::unordered_map<uint64_t, VkImageView> views;
    uint64_t views_gen = 0;
    uint64_t ran = 0;
    std::vector<Dead> dead;
    const char* told = nullptr;
    int told_how = -1;
};
State& st() {
    static State* s = new State;   // (never destroyed: the renderer's threads may still ask at exit)
    return *s;
}

void later(State& s, std::function<void()> f) { s.dead.push_back({texture_frame_no(), vk_retirement_value(), std::move(f)}); }

void drop_copy(State& s) {
    if (!s.image) return;
    const VkImage image = s.image;
    const VmaAllocation memory = s.memory;
    const VkImageView view = s.view;
    later(s, [=] {
        if (view) vkDestroyImageView(dev.device, view, nullptr);
        destroy_image(image, memory);
    });
    s.image = VK_NULL_HANDLE, s.memory = nullptr, s.view = VK_NULL_HANDLE, s.w = s.h = 0, s.format = VK_FORMAT_UNDEFINED;
}

VkImageView make_view(VkImage image, VkFormat format) {
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView v = VK_NULL_HANDLE;
    return vkCreateImageView(dev.device, &vc, nullptr, &v) == VK_SUCCESS ? v : VK_NULL_HANDLE;
}

bool make_pipe(State& s, const BuiltinSpv& spv, VkPipeline& pipe) {
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = spv.size, mi.pCode = spv.code;
    VkShaderModule m{};
    IntelDriverGate gate;
    if (extern_guarded_shader_module(&mi, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = s.layout;
    const bool ok = extern_guarded_compute(VK_NULL_HANDLE, &ci, &pipe) == VK_SUCCESS;
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (!ok) pipe = VK_NULL_HANDLE;
    return ok;
}

bool make(State& s) {
    if (s.tried) return s.made;
    s.tried = true;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return false;
    VkDescriptorSetLayoutBinding b[3]{};
    b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    b[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = 3, li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &s.set) != VK_SUCCESS) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &s.set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &s.layout) != VK_SUCCESS) return false;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(dev.device, &si, nullptr, &s.point) != VK_SUCCESS) return false;
    return s.made = true;
}

/// Whether the device stores into B10G11R11 (the packed shader needs the feature, which is optional in Vulkan)
bool packed_stores() {
    static const bool ok = [] {
        if (!dev.features.shaderStorageImageExtendedFormats) return false;
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(dev.physical, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &props);
        return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    }();
    return ok;
}

/// The pipeline of one format, made when a picture first comes in it: a device without one keeps the other
bool make_format(State& s, bool rgba) {
    if (!make(s)) return false;
    if (!s.pipe_tried[rgba]) {
        s.pipe_tried[rgba] = true;
        if (rgba) make_pipe(s, BUILTIN_SPV(SHARPEN_RGBA_COMP_SPV), s.pipe[1]);
        else if (packed_stores()) make_pipe(s, BUILTIN_SPV(SHARPEN_COMP_SPV), s.pipe[0]);
    }
    return s.pipe[rgba] != VK_NULL_HANDLE;
}

/// The copy of a w x h picture in `format`, made in cmd when it is not that
bool make_copy(VkCommandBuffer cmd, State& s, uint32_t w, uint32_t h, VkFormat format) {
    if (s.image && s.w == w && s.h == h && s.format == format) return true;
    drop_copy(s);
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {w, h, 1}, ic.mipLevels = 1;
    ic.arrayLayers = 1, ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!create_image(ic, s.image, s.memory)) return s.image = VK_NULL_HANDLE, s.memory = nullptr, false;
    s.view = make_view(s.image, format);
    s.w = w, s.h = h, s.format = format;
    if (!s.view) return drop_copy(s), false;
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};   // (UNDEFINED -> GENERAL, once)
    b.srcStageMask = VK_PIPELINE_STAGE_2_NONE, b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = s.image, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    return true;
}

/// A view of the picture to store into (a texture destroyed makes them all stale, as vk_effects.cpp picture_view's)
VkImageView picture_view(State& s, const Texture* t) {
    const uint64_t gen = texture_destroy_generation();
    if (gen != s.views_gen) {
        auto old = std::move(s.views);
        s.views.clear();
        later(s, [old] {
            for (const auto& [key, view] : old) vkDestroyImageView(dev.device, view, nullptr);
        });
        s.views_gen = gen;
    }
    const uint64_t key = (uint64_t)(uintptr_t)t->image ^ ((uint64_t)t->format << 48);
    if (auto it = s.views.find(key); it != s.views.end()) return it->second;
    return s.views[key] = make_view(t->image, t->format);
}

const char* not_sharpened(const Texture* t) {
    if (!t || !t->image) return "no picture";
    if (t->type != VK_IMAGE_TYPE_2D || t->levels != 1 || t->layers != 1 || t->samples != VK_SAMPLE_COUNT_1_BIT)
        return "the picture is not one plain 2D image";
    if (t->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32 && t->format != VK_FORMAT_R16G16B16A16_SFLOAT)
        return "the picture is in a format it does not write";
    if (!(t->usage & VK_IMAGE_USAGE_STORAGE_BIT) || !(t->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return "the picture cannot be copied and stored into on this path";
    return nullptr;
}

/// The scene's depth for the shader: its view and what the shader needs of it. Null when the frame has none to take
/// (in: the upscale's input. A network that takes another picture than the scene is not sharpened by the scene's depth)
VkImageView scene_depth(VkCommandBuffer cmd, const Texture* in, Push& pc, VkImageLayout& layout) {
    TemporalScene sc{};
    if (!in || !sharpen_depth_wanted() || !temporal_world_scene(sc) || !sc.depth) return VK_NULL_HANDLE;
    if (in->width != sc.width || in->height != sc.height) return VK_NULL_HANDLE;
    if (sc.depth->samples != VK_SAMPLE_COUNT_1_BIT || !(sc.depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) ||
        !(sc.depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT))
        return VK_NULL_HANDLE;
    const world_depth::Model m = world_depth::model_of(sc.projection);
    if (!m.ok) return VK_NULL_HANDLE;
    // (after a DLSS on the compute queue the scene's own may hold the next frame's by now: the copy DLSS took)
    VkImageView view = temporal_tail_depth(sc.depth->width, sc.depth->height);
    layout = view ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    if (!view) view = temporal_scene_depth_view(cmd, sc.depth);
    if (!view) return VK_NULL_HANDLE;
    // (where nothing was drawn the depth holds its far end: one of its two ends is the farthest, or past every distance)
    const double ends[2] = {world_depth::view_distance(m, 0.0), world_depth::view_distance(m, 1.0)};
    pc.sky = (float)std::min(1e9, std::max(ends[0], ends[1]));
    pc.model[0] = (float)m.a, pc.model[1] = (float)m.b;
    pc.model[2] = (float)std::min(sc.width, sc.depth->width), pc.model[3] = (float)std::min(sc.height, sc.depth->height);
    // (the jitter in clip space, +y up; the picture's y goes down)
    pc.jitter[0] = sc.jitter[0] * 0.5f, pc.jitter[1] = sc.jitter[1] * -0.5f;
    pc.deep = 1;
    return view;
}

} // namespace

bool sharpen_on() { return settings_now().sharpness > 0; }

bool sharpen_depth_wanted() {
    static const bool off = [] {
        const char* v = getenv("RX_VK_SHARPEN_DEPTH");
        return v && !strcmp(v, "0");
    }();
    return !off && sharpen_on();
}

bool sharpen_run(VkCommandBuffer cmd, Texture* picture, const Texture* in) {
    const int row = std::clamp(settings_now().sharpness, 0, 100);
    if (!row) return false;
    State& s = st();
    std::lock_guard lk(s.mu);
    const char* why = not_sharpened(picture);
    const bool rgba = picture && picture->format == VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!why && !rgba && !packed_stores()) why = "the device does not store into B10G11R11";
    if (!why && !make_format(s, rgba)) why = "its shader was not made";
    const VkImageView view = why ? VK_NULL_HANDLE : picture_view(s, picture);
    if (!why && !view) why = "no view of the picture";
    if (!why) end_pass(cmd);
    if (!why && !make_copy(cmd, s, picture->width, picture->height, picture->format)) why = "no room for its copy";
    if (why) {
        if (s.told != why) s.told = why, logf("vk: sharpness: not drawn now: %s", why);
        return false;
    }
    s.told = nullptr;
    struct Disturbed {   // (the draw path's pushes and bindings are gone: they are made again)
        ~Disturbed() { draw_state_disturbed(); }
    } disturbed;
    GprofSpan span(cmd, "m sharpen");
    const uint32_t w = picture->width, h = picture->height;
    Push pc{};
    pc.size[0] = (int32_t)w, pc.size[1] = (int32_t)h;
    pc.amount = (float)row / 100.0f;
    full_barrier(cmd, "sharpness: the picture as the upscaler wrote it");
    const VkImageCopy copy{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyImage(cmd, picture->image, VK_IMAGE_LAYOUT_GENERAL, s.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_GENERAL;
    const VkImageView depth = scene_depth(cmd, in, pc, depth_layout);
    full_barrier(cmd, "sharpness: its copy");
    // (with no depth its binding is given the copy, which the shader does not read there)
    const VkDescriptorImageInfo info[3] = {
        {s.point, s.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL},
        {s.point, depth ? depth : s.view, depth ? depth_layout : VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[3]{};
    for (uint32_t i = 0; i < 3; i++) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstBinding = i, wr[i].descriptorCount = 1, wr[i].pImageInfo = &info[i];
        wr[i].descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe[rgba]);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 3, wr);
    vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
    full_barrier(cmd, "sharpness: the picture sharpened");
    texture_written(picture);
    s.ran = texture_frame_no();
    const int how = row * 4 + (depth ? 2 : 0) + (rgba ? 1 : 0);
    if (s.told_how != how) {
        s.told_how = how;
        char by[64] = "no scene depth";
        if (depth) snprintf(by, sizeof by, "by the scene's depth (sky at %.0f m)", pc.sky);
        logf("vk: sharpness: %d%% on the 3D scene before the HUD, %ux%u, %s, %s", row, w, h, rgba ? "RGBA16F" : "B10G11R11", by);
    }
    return true;
}

void sharpen_poll() {
    State& s = st();
    std::lock_guard lk(s.mu);
    const uint64_t now = texture_frame_no();
    if (s.image && now - s.ran > kIdleFrames) drop_copy(s);
    const uint64_t done = vk_timeline_completed();
    for (size_t i = 0; i < s.dead.size();) {
        if (now - s.dead[i].frame > 4 && s.dead[i].value && done >= s.dead[i].value) {
            s.dead[i].free();
            s.dead[i] = std::move(s.dead.back());
            s.dead.pop_back();
        } else {
            i++;
        }
    }
}

} // namespace mkwvk
