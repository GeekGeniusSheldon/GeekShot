// Frame generation's zero-copy game-frame ring (vk_framegen.cpp pick_frame_ring) never takes the previous frame's slot or
// a busy set's, and SDR fsr3.output narrows to B10G11R11 where the GPU can store it (vk_fsr3.cpp default_output_format).
#include "check.h"
#include "std_all.h"
constexpr int kMaxMult = 8;
using VkImage = uint64_t;
using VkImageView = uint64_t;
using VmaAllocation = void*;
using VkFormat = int;
using VkFormatFeatureFlags = uint32_t;
constexpr VkImage VK_NULL_HANDLE = 0;
constexpr VkFormat VK_FORMAT_R16G16B16A16_SFLOAT = 97;
constexpr VkFormat VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
constexpr VkFormatFeatureFlags VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT = 1u << 3;
constexpr VkFormatFeatureFlags VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT = 1u << 0;
struct VkFormatProperties {
    VkFormatFeatureFlags linearTilingFeatures = 0;
    VkFormatFeatureFlags optimalTilingFeatures = 0;
    VkFormatFeatureFlags bufferFeatures = 0;
};
struct Features {
    bool shaderStorageImageWriteWithoutFormat = true;
};
struct Dev {
    int physical = 1;
    Features features;
} dev;
bool g_scene_rgba16f = false;
VkFormatFeatureFlags g_b10_features = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
bool scene_rgba16f() { return g_scene_rgba16f; }
void vkGetPhysicalDeviceFormatProperties(int, VkFormat fmt, VkFormatProperties* props) {
    *props = {};
    if (fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32) props->optimalTilingFeatures = g_b10_features;
}
struct Img {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
};
struct OutSet {
    Img frame[kMaxMult];
    VkImage show_image[kMaxMult] = {};
    VkImageView show_view[kMaxMult] = {};
    int game_ring = -1;
    int made = 0;
    bool busy = false;
};
struct State {
    static constexpr int kFrameRing = 4;
};
#include "cut/fg_pick_frame_ring.inc"
#include "cut/fg_fsr3_output_format.inc"
#define check(cond, msg) CHECK_MESSAGE((cond), (msg))

TEST_CASE("the zero-copy ring never aliases a frame in use; SDR output narrows to B10G11R11") {
    // 1. Exhaustive pigeonhole test of pick_frame_ring(): whenever at least one OutSet is not busy,
    //    at most 2 busy sets + 1 prev_ring = 3 slots are pinned, so a free slot in [0, 4) always exists.
    for (int have_prev = 0; have_prev <= 1; ++have_prev) {
        for (int prev = -1; prev < State::kFrameRing; ++prev) {
            if (have_prev && prev < 0) continue;
            for (int busy_mask = 0; busy_mask < 7; ++busy_mask) {   // excludes 0b111 (current set is always free)
                for (int r0 = -1; r0 < State::kFrameRing; ++r0) {
                    for (int r1 = -1; r1 < State::kFrameRing; ++r1) {
                        for (int r2 = -1; r2 < State::kFrameRing; ++r2) {
                            OutSet sets[3];
                            sets[0].busy = (busy_mask & 1) != 0;
                            sets[1].busy = (busy_mask & 2) != 0;
                            sets[2].busy = (busy_mask & 4) != 0;
                            sets[0].game_ring = r0;
                            sets[1].game_ring = r1;
                            sets[2].game_ring = r2;
                            const int picked = pick_frame_ring(have_prev != 0, prev, sets);
                            check(picked >= 0 && picked < State::kFrameRing, "pick_frame_ring out of range");
                            if (have_prev) check(picked != prev, "pick_frame_ring aliased prev_ring");
                            for (int s = 0; s < 3; ++s) {
                                if (sets[s].busy)
                                    check(picked != sets[s].game_ring, "pick_frame_ring aliased busy OutSet");
                            }
                        }
                    }
                }
            }
        }
    }
    // 2. Simulate 200 frames of steady-state 3-set pipeline rotation (2 sets busy in display_main, 1 recording).
    OutSet pipe[3];
    int prev_ring = -1;
    bool have_prev = false;
    int next_set = 0;
    for (int frame = 0; frame < 200; ++frame) {
        OutSet& cur_set = pipe[next_set];
        cur_set.busy = false;
        cur_set.game_ring = -1;
        cur_set.busy = true;
        const int cur_ring = pick_frame_ring(have_prev, prev_ring, pipe);
        check(cur_ring >= 0 && cur_ring < State::kFrameRing, "pipeline steady-state ring out of range");
        if (have_prev) check(cur_ring != prev_ring, "pipeline steady-state aliased prev_ring");
        for (int s = 0; s < 3; ++s) {
            if (s != next_set && pipe[s].busy)
                check(cur_ring != pipe[s].game_ring, "pipeline steady-state aliased in-flight set");
        }
        cur_set.game_ring = cur_ring;
        prev_ring = cur_ring;
        have_prev = true;
        next_set = (next_set + 1) % 3;
    }
    // 3. SDR vs HDR / capability checks for fsr3 default_output_format().
    g_scene_rgba16f = false;
    dev.features.shaderStorageImageWriteWithoutFormat = true;
    g_b10_features = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    check(default_output_format() == VK_FORMAT_B10G11R11_UFLOAT_PACK32, "SDR with B10G11R11 storage should pick B10G11R11");
    g_scene_rgba16f = true;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "HDR RGBA16F scene must keep RGBA16F");
    g_scene_rgba16f = false;
    dev.features.shaderStorageImageWriteWithoutFormat = false;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "missing writeWithoutFormat must fall back to RGBA16F");
    dev.features.shaderStorageImageWriteWithoutFormat = true;
    g_b10_features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "missing B10G11R11 storage bit must fall back to RGBA16F");
}
