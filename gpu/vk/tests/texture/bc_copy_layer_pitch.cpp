// The copy out of the ASTC-to-BC encoder's buffer (vk_texture.cpp bc_encode_into, cut): an explicit whole-block pitch
// everywhere, and per-layer regions (chunked by 8) for non-4-aligned multi-layer levels only where
// dev.policy.bc_copy_per_layer is on: AMD's Windows driver truncated such copies to floor(w/4) blocks (#2006, #2015).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "check.h"

#include "std_all.h"

struct Texture { VkImage image = (VkImage)1; };
static struct { struct { bool bc_copy_per_layer = false; } policy; } dev;
static VkPipeline bc_pipe = (VkPipeline)1, bc7_pipe = (VkPipeline)2;
static VkPipelineLayout bc_layout = (VkPipelineLayout)1;
static VkImageView bc_scratch_view = (VkImageView)1;
static VkBuffer bc_out = (VkBuffer)1;
static bool bc7_enabled() { return false; }
static void full_barrier(VkCommandBuffer) {}
static void descriptors_disturbed() {}
static void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
static void vkCmdPushDescriptorSetKHR(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkWriteDescriptorSet*) {}
static void vkCmdDispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t) {}
#include "cut/tex_bc_push.inc"
;
static BcPush pushed{};
static std::vector<VkBufferImageCopy> copied;
static int copy_calls = 0;
static void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t size, const void* p) {
    if (size == sizeof pushed) std::memcpy(&pushed, p, size);
}
static void vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t count, const VkBufferImageCopy* c) {
    copy_calls++;
    for (uint32_t i = 0; i < count; ++i) copied.push_back(c[i]);
}
#include "cut/tex_bc_encode_into.inc"

static void one(uint32_t w, uint32_t h, uint32_t n, int dx, int dy, bool per_layer) {
    CAPTURE(w);
    CAPTURE(h);
    CAPTURE(n);
    CAPTURE(dx);
    CAPTURE(dy);
    CAPTURE(per_layer);
    pushed = {}, copied.clear(), copy_calls = 0;
    dev.policy.bc_copy_per_layer = per_layer;
    Texture t;
    constexpr uint32_t kLevel = 8, kBaseLayer = 3;
    bc_encode_into((VkCommandBuffer)1, w, h, n, t, kLevel, kBaseLayer, dx, dy);
    // (the block counts and byte layout, derived from (w, h) independently)
    const uint32_t exp_bx = (w + 3u) / 4u, exp_by = (h + 3u) / 4u;
    const uint64_t exp_layer = (uint64_t)exp_bx * 16u * exp_by;
    REQUIRE_MESSAGE((pushed.blocks_x == exp_bx && pushed.blocks_y == exp_by), "encoder push constants are not ceil(w/4) x ceil(h/4)");
    const bool expect_split = per_layer && n > 1 && ((w & 3u) || (h & 3u));
    REQUIRE(copied.size() == (expect_split ? (size_t)n : 1u));
    CHECK(copy_calls == (expect_split ? (int)((n + 7u) / 8u) : 1));
    for (size_t i = 0; i < copied.size(); ++i) {
        const VkBufferImageCopy& c = copied[i];
        CAPTURE(i);
        CHECK_MESSAGE((c.bufferRowLength && c.bufferImageHeight), "bufferRowLength or bufferImageHeight left at 0");
        CHECK_MESSAGE((c.bufferRowLength == exp_bx * 4u && c.bufferImageHeight == exp_by * 4u), "the buffer pitch is not ceil(w/4)*4 x ceil(h/4)*4");
        CHECK((c.imageOffset.x == dx && c.imageOffset.y == dy && c.imageOffset.z == 0));
        CHECK((c.imageExtent.width == w && c.imageExtent.height == h && c.imageExtent.depth == 1));
        CHECK(c.imageSubresource.mipLevel == kLevel);
        if (expect_split) {
            CHECK_MESSAGE((c.imageSubresource.layerCount == 1 && c.imageSubresource.baseArrayLayer == kBaseLayer + (uint32_t)i),
                          "a per-layer region does not target layer base+i with layerCount=1");
            CHECK(c.bufferOffset == (uint64_t)i * exp_layer);
        } else {
            CHECK_MESSAGE((c.imageSubresource.layerCount == n && c.imageSubresource.baseArrayLayer == kBaseLayer && c.bufferOffset == 0),
                          "a single-region copy does not cover [base, base+n) at offset 0");
        }
    }
}

TEST_CASE("explicit block pitch everywhere, per-layer regions only for non-4-aligned levels with bc_copy_per_layer") {
    // (the terrain's 1365 x 1365 mips, 5 x 5 mip 8 among them; other unaligned sizes; 1024 x 1024; one layer; a sub-region
    // copy as texture_copy_into_bc's; n > 8 for the chunked loop)
    const struct { uint32_t w, h, n; int dx, dy; } cases[] = {
        {682, 682, 8, 0, 0}, {341, 341, 8, 0, 0}, {85, 85, 8, 0, 0}, {5, 5, 8, 0, 0}, {6, 6, 8, 0, 0},
        {9, 9, 8, 0, 0}, {2, 2, 8, 0, 0}, {1, 1, 8, 0, 0}, {1024, 1024, 8, 0, 0}, {1365, 1365, 1, 0, 0},
        {683, 170, 3, 0, 0}, {5, 5, 4, 4, 8}, {5, 5, 10, 0, 0}};
    for (bool per_layer : {false, true})
        for (const auto& c : cases) one(c.w, c.h, c.n, c.dx, c.dy, per_layer);
}
