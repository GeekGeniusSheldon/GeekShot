// Vulkan Memory Allocator (v3.3.0, from Eglantine's CPM cache: builder/crates/build-compile adds its include path): images and
// device buffers are sub-allocated from large blocks (NVIDIA allows ~4096 allocations, and the imported pools
// already take about 2400 of them). Its Vulkan functions come from vkGetInstanceProcAddr / vkGetDeviceProcAddr.
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#include "vk_internal.h"
#include "thread_stack.h"
#include <vk_mem_alloc.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#ifndef LONGSHOT_ENV_H   // (env_on: the switches' one rule)
#include "longshot_env.h"
#endif
#include "vram_compact.h"
#include "vram_size_class.h"
#include "memory_priority.h"
#include "target_pool.h"
#if defined(__APPLE__)
#include "system_memory.h"
#include "unified_budget.h"
#endif
#include "settings/settings.h"   // (settings_start: image_block_mb, image_prealloc_blocks)
#include "vk_work.h"   // (last: RX_VK_RECORDER=defer drains before the destructions and the invalidate below)

namespace mkwvk {

VmaAllocator vma;

/// Largest DEVICE_LOCAL heap size in bytes reported by Vulkan physical device memory properties.
static uint64_t device_local_heap_bytes() {
    uint64_t heap = 0;
    for (uint32_t h = 0; h < dev.memory.memoryHeapCount; h++)
        if (dev.memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) heap = std::max<uint64_t>(heap, test_vram_bytes(dev.memory.memoryHeaps[h].size));   // (RX_VK_TEST_VRAM_MB)
    return heap;
}

// (longshot) RX_VK_MEMORY_PRIORITY's priorities (memory_priority.h), read once. With the extension on, VMA gives each pool of
// ours and each allocation with a memory object of its own the priority in its create info, and a zero left there is the
// lowest there is: every pool and every allocation below sets one. Off, VMA ignores them all
static const memory_priority::Tiers& memory_tiers() {
    static const memory_priority::Tiers t = memory_priority::parse(getenv("RX_VK_MEMORY_PRIORITY"));
    return t;
}

bool vma_init(PFN_vkGetInstanceProcAddr gipa) {
    VmaVulkanFunctions f{};
    f.vkGetInstanceProcAddr = gipa;
    f.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo ci{};
    ci.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT |
               (dev.memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0);
    if (dev.memory_priority) ci.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_PRIORITY_BIT;
    if (memory_tiers().unread)
        logf("vk: memory priority (RX_VK_MEMORY_PRIORITY): the value is not <targets>,<textures> with two numbers from 0 to 1 "
             "(a decimal point, not a comma): the usual %.2f and %.2f instead", memory_tiers().targets, memory_tiers().textures);
    if (memory_tiers().on && dev.memory_priority)
        logf("vk: memory priority (RX_VK_MEMORY_PRIORITY, VK_EXT_memory_priority): render targets %.2f, textures %.2f, the rest %.2f",
             memory_tiers().targets, memory_tiers().textures, memory_tiers().rest);
    else if (memory_tiers().on)
        logf("vk: memory priority (RX_VK_MEMORY_PRIORITY): the device has no VK_EXT_memory_priority with its feature, nothing changes");
    ci.physicalDevice = dev.physical;
    ci.device = dev.device;
    ci.instance = dev.instance;
    ci.vulkanApiVersion = VK_API_VERSION_1_3;
    ci.pVulkanFunctions = &f;
    // (64 MB blocks on > 8 GB cards; 32 MB on <= 8 GB cards to halve fragmentation in default heap 0 blocks)
    ci.preferredLargeHeapBlockSize = device_local_heap_bytes() <= vram_compact::GLOBAL_MIN_GRAPHICS_REQ ? (32ull << 20) : (64ull << 20);
    VmaAllocator made = nullptr;
    if (vmaCreateAllocator(&ci, &made) != VK_SUCCESS) return false;
    vma = made;
    return true;
}

void vma_startup_rollback() {
    if (vma) vmaDestroyAllocator(vma);
    vma = nullptr;
}

// Images come from a pool of 128 MB blocks: on their own, VMA gave most of them dedicated memory (the driver prefers it
// for render targets, and anything over half a default block), a vkAllocateMemory and a kernel call for each, and
// the dynamic resolution makes a new set of render targets every few frames. Images too large for a block, or of a
// memory type the pool's is not, are allocated as before.
VmaPool sparse_pool = VK_NULL_HANDLE;   // (the sparse mirrors' blocks': sparse_blocks_pool)
uint32_t sparse_pool_type = UINT32_MAX;
std::atomic<uint32_t> sparse_pool_refused{0};   // (pages a new block of the pool was refused for, made in VMA's own blocks then: alloc_sparse_block)
VmaPool image_pool = VK_NULL_HANDLE;
std::atomic<bool> image_pool_tried{false};   // (set last, once image_pool and image_pool_small are written: a reader that sees it sees both)
std::once_flag image_pool_once;
bool image_pool_small = false;   // (its blocks the 8 MB ones: an image they do not take gets a memory object of its own)
// (the image_block_mb setting, RX_VK_IMAGE_BLOCK_MB=<n>, 16 and up: the block's size; 0 Auto, 32, and 8 for the images' pool while
// the textures are compacted (images_pool). VMA keeps one block empty for
// the next image, 128 MB of VRAM that a 64 MB block would halve, at twice the memory objects: the driver allows ~4096, the
// imported pools take ~2400. Read at the first pool, not at the start of the library: the settings are not there yet)
uint64_t image_block() {
    static const uint64_t v = (uint64_t)(settings_start().image_block_mb > 0 ? std::max(16, settings_start().image_block_mb) : 32) << 20;
    return v;
}

// (longshot) and the render targets' images in blocks of their own (texture_get's for a target: the game's transient ones, made and let go
// all the time). In the same blocks as the textures that stay, each one gone left a hole beside a texture that kept its block: the
// pool's 47-54 blocks (6-6.9 GB) held 1.9-3.6 GB of images in Kokiri Forest, VRAM sat at 93-98% of what the driver allows, and an
// image made there then took 30-70 ms (RTX 5070)
VmaPool target_image_pool = VK_NULL_HANDLE;
bool target_pool_tried = false;
uint32_t target_image_pool_type = UINT32_MAX;   // (its memory type: VMA does not check an image's memoryTypeBits against a pool's)
VmaPool images_pool();
VmaPool target_images_pool() {
    if (target_pool_tried) return target_image_pool;
    target_pool_tried = true;
    if (!images_pool()) return VK_NULL_HANDLE;
    VkImageCreateInfo rep{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};   // (the image pool's representative image: the same memory type)
    rep.imageType = VK_IMAGE_TYPE_2D;
    rep.format = VK_FORMAT_R8G8B8A8_UNORM;
    rep.extent = {256, 256, 1};
    rep.mipLevels = rep.arrayLayers = 1;
    rep.samples = VK_SAMPLE_COUNT_1_BIT;
    rep.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForImageInfo(vma, &rep, &ai, &type) != VK_SUCCESS) return VK_NULL_HANDLE;
    target_image_pool_type = type;
    const uint64_t block_size =
        device_local_heap_bytes() <= vram_compact::GLOBAL_MIN_GRAPHICS_REQ ? std::min<uint64_t>(image_block(), 16ull << 20) : image_block();
    const size_t prealloc = [&]() -> size_t {
        const char* e = getenv("RX_VK_TARGET_PREALLOC");
        if (e && *e) return (size_t)std::clamp(atoi(e), 0, 32);
        return 0u;   // (default off: VMA minBlockCount keeps blocks pinned through critical memory pressure)
    }();
    VmaPoolCreateInfo pi{};
    pi.memoryTypeIndex = type;
    pi.blockSize = block_size;
    pi.priority = memory_tiers().targets;
    pi.minBlockCount = prealloc;
    size_t made = 0;
    if (prealloc && vmaCreatePool(vma, &pi, &target_image_pool) == VK_SUCCESS) {
        made = prealloc;
    } else {
        pi.minBlockCount = 0;
        if (vmaCreatePool(vma, &pi, &target_image_pool) != VK_SUCCESS) target_image_pool = VK_NULL_HANDLE;
    }
    logf("vk: render targets' images from blocks of their own (%llu MB, memory type %u, %zu at start)%s", (unsigned long long)(block_size >> 20),
         type, made, target_image_pool ? "" : ": not made");
    return target_image_pool;
}

// (longshot, RX 7800 XT: part of a pool's blocks made at the start, not when the game first needs them. Each is a vkAllocateMemory of
// 128 MB, ~170 ms on AMD's driver, on the replay thread: ~70 of them in a walk across Hyrule Field, the frame rate dropping to the low
// 40s whenever new ground came in. In the pool the sampled textures are made in and no other, 15% of the card's memory, 2 to 24 blocks,
// none on an integrated GPU: vram_compact::blocks_at_start. The image_prealloc_blocks setting, RX_VK_IMAGE_PREALLOC=<blocks>:
// that many plus one, its 1 none)
static size_t blocks_at_start(bool holds_textures) {
    if (!holds_textures) return 0;
    if (const int set = settings_start().image_prealloc_blocks; set > 0) return (size_t)(set - 1);
    if (dev.policy.gpu_clock_adapt) return 16u;   // (Steam Deck UMA: 16 x 32 MB = 512 MB, avoids mid-frame amdgpu_bo_alloc stalls)
    return (size_t)vram_compact::blocks_at_start(device_local_heap_bytes(), image_block(), holds_textures,
                                                 dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
}
/// The pool with n blocks made now, or empty when there is no room for them (its blocks made as needed); the blocks made
static size_t make_pool(VmaPoolCreateInfo pi, size_t n, VmaPool& pool) {
    pi.minBlockCount = n;
    if (n && vmaCreatePool(vma, &pi, &pool) == VK_SUCCESS) return n;
    pi.minBlockCount = 0;
    if (vmaCreatePool(vma, &pi, &pool) != VK_SUCCESS) pool = VK_NULL_HANDLE;
    return 0;
}

static void make_images_pool() {
    struct Publish { ~Publish() { image_pool_tried.store(true, std::memory_order_release); } } publish;
    VkImageCreateInfo rep{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};   // (a representative image: the pool's memory type)
    rep.imageType = VK_IMAGE_TYPE_2D;
    rep.format = VK_FORMAT_R8G8B8A8_UNORM;
    rep.extent = {256, 256, 1};
    rep.mipLevels = rep.arrayLayers = 1;
    rep.samples = VK_SAMPLE_COUNT_1_BIT;
    rep.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForImageInfo(vma, &rep, &ai, &type) != VK_SUCCESS) return;
    VmaPoolCreateInfo pi{};
    pi.memoryTypeIndex = type;
    // (longshot) Compacted, the textures have a pool of their own and this one holds the scratch images and DLSS's and the frame
    // interpolation's: 3 to 5 images of 6 MB all play long, in one 32 MB block (26 MB of it free: VRAM, or the machine's RAM on
    // an integrated GPU). Blocks of 8 MB there; an image bigger than that is a memory object of its own (create_image). The
    // image_block_mb setting, when set, sizes them as it does the other pools' (RX_VK_IMAGE_BLOCK_MB=32: as before #3259)
    image_pool_small = vram_compact::enabled(getenv("RX_VK_COMPACT")) && settings_start().image_block_mb <= 0;
    pi.blockSize = image_pool_small ? 8ull << 20 : image_block();
    pi.priority = memory_tiers().rest;   // (the textures' too when they are made here: RX_VK_COMPACT=0)
    const size_t n = make_pool(pi, blocks_at_start(!vram_compact::enabled(getenv("RX_VK_COMPACT"))), image_pool);
    logf("vk: images from a pool of %llu MB blocks (memory type %u), %zu made at the start%s", (unsigned long long)(pi.blockSize >> 20), type,
         n, image_pool ? "" : ": not made");
}

/// The images' pool, made once under a once_flag (the startup painter and the first game thread can both come here first)
/// and published with its policy (image_pool_small): readers that must not make it use image_pool_if_made()
VmaPool images_pool() {
    if (image_pool_tried.load(std::memory_order_acquire)) return image_pool;
    std::call_once(image_pool_once, make_images_pool);
    return image_pool;
}
static VmaPool image_pool_if_made() { return image_pool_tried.load(std::memory_order_acquire) ? image_pool : VK_NULL_HANDLE; }

// (longshot) The sampled textures' own pool, when they are compacted (unless RX_VK_COMPACT=0): VMA's defragmentation asks to move any
// allocation of the pool it works on, and only vk_texture.cpp's images can be moved (it knows what they hold and who uses
// them) or kept from being freed while a pass is open. The render targets' images stay in their blocks above; DLSS's, the
// frame interpolation's and the scratch ones in the images' pool
VmaPool texture_pool = VK_NULL_HANDLE;
VmaPool texture_small_pool = VK_NULL_HANDLE;   // (longshot) STWeaver-style size-class pool for <= 512 KB sampled textures
bool texture_pool_tried = false;
uint64_t texture_pool_kept = 0;   // (its blocks made at the start, which VMA keeps: bytes)
VmaPool textures_pool() {
    if (texture_pool_tried) return texture_pool;
    texture_pool_tried = true;
    VkImageCreateInfo rep{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};   // (the image pool's representative image: the same memory type)
    rep.imageType = VK_IMAGE_TYPE_2D;
    rep.format = VK_FORMAT_R8G8B8A8_UNORM;
    rep.extent = {256, 256, 1};
    rep.mipLevels = rep.arrayLayers = 1;
    rep.samples = VK_SAMPLE_COUNT_1_BIT;
    rep.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForImageInfo(vma, &rep, &ai, &type) != VK_SUCCESS) return VK_NULL_HANDLE;
    VmaPoolCreateInfo pi{};
    pi.memoryTypeIndex = type;
    pi.blockSize = image_block();
    pi.priority = memory_tiers().textures;
    texture_pool_kept = make_pool(pi, blocks_at_start(true), texture_pool) * image_block();
    VmaPoolCreateInfo spi{};
    spi.memoryTypeIndex = type;
    spi.blockSize = vram_size_class::kSmallBlockBytes;
    spi.priority = memory_tiers().textures;
    make_pool(spi, 0, texture_small_pool);
    logf("vk: textures from size-class pools: large %llu MB blocks (%llu at start), small <=%llu KB in %llu MB blocks%s",
         (unsigned long long)(image_block() >> 20), (unsigned long long)(texture_pool_kept / image_block()),
         (unsigned long long)(vram_size_class::kSmallMaxBytes >> 10),
         (unsigned long long)(vram_size_class::kSmallBlockBytes >> 20), texture_pool ? "" : ": not made");
    return texture_pool;
}
// (longshot, RX_VK_SIZE_CLASS_REAL=1) The pool picked by the size the driver gives the image, not by 4 bytes a texel whatever its
// format: a BC1 texture went to the small textures' pool only up to 64 KB of its own, a BC3 one up to 128 KB, and those of
// 64-512 KB (most of the game's materials) into the large one's blocks, beside the 4-16 MB ones the small pool keeps them from.
// Neutral to slightly better measured (PC 16 GB, laptop 6 GB: the same free space in the blocks, frame times within noise).
// On unless =0
bool size_class_real_on() {
    static const bool on = [] { const char* e = getenv("RX_VK_SIZE_CLASS_REAL"); return !e || atoi(e) != 0; }();
    return on;
}
VmaPool textures_pool_for(const VkImageCreateInfo& ci, ImageNeed* need) {
    VmaPool large = textures_pool();
    if (!large) return VK_NULL_HANDLE;
    if (texture_small_pool) {
        const VkMemoryRequirements* mr = size_class_real_on() && need ? need->get() : nullptr;
        const uint64_t est = mr ? mr->size
                                : vram_size_class::estimate_bytes(ci.extent.width, ci.extent.height, ci.extent.depth,
                                                                  ci.arrayLayers, ci.mipLevels, 4);
        if (vram_size_class::is_small(est)) return texture_small_pool;
    }
    return large;
}
bool textures_pool_usage(uint64_t* block_bytes, uint64_t* free_bytes, uint64_t* kept_bytes, uint64_t* reserved_bytes) {
    if (!texture_pool) return false;
    VmaStatistics st{};
    vmaGetPoolStatistics(vma, texture_pool, &st);
    uint64_t blk = st.blockBytes;
    uint64_t fre = st.blockBytes - std::min(st.blockBytes, st.allocationBytes);
    // (kept: what a run cannot give back beyond the free space it frees: the large pool's blocks made at the start, and the
    // small pool's textures (it keeps no block). vram_compact::returnable of the sums is then each pool's own, as
    // image_compact_begin counts them: with the large pool's kept alone, the free space inside its kept blocks counted up to
    // the small pool's size, and a run that could give nothing back started at every check. None kept (an integrated GPU):
    // the sums' returnable is already each pool's, and kept stays 0, which vram_compact::kept_only reads as never down to them)
    uint64_t kept = texture_pool_kept;
    if (texture_small_pool) {
        VmaStatistics sst{};
        vmaGetPoolStatistics(vma, texture_small_pool, &sst);
        blk += sst.blockBytes;
        fre += sst.blockBytes - std::min(sst.blockBytes, sst.allocationBytes);
        if (kept) kept += std::min(sst.blockBytes, sst.allocationBytes);
    }
    *block_bytes = blk;
    *free_bytes = fre;
    if (kept_bytes) *kept_bytes = kept;
    // (the large pool's blocks made at the start alone: the pools are down to them when the sums of blocks are no more. The small
    // pool's textures are in `kept` for returnable, not here: its blocks go back once its textures are evicted)
    if (reserved_bytes) *reserved_bytes = texture_pool_kept;
    return true;
}

// ---- the textures' pool compacted: VMA's defragmentation context and its open pass ----
namespace {
VmaDefragmentationContext compact_ctx = VK_NULL_HANDLE;
VmaDefragmentationPassMoveInfo compact_pass{};
bool compact_in_pass = false;
// (the reaper's, destroy_image_later: its frees and a pass take turns; a pass waits for the frees in flight)
std::mutex reap_mu;
std::condition_variable reap_cv;        // (the reaper's: something handed over, or a pass ended)
std::condition_variable reap_done_cv;   // (a pass's: the frees in flight are done)
int reaping = 0;                        // (under reap_mu: frees in flight, outside the lock: the reaper's, a cap's, reap_now's)
bool pass_waiting = false;              // (under reap_mu: a pass waits for them: the reaper takes no more until it has begun)
bool compact_over(uint64_t* freed_bytes, uint32_t* freed_blocks) {
    VmaDefragmentationStats st{};
    vmaEndDefragmentation(vma, compact_ctx, &st);
    compact_ctx = VK_NULL_HANDLE;
    if (freed_bytes) *freed_bytes = st.bytesFreed;
    if (freed_blocks) *freed_blocks = st.deviceMemoryBlocksFreed;
    return false;
}
}
bool image_compact_begin(uint64_t max_bytes_a_pass, uint32_t max_moves_a_pass) {
    if (compact_ctx || !texture_pool) return false;
    VmaPool target_pool = texture_pool;
    if (texture_small_pool) {
        VmaStatistics lg{}, sm{};
        vmaGetPoolStatistics(vma, texture_pool, &lg);
        vmaGetPoolStatistics(vma, texture_small_pool, &sm);
        const uint64_t lg_free = lg.blockBytes - std::min(lg.blockBytes, lg.allocationBytes);
        const uint64_t lg_ret = vram_compact::returnable(lg.blockBytes, lg_free, texture_pool_kept);
        const uint64_t sm_free = sm.blockBytes - std::min(sm.blockBytes, sm.allocationBytes);
        if (sm_free > lg_ret) target_pool = texture_small_pool;
    }
    VmaDefragmentationInfo di{};
    di.pool = target_pool;
    di.maxBytesPerPass = max_bytes_a_pass;
    di.maxAllocationsPerPass = max_moves_a_pass;
    return vmaBeginDefragmentation(vma, &di, &compact_ctx) == VK_SUCCESS;
}
bool image_compact_active() { return compact_ctx != VK_NULL_HANDLE; }
bool image_compact_pass(std::vector<ImageMove>& moves, uint64_t* freed_bytes, uint32_t* freed_blocks) {
    moves.clear();
    if (!compact_ctx || compact_in_pass) return false;
    std::unique_lock rk(reap_mu);   // (nothing freed by the reaper from here until the pass ends: image_compact_pass_end)
    pass_waiting = true;   // (or a reaper with a queue begins its next free before this wakes, and the pass starves)
    reap_done_cv.wait(rk, [] { return !reaping; });   // (the frees in flight, done first)
    pass_waiting = false;
    const VkResult r = vmaBeginDefragmentationPass(vma, compact_ctx, &compact_pass);
    if (r != VK_INCOMPLETE) {   // (VK_SUCCESS: nothing left to move; or an error. The reaper, held for it, goes on)
        compact_over(freed_bytes, freed_blocks);
        rk.unlock();
        reap_cv.notify_one();
        return false;
    }
    compact_in_pass = true;
    for (uint32_t i = 0; i < compact_pass.moveCount; i++) moves.push_back({compact_pass.pMoves[i].srcAllocation});
    return true;
}
bool image_compact_bind(size_t i, VkImage image) {
    return compact_in_pass && i < compact_pass.moveCount &&
           vmaBindImageMemory(vma, compact_pass.pMoves[i].dstTmpAllocation, image) == VK_SUCCESS;
}
void image_compact_ignore(size_t i) {
    if (compact_in_pass && i < compact_pass.moveCount)
        compact_pass.pMoves[i].operation = VMA_DEFRAGMENTATION_MOVE_OPERATION_IGNORE;
}
bool image_compact_pass_end(uint64_t* freed_bytes, uint32_t* freed_blocks) {
    if (!compact_ctx || !compact_in_pass) return false;
    bool more;
    {
        std::lock_guard rk(reap_mu);   // (the pass ended before the reaper frees again)
        compact_in_pass = false;
        more = vmaEndDefragmentationPass(vma, compact_ctx, &compact_pass) == VK_INCOMPLETE;
    }
    reap_cv.notify_one();
    return more || compact_over(freed_bytes, freed_blocks);
}

// (mem_account.h) what every image made here takes, by its allocation: the textures', the render targets', the upscalers', the
// scratch ones. vk_texture.cpp takes the ones it knows off it, and the rest is the budget line's "other images". Counted apart
// by where the memory is, [0] a device-local heap and [1] system memory: the last resort below puts an image there when VRAM is full
static std::atomic<uint64_t> image_bytes[2]{};
// (longshot) the user data of the allocations made in the render targets' blocks: allocation_fit_info tells them by it. VMA never
// makes memory of their own there (their pool's block size is set), so another target may be bound to one (pool_take_memory)
char target_blocks_tag;
/// Whether an image may be in the targets' blocks: their memory type among those it can use, which VMA does not check for a pool
/// (not known: as before, yes). From the requirements create asked for already, where it did (need)
bool target_pool_takes(const VkImageCreateInfo& ci, ImageNeed* need) {
    VkMemoryRequirements asked{};
    const VkMemoryRequirements* mr = need ? need->get() : image_requirements(ci, &asked) ? &asked : nullptr;
    return !mr || (mr->memoryTypeBits >> target_image_pool_type & 1);
}
bool create_image(const VkImageCreateInfo& ci, VkImage& image, VmaAllocation& allocation, bool dedicated, bool target, bool textures,
                  ImageNeed* need) {
    const auto made = [&] {
        return image_bytes[allocation_in_vram(allocation) ? 0 : 1].fetch_add(allocation_size(allocation), std::memory_order_relaxed), true;
    };
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    // (in VRAM or not at all: an image VMA puts in system memory when VRAM is full is read over PCIe every frame,
    // and takes the RAM the game and everything else on the machine need)
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ai.priority = memory_priority::image(memory_tiers(), target, textures);   // (a memory object of its own; a pool's block has its pool's)
    if (dev.memory_budget) ai.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    if (dedicated) {   // (a memory object of its own, which freeing gives back whole: a pool's block is kept by VMA when it empties)
        VmaAllocationCreateInfo dai = ai;
        dai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        if (vmaCreateImage(vma, &ci, &dai, &image, &allocation, nullptr) == VK_SUCCESS) return made();
    }
    ImageNeed own_need{&ci};   // (the size class's, where the caller asked nothing)
    if (VmaPool pool = textures && textures_pool() ? textures_pool_for(ci, need ? need : &own_need)
                       : target && target_images_pool() ? target_images_pool() : images_pool()) {
        VmaAllocationCreateInfo pai = ai;
        pai.pool = pool;
        pai.usage = VMA_MEMORY_USAGE_UNKNOWN;
        if (pool == target_image_pool) pai.pUserData = &target_blocks_tag;
        // (the images' pool's blocks the 8 MB ones: what the pool, then the memory object of its own an image bigger than them
        // gets, cost, each timed right after its call)
        const bool small = pool == image_pool_if_made() && image_pool_small && !dedicated;
        const auto ms_since = [](std::chrono::steady_clock::time_point t) {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        };
        double pool_ms = 0;
        bool tried_pool = false, pool_ok = false;
        if (pool != target_image_pool || target_pool_takes(ci, need)) {
            // (the clock is read only for the 8 MB pool, the one whose refusal is told)
            const auto t0 = small ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            pool_ok = vmaCreateImage(vma, &ci, &pai, &image, &allocation, nullptr) == VK_SUCCESS;
            if (small) pool_ms = ms_since(t0);
            tried_pool = true;
        }
        if (pool_ok) return made();
        if (small) {   // (bigger than its 8 MB blocks: one of its own, not in a 64 MB block of VMA's)
            VmaAllocationCreateInfo dai = ai;
            dai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            const auto t1 = std::chrono::steady_clock::now();
            const bool own_ok = vmaCreateImage(vma, &ci, &dai, &image, &allocation, nullptr) == VK_SUCCESS;
            const double own_ms = ms_since(t1);
            // (a vkAllocateMemory each, ~170 ms on AMD's driver for 128 MB ones: the first 16 told, then the 32nd, 64th..., failed
            // or not. The size is the one made, or, refused, the one the image asked for. The count is process-wide: in a long session a
            // resize burst can land past 16, where only the powers of two are told)
            static std::atomic<int> own{0};
            if (const int k = ++own; k <= 16 || !(k & (k - 1))) {
                VkMemoryRequirements asked{};
                const VkMemoryRequirements* mr = need ? need->get() : image_requirements(ci, &asked) ? &asked : nullptr;
                const double mb = own_ok ? allocation_size(allocation) / 1048576.0 : mr ? mr->size / 1048576.0 : -1.0;
                logf("vk: a %ux%u image (format %d, %s%.2f MB) not taken by the images' pool (8 MB blocks): the pool %s in %.1f ms, "
                     "a memory object of its own %s in %.1f ms (%d so far)", ci.extent.width, ci.extent.height, (int)ci.format,
                     mb < 0 ? "size unknown, " : own_ok ? "" : "asked ", mb < 0 ? 0.0 : mb, tried_pool ? "refused it" : "not tried",
                     pool_ms, own_ok ? "made" : "refused", own_ms, k);
            }
            if (own_ok) return made();
        }
    }
    if (vmaCreateImage(vma, &ci, &ai, &image, &allocation, nullptr) == VK_SUCCESS) return made();
    if (ai.flags & VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT) {
        static std::atomic<int> told_budget{0};
        if (told_budget++ < 10) logf("vk: image over budget, retrying without WITHIN_BUDGET");
        VmaAllocationCreateInfo vai = ai;
        vai.flags &= ~VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        if (vmaCreateImage(vma, &ci, &vai, &image, &allocation, nullptr) == VK_SUCCESS) return made();
    }
    // (longshot) VRAM is full (a 4 GB card at a high resolution, #96): an image left unmade is a black screen, so it goes
    // to system memory instead, slow but drawn
    VmaAllocationCreateInfo sai{};
    sai.usage = VMA_MEMORY_USAGE_AUTO;
    sai.priority = ai.priority;
    if (vmaCreateImage(vma, &ci, &sai, &image, &allocation, nullptr) != VK_SUCCESS) return false;
    static std::atomic<int> told{0};
    if (told++ < 4) logf("vk: VRAM full: a %ux%u image (format %d) in system memory", ci.extent.width, ci.extent.height, (int)ci.format);
    return made();
}
void destroy_image(VkImage image, VmaAllocation allocation) {
    image_bytes[allocation_in_vram(allocation) ? 0 : 1].fetch_sub(allocation_size(allocation), std::memory_order_relaxed);
    vmaDestroyImage(vma, image, allocation);
}

// ---- (longshot) Images destroyed on a thread of their own (destroy_image_later): on NVIDIA's Windows driver a vmaDestroyImage
// is a kernel call of a millisecond and more, and texture_frame made them on the render thread, many in one present when the
// camera turned (Project ReLink measured 2.4 ms of each frame over 25 ms there, against 0.1 ms of the others: 31689010,
// 5224e821). The views, the buffer and the memory objects that go with an image go with it. VMA is thread-safe here (no
// externally synchronized flag, vma_init); an image here is one nothing can use again (texture_frame: its last recorded
// use has finished). The pool's compaction frees nothing while a pass is open (image_compact_pass): the reaper waits for
// it, and a pass waits for the frees in flight. RX_VK_REAPER=0: destroyed where they were, as before.
// What the queue holds is bounded: past reap_cap() (an 8th of the driver's VRAM allowance, 128 MB to 1 GB: a safety net above an
// arrival's burst, 444 images and 255 MB and more on a 10 GB card) an image handed over is destroyed where it was, as before;
// near the allowance the arbiter (mem_account.h, the pool "reaper") has the queue freed at once on its thread (reap_now). A pass open holds the queue as main's dead list held its images then. A line every 10 s
// says what went and the queue's most (gpu/vk/tests/memory/image_reaper.cpp runs this against stubs) ----
namespace {
struct Reaped {
    VkImage image;
    VmaAllocation allocation;
    std::vector<VkImageView> views;
    VkBuffer buffer;
    VmaAllocation buffer_alloc;
    std::vector<VkDeviceMemory> memory;
    uint64_t image_bytes = 0, buffer_bytes = 0;   // (allocation_size, at the hand-over)
    int ledger = 0, buffer_ledger = 0;            // (0: VRAM, 1: system memory: mem_account.h's Ledger)
    // (by ledger, what its free gives back to the driver: its dedicated allocations' bytes. A share of a block leaves the block
    // with VMA, and the sparse chunks' sizes are not known here: 0, so the arbiter goes on asking the other pools)
    uint64_t returns[2]{};
    uint64_t ring = UINT64_MAX;   // (write-position rec::ring_mark at retirement/hand-over: RetiredCompleted)
    /// Something of it in that ledger: its image, its buffer, or (VRAM) a sparse texture's chunks
    bool in(int l) const { return (image_bytes && ledger == l) || (buffer_bytes && buffer_ledger == l) || (l == 0 && !memory.empty()); }
};
std::deque<Reaped> reap_queue;   // (under reap_mu)
// (under reap_mu: what the queue and the frees in flight hold, by ledger; the queue's most since the last line; what went)
uint64_t reap_image_bytes[2]{}, reap_buffer_bytes[2]{};
uint64_t reap_peak_bytes = 0, reap_peak_count = 0, reaped_n = 0, reaped_bytes = 0, reaped_in_place = 0;
uint64_t reap_held() { return reap_image_bytes[0] + reap_image_bytes[1] + reap_buffer_bytes[0] + reap_buffer_bytes[1]; }
void reap(Reaped& r) {   // (destroy_image and destroy_buffer: their counts, mem_account.h, go down with them)
    rec::RetiredCompleted retired(r.ring);
    for (VkImageView v : r.views) vkDestroyImageView(dev.device, v, nullptr);
    if (r.image) destroy_image(r.image, r.allocation);
    if (r.buffer) destroy_buffer(r.buffer, r.buffer_alloc);
    for (VkDeviceMemory m : r.memory) vkFreeMemory(dev.device, m, nullptr);
}
void reaped_one(const Reaped& r, bool in_place, bool queued = true) {   // (under reap_mu, once its free is done)
    if (queued) reap_image_bytes[r.ledger] -= r.image_bytes, reap_buffer_bytes[r.buffer_ledger] -= r.buffer_bytes;
    reaped_n++, reaped_bytes += r.image_bytes + r.buffer_bytes, reaped_in_place += in_place;
}
/// (under reap_mu) the reaper's line, at most every 10 s and only when something went
void reap_tell(std::chrono::steady_clock::time_point now) {
    static std::chrono::steady_clock::time_point told_at = now;
    if (now - told_at < std::chrono::seconds(10) || !reaped_n) return;
    told_at = now;
    logf("vk: reaper: %llu images (%llu MB) destroyed in 10 s, %llu of them where they were handed over (its cap or VRAM "
         "pressure); the queue at most %llu (%llu MB)", (unsigned long long)reaped_n, (unsigned long long)(reaped_bytes >> 20),
         (unsigned long long)reaped_in_place, (unsigned long long)reap_peak_count, (unsigned long long)(reap_peak_bytes >> 20));
    reaped_n = reaped_bytes = reaped_in_place = 0;
    reap_peak_count = reap_queue.size(), reap_peak_bytes = reap_held();
}
void reaper() {
    SetThreadDescription(GetCurrentThread(), L"mkw_vk reaper");
    std::unique_lock lk(reap_mu);
    for (;;) {
        reap_cv.wait(lk, [] { return !reap_queue.empty() && !compact_in_pass && !pass_waiting; });
        Reaped r = std::move(reap_queue.front());
        reap_queue.pop_front();
        // (freed outside the lock, so that the render thread hands more over meanwhile: under it, the lock was held through
        // the whole queue, and destroy_image_later waited for every free before its own, as on the render thread before. A
        // pass that begins waits for this one: reaping, image_compact_pass)
        reaping++;
        lk.unlock();
        reap(r);
        lk.lock();
        reaped_one(r, false);
        reap_tell(std::chrono::steady_clock::now());
        if (!--reaping) reap_done_cv.notify_all();
    }
}
bool reaper_on() {
    static const bool on = [] {
        const bool v = env_on_or("RX_VK_REAPER", 1);   // (longshot_env.h: unset is on)
        if (!v) logf("vk: images destroyed on the render thread, as before (RX_VK_REAPER=0)");
        return v;
    }();
    return on;
}
/// The most the queue holds: an 8th of the driver's VRAM allowance, 128 MB to 1 GB (256 MB when the allowance is unknown)
uint64_t reap_cap() {
    static const uint64_t cap = []() -> uint64_t {
        uint64_t used = 0, allowed = 0;
        if (!vram_usage(&used, &allowed) || !allowed) return 256ull << 20;
        return std::clamp<uint64_t>(allowed / 8, 128ull << 20, 1024ull << 20);
    }();
    return cap;
}
bool reaper_started = false;   // (under reap_mu; false again when no thread could be made)
}  // namespace
void destroy_image_later(VkImage image, VmaAllocation allocation, std::vector<VkImageView> views, VkBuffer buffer,
                         VmaAllocation buffer_alloc, std::vector<VkDeviceMemory> memory, uint64_t ring) {
    Reaped r{image, allocation, std::move(views), buffer, buffer_alloc, std::move(memory)};
    r.ring = (ring != UINT64_MAX) ? ring : rec::ring_mark();
    if (!reaper_on()) {
        reap(r);
        return;
    }
    r.image_bytes = allocation_size(allocation), r.ledger = allocation_in_vram(allocation) ? 0 : 1;
    r.buffer_bytes = buffer_alloc ? allocation_size(buffer_alloc) : 0, r.buffer_ledger = allocation_in_vram(buffer_alloc) ? 0 : 1;
    if (allocation_dedicated(allocation)) r.returns[r.ledger] += r.image_bytes;
    if (allocation_dedicated(buffer_alloc)) r.returns[r.buffer_ledger] += r.buffer_bytes;
    const uint64_t cap = reap_cap();   // (before the lock: the first one asks the driver)
    {
        std::unique_lock lk(reap_mu);
        if (!reaper_started) {
            try {
                thread_stack::thread(reaper).detach();   // (the device lives as long as the process: nothing to join)
            } catch (...) {   // (no thread: destroyed here, as before; the next one tries again)
                lk.unlock();
                reap(r);
                return;
            }
            reaper_started = true;
            logf("vk: images are destroyed on a thread of their own (RX_VK_REAPER=0: on the render thread)");
        }
        // (past the cap: destroyed here, as before, unless a pass is open, when nothing of the pools may be freed: then it waits
        // for the pass's end, as it waited in texture_frame's dead list)
        if (!reap_queue.empty() && reap_held() + r.image_bytes + r.buffer_bytes > cap && !compact_in_pass) {
            reaping++;
            lk.unlock();
            reap(r);
            lk.lock();
            reaped_one(r, true, false);   // (never queued: its bytes were not added)
            if (!--reaping) reap_done_cv.notify_all();
            return;
        }
        reap_image_bytes[r.ledger] += r.image_bytes, reap_buffer_bytes[r.buffer_ledger] += r.buffer_bytes;
        reap_queue.push_back(std::move(r));
        reap_peak_count = std::max<uint64_t>(reap_peak_count, reap_queue.size()), reap_peak_bytes = std::max(reap_peak_bytes, reap_held());
    }
    reap_cv.notify_one();
}
size_t images_to_reap() {
    std::lock_guard lk(reap_mu);   // (the reaper holds it only to take one off the queue)
    return reap_queue.size() + (size_t)reaping;
}
void reaper_bytes(uint64_t images[2], uint64_t buffers[2]) {
    std::lock_guard lk(reap_mu);
    for (int l = 0; l < 2; l++) images[l] = reap_image_bytes[l], buffers[l] = reap_buffer_bytes[l];
}
uint64_t reap_now(uint64_t want, bool vram) {
    std::vector<Reaped> taken;
    uint64_t got = 0;   // (what goes back to the driver: the dedicated allocations' bytes in the ledger asked)
    const int l = vram ? 0 : 1;
    {
        std::lock_guard lk(reap_mu);
        if (compact_in_pass) return 0;   // (nothing of the pools freed inside a pass)
        // (every entry with something in that ledger, until what goes back covers want: the shares of blocks give nothing back
        // the driver counts, so with only those queued all of them go, their space for the next images of the blocks)
        for (auto it = reap_queue.begin(); it != reap_queue.end() && got < want;) {
            if (!it->in(l)) {
                ++it;
                continue;
            }
            got += it->returns[l];
            taken.push_back(std::move(*it));
            it = reap_queue.erase(it);
        }
        reaping += (int)!taken.empty();
    }
    if (taken.empty()) return 0;
    for (Reaped& r : taken) reap(r);
    std::lock_guard lk(reap_mu);
    for (const Reaped& r : taken) reaped_one(r, true);
    if (!--reaping) reap_done_cv.notify_all();
    return got;
}
uint64_t allocation_size(VmaAllocation allocation) {
    VmaAllocationInfo info{};
    if (allocation) vmaGetAllocationInfo(vma, allocation, &info);
    return info.size;
}
bool allocation_dedicated(VmaAllocation allocation) {
    if (!allocation) return false;
    VmaAllocationInfo2 info{};
    vmaGetAllocationInfo2(vma, allocation, &info);
    return info.dedicatedMemory == VK_TRUE;
}
uint64_t images_made_bytes(bool in_vram) { return image_bytes[in_vram ? 0 : 1].load(std::memory_order_relaxed); }
bool allocation_in_vram(VmaAllocation allocation) {
    if (!allocation) return false;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(vma, allocation, &info);
    return info.memoryType < dev.memory.memoryTypeCount &&
           (dev.memory.memoryHeaps[dev.memory.memoryTypes[info.memoryType].heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT);
}
bool system_heap_exists() {
    for (uint32_t h = 0; h < dev.memory.memoryHeapCount; h++)
        if (!(dev.memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) return true;
    return false;
}
// (mem_account.h) and what every buffer made here takes, and every sparse mirror's block: [0] in a device-local heap, [1] in
// system memory. With the images' count these are all the allocator holds for the renderer, so what the budget line leaves
// "unaccounted" is what the allocator never made. The pools take the buffers they know off it; the rest is "other buffers"
static std::atomic<uint64_t> buffer_bytes[2]{};
static void buffer_count(VmaAllocation allocation, bool made) {
    std::atomic<uint64_t>& n = buffer_bytes[allocation_in_vram(allocation) ? 0 : 1];
    if (made) n.fetch_add(allocation_size(allocation), std::memory_order_relaxed);
    else n.fetch_sub(allocation_size(allocation), std::memory_order_relaxed);
}
uint64_t buffers_made_bytes(bool in_vram) { return buffer_bytes[in_vram ? 0 : 1].load(std::memory_order_relaxed); }
bool allocation_fit_info(VmaAllocation allocation, uint64_t* bytes, uint64_t* offset, uint32_t* memory_type, bool* dedicated) {
    if (!allocation) return false;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(vma, allocation, &info);
    *bytes = info.size, *offset = info.offset, *memory_type = info.memoryType;
    *dedicated = info.pUserData != &target_blocks_tag;   // (not known to be a share of the targets' blocks: taken as its own)
    return true;
}
bool image_requirements(const VkImageCreateInfo& ci, VkMemoryRequirements* mr) {
    if (!vkGetDeviceImageMemoryRequirements) return false;
    VkDeviceImageMemoryRequirements in{VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS};
    in.pCreateInfo = &ci;
    VkMemoryDedicatedRequirements own{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 out{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &own};
    vkGetDeviceImageMemoryRequirements(dev.device, &in, &out);
    *mr = out.memoryRequirements;
    return mr->size != 0 && !own.requiresDedicatedAllocation;   // (an image that must have memory of its own: never on another's)
}
uint64_t target_block_bytes() {
    static const uint64_t v =
        device_local_heap_bytes() <= vram_compact::GLOBAL_MIN_GRAPHICS_REQ ? std::min<uint64_t>(image_block(), 16ull << 20) : image_block();
    return v;
}
uint32_t device_local_types() {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < dev.memory.memoryTypeCount && i < 32; i++)
        if (dev.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) mask |= 1u << i;
    return mask;
}
bool create_image_in_class(ImageNeed& need, VkImage& image, VmaAllocation& allocation) {
    image = VK_NULL_HANDLE, allocation = nullptr;
    const VmaPool pool = target_images_pool();
    const VkMemoryRequirements* mr = need.get();
    // (VMA allocates in the pool's memory type whatever the requirements say: one the image cannot use, made as before)
    if (!pool || !mr || !(mr->memoryTypeBits >> target_image_pool_type & 1)) return false;
    const uint64_t cls = target_pool::class_bytes(mr->size, target_block_bytes());
    if (!cls) return false;
    // (the class's size, and an alignment any image of it may ask: what the next image on this allocation will need)
    VkMemoryRequirements cr = *mr;
    cr.size = cls, cr.alignment = std::max<VkDeviceSize>(mr->alignment, target_pool::kClassAlign);
    VmaAllocationCreateInfo ai{};
    ai.pool = pool;
    ai.pUserData = &target_blocks_tag;
    // (a render target's, as create_image gives one: VMA takes the pool's own for a pool's block, this one stands where it does not)
    ai.priority = memory_priority::image(memory_tiers(), true, false);
    if (dev.memory_budget) ai.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    if (vmaAllocateMemory(vma, &cr, &ai, &allocation, nullptr) != VK_SUCCESS) return allocation = nullptr, false;
    if (vmaCreateAliasingImage(vma, allocation, need.ci, &image) != VK_SUCCESS) {
        vmaFreeMemory(vma, allocation);
        image = VK_NULL_HANDLE, allocation = nullptr;
        return false;
    }
    image_bytes[allocation_in_vram(allocation) ? 0 : 1].fetch_add(allocation_size(allocation), std::memory_order_relaxed);
    return true;
}
bool create_aliasing_image(const VkImageCreateInfo& ci, VmaAllocation allocation, VkImage& image) {
    image = VK_NULL_HANDLE;
    return vmaCreateAliasingImage(vma, allocation, &ci, &image) == VK_SUCCESS;
}
// (longshot, #1879) RX_VK_BUFFER_BUDGET=0: a host-visible buffer made where VMA prefers it whatever its heap's budget, as before
static bool buffer_budget_on() {
    static const bool on = [] {
        const bool v = env_on_or("RX_VK_BUFFER_BUDGET", 1);   // (longshot_env.h: unset is on)
        if (!v) logf("vk: host-visible buffers made where VMA prefers them whatever their heap's budget, as before (RX_VK_BUFFER_BUDGET=0)");
        return v;
    }();
    return on;
}
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible, VkBuffer& buffer,
                   VmaAllocation& allocation, void** mapped, bool dedicated, uint64_t min_align) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.priority = memory_tiers().rest;
    if (host_visible) ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (dedicated) ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    VmaAllocationInfo info{};
    // (longshot, #1879) a host-visible buffer first where its heap's budget has room: asked to stay within the budgets, VMA takes
    // the next memory type the buffer can use when the heap of the one it prefers is full. Not asked, it put a host-visible buffer
    // the GPU reads (the staging arenas: STORAGE, for the ASTC decoder) in DEVICE_LOCAL | HOST_VISIBLE whatever that heap held. On
    // a Legion Go (Radeon 780M, 8 GB UMA, no resizable BAR) that heap is the carve-out's 256 MB window, of which AMD's Windows
    // driver allows 243 MB; a save load's or an area's staging took it to 252-277 MB while VRAM as a whole stood at 1.9 of 7.8 GB,
    // and the driver refused every submit after (VK_ERROR_OUT_OF_DEVICE_MEMORY): a black screen, the sound going on. Now such an
    // arena goes to system memory, which the GPU reads as well (the same RAM on an APU). Where no heap has room, made as before
    // (#1477 CS-1: an address that must be a multiple of min_align — the fallback records, whose packed4 vectors promise
    // Aligned 16 from the base up. VMA 3.3.0 takes the request per buffer: vmaCreateBufferWithAlignment raises the
    // requirements' alignment before allocating (the documented answer, and its docs warn default pools away from it).
    // It aligns where the buffer sits inside a block: the block's own base is Vulkan's, not VMA's, which is why
    // vk_draw.cpp still checks the address and rejects a crooked base. A pool carrying the alignment through
    // pMemoryAllocateNext was tried and dropped: the allocator already prepends its own device-address flags then
    // (vma_init's flag), so the chain repeats a structure type, and static init would race the parallel replay)
    VkResult made = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (host_visible && dev.memory_budget && buffer_budget_on()) {
        VmaAllocationCreateInfo within = ai;
        within.flags |= VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        made = vmaCreateBuffer(vma, &bi, &within, &buffer, &allocation, &info);
    }
    if (made != VK_SUCCESS) {
        made = min_align ? vmaCreateBufferWithAlignment(vma, &bi, &ai, min_align, &buffer, &allocation, &info)
                         : vmaCreateBuffer(vma, &bi, &ai, &buffer, &allocation, &info);
    }
    if (made != VK_SUCCESS) return false;
    buffer_count(allocation, true);
    if (mapped) *mapped = info.pMappedData;
    return true;
}
/// A buffer in cached host memory, mapped: written on one thread, read back on the CPU too (the captures: the game's
/// threads copy pages into it, the replay reads texture pages out of it and the GPU copies the rest from it)
bool create_buffer_cached(uint64_t size, VkBufferUsageFlags usage, VkBuffer& buffer, VmaAllocation& allocation,
                          void** mapped, bool dedicated, bool require_coherent_cached) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    ai.priority = memory_tiers().rest;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (dedicated) ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;   // (its own memory object: no part of a 64 MB block left unused)
    if (require_coherent_cached) {
        ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (dev.memory_budget && buffer_budget_on()) ai.flags |= VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    }
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(vma, &bi, &ai, &buffer, &allocation, &info) != VK_SUCCESS) return false;
    if (mapped && !info.pMappedData) {
        vmaDestroyBuffer(vma, buffer, allocation);
        buffer = VK_NULL_HANDLE;
        allocation = nullptr;
        *mapped = nullptr;
        return false;
    }
    buffer_count(allocation, true);
    if (mapped) *mapped = info.pMappedData;
    return true;
}
// (longshot, RX_VK_CAP_ARENA_MB) The capture arena: host-cached memory for the captures' buffers made once, in blocks of a pool
// each (one block, never more), each block kept mapped for good by a small allocation pinned in it and its pages touched once.
// A capture's buffer is then a buffer bound inside a block (VMA's suballocation: its own allocation and offset, flushed and
// read as any other), made and destroyed with no memory object made or freed, nothing mapped or unmapped and no page
// faulted in: on Linux every one of those takes the process's one VM reservation, which the captures' copies faulted against
// (vk_memory.cpp, cap_buf_get)
namespace {
struct CapArena {
    VmaPool pool = VK_NULL_HANDLE;
    VmaAllocation pin = nullptr;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t block = 0;
    bool gone = false;   // (given back under memory pressure, cap_arena_give_back: no buffer is made in it again)
};
std::vector<CapArena> cap_arenas;   // (made once, before cap_arena_ready; then only a block's gone, under cap_arena_mu)
std::atomic<bool> cap_arena_ready{false};
std::mutex cap_arena_mu;   // (a leaf: a buffer made in a block, a buffer's block looked up, a block given back)
}  // namespace
bool cap_arena_make(uint64_t block, int blocks, VkBufferUsageFlags usage, const std::atomic<bool>* stop, double* touch_ms) {
    *touch_ms = 0;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = block;
    bi.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    ai.priority = memory_tiers().rest;   // (RX_VK_MEMORY_PRIORITY: as the capture buffers made one by one, create_buffer_cached)
    uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForBufferInfo(vma, &bi, &ai, &type) != VK_SUCCESS) return false;
    std::vector<CapArena> made;
    for (int i = 0; i < blocks && !stop->load(); i++) {
        CapArena a;
        a.block = block;
        VmaPoolCreateInfo pi{};
        pi.memoryTypeIndex = type;
        pi.blockSize = block;
        pi.minBlockCount = pi.maxBlockCount = 1;   // (its block made now, and never another)
        pi.priority = memory_tiers().rest;
        if (vmaCreatePool(vma, &pi, &a.pool) != VK_SUCCESS) break;
        VkMemoryRequirements pin{};
        pin.size = 64 << 10, pin.alignment = 64 << 10, pin.memoryTypeBits = 1u << type;
        VmaAllocationCreateInfo pa{};
        pa.pool = a.pool;
        pa.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        pa.priority = pi.priority;   // (the block is its pool's, with the pool's priority)
        VmaAllocationInfo info{};
        if (vmaAllocateMemory(vma, &pin, &pa, &a.pin, &info) != VK_SUCCESS || !info.pMappedData) {
            if (a.pin) vmaFreeMemory(vma, a.pin);
            vmaDestroyPool(vma, a.pool);
            break;
        }
        a.memory = info.deviceMemory;
        const auto t0 = std::chrono::steady_clock::now();
        const volatile uint8_t* base = static_cast<const volatile uint8_t*>(info.pMappedData) - info.offset;
        for (uint64_t off = 0; off < block && !stop->load(); off += 4096) (void)base[off];   // (its pages mapped, once)
        *touch_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        made.push_back(a);
    }
    if (made.empty() || stop->load()) return false;   // (at the exit: what was made goes with the process)
    cap_arenas = std::move(made);
    cap_arena_ready.store(true, std::memory_order_release);
    return true;
}
bool cap_arena_buffer(uint64_t size, VkBufferUsageFlags usage, VkBuffer& buffer, VmaAllocation& allocation, void** mapped) {
    if (!cap_arena_ready.load(std::memory_order_acquire)) return false;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    std::lock_guard lk(cap_arena_mu);
    for (const CapArena& a : cap_arenas) {
        if (a.gone || size > a.block) continue;
        VmaAllocationCreateInfo ai{};
        ai.pool = a.pool;
        ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT;   // (room in its block, or none)
        ai.priority = memory_tiers().rest;   // (no memory is made here: its block has the arena's pool's, cap_arena_make)
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(vma, &bi, &ai, &buffer, &allocation, &info) != VK_SUCCESS) continue;
        if (!info.pMappedData) {
            vmaDestroyBuffer(vma, buffer, allocation);
            continue;
        }
        buffer_count(allocation, true);
        *mapped = info.pMappedData;
        return true;
    }
    buffer = VK_NULL_HANDLE, allocation = nullptr;
    return false;
}
bool cap_arena_owns(VmaAllocation allocation) {
    if (!allocation || !cap_arena_ready.load(std::memory_order_acquire)) return false;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(vma, allocation, &info);
    std::lock_guard lk(cap_arena_mu);
    for (const CapArena& a : cap_arenas)
        if (!a.gone && info.deviceMemory == a.memory) return true;
    return false;
}
void cap_arena_usage(uint64_t* bytes, uint64_t* used, int* blocks) {
    *bytes = *used = 0, *blocks = 0;
    if (!cap_arena_ready.load(std::memory_order_acquire)) return;
    std::lock_guard lk(cap_arena_mu);
    for (const CapArena& a : cap_arenas) {
        if (a.gone) continue;
        VmaStatistics s{};
        vmaGetPoolStatistics(vma, a.pool, &s);
        *bytes += s.blockBytes, *used += s.allocationBytes, ++*blocks;
    }
}
/// (longshot, RX_VK_CAP_ARENA_MB) Under memory pressure (texture_frame and vk_memory.cpp cap_buf_free): every block that holds no capture's buffer,
/// only the allocation that pins it, given back, its memory freed; a block still holding one stays until it holds none. A block
/// given back is not made again: the captures past what is left take spares or buffers of their own, as before. The bytes given
/// back
uint64_t cap_arena_give_back() {
    if (!cap_arena_ready.load(std::memory_order_acquire)) return 0;
    std::lock_guard lk(cap_arena_mu);
    uint64_t freed = 0;
    for (CapArena& a : cap_arenas) {
        if (a.gone) continue;
        VmaStatistics s{};
        vmaGetPoolStatistics(vma, a.pool, &s);
        if (s.allocationCount > 1) continue;   // (a capture's buffer in it: the pin and that)
        vmaFreeMemory(vma, a.pin);
        vmaDestroyPool(vma, a.pool);
        a.pin = nullptr, a.pool = VK_NULL_HANDLE, a.gone = true;
        freed += a.block;
    }
    return freed;
}
bool host_cached(VmaAllocation allocation) {
    VkMemoryPropertyFlags f = 0;
    if (allocation) vmaGetAllocationMemoryProperties(vma, allocation, &f);
    return (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
}
bool host_coherent(VmaAllocation allocation) {
    VkMemoryPropertyFlags f = 0;
    if (allocation) vmaGetAllocationMemoryProperties(vma, allocation, &f);
    return (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
}
void flush_mapped(VmaAllocation allocation, uint64_t size) {
    if (size) vmaFlushAllocation(vma, allocation, 0, size);
}
void flush_mapped_range(VmaAllocation allocation, uint64_t offset, uint64_t size) {
    if (size) vmaFlushAllocation(vma, allocation, offset, size);
}
void invalidate_mapped(VmaAllocation allocation, uint64_t size) {
    if (size) vmaInvalidateAllocation(vma, allocation, 0, size);
}
bool flush_mapped_checked(VmaAllocation allocation, uint64_t size) {
    return !size || vmaFlushAllocation(vma, allocation, 0, size) == VK_SUCCESS;
}
bool invalidate_mapped_checked(VmaAllocation allocation, uint64_t size) {
    return !size || vmaInvalidateAllocation(vma, allocation, 0, size) == VK_SUCCESS;
}
void destroy_buffer(VkBuffer buffer, VmaAllocation allocation) {
    if (allocation) buffer_count(allocation, false);
    vmaDestroyBuffer(vma, buffer, allocation);
}
bool create_device_buffer(uint64_t size, VkBufferUsageFlags usage, VkBuffer& buffer, VmaAllocation& allocation, bool dedicated) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ai.priority = memory_tiers().rest;
    if (dev.memory_budget) ai.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    if (dedicated) ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    if (vmaCreateBuffer(vma, &bi, &ai, &buffer, &allocation, nullptr) != VK_SUCCESS) return false;
    buffer_count(allocation, true);
    return true;
}
/// (longshot, RX_VK_MIRROR_SPARSE) A buffer with sparse residency and no memory: its blocks are bound one by one
/// (vk_memory.cpp, sparse_mirror.h). req: its size, block (alignment) and memory types
bool create_sparse_buffer(uint64_t size, VkBufferUsageFlags usage, VkBuffer& buffer, VkMemoryRequirements& req) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(dev.device, &bi, nullptr, &buffer) != VK_SUCCESS) {
        buffer = VK_NULL_HANDLE;
        return false;
    }
    vkGetBufferMemoryRequirements(dev.device, buffer, &req);
    return true;
}
// (longshot, RX_VK_SPARSE_BLOCK_MB) The sparse mirrors' blocks in blocks of their own, 8 MB. Each is 64 KB of device memory taken
// and given back as the pools heat and cool (Hyrule Field at 1080p: 14,000 of them, 0.9-1 GB, 4,136 given back in a minute), in
// VMA's default blocks of 32 or 64 MB beside the whole mirrors, the shadows and the staging buffers. What was given back left
// holes in blocks that stayed (0.19-0.33 GB free in 55-100 ranges, no block empty: VMA gives a block back only when none of its
// allocations is left); in blocks of their own 8 MB wide, more of them empty and are given back (0.16 GB free, 8 MB blocks;
// 0.11 GB, 4 MB blocks) and the default blocks hold little free (0.01 GB). 0 puts them in the default blocks as before
// (its value: 0, or 1 to 256 MB, the whole text a number; anything else is logged and the measured 8 kept)
static int sparse_block_mb(const char* e) {
    if (!e || !*e) return 8;
    int mb = -1;
    const char* end = e + std::strlen(e);
    const auto [at, error] = std::from_chars(e, end, mb);
    if (error == std::errc{} && at == end && mb >= 0 && mb <= 256) return mb;
    logf("vk: RX_VK_SPARSE_BLOCK_MB=%s is not 0 or 1 to 256 (MB): 8", e);
    return 8;
}
static VmaPool sparse_blocks_pool(const VkMemoryRequirements& req) {
    static std::once_flag once;
    std::call_once(once, [&] {
        const int mb = sparse_block_mb(getenv("RX_VK_SPARSE_BLOCK_MB"));
        if (!mb) return;
        VmaAllocationCreateInfo ai{};   // (only to find the memory type)
        ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        ai.priority = memory_tiers().rest;
        VmaPoolCreateInfo pi{};
        pi.blockSize = (uint64_t)mb << 20;
        pi.priority = memory_tiers().rest;
        if (vmaFindMemoryTypeIndex(vma, req.memoryTypeBits, &ai, &pi.memoryTypeIndex) == VK_SUCCESS &&
            vmaCreatePool(vma, &pi, &sparse_pool) == VK_SUCCESS)
            sparse_pool_type = pi.memoryTypeIndex;
        else
            sparse_pool = VK_NULL_HANDLE;
        logf("vk: the sparse mirrors' blocks from a pool of %d MB blocks (memory type %u)%s", mb, pi.memoryTypeIndex,
             sparse_pool ? "" : ": not made, VMA's blocks");
    });
    // (a buffer of another memory type than the pool's: VMA does not check it)
    return sparse_pool && (req.memoryTypeBits >> sparse_pool_type & 1) ? sparse_pool : VK_NULL_HANDLE;
}
/// One block of device memory for a sparse buffer (req's alignment and memory types), from VMA's blocks: counted in its
/// budget as the rest of the device's memory is. A mirror's page comes from the sparse mirrors' pool (sparse_blocks_pool); a
/// write-back shadow's from VMA's default blocks, as before: it lives as long as its write-back, not as a pool's heat
bool alloc_sparse_block(const VkMemoryRequirements& req, VmaAllocation& allocation, VkDeviceMemory& memory, uint64_t& offset,
                        SparseBlock use) {
    VkMemoryRequirements r = req;
    r.size = req.alignment;
    VmaAllocationCreateInfo ai{};
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ai.priority = memory_tiers().rest;
    if (dev.memory_budget) ai.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
    ai.pool = use == SparseBlock::mirror ? sparse_blocks_pool(req) : VK_NULL_HANDLE;
    VmaAllocationInfo info{};
    VkResult res = vmaAllocateMemory(vma, &r, &ai, &allocation, &info);
    // (no room in the pool's blocks and the driver refused a new 8 MB one: VMA's own blocks may still hold a hole. VMA 3.3.0 makes
    // a pool's block of a set size whatever the budget, WITHIN_BUDGET or not; main's pages, in the default blocks, went past it
    // too, each a 64 KB memory object of its own once the blocks were full)
    if (res != VK_SUCCESS && ai.pool) {
        ai.pool = VK_NULL_HANDLE;
        res = vmaAllocateMemory(vma, &r, &ai, &allocation, &info);
        if (res == VK_SUCCESS) sparse_pool_refused.fetch_add(1, std::memory_order_relaxed);
    }
    if (res != VK_SUCCESS) {
        allocation = nullptr;
        return false;
    }
    buffer_count(allocation, true);
    memory = info.deviceMemory;
    offset = info.offset;
    return true;
}
void free_sparse_block(VmaAllocation allocation) {
    if (allocation) buffer_count(allocation, false), vmaFreeMemory(vma, allocation);
}
void destroy_sparse_buffer(VkBuffer buffer) {   // (its blocks' memory is the caller's to free, after)
    if (buffer) vkDestroyBuffer(dev.device, buffer, nullptr);
}
/// (every heap: what VMA has in blocks and allocations there, what the process uses of it, its budget; one line)
/// The image pools: their blocks, the images in them, and the free ranges between them (every 600 presents, with the heaps)
void vma_log_image_blocks() {
    for (VmaPool pool : {image_pool_if_made(), target_image_pool, texture_pool}) {
        if (!pool) continue;
        VmaDetailedStatistics d{};
        vmaCalculatePoolStatistics(vma, pool, &d);
        logf("vk: image blocks%s: %u blocks %llu MB, %u images %llu MB; %u free ranges, the largest %llu MB",
             pool == target_image_pool ? " (render targets)" : pool == texture_pool ? " (textures, compacted)" : "", d.statistics.blockCount,
             (unsigned long long)(d.statistics.blockBytes >> 20), d.statistics.allocationCount,
             (unsigned long long)(d.statistics.allocationBytes >> 20), d.unusedRangeCount,
             (unsigned long long)(d.unusedRangeSizeMax >> 20));
    }
    // (the sparse mirrors' pool holds 64 KB pages, not images; and the pages the driver refused it a new block for, made in VMA's own blocks then)
    if (sparse_pool) {
        VmaDetailedStatistics d{};
        vmaCalculatePoolStatistics(vma, sparse_pool, &d);
        logf("vk: sparse mirror blocks: %u blocks %llu MB, %u pages %llu MB; %u free ranges, the largest %llu MB; %u pages refused, "
             "in VMA's blocks",
             d.statistics.blockCount, (unsigned long long)(d.statistics.blockBytes >> 20), d.statistics.allocationCount,
             (unsigned long long)(d.statistics.allocationBytes >> 20), d.unusedRangeCount,
             (unsigned long long)(d.unusedRangeSizeMax >> 20), sparse_pool_refused.load(std::memory_order_relaxed));
    }
}
/// The free space in VMA's blocks a texture or a whole buffer can take: block_free (vram_usage's, every block's) less the sparse
/// mirrors' pool's, which only their 64 KB pages take
uint64_t reusable_block_free(uint64_t block_free) {
    // (and the images' pool's, when the sampled textures have a pool of their own: only the scratch images, DLSS's and the frame
    // interpolation's take it. With the textures made in it, RX_VK_COMPACT=0, its free space is theirs too)
    VmaPool only_others[2] = {sparse_pool, texture_pool ? image_pool_if_made() : VK_NULL_HANDLE};
    for (VmaPool pool : only_others) {
        if (!pool) continue;
        VmaStatistics s{};
        vmaGetPoolStatistics(vma, pool, &s);
        block_free -= std::min(block_free, s.blockBytes - std::min(s.blockBytes, s.allocationBytes));
    }
    return block_free;
}
/// What VMA's default blocks hold (the buffers and the images no pool takes), by device-local memory type: read from its default
/// block vectors themselves, with no pool's blocks and no allocation of a memory object of its own in it
void vma_log_default_blocks() {
    for (uint32_t t = 0; t < dev.memory.memoryTypeCount; t++) {
        if (!(dev.memory.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) || !vma->m_pBlockVectors[t]) continue;
        VmaDetailedStatistics d;
        VmaClearDetailedStatistics(d);
        vma->m_pBlockVectors[t]->AddDetailedStatistics(d);
        if (!d.statistics.blockCount) continue;
        logf("vk: default blocks (memory type %u): %u blocks %llu MB, %u allocations %llu MB; %llu MB free in %u ranges", t,
             d.statistics.blockCount, (unsigned long long)(d.statistics.blockBytes >> 20), d.statistics.allocationCount,
             (unsigned long long)(d.statistics.allocationBytes >> 20),
             (unsigned long long)((d.statistics.blockBytes - std::min(d.statistics.blockBytes, d.statistics.allocationBytes)) >> 20),
             d.unusedRangeCount);
    }
}
void vma_log_heaps() {
    VmaBudget b[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(vma, b);
    char line[1024];
    int n = snprintf(line, sizeof line, "vk: memory heaps:");
    for (uint32_t h = 0; h < dev.memory.memoryHeapCount && n < 900; h++)
        n += snprintf(line + n, sizeof line - n, " heap %u%s: %u blocks %llu MB, %u allocations %llu MB; used %llu of %llu MB;", h,
                      (dev.memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " (device)" : " (system)",
                      b[h].statistics.blockCount, (unsigned long long)(b[h].statistics.blockBytes >> 20),
                      b[h].statistics.allocationCount, (unsigned long long)(b[h].statistics.allocationBytes >> 20),
                      (unsigned long long)(b[h].usage >> 20), (unsigned long long)(b[h].budget >> 20));
    logf("%s", line);
    vma_log_default_blocks();
}
#if defined(__APPLE__)
// ---- (longshot, macOS) Unified memory: the GPU's memory is the Mac's RAM, and the driver's allowance (Metal's
// recommendedMaxWorkingSetSize, 53 GB of a 64 GB Mac) does not know what else holds it. vram_usage answers unified_budget.h's
// allowance instead, so every rule that gives memory back near the allowance (the textures' budget, the render targets' pool, the
// compaction) goes by it; a "vk: unified memory" line says what it is and what holds the GPU's memory, as it moves.
// RX_VK_UNIFIED_BUDGET=0: the driver's allowance, as before ----
static_assert(unified_budget::kHeapDeviceLocal == VK_MEMORY_HEAP_DEVICE_LOCAL_BIT &&
                  unified_budget::kDeviceLocal == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT &&
                  unified_budget::kHostVisible == VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT &&
                  unified_budget::kHostCoherent == VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
              "unified_budget.h's flags are Vulkan's");
namespace {
bool unified_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_UNIFIED_BUDGET");
        return unified_budget::unified(dev.memory) && !(e && env_value_off(e));
    }();
    return on;
}
int64_t unified_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::mutex unified_mu;
SystemMemory unified_sys;                  // (unified_mu: the system's memory, read at most every kReadMs)
unified_budget::Gate unified_read_gate;    // (unified_mu)
bool unified_lined = false;                // (unified_mu: the line's last numbers)
uint64_t unified_line_allowed = 0, unified_line_used = 0;
int64_t unified_line_at = 0;
std::atomic<uint64_t> unified_used{0}, unified_allowed{0};   // (the last answer: unified_memory_short)

/// The allowance on unified memory for `used` of the device-local heaps and the driver's `driver`; blocks: VMA's own there
uint64_t unified_allowance(uint64_t used, uint64_t driver, uint64_t blocks) {
    if (!unified_on()) return driver;
    std::lock_guard lk(unified_mu);
    const int64_t now = unified_now_ms();
    if (unified_read_gate.take(now, unified_budget::kReadMs)) unified_sys = system_memory_read();
    unified_budget::Inputs in;
    in.driver = driver, in.used = used, in.known = unified_sys.known;
    in.physical = unified_sys.physical_mb << 20, in.footprint = unified_sys.footprint_mb << 20;
    in.available = unified_sys.available_mb << 20;
    const unified_budget::Budget a = unified_budget::compute(in);
    unified_used.store(used, std::memory_order_relaxed), unified_allowed.store(a.allowed, std::memory_order_relaxed);
    if (unified_budget::line_due(!unified_lined, a.allowed, used, unified_line_allowed, unified_line_used, now - unified_line_at)) {
        unified_lined = true, unified_line_allowed = a.allowed, unified_line_used = used, unified_line_at = now;
        constexpr uint64_t M = 20;
        if (!in.known)
            logf("vk: unified memory: the GPU's memory allowed %llu MB, the driver's allowance (the system's memory unread); in use "
                 "%llu MB: the renderer's blocks %llu MB, the rest (Metal's and MoltenVK's own) %llu MB",
                 (unsigned long long)(a.allowed >> M), (unsigned long long)(used >> M), (unsigned long long)(blocks >> M),
                 (unsigned long long)((used - std::min(used, blocks)) >> M));
        else
            logf("vk: unified memory: the GPU's memory allowed %llu MB (the driver allows %llu; RAM %llu less this process's CPU "
                 "memory %llu and %llu for the rest of the Mac: %llu; %llu in use and %llu available less %llu kept available: %llu); "
                 "in use %llu MB: the renderer's blocks %llu MB, the rest (Metal's and MoltenVK's own: pipelines, descriptor and "
                 "command memory, imported guest memory) %llu MB; this process %llu MB, pressure %s, swap %llu of %llu MB%s "
                 "(RX_VK_UNIFIED_BUDGET=0: the driver's allowance)",
                 (unsigned long long)(a.allowed >> M), (unsigned long long)(driver >> M), (unsigned long long)(in.physical >> M),
                 (unsigned long long)(a.cpu >> M), (unsigned long long)(a.reserve >> M), (unsigned long long)(a.by_ram >> M),
                 (unsigned long long)(used >> M), (unsigned long long)(in.available >> M), (unsigned long long)(a.headroom >> M),
                 (unsigned long long)(a.by_free >> M), (unsigned long long)(used >> M), (unsigned long long)(blocks >> M),
                 (unsigned long long)((used - std::min(used, blocks)) >> M), (unsigned long long)unified_sys.footprint_mb,
                 system_memory_level_name(unified_sys.level), (unsigned long long)unified_sys.swap_used_mb,
                 (unsigned long long)unified_sys.swap_total_mb,
                 unified_budget::short_of(used, a.allowed) ? "; short: textures, spare capture buffers and idle staging given back" : "");
    }
    return a.allowed;
}
}  // namespace
#endif

bool vram_usage(uint64_t* used, uint64_t* budget, uint64_t* block_free) {
    VmaBudget b[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(vma, b);
    uint64_t u = 0, t = 0, f = 0;
#if defined(__APPLE__)
    uint64_t blocks = 0;   // (VMA's own blocks there: the renderer's part of the count, for the unified memory line)
#endif
    for (uint32_t h = 0; h < dev.memory.memoryHeapCount; h++)
        if (dev.memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            u += b[h].usage, t += std::min<uint64_t>(b[h].budget, test_vram_bytes(dev.memory.memoryHeaps[h].size));   // (RX_VK_TEST_VRAM_MB: a smaller card allows no more than it has)
            // (the free space in VMA's blocks: the driver counts it as the process's, new allocations take it first)
            f += b[h].statistics.blockBytes - std::min(b[h].statistics.blockBytes, b[h].statistics.allocationBytes);
#if defined(__APPLE__)
            blocks += b[h].statistics.blockBytes;
#endif
        }
#if defined(__APPLE__)
    t = unified_allowance(u, t, blocks);   // (longshot, macOS: on unified memory, unified_budget.h's; elsewhere the driver's)
#endif
    // (a test: RX_VK_TEST_ALLOWED_MB=<n> reports what the driver allows as at most n MB, so a 16 GB card plays the eviction and
    // keep-rendered paths an 8 GB card takes when its VRAM fills)
    static const uint64_t test_allowed = getenv("RX_VK_TEST_ALLOWED_MB") ? (uint64_t)atoi(getenv("RX_VK_TEST_ALLOWED_MB")) << 20 : 0;
    if (test_allowed && t > test_allowed) t = test_allowed;
    // (and RX_VK_TEST_ALLOWED_FILE=<file>: the same bound read from that file's number of MB, looked at again once a second, so
    // a run can shrink the allowance in play, as Windows does when another program takes VRAM. A missing file or 0 leaves the
    // driver's)
    static const char* test_file = getenv("RX_VK_TEST_ALLOWED_FILE");
    if (test_file) {
        static std::atomic<uint64_t> file_allowed{0};
        static std::atomic<int64_t> read_at{0};
        const int64_t now = (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count();
        if (now - read_at.load(std::memory_order_relaxed) >= 1000) {
            read_at.store(now, std::memory_order_relaxed);
            uint64_t mb = 0;
            if (FILE* fp = fopen(test_file, "r")) {
                unsigned long long v = 0;
                if (fscanf(fp, "%llu", &v) == 1) mb = v;
                fclose(fp);
            }
            if ((mb << 20) != file_allowed.load(std::memory_order_relaxed))
                logf("vk: test allowance (RX_VK_TEST_ALLOWED_FILE): %llu MB%s", (unsigned long long)mb, mb ? "" : " (the driver's)");
            file_allowed.store(mb << 20, std::memory_order_relaxed);
        }
        const uint64_t fa = file_allowed.load(std::memory_order_relaxed);
        if (fa && t > fa) t = fa;
    }
    // (and RX_VK_TEST_ALLOWED_FOLLOW=1: an allowance the count is past is reported as the count, as AMD's Windows driver does,
    // so the rule below can be seen at work on any card)
    static const bool test_follow = env_on("RX_VK_TEST_ALLOWED_FOLLOW");
    if (test_follow && (test_allowed || test_file) && t && u > t) t = u;
    // (longshot) an allowance the driver gives as the count itself is past: AMD's Windows driver, once a process is over what it
    // allows, reports the allowance as what the process uses (5940 of 5940 MB, the allowance rising with the count). Taken as it
    // is, the count is within it: room in the blocks keeps the 97% squeeze waiting and the hold's line rises with the count, while
    // the driver pages: frames of seconds. vram_compact::past_allowance makes it a tenth under the count, so every rule sees the
    // count past it and gives back until the driver reports an allowance over the count again
    {
        const uint64_t was = t;
        t = vram_compact::past_allowance(u, t);
        static std::atomic<int> told{0};
        if (t != was && told.fetch_add(1, std::memory_order_relaxed) < 8)
            logf("vk: the driver's allowance is the count itself (%llu MB used of %llu): past it, taken as %llu MB",
                 (unsigned long long)(u >> 20), (unsigned long long)(was >> 20), (unsigned long long)(t >> 20));
    }
    *used = u, *budget = t;
    if (block_free) *block_free = f;
    return t != 0;
}

/// The system-memory heaps the GPU reaches: what the process uses there (the imported guest memory too: pinned by the
/// driver) and what the driver allows it, asked now (a new frame index makes VMA ask the driver again); false when unknown
namespace {
std::atomic<uint32_t> budget_frame{0};   // (VMA's frame index: a new one makes it ask the driver for the budgets again)
}
bool vram_usage_now(uint64_t* used, uint64_t* budget) {
    vmaSetCurrentFrameIndex(vma, ++budget_frame);
    return vram_usage(used, budget) && dev.memory_budget;
}
#if defined(__APPLE__)
bool unified_memory_short() {
    return unified_on() && unified_budget::short_of(unified_used.load(std::memory_order_relaxed), unified_allowed.load(std::memory_order_relaxed));
}
void unified_memory_watch() {
    if (!unified_on()) return;
    {
        static std::mutex mu;
        static unified_budget::Gate gate;
        std::lock_guard lk(mu);
        if (!gate.take(unified_now_ms(), unified_budget::kWatchMs)) return;
    }
    uint64_t used = 0, allowed = 0;
    vram_usage_now(&used, &allowed);   // (the driver asked again: the allowance, its answer kept, and the line when it is due)
}
#endif
bool system_heap_usage(uint64_t* used, uint64_t* budget) {
    vmaSetCurrentFrameIndex(vma, ++budget_frame);
    VmaBudget b[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(vma, b);
    uint64_t u = 0, t = 0;
    for (uint32_t h = 0; h < dev.memory.memoryHeapCount; h++)
        if (!(dev.memory.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) u += b[h].usage, t += b[h].budget;
    *used = u, *budget = t;
    return dev.memory_budget && t != 0;
}

} // namespace mkwvk
