// Without nullDescriptor, a texture or storage image that does not resolve gets a dummy view, never VK_NULL_HANDLE
// (VUID-VkWriteDescriptorSet-descriptorType-02997); comparison samples get a depth dummy. Runs the real make_dummies,
// make_depth_dummies and build_descriptors' texture descriptors against stubbed Vulkan calls, one process per case.
#include "self_run.h"
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <initializer_list>
#include "draw_overhead_lean.h"   // (RX_VK_DRAW_OVERHEAD_LEAN: build_descriptors marks the images bind_descriptors refuses)
#include "gpu/vk/mac_paths.h"   // (kMacPaths: the stand-ins' gate the cut reads beside dummies.made)
namespace draw_overhead_lean = mkwvk::draw_overhead_lean;
using mkwvk::kMacPaths;
typedef struct VmaAllocation_T* VmaAllocation;
struct { VkDevice device = (VkDevice)1; bool null_descriptor = false; VkPhysicalDevice physical = (VkPhysicalDevice)1; VkPhysicalDeviceFeatures features{}; } dev;
struct Texture { bool gpu_written = false; int levels = 1; bool depth = false; };
struct Dummies {
    Texture* tex[7]{}; VkImageView view[7]{}, depth_view[7]{};
    bool made = false;   // (TexelDesc's stand-ins: not made here, the generic dummies bound)
    VkSampler null_sampler{}, null_compare_sampler{}, default_sampler{}, default_compare_sampler{};
} dummies;
namespace null_dummies { enum class SampledClass { Float, Integer, Depth };
    inline SampledClass sampled_class(bool depth, bool, int) { return depth ? SampledClass::Depth : SampledClass::Float; } }
template <class D> static VkImageView dummy_sampled(const D&) { return VK_NULL_HANDLE; }
thread_local VkCommandBuffer rec_cmd = VK_NULL_HANDLE;
static int images = 0, fail_image = -1, views = 0, cleared = 0, depth_clears = 0;
static bool fail_depth_images = false, fail_depth_1d_view = false;
static int depth_images = 0, depth_1d_images = 0;
static VkFormat last_depth_view = VK_FORMAT_UNDEFINED;
static bool support_depth = false, support_d32 = true, support_cube_depth = true;
bool create_image(const VkImageCreateInfo& info, VkImage& image, VmaAllocation& mem) {
    if (images++ == fail_image) return false;
    if (info.format != VK_FORMAT_R8G8B8A8_UNORM) {
        if (fail_depth_images) return false;
        ++depth_images;
        if (info.imageType == VK_IMAGE_TYPE_1D) ++depth_1d_images;
    }
    image = (VkImage)(uintptr_t)(0x100 + images), mem = (VmaAllocation)(uintptr_t)(0x200 + images);
    return true;
}
static int destroyed = 0;
void destroy_image(VkImage, VmaAllocation) { destroyed++; }
void logf(const char*, ...) {}
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
void vkCmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue*, uint32_t, const VkImageSubresourceRange*) { cleared++; }
void vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice, VkFormat format, VkFormatProperties2* props) {
    auto* features = static_cast<VkFormatProperties3*>(props->pNext);
    if (support_depth && (format == VK_FORMAT_D16_UNORM || (format == VK_FORMAT_D32_SFLOAT && support_d32)))
        features->optimalTilingFeatures = VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT |
                                          VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT |
                                          VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT;
}
VkResult vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType,
                          VkImageTiling, VkImageUsageFlags, VkImageCreateFlags flags, VkImageFormatProperties* out) {
    if (!support_cube_depth && (flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    out->maxArrayLayers = 6;
    return VK_SUCCESS;
}
void vkCmdClearDepthStencilImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearDepthStencilValue* clear,
                                 uint32_t, const VkImageSubresourceRange* range) {
    if (clear->depth == 0.0f && range->aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT) depth_clears++;
}
VkResult vkCreateImageView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* v) {
    if (info->subresourceRange.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT) {
        if (fail_depth_1d_view && info->viewType == VK_IMAGE_VIEW_TYPE_1D) return VK_ERROR_OUT_OF_HOST_MEMORY;
        last_depth_view = info->format;
    }
    *v = (VkImageView)(uintptr_t)(0x300 + ++views);
    return VK_SUCCESS;
}
#include "cut/draw_dummy_depth_guard.inc"
#include "cut/draw_dummy_family_struct.inc"
;
#include "cut/draw_dummies.inc"
enum class ViewUse { Sample };
static VkFormat last_view_format;
static Texture sampled;
static const VkImageView real_view = (VkImageView)0x701;
static const VkImageView comparison_dummy = (VkImageView)0x702;
static const VkImageView color_dummy = (VkImageView)0x703;
static VkImageView texture_view_of(uint32_t, VkImageViewType, ViewUse, VkFormat, Texture** tex) {
    *tex = &sampled;
    return real_view;
}
static bool is_depth_texture(const Texture* tex) { return tex && tex->depth; }
static VkSampler sampler_for(int, bool, bool) { return (VkSampler)0x704; }
struct Output {
    struct DepthSample { Texture* texture; size_t descriptor; };
    std::vector<VkDescriptorImageInfo> imgs;
    std::vector<DepthSample> depth_samples;
    bool unbindable_image = false;
    void present(bool) {}   // (the presence bits: not checked here)
};
static std::vector<Texture*>& draw_sampled() {
    static std::vector<Texture*> textures;
    return textures;
}
static VkDescriptorImageInfo descriptor(bool table, bool compare, VkFormat format) {
    const bool is_table = table;
    const auto vt = VK_IMAGE_VIEW_TYPE_2D;
    const VkImageView dummy_view = compare ? comparison_dummy : color_dummy;
    Output out;
    auto* tm_sampled = &draw_sampled();
    const bool tm_defer = false;
    [[maybe_unused]] bool upload_defer_ok = false;
    bool have_prev = false;
    uint32_t prev_handle = 0;
    VkImageView prev_view = VK_NULL_HANDLE;
    Texture* prev_tex = nullptr;
    [[maybe_unused]] int st_dummy_textures = 0;
    const struct { bool is_depth, is_integer; int type; } d{compare, false, 0};
    const struct { uint64_t key; } p{0};
    const struct { VkShaderStageFlagBits vk_stage; } st{VK_SHADER_STAGE_FRAGMENT_BIT};
    const uint32_t handle = 7, k = 0;
    last_view_format = format;
    sampled.depth = format == VK_FORMAT_D16_UNORM;
    if (!table) {
#include "cut/draw_ordinary_descriptor.inc"
    } else {
#include "cut/draw_table_descriptor.inc"
    }
    return out.imgs.at(0);
}
static void require(bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); } }
static int run_case(const char* c) {
    rec_cmd = (VkCommandBuffer)1;
    if (!std::strcmp(c, "made")) {
        dev.features.imageCubeArray = VK_TRUE;
        make_dummies();
        for (int v = 0; v < 7; v++) require(dummies.view[v] != VK_NULL_HANDLE, "every view type has a dummy view");
        require(images == 3 && cleared == 3, "three images made and cleared");
        make_dummies();
        require(images == 3, "made once");
    } else if (!std::strcmp(c, "depth") || !std::strcmp(c, "depth-d16")) {
        support_depth = true;
        support_d32 = !std::strcmp(c, "depth");
        dev.features.imageCubeArray = VK_TRUE;
        make_dummies();
        make_depth_dummies();
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D] != VK_NULL_HANDLE,
                "comparison binding needs a depth view when nullDescriptor is unavailable");
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY] != VK_NULL_HANDLE,
                "comparison fallback preserves the cube-array view type");
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D] != dummies.view[VK_IMAGE_VIEW_TYPE_2D],
                "comparison fallback must not use the color view");
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D] && dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D_ARRAY],
                "1D comparison views use the 1D image");
        require(depth_1d_images == 1 && depth_clears == 2 && last_depth_view == (support_d32 ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_D16_UNORM),
                "clear a supported depth format, falling back to D16");
    } else if (!std::strcmp(c, "depth-no-cube")) {
        support_depth = true;
        support_cube_depth = false;
        dev.features.imageCubeArray = VK_TRUE;
        make_depth_dummies();
        const auto plane = dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D];
        require(plane && dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D_ARRAY],
                "ordinary 2D comparison views work when cube depth is unsupported");
        require(!dummies.depth_view[VK_IMAGE_VIEW_TYPE_CUBE] && !dummies.depth_view[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY],
                "unavailable cube depth views stay absent");
        make_depth_dummies();
        require(depth_images == 2 && depth_clears == 2 && dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D] == plane,
                "keep the successful 1D and ordinary 2D fallback resources");
    } else if (!std::strcmp(c, "depth-retry")) {
        support_depth = true;
        fail_depth_images = true;
        make_dummies();
        make_depth_dummies();
        require(!dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D], "first depth allocation fails");
        fail_depth_images = false;
        fail_depth_1d_view = true;
        make_depth_dummies();
        const auto two_d = dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D];
        const auto array = dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D_ARRAY];
        require(two_d && array && !dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D], "preserve views made before partial failure");
        require(depth_images == 2 && depth_clears == 2, "clear each depth image once");
        fail_depth_1d_view = false;
        make_depth_dummies();
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D], "retry a failed view on the next recording");
        require(dummies.depth_view[VK_IMAGE_VIEW_TYPE_2D] == two_d &&
                dummies.depth_view[VK_IMAGE_VIEW_TYPE_1D_ARRAY] == array, "keep successful image views");
        require(depth_images == 2 && depth_clears == 2, "do not allocate or clear a successful depth image again");
    } else if (!std::strcmp(c, "comparison")) {
        support_depth = true;
        for (bool table : {false, true}) {
            const auto fallback = descriptor(table, true, VK_FORMAT_R32_SFLOAT);
            require(fallback.imageView == comparison_dummy && fallback.imageLayout == VK_IMAGE_LAYOUT_GENERAL,
                    table ? "table descriptor emits depth fallback" : "ordinary descriptor emits depth fallback");
            const auto real_depth = descriptor(table, true, VK_FORMAT_D16_UNORM);
            require(real_depth.imageView == real_view && real_depth.imageLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                    "a supported comparison descriptor keeps the Vulkan image and layout");
            require(descriptor(table, false, VK_FORMAT_R32_SFLOAT).imageView == real_view,
                    "a plain R32 sample keeps the real view");
        }
        Texture texture;
        for (bool table : {false, true}) {
            auto view = (VkImageView)1;
            auto* bound = &texture;
            guard_depth_comparison(view, bound, VK_FORMAT_R32_SFLOAT, false, table, 0, 0);
            require(view && bound, "a plain sample keeps the R32 view");
            guard_depth_comparison(view, bound, VK_FORMAT_D16_UNORM, true, table, 0, 0);
            require(view && bound, "a supported comparison keeps the actual depth view");
            guard_depth_comparison(view, bound, VK_FORMAT_R32_SFLOAT, true, table, 0, 0);
            require(!view && !bound, "an unsupported comparison drops the actual R32 view");
        }
    } else if (!std::strcmp(c, "no-cube-array")) {
        make_dummies();
        require(dummies.view[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY] == VK_NULL_HANDLE, "no cube array view without imageCubeArray");
        require(dummies.view[VK_IMAGE_VIEW_TYPE_2D] != VK_NULL_HANDLE, "2D view made");
    } else if (!std::strcmp(c, "null-descriptor")) {
        dev.null_descriptor = true;
        make_dummies();
        require(images == 0 && dummies.view[1] == VK_NULL_HANDLE, "nothing made with nullDescriptor");
    } else if (!std::strcmp(c, "image-fails")) {
        fail_image = 1;
        make_dummies();
        require(destroyed == 1 && dummies.view[1] == VK_NULL_HANDLE, "the images made are given back");
    }
    return 0;
}

TEST_CASE("dummy views without nullDescriptor") {
    for (const char* c : {"depth", "depth-d16", "depth-no-cube", "depth-retry", "comparison", "made", "no-cube-array",
                          "null-descriptor", "image-fails"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}
LS_SELF_MAIN(run_case)
