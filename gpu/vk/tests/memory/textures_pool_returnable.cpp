// A VRAM compaction runs only for free space a run can give back, counted pool by pool (#2810): textures_pool_usage's
// sums must give vram_compact::returnable the large pool's returnable plus the small pool's free space, and kept_only
// counts the large pool's blocks made at the start alone.
#include "check.h"
#include "gpu/vk/vram_compact.h"

#include <algorithm>
#include <cstdint>

#define VK_NULL_HANDLE nullptr
struct VmaPool_T {};
using VmaPool = VmaPool_T*;
using VmaAllocator = void*;
struct VmaStatistics {
    uint32_t blockCount, allocationCount;
    uint64_t blockBytes, allocationBytes;
};
static VmaPool_T large_pool, small_pool;
static VmaAllocator vma = nullptr;
static VmaStatistics large_st{}, small_st{};
static void vmaGetPoolStatistics(VmaAllocator, VmaPool pool, VmaStatistics* st) { *st = pool == &large_pool ? large_st : small_st; }
static VmaPool texture_pool = &large_pool, texture_small_pool = VK_NULL_HANDLE;
static uint64_t texture_pool_kept = 0;
#include "cut/textures_pool_usage.inc"

TEST_CASE("the compaction's returnable space is each textures' pool's own") {
    const uint64_t mb = 1ull << 20;
    // (large pool MB, its free, its kept; small pool MB, its free)
    const uint64_t cases[][5] = {
        {768, 300, 768, 160, 10},    // (down to its kept blocks: only the small pool's 10 MB can come back)
        {768, 300, 768, 0, 0},       // (no small pool)
        {1024, 300, 768, 160, 10},   // (8 blocks past the kept ones: 256 MB of the 300, and the small pool's 10)
        {1024, 100, 768, 160, 10},   // (less free than the blocks past the kept: all of it)
        {1024, 0, 768, 160, 64},     // (the large pool full)
        {768, 0, 768, 160, 0},       // (both full)
        {512, 200, 0, 96, 40},       // (an integrated GPU: none kept)
    };
    for (const auto& c : cases) {
        const uint64_t large = c[0], large_free = c[1], large_kept = c[2], small = c[3], small_free = c[4];
        CAPTURE(large);
        CAPTURE(large_free);
        CAPTURE(large_kept);
        CAPTURE(small);
        CAPTURE(small_free);
        large_st.blockBytes = c[0] * mb, large_st.allocationBytes = (c[0] - c[1]) * mb, texture_pool_kept = c[2] * mb;
        small_st.blockBytes = c[3] * mb, small_st.allocationBytes = (c[3] - c[4]) * mb;
        texture_small_pool = c[3] ? &small_pool : VK_NULL_HANDLE;
        uint64_t blocks = 0, free_bytes = 0, kept = 0, reserved = 0;
        REQUIRE(textures_pool_usage(&blocks, &free_bytes, &kept, &reserved));
        // (image_compact_begin's count: each pool's own, the small one keeping no block)
        CHECK(vram_compact::returnable(blocks, free_bytes, kept) ==
              vram_compact::returnable(c[0] * mb, c[1] * mb, c[2] * mb) + c[4] * mb);
        CHECK(free_bytes == (c[1] + c[4]) * mb);
        // (none kept: kept stays 0, which kept_only reads as never down to its kept blocks, vram_compact.h blocks_at_start)
        if (!c[2]) CHECK(kept == 0);
        // (the 97% rule's guard: down to the large pool's blocks made at the start, the small pool's blocks counted too)
        CHECK(vram_compact::kept_only(blocks, reserved) == (c[2] && c[0] + c[3] <= c[2]));
    }
}
