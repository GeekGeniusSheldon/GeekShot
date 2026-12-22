// (longshot) The mods' coat in the renderer (vk_coat.h). The coat goes into a fragment module beside the game's own values
// (coat_spirv.h), so what is here is small: which draws take it, and one descriptor set for all of them, its bindings
//     0  the coat's block (coat_spirv::Block): the camera the draw has, once a frame a camera, a copy for each step of a program's
//        fade, picked by the dynamic offset. The draw's own camera block says where a pixel is, so nothing is a frame late
//     1  the shelter map: what is over each square metre around the camera, and the water's height, as the game side found it in the
//        game's collision (game/crates/api/src/services/coat.rs). Uploaded when it changes, into the one image, between the frames'
//        reads in the queue's order
//     2  a small tiled noise with its slope, made once
// All of it is made when a mod first asks for a coat; a device that cannot make it draws the game's own programs, said once.
#include "vk_coat.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <mutex>

#include "../../game/game.h"
#include "coat_view.h"
#include "vk_draw.h"
#include "vk_rt.h"
#include "vk_shader.h"
#include "vk_texture.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk::coat {
std::atomic<bool> on{false};

namespace {

constexpr VkFormat kMapFormat = VK_FORMAT_R16G16B16A16_SFLOAT, kNoiseFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr uint32_t kSide = GAME_COAT_SIDE, kNoiseSide = 128, kNoiseCells = 8;
static_assert(static_cast<float>(kSide) == coat_spirv::kShelterSide);
constexpr uint32_t kStride = 256;            // (an aligned block: minUniformBufferOffsetAlignment is at most 256)
constexpr uint32_t kSlots = 64;              // (cameras kept: a frame has a few, and a slot is written again once the GPU is done with it)
constexpr uint32_t kNone = kSlots;           // (and one after them, never written again: an amount of 0, the game's own picture)
constexpr uint32_t kCameras = 4;             // (the last ones looked through for a draw's)

constexpr uint32_t kNoSet = 0xffff;          // (the coat's set in a module still being patched)
constexpr uint32_t kDepthEqual = 3;          // (NVN's depth function)

/// Whether the draw's vertices are on bones: joints at attribute 6 (vk_rt_scene.cpp skinned())
bool skinned(const NvnState& s) {
    if (s.nvattr < 7) return false;
    const uint32_t j = reinterpret_cast<const nvn_va_st*>(&s.vattr[6])->fmt;
    return j == NVN_FORMAT_RGBA16UI || j == NVN_FORMAT_RGBA8UI || j == NVN_FORMAT_R8UI || j == NVN_FORMAT_R16UI || j == NVN_FORMAT_RG8UI;
}

/// The game side's coat, copied (its map's half floats only when they changed)
struct Now {
    float amount = 0, colour[3] = {}, corner[3] = {}, side = 0;
    uint64_t map_generation = 0;
    std::vector<uint16_t> map;
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    bool ready = false;   // (uploaded once: in the shader's layout)
};

/// All of it the thread's that records and presents, but for the set's layout (the workers that make variants ask for it: mu)
struct State {
    std::mutex mu;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    bool layout_tried = false;

    Now now;
    bool tried = false, ready = false;
    uint64_t uploaded = 0;   // (the map in the image: its generation)
    float corner[3] = {}, side = 0;   // (...and where it lies: the block names the map the image holds)
    Image map, noise;
    VkSampler clamped = VK_NULL_HANDLE, tiled = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkBuffer block = VK_NULL_HANDLE;
    VmaAllocation block_memory = nullptr;
    uint8_t* block_at = nullptr;
    uint32_t slot = 0;   // (the last block's)
    uint32_t bound = 0;  // (the offset last bound)
    // (the camera of each block: its frame, its address and the target it was checked against, coat_view::block_of)
    struct Camera {
        uint64_t frame = ~0ull, at = 0;
        uint32_t width = 0, height = 0;
    } camera[kSlots];
    uint64_t used[kSlots] = {};   // (...and when the last recording that reads it is done: vk_retirement_value)
};
State& st() {
    static State s;
    return s;
}

bool make_image(Image& im, VkFormat format, uint32_t side, uint32_t levels) {
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {side, side, 1}, ic.mipLevels = levels, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!create_image(ic, im.image, im.memory)) return false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    return vkCreateImageView(dev.device, &vc, nullptr, &im.view) == VK_SUCCESS;
}

/// Every level of im from `bytes` (level 0 first, tightly packed), outside a pass. False: the recording's stream has no room now
bool upload(VkCommandBuffer cmd, Image& im, const void* bytes, uint64_t size, uint32_t side, uint32_t levels, uint32_t texel) {
    const BufferRef src = stream_copy(bytes, size);
    if (!src) return false;
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    // (the frames before read it in their fragment stages: the copy waits for them, and the draws after it for the copy)
    b.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    VkBufferImageCopy r[16]{};
    uint64_t at = src.offset;
    for (uint32_t l = 0; l < levels; l++) {
        const uint32_t s = std::max(1u, side >> l);
        r[l].bufferOffset = at, r[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1}, r[l].imageExtent = {s, s, 1};
        at += static_cast<uint64_t>(s) * s * texel;
    }
    vkCmdCopyBufferToImage(cmd, src.buffer, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, r);
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier2(cmd, &di);
    return im.ready = true;
}

/// What make_once made of it, let go: nothing was drawn with yet
void unmake(State& k) {
    for (Image* im : {&k.map, &k.noise}) {
        if (im->view) vkDestroyImageView(dev.device, im->view, nullptr);
        if (im->image) destroy_image(im->image, im->memory);
        *im = {};
    }
    for (VkSampler* s : {&k.clamped, &k.tiled})
        if (*s) vkDestroySampler(dev.device, *s, nullptr), *s = VK_NULL_HANDLE;
    if (k.pool) vkDestroyDescriptorPool(dev.device, k.pool, nullptr), k.pool = VK_NULL_HANDLE, k.set = VK_NULL_HANDLE;
    if (k.block) destroy_buffer(k.block, k.block_memory), k.block = VK_NULL_HANDLE, k.block_memory = nullptr, k.block_at = nullptr;
}

/// Everything the set names, once
bool make_once(State& k) {
    const VkDescriptorSetLayout layout = set_layout();
    if (!layout) return false;
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR, sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR, sc.maxLod = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.tiled) != VK_SUCCESS) return false;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(dev.device, &sc, nullptr, &k.clamped) != VK_SUCCESS) return false;
    if (!make_image(k.map, kMapFormat, kSide, 1) || !make_image(k.noise, kNoiseFormat, kNoiseSide, std::bit_width(kNoiseSide))) return false;
    void* at = nullptr;
    if (!create_buffer(static_cast<uint64_t>(kSlots + 1) * coat_view::kFades * kStride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, k.block, k.block_memory, &at) || !at)
        return false;
    k.block_at = static_cast<uint8_t*>(at);
    const uint64_t none = static_cast<uint64_t>(kNone) * coat_view::kFades * kStride;
    for (int i = 0; i < coat_view::kFades; i++) {
        const coat_spirv::Block b{};
        std::memcpy(k.block_at + none + static_cast<uint64_t>(i) * kStride, &b, sizeof b);
    }
    flush_mapped_range(k.block_memory, none, static_cast<uint64_t>(coat_view::kFades) * kStride);
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pc.maxSets = 1, pc.poolSizeCount = 2, pc.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(dev.device, &pc, nullptr, &k.pool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = k.pool, ai.descriptorSetCount = 1, ai.pSetLayouts = &layout;
    if (vkAllocateDescriptorSets(dev.device, &ai, &k.set) != VK_SUCCESS) return false;
    const VkDescriptorBufferInfo block{k.block, 0, sizeof(coat_spirv::Block)};
    const VkDescriptorImageInfo images[2] = {{k.clamped, k.map.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                             {k.tiled, k.noise.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet w[coat_spirv::kBindings]{};
    for (uint32_t i = 0; i < coat_spirv::kBindings; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstSet = k.set, w[i].dstBinding = i, w[i].descriptorCount = 1;
        w[i].descriptorType = i == coat_spirv::kBlock ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    w[coat_spirv::kBlock].pBufferInfo = &block;
    w[coat_spirv::kShelter].pImageInfo = &images[0], w[coat_spirv::kNoise].pImageInfo = &images[1];
    vkUpdateDescriptorSets(dev.device, coat_spirv::kBindings, w, 0, nullptr);
    return true;
}

/// The set bound with a slot's block, unless the draw before (kept) left it so
void bind_block(VkCommandBuffer cmd, const Program& p, uint32_t slot, bool kept) {
    State& k = st();
    const uint32_t fade = std::min<uint32_t>(p.coat_fade, coat_view::kFades - 1);
    const uint32_t offset = (slot * coat_view::kFades + fade) * kStride;
    if (kept && offset == k.bound) return;
    k.bound = offset;
    // (a value of 0, no timeline: never known to be done. What is kept bound is read by the same recording)
    if (slot < kSlots) k.used[slot] = std::max(k.used[slot], vk_retirement_value() ? vk_retirement_value() : UINT64_MAX);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, p.coat_set, 1, &k.set, 1, &offset);
}

/// The device cannot: no draw takes the coat from now on
void give_up(const char* what) {
    static std::atomic<bool> told{false};
    if (!told.exchange(true)) logf("vk: coat: %s: a mod's coat (snow) is not drawn on this device", what);
}

}   // namespace

void poll() {
    if (!host || !host->game_coat) return;
    static const int env = env_int("RX_VK_COAT", 1);
    State& k = st();
    Now& n = k.now;
    GameCoat coat;
    const int told = host->game_coat(&coat, n.map_generation, n.map.empty() ? nullptr : n.map.data());
    if (!told) return;   // (no mod ever had one)
    const int lets = host && host->ab_value ? host->ab_value("RX_VK_COAT", env) : env;
    const bool asked = coat.amount > 0.0f && lets != 0;
    n.amount = std::min(coat.amount, 1.0f), std::memcpy(n.colour, coat.color, sizeof n.colour);
    if (told == 2) {   // (the map with where it lies)
        n.map_generation = coat.shelter_generation, n.side = coat.shelter_cell * static_cast<float>(kSide);
        std::memcpy(n.corner, coat.shelter_corner, sizeof n.corner);
    }
    if (asked && n.map.empty()) n.map.assign(static_cast<size_t>(kSide) * kSide * 4, 0);   // (nothing known to be over anything; the map comes at the next present)
    // (before a variant is asked for: no draw has a program whose set could not be made)
    if (asked && !k.tried) {
        k.tried = true, k.ready = make_once(k);
        if (!k.ready) unmake(k), give_up("its descriptor set could not be made");
    }
    on.store(asked && k.ready, std::memory_order_relaxed);
}

bool takes(const NvnState& s, int colours, VkFormat format, uint32_t width, uint32_t height) {
    if (!colours || width <= height || static_cast<uint64_t>(width) * height < rt::kSceneMinArea || !rt::scene_color(format)) return false;
    // (a blended draw that tests its depth for equality is another layer of a surface already there, a terrain's or a wall's: without
    // the coat it lay bare over it. The other blended ones, the water, the decals and the glows, are left as they are)
    if ((s.color.blend_en & 1) && s.ds.df != kDepthEqual) return false;
    return !skinned(s);
}

bool patch_fragment(std::vector<uint32_t>& spirv, bool plant) {
    if (!set_layout()) return false;
    std::vector<uint32_t> out;
    if (!coat_spirv::patch(spirv, out, kNoSet, plant ? coat_spirv::plants() : coat_spirv::Look{})) return false;
    spirv.swap(out);
    return true;
}

bool patched_set(std::vector<uint32_t>& spirv, uint32_t set) {
    if (set >= dev.props.limits.maxBoundDescriptorSets) {   // (Vulkan promises four: no device is known to be here)
        give_up("too few descriptor sets for a program with it");
        return false;
    }
    coat_spirv::set_number(spirv, kNoSet, set);
    return true;
}

VkDescriptorSetLayout set_layout() {
    State& k = st();
    std::lock_guard lk(k.mu);
    if (!k.layout_tried) {
        k.layout_tried = true;
        VkDescriptorSetLayoutBinding b[coat_spirv::kBindings]{};
        for (uint32_t i = 0; i < coat_spirv::kBindings; i++)
            b[i] = {i, i == coat_spirv::kBlock ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                    VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = coat_spirv::kBindings, li.pBindings = b;
        if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &k.layout) != VK_SUCCESS) k.layout = VK_NULL_HANDLE;
    }
    return k.layout;
}

bool drawable() {
    const State& k = st();
    return k.ready && k.noise.ready && k.map.ready;
}

void before_draw(VkCommandBuffer cmd) {
    State& k = st();
    if (!k.ready || (k.noise.ready && k.uploaded == k.now.map_generation && k.map.ready)) return;
    end_pass(cmd);   // (copies and barriers only: nothing the game's draws have bound is disturbed)
    if (!k.noise.ready) {
        const std::vector<uint8_t> texels = coat_view::noise(kNoiseSide, kNoiseCells);
        if (!upload(cmd, k.noise, texels.data(), texels.size(), kNoiseSide, std::bit_width(kNoiseSide), 4)) return;
    }
    if (upload(cmd, k.map, k.now.map.data(), k.now.map.size() * 2, kSide, 1, 8)) {
        k.uploaded = k.now.map_generation, k.side = k.now.side;
        std::memcpy(k.corner, k.now.corner, sizeof k.corner);
        std::fill(std::begin(k.camera), std::end(k.camera), State::Camera{});   // (the blocks from here on name this map)
    }
}

void bind_set(VkCommandBuffer cmd, const NvnState& s, const Program& p, uint32_t width, uint32_t height, bool kept) {
    State& k = st();
    // (a mesh program's camera is its mesh stage's: the vertex stage's binding is what the last draw with a vertex stage left)
    const nvn_p_bind_buf& scene = (p.mesh || p.fallback) && s.ubo[7][0].addr ? s.ubo[7][0] : s.ubo[0][0];
    const uint64_t frame = texture_frame_no(), camera = scene.addr;
    const auto is = [&](uint32_t slot) {
        const State::Camera& c = k.camera[slot];
        return c.frame == frame && c.at == camera && c.width == width && c.height == height;
    };
    // (a frame's draws go back and forth between its cameras: a block made this frame is found again, the last ones first)
    for (uint32_t back = 1; back < kCameras && !is(k.slot); back++)
        if (const uint32_t slot = (k.slot + kSlots - back) % kSlots; is(slot)) return bind_block(cmd, p, slot, kept);
    if (!is(k.slot)) {
        float c[coat_view::kSceneWords] = {};
        coat_spirv::Block b{};   // (no camera read: an amount of 0, the game's own picture)
        if (camera && scene.size >= sizeof c && ub_read(camera, c, sizeof c))
            coat_view::block_of(c, width, height, k.corner, k.side, k.now.amount, k.now.colour, b);
        const uint32_t slot = coat_view::free_slot(k.used, kSlots, k.slot, vk_timeline_completed());
        if (slot == kSlots) return bind_block(cmd, p, kNone, kept);
        k.slot = slot, k.camera[k.slot] = {frame, camera, width, height};
        const uint64_t at = static_cast<uint64_t>(k.slot) * coat_view::kFades * kStride;
        const float amount = b.corner[3];
        for (int i = 0; i < coat_view::kFades; i++) {
            b.corner[3] = amount * static_cast<float>(i + 1) / coat_view::kFades;
            std::memcpy(k.block_at + at + static_cast<uint64_t>(i) * kStride, &b, sizeof b);
        }
        flush_mapped_range(k.block_memory, at, static_cast<uint64_t>(coat_view::kFades) * kStride);
    }
    bind_block(cmd, p, k.slot, kept);
}

}   // namespace mkwvk::coat
