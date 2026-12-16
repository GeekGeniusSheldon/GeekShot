// (TexelDesc) gpu/vk/null_dummies.h's tables, and vk_texture.cpp's null_dummies_make run over a recording Vulkan stand-in
// (tests/test_null_dummies.py fills the markers). Prints JSON lines the check compares with its own model and with MoltenVK
// 1.4.2's format rows.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <atomic>
#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "null_dummies.h"

namespace mkwvk {
// ---- what the cut code reads ----
struct nvn_tex;
struct nvn_view;
using VmaAllocation = void*;
struct {
    VkDevice device = reinterpret_cast<VkDevice>(1);
    VkPhysicalDevice physical = reinterpret_cast<VkPhysicalDevice>(2);
    VkQueue queue = reinterpret_cast<VkQueue>(3);
    uint32_t queue_family = 0;
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceProperties props{};
    bool null_descriptor = false;
    struct {
        bool null_emulation = true;   // (device_policy.h: Metal's drivers; make() sets it from kApple)
    } policy;
    std::mutex present_mu;
} dev;
bool kApple = true;   // (vk_texture.cpp's constexpr: the cases set it)
uint64_t frame_no = 1;
VkBuffer texel_zero_buffer = VK_NULL_HANDLE;
VmaAllocation texel_zero_alloc = nullptr;
enum { log_error = 1 };
std::vector<std::string> errors;
void logf(const char*, ...) {}
void logf_at(int, const char* f, ...) {
    char b[4096];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    errors.push_back(b);
}
static const std::pair<int, uint64_t> kFeatures[] = {
/* FEATURES */
};
VkFormatProperties format_props(VkFormat f) {
    VkFormatProperties p{};
    for (const auto& [v, flags] : kFeatures)
        if (v == (int)f) p.bufferFeatures = (VkFormatFeatureFlags)flags;
    return p;
}
bool is_depth_format(VkFormat f) {
    return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_X8_D24_UNORM_PACK32 ||
           f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}
void queue_flush_locked() {}
template <class T> T handle(uintptr_t n) { return reinterpret_cast<T>(n); }

// ---- the recording stand-in ----
struct Img { VkImageCreateInfo ci; int cleared = 0; uint32_t clear_layers = 0; VkImageLayout clear_layout{}; bool depth_clear = false; };
struct View { VkImageViewCreateInfo ci; };
std::vector<Img> images;
std::vector<View> views;
std::vector<std::pair<VkBuffer, VkBufferViewCreateInfo>> buffer_views;
std::vector<VkSamplerCreateInfo> samplers;
struct Buf { uint64_t size; VkBufferUsageFlags usage; bool host; };
std::vector<Buf> buffers;
std::vector<uint8_t> zero_bytes;
int submits = 0, barriers = 0, waits = 0, pools = 0, pools_destroyed = 0;
bool slow_clear = false;   // (make-slow-clear: the clear's fence is not seen signalled within a finite wait)
std::vector<uint64_t> wait_timeouts;
int unbounded_before_pool = 0, unbounded_before_fence = 0;   // (an unbounded wait made before the pool, the fence, is destroyed)
int unbounded_waits() { return (int)std::count(wait_timeouts.begin(), wait_timeouts.end(), UINT64_MAX); }
bool refuse_1d_depth = false;
VkResult vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat f, VkImageType type, VkImageTiling, VkImageUsageFlags,
                                                  VkImageCreateFlags, VkImageFormatProperties* out) {
    *out = {};
    if (refuse_1d_depth && type == VK_IMAGE_TYPE_1D && f == VK_FORMAT_D32_SFLOAT) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    out->maxExtent = {16384, 16384, 2048};
    out->maxMipLevels = 15, out->maxArrayLayers = 2048, out->sampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT;
    return VK_SUCCESS;
}
bool create_image(const VkImageCreateInfo& ci, VkImage& image, VmaAllocation& alloc) {
    images.push_back({ci});
    image = handle<VkImage>(0x1000 + images.size());
    alloc = handle<VmaAllocation>(0x2000 + images.size());
    return true;
}
int image_index(VkImage i) { return (int)(reinterpret_cast<uintptr_t>(i) - 0x1001); }
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host, VkBuffer& b, VmaAllocation& a, void** mapped) {
    buffers.push_back({size, usage, host});
    zero_bytes.assign(size, 0xA5);   // (the cut code must clear it)
    b = handle<VkBuffer>(0x3000 + buffers.size());
    a = handle<VmaAllocation>(0x4000 + buffers.size());
    *mapped = zero_bytes.data();
    return true;
}
void flush_mapped(VmaAllocation, uint64_t) {}
VkResult vkCreateBufferView(VkDevice, const VkBufferViewCreateInfo* ci, const VkAllocationCallbacks*, VkBufferView* out) {
    buffer_views.push_back({ci->buffer, *ci});
    *out = handle<VkBufferView>(0x5000 + buffer_views.size());
    return VK_SUCCESS;
}
void vkDestroyBufferView(VkDevice, VkBufferView, const VkAllocationCallbacks*) {}
VkResult vkCreateImageView(VkDevice, const VkImageViewCreateInfo* ci, const VkAllocationCallbacks*, VkImageView* out) {
    views.push_back({*ci});
    *out = handle<VkImageView>(0x6000 + views.size());
    return VK_SUCCESS;
}
int view_index(VkImageView v) { return v ? (int)(reinterpret_cast<uintptr_t>(v) - 0x6001) : -1; }
VkResult vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* p) {
    pools++;
    *p = handle<VkCommandPool>(0x7001);
    return VK_SUCCESS;
}
void vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {
    pools_destroyed++;
    unbounded_before_pool += unbounded_waits() > 0;
}
VkResult vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* c) {
    assert(ai->commandPool);
    *c = handle<VkCommandBuffer>(0x7002);
    return VK_SUCCESS;
}
VkResult vkCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* f) {
    *f = handle<VkFence>(0x7003);
    return VK_SUCCESS;
}
void vkDestroyFence(VkDevice, VkFence, const VkAllocationCallbacks*) { unbounded_before_fence += unbounded_waits() > 0; }
VkResult vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
std::vector<int> barrier_images;   // (each image transitioned to GENERAL, before the clears)
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* d) {
    barriers++;
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2& b = d->pImageMemoryBarriers[i];
        assert(b.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && b.newLayout == VK_IMAGE_LAYOUT_GENERAL);
        assert(!images[image_index(b.image)].cleared);   // (transitioned before its clear)
        barrier_images.push_back(image_index(b.image));
    }
}
void vkCmdClearColorImage(VkCommandBuffer, VkImage i, VkImageLayout l, const VkClearColorValue* c, uint32_t n, const VkImageSubresourceRange* r) {
    assert(n == 1 && !c->uint32[0] && !c->uint32[1] && !c->uint32[2] && !c->uint32[3]);
    Img& m = images[image_index(i)];
    m.cleared++, m.clear_layout = l, m.clear_layers = r->layerCount;
    assert(r->aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && r->baseArrayLayer == 0 && r->levelCount == 1);
}
void vkCmdClearDepthStencilImage(VkCommandBuffer, VkImage i, VkImageLayout l, const VkClearDepthStencilValue* z, uint32_t n,
                                 const VkImageSubresourceRange* r) {
    assert(n == 1 && z->depth == 0.0f && z->stencil == 0);
    Img& m = images[image_index(i)];
    m.cleared++, m.clear_layout = l, m.clear_layers = r->layerCount, m.depth_clear = true;
    assert(r->aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT);
}
VkResult vkQueueSubmit2(VkQueue, uint32_t n, const VkSubmitInfo2*, VkFence f) {
    assert(n == 1 && f);
    submits++;
    return VK_SUCCESS;
}
VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t timeout) {
    waits++;
    wait_timeouts.push_back(timeout);
    return slow_clear && timeout != UINT64_MAX ? VK_TIMEOUT : VK_SUCCESS;
}
VkResult vkCreateSampler(VkDevice, const VkSamplerCreateInfo* ci, const VkAllocationCallbacks*, VkSampler* s) {
    samplers.push_back(*ci);
    *s = handle<VkSampler>(0x8000 + samplers.size());
    return VK_SUCCESS;
}

// ---- the cut code (vk_texture.h NullDummies; vk_texture.cpp's texel view cache, null_dummies_on, texel_zero_view,
// null_dummies_make) ----
/* ACTUAL */

// ---- printing ----
void tables() {
    using namespace null_dummies;
    for (uint32_t t = 0; t < 9; t++)
        for (int depth = 0; depth < 2; depth++)
            for (int integer = 0; integer < 2; integer++)
                for (int ms = 0; ms < 2; ms++) {
                    const auto tt = (Shader::TextureType)t;
                    const VkImageViewType vt = view_type(tt);
                    const SampledClass c = sampled_class(depth, integer, tt);
                    const bool m = sampled_multisample(ms, tt);
                    std::printf("SAMPLED_DESC {\"type\":%u,\"depth\":%d,\"integer\":%d,\"ms\":%d,\"view_type\":%d,\"class\":%d,\"multisample\":%d,"
                                "\"exists\":%d,\"format\":%d}\n",
                                t, depth, integer, ms, (int)vt, (int)c, (int)m, (int)sampled_exists(vt, c, m), (int)sampled_format(c));
                }
    for (uint32_t vt = 0; vt < kViewTypes + 1; vt++)
        for (uint32_t c = 0; c < kSampledClasses; c++)
            for (int ms = 0; ms < 2; ms++) {
                const ImageKind k = sampled_image((VkImageViewType)vt, ms);
                const ImageShape s = image_shape(k);
                std::printf("SAMPLED_SLOT {\"view_type\":%u,\"class\":%u,\"ms\":%d,\"exists\":%d,\"kind\":%d,\"layers\":%u,\"type\":%d,"
                            "\"image_layers\":%u,\"samples\":%u,\"cube\":%d}\n",
                            vt, c, ms, (int)sampled_exists((VkImageViewType)vt, (SampledClass)c, ms), (int)k,
                            view_layers((VkImageViewType)vt, k), (int)s.type, s.layers, s.samples, (int)s.cube);
            }
    for (uint32_t f = 0; f < 9; f++)
        for (int integer = 0; integer < 2; integer++)
            std::printf("STORAGE_DESC {\"format\":%u,\"integer\":%d,\"vk\":%d,\"index\":%u}\n", f, integer,
                        (int)storage_format((Shader::ImageFormat)f, integer), storage_index((Shader::ImageFormat)f, integer));
    for (uint32_t vt = 0; vt < kViewTypes + 1; vt++) {
        const ImageKind k = storage_image((VkImageViewType)vt);
        std::printf("STORAGE_SLOT {\"view_type\":%u,\"exists\":%d,\"kind\":%d,\"layers\":%u}\n", vt, (int)storage_exists((VkImageViewType)vt),
                    (int)k, view_layers((VkImageViewType)vt, k));
    }
    for (uint32_t i = 0; i < kStorageFormats; i++) std::printf("STORAGE_LIST {\"index\":%u,\"vk\":%d}\n", i, (int)kStorageFormatList[i]);
    for (int storage = 0; storage < 2; storage++)
        for (uint32_t answer = 0; answer < 16; answer++)
            for (uint32_t declared = 0; declared < 8; declared++)
                for (int integer = 0; integer < 2; integer++) {
                    const uint8_t a = answer == 15 ? kNoAnswer : (uint8_t)answer;
                    std::printf("TEXEL_ZERO {\"storage\":%d,\"answer\":%u,\"declared\":%u,\"integer\":%d,\"vk\":%d}\n", storage, a, declared,
                                integer, (int)texel_zero_format(storage, a, (Shader::ImageFormat)declared, integer));
                }
    for (uint32_t i = 0; i < kTexelZeroFormats; i++)
        std::printf("TEXEL_LIST {\"index\":%u,\"vk\":%d,\"found\":%u}\n", i, (int)kTexelZeroFormatList[i], texel_zero_index(kTexelZeroFormatList[i]));
    std::printf("TEXEL_LIST_MISS {\"found\":%u}\n", texel_zero_index(VK_FORMAT_R8G8B8A8_UNORM));
    for (int apple = 0; apple < 2; apple++)
        for (int nd = 0; nd < 2; nd++) std::printf("WANTED {\"apple\":%d,\"null_descriptor\":%d,\"on\":%d}\n", apple, nd, (int)wanted(apple, nd));
    for (uint32_t n = 0; n <= 100; n++) std::printf("WORDS {\"bits\":%u,\"words\":%u}\n", n, presence_words(n));
    std::printf("CONST {\"zero_bytes\":%llu,\"storage_offset\":%llu,\"buffer_bytes\":%llu,\"ms_samples\":%u}\n",
                (unsigned long long)kTexelZeroBytes, (unsigned long long)kTexelZeroStorageOffset, (unsigned long long)kTexelZeroBufferBytes,
                kMsSamples);
}

void make(const std::string& how) {
    dev.features.imageCubeArray = VK_TRUE;
    refuse_1d_depth = how == "make-missing";
    if (how == "make-off-apple") kApple = false;
    dev.policy.null_emulation = kApple;
    if (how == "make-off-null") dev.null_descriptor = true;
    slow_clear = how == "make-slow-clear";
    NullDummies d;
    const bool made = null_dummies_make(&d);
    const bool again = null_dummies_make(&d);   // (once: nothing more made)
    std::printf("MADE {\"made\":%d,\"again\":%d,\"flag\":%d,\"images\":%zu,\"views\":%zu,\"buffer_views\":%zu,\"samplers\":%zu,"
                "\"submits\":%d,\"waits\":%d,\"pools\":%d,\"pools_destroyed\":%d,\"errors\":%zu,\"zero_clear\":%d}\n",
                (int)made, (int)again, (int)d.made, images.size(), views.size(), buffer_views.size(), samplers.size(), submits, waits, pools,
                pools_destroyed, errors.size(), (int)(zero_bytes.empty() || std::all_of(zero_bytes.begin(), zero_bytes.end(), [](uint8_t b) { return b == 0; })));
    std::printf("SLOW {\"waits\":%d,\"timeouts\":[", waits);
    for (size_t i = 0; i < wait_timeouts.size(); i++) std::printf("%s%llu", i ? "," : "", (unsigned long long)wait_timeouts[i]);
    std::printf("],\"unbounded_before_pool\":%d,\"unbounded_before_fence\":%d}\n", unbounded_before_pool, unbounded_before_fence);
    for (size_t i = 0; i < images.size(); i++) {
        const Img& m = images[i];
        std::printf("IMAGE {\"i\":%zu,\"type\":%d,\"format\":%d,\"extent\":[%u,%u,%u],\"layers\":%u,\"levels\":%u,\"samples\":%d,\"flags\":%u,"
                    "\"usage\":%u,\"tiling\":%d,\"initial\":%d,\"cleared\":%d,\"clear_layers\":%u,\"clear_layout\":%d,\"depth_clear\":%d,"
                    "\"transitioned\":%d}\n",
                    i, (int)m.ci.imageType, (int)m.ci.format, m.ci.extent.width, m.ci.extent.height, m.ci.extent.depth, m.ci.arrayLayers,
                    m.ci.mipLevels, (int)m.ci.samples, (unsigned)m.ci.flags, (unsigned)m.ci.usage, (int)m.ci.tiling, (int)m.ci.initialLayout,
                    m.cleared, m.clear_layers, (int)m.clear_layout, (int)m.depth_clear,
                    (int)std::count(barrier_images.begin(), barrier_images.end(), (int)i));
    }
    for (size_t i = 0; i < views.size(); i++) {
        const VkImageViewCreateInfo& v = views[i].ci;
        std::printf("VIEW {\"i\":%zu,\"image\":%d,\"view_type\":%d,\"format\":%d,\"aspect\":%u,\"base_layer\":%u,\"layers\":%u,\"levels\":%u}\n",
                    i, image_index(v.image), (int)v.viewType, (int)v.format, (unsigned)v.subresourceRange.aspectMask,
                    v.subresourceRange.baseArrayLayer, v.subresourceRange.layerCount, v.subresourceRange.levelCount);
    }
    for (const auto& [b, ci] : buffer_views)
        std::printf("BUFFER_VIEW {\"buffer\":%llu,\"format\":%d,\"offset\":%llu,\"range\":%llu}\n",
                    (unsigned long long)reinterpret_cast<uintptr_t>(b), (int)ci.format, (unsigned long long)ci.offset, (unsigned long long)ci.range);
    for (size_t i = 0; i < buffers.size(); i++)
        std::printf("BUFFER {\"i\":%zu,\"handle\":%llu,\"size\":%llu,\"usage\":%u,\"host\":%d}\n", i, (unsigned long long)(0x3001 + i),
                    (unsigned long long)buffers[i].size, (unsigned)buffers[i].usage, (int)buffers[i].host);
    const char* names[4] = {"null", "null_compare", "default", "default_compare"};
    const VkSampler handles[4] = {d.null_sampler, d.null_compare_sampler, d.default_sampler, d.default_compare_sampler};
    for (int k = 0; k < 4; k++) {
        if (!handles[k]) { std::printf("SAMPLER {\"name\":\"%s\",\"made\":0}\n", names[k]); continue; }
        const VkSamplerCreateInfo& s = samplers[reinterpret_cast<uintptr_t>(handles[k]) - 0x8001];
        std::printf("SAMPLER {\"name\":\"%s\",\"made\":1,\"mag\":%d,\"min\":%d,\"mipmap\":%d,\"address\":[%d,%d,%d],\"min_lod\":%g,\"max_lod\":%g,"
                    "\"lod_clamp_none\":%d,\"compare_enable\":%u,\"compare_op\":%d,\"border\":%d,\"anisotropy\":%u,\"unnormalized\":%u,\"bias\":%g}\n",
                    names[k], (int)s.magFilter, (int)s.minFilter, (int)s.mipmapMode, (int)s.addressModeU, (int)s.addressModeV, (int)s.addressModeW,
                    (double)s.minLod, s.maxLod == VK_LOD_CLAMP_NONE ? 0.0 : (double)s.maxLod, (int)(s.maxLod == VK_LOD_CLAMP_NONE),
                    (unsigned)s.compareEnable, (int)s.compareOp, (int)s.borderColor, (unsigned)s.anisotropyEnable, (unsigned)s.unnormalizedCoordinates,
                    (double)s.mipLodBias);
    }
    for (uint32_t vt = 0; vt < NullDummies::kViewTypes; vt++) {
        for (uint32_t c = 0; c < NullDummies::kClasses; c++)
            for (int ms = 0; ms < 2; ms++)
                std::printf("SLOT_SAMPLED {\"view_type\":%u,\"class\":%u,\"ms\":%d,\"view\":%d}\n", vt, c, ms, view_index(d.sampled[vt][c][ms]));
        for (uint32_t f = 0; f < NullDummies::kStorageFormats; f++)
            std::printf("SLOT_STORAGE {\"view_type\":%u,\"index\":%u,\"view\":%d}\n", vt, f, view_index(d.storage[vt][f]));
    }
    for (const std::string& e : errors) std::printf("ERROR %s\n", e.c_str());
}
} // namespace mkwvk

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string how = argv[1];
    if (how == "tables") mkwvk::tables();
    else mkwvk::make(how);
    return 0;
}
