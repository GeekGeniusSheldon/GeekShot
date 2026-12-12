// clear_tex (vk_xfer.cpp) over recorded Vulkan commands: a partial clear of a view's level and layers touches only that
// mip and those layers (a texture's skipped levels taken off), a BC volume's clear goes through its block image slice by
// slice, and an image kept in ASTC blocks is not cleared.
#include "check.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "std_all.h"
struct Texture {
    VkImage image = (VkImage)1;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    uint64_t gpu = 0x1000;
    uint32_t width = 64, height = 32, depth = 1, layers = 4, levels = 4, skip = 0;
    int nvn_format = 1;
    bool bc = false, astc = false, sparse = false, gpu_written = false, released = false, only_cleared = false;
} tex;
inline bool is_depth_texture(const Texture* t) {
    return t && (t->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0;
}
void texture_transition_layout(VkCommandBuffer, Texture* t, VkImageLayout target, bool = false) {
    if (is_depth_texture(t) && t->image) t->layout = target;
}
struct nvn_tex { uint64_t gpu = 0x1000; };
struct nvn_view { bool set_levels = false, set_layers = false; uint8_t base_level = 0, nlevels = 0; uint16_t min_layer = 0, nlayers = 0; };
struct NVNcopyRegion { int32_t xoffset = 0, yoffset = 0, zoffset = 0, width = 0, height = 0, depth = 1; };
struct NvnState { int64_t copy_stride = 0; };
union Color { float f[4]; uint32_t u[4]; };
struct nvn_p_clear_tex { const nvn_tex* tex; nvn_view view{}; bool has_view = true; NVNcopyRegion r{}; uint32_t mask = 15; Color c{}; };
struct TextureAttachment { VkImageView view; VkFormat format; VkImage blocks; };
unsigned selected_mip, expected_mip, first_layer, clear_count, whole_count, touched[4][4], block_copies;
void warn(int, const char*) {}
template <typename... T> void logf(const char*, T...) {}
Texture* texture_get(const nvn_tex*, bool) { return &tex; }
int view_nvn_format(const nvn_tex*, const nvn_view*) { return 1; }
int nvn_block_size(int, int* w, int* h) {
    const bool raw = tex.format == VK_FORMAT_BC4_UNORM_BLOCK;
    *w = *h = raw ? 4 : 1;
    return raw ? 8 : 4;
}
void texture_resident(Texture*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
void end_pass(VkCommandBuffer) {}
void full_barrier(VkCommandBuffer) {}
struct GprofSpan { GprofSpan(VkCommandBuffer, const char*) {} };
void texture_written(Texture* t) { t->gpu_written = true; }
#include "cut/tex_view_levels.inc"
TextureAttachment texture_attachment(Texture* t, const nvn_tex*, const nvn_view* view) {
    selected_mip = image_level(t, view_level(view)), first_layer = view_layer(view);
    CHECK(view->nlevels == 1);
    CHECK(view->nlayers == 1);
    return {(VkImageView)1, t->format, t->format == VK_FORMAT_BC4_UNORM_BLOCK ? (VkImage)2 : VK_NULL_HANDLE};
}
void vkCmdCopyImage(VkCommandBuffer, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t count, const VkImageCopy* r) {
    const bool load = block_copies % 2 == 0;   // (into the block image, then back)
    const int32_t slice = 2 + block_copies / 2;
    CHECK((sl == VK_IMAGE_LAYOUT_GENERAL && dl == VK_IMAGE_LAYOUT_GENERAL && count == 1));
    CHECK((src == (VkImage)(uintptr_t)(load ? 1 : 2) && dst == (VkImage)(uintptr_t)(load ? 2 : 1)));
    CHECK((r->srcSubresource.mipLevel == (load ? 1u : 0u) && r->dstSubresource.mipLevel == (load ? 0u : 1u)));
    CHECK((r->srcSubresource.baseArrayLayer == 0 && r->dstSubresource.baseArrayLayer == 0));
    CHECK((r->srcSubresource.layerCount == 1 && r->dstSubresource.layerCount == 1));
    CHECK((r->srcOffset.z == slice && r->dstOffset.z == slice));
    CHECK((r->extent.width == (load ? 63u : 16u) && r->extent.height == (load ? 31u : 8u) && r->extent.depth == 1));
    ++block_copies;
}
void vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* info) {
    CHECK(selected_mip == expected_mip);
    if (tex.format == VK_FORMAT_BC4_UNORM_BLOCK) {
        CHECK(block_copies == 2 * clear_count + 1);
        CHECK((info->renderArea.extent.width == 16 && info->renderArea.extent.height == 8));
    } else {
        CHECK(info->renderArea.extent.width == std::max(1u, tex.width >> selected_mip));
        CHECK(info->renderArea.extent.height == std::max(1u, tex.height >> selected_mip));
    }
}
void vkCmdClearAttachments(VkCommandBuffer, uint32_t, const VkClearAttachment*, uint32_t, const VkClearRect*) {
    ++clear_count, ++touched[selected_mip][first_layer];
}
void vkCmdEndRendering(VkCommandBuffer) {}
void vkCmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue*, uint32_t, const VkImageSubresourceRange* r) {
    CHECK(r->baseMipLevel == expected_mip);
    ++whole_count;
}
void vkCmdClearDepthStencilImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearDepthStencilValue*, uint32_t,
                                 const VkImageSubresourceRange*) { CHECK(false); }
#include "cut/tex_copy_block_attachment.inc"
#include "cut/xfer_sub.inc"
;
#include "cut/xfer_clear.inc"

static void reset(Texture t, unsigned mip) {
    tex = t, expected_mip = mip, clear_count = whole_count = block_copies = 0;
    std::memset(touched, 0, sizeof touched);
}

TEST_CASE("a clear of a view's level and two layers") {
    struct Run { unsigned skip, logical, layer; bool whole; };
    for (const Run& r : {Run{1, 2, 1, false}, Run{2, 3, 1, false}, Run{1, 1, 0, false}, Run{0, 2, 1, false},
                         Run{0, 0, 0, false}, Run{1, 2, 1, true}}) {
        const unsigned skip = r.skip, logical = r.logical, layer = r.layer;
        const bool whole = r.whole;
        CAPTURE(skip);
        CAPTURE(logical);
        Texture t;
        t.skip = skip;
        reset(t, logical - skip);
        nvn_tex in;
        nvn_p_clear_tex p{&in};
        p.view.set_levels = p.view.set_layers = true;
        p.view.base_level = (uint8_t)logical, p.view.nlevels = 1, p.view.min_layer = (uint16_t)layer, p.view.nlayers = 2;
        p.r.xoffset = p.r.yoffset = whole ? 0 : 1;
        p.r.width = whole ? (int32_t)(tex.width >> expected_mip) : 2;
        p.r.height = whole ? (int32_t)(tex.height >> expected_mip) : 2;
        p.r.depth = 2;
        NvnState s;
        clear_tex(VK_NULL_HANDLE, s, p);
        CHECK(tex.gpu_written);
        CHECK(whole_count == (whole ? 1u : 0u));
        CHECK(clear_count == (whole ? 0u : 2u));
        if (!whole)
            for (unsigned mip = 0; mip < 4; ++mip)
                for (unsigned l = 0; l < 4; ++l) CHECK(touched[mip][l] == unsigned(mip == expected_mip && l >= layer && l < layer + 2));
    }
}

TEST_CASE("a BC volume through its block image; an ASTC-kept image not at all") {
    Texture bc;
    bc.type = VK_IMAGE_TYPE_3D, bc.format = VK_FORMAT_BC4_UNORM_BLOCK, bc.width = 126, bc.height = 62, bc.depth = 8, bc.layers = 1;
    reset(bc, 1);
    nvn_tex in;
    nvn_p_clear_tex c{&in};
    c.view.set_levels = true, c.view.base_level = 1, c.view.nlevels = 1;
    c.r = {4, 4, 2, 3, 3, 2};
    NvnState s;
    clear_tex(VK_NULL_HANDLE, s, c);
    CHECK((tex.gpu_written && clear_count == 2 && whole_count == 0 && block_copies == 4));
    CHECK((touched[1][0] == 0 && touched[1][1] == 0 && touched[1][2] == 1 && touched[1][3] == 1));
    Texture astc;
    astc.format = VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    reset(astc, 0);
    nvn_p_clear_tex a{&in};
    a.view.set_levels = a.view.set_layers = true;
    a.view.nlevels = a.view.nlayers = 1;
    a.r.width = 64, a.r.height = 32;
    clear_tex(VK_NULL_HANDLE, s, a);
    CHECK((!tex.gpu_written && clear_count == 0 && whole_count == 0 && block_copies == 0));
}
