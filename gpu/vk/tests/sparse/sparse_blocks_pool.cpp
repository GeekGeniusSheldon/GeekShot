// The sparse mirrors' blocks in a pool of 8 MB blocks of their own (vk_vma.cpp alloc_sparse_block and its pool, cut, on a
// stand-in allocator): a shadow's never there, a refused page asked again of VMA's blocks, RX_VK_SPARSE_BLOCK_MB, the room.
#include "std_all.h"
#include <charconv>
#include <system_error>
#include "self_run.h"
#include "memory_priority.h"
#include "vram_compact.h"
constexpr int VK_SUCCESS = 0, VK_ERROR_OUT_OF_DEVICE_MEMORY = -2;
constexpr uint32_t VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT = 1, VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT = 2;
#define VK_NULL_HANDLE nullptr
using VkResult = int;
using VkDeviceSize = uint64_t;
using VkDeviceMemory = void*;
struct VkMemoryRequirements { VkDeviceSize size, alignment; uint32_t memoryTypeBits; };
struct VmaAllocationCreateInfo { uint32_t flags{}, requiredFlags{}; float priority{}; struct Pool* pool{}; };
struct VmaPoolCreateInfo { uint32_t memoryTypeIndex{}; uint64_t blockSize{}; size_t minBlockCount{}; float priority{}; };
struct Pool { VmaPoolCreateInfo info; };
using VmaPool = Pool*;
struct Allocation { VmaPool pool; uint64_t size; uint32_t flags; };
using VmaAllocation = Allocation*;
struct VmaAllocationInfo { VkDeviceMemory deviceMemory{}; uint64_t offset{}; };
struct VmaStatistics { uint32_t blockCount{}, allocationCount{}; uint64_t blockBytes{}, allocationBytes{}; };
enum class SparseBlock { mirror, shadow };
uint64_t pool_block_bytes, pool_allocation_bytes;   // (what the stand-in's sparse pool holds)
void vmaGetPoolStatistics(int, VmaPool, VmaStatistics* s) { s->blockBytes = pool_block_bytes, s->allocationBytes = pool_allocation_bytes; }
struct { bool memory_budget = true; } dev;
int vma, pool_calls, find_calls, alloc_calls, size_logged;
bool fail_pool, full_pool, full_all;   // (full_pool: the pool made, but the driver refuses it a new 8 MB block: its pages refused)
Pool pools[4]{};
Allocation allocations[64]{};
int made;
const char* block_env;
const char* test_getenv(const char* name) { return !std::strcmp(name, "RX_VK_SPARSE_BLOCK_MB") ? block_env : nullptr; }
#define getenv test_getenv
void logf(const char* f, ...) { size_logged += std::strstr(f, "RX_VK_SPARSE_BLOCK_MB") != nullptr; }
const memory_priority::Tiers& memory_tiers() { static const memory_priority::Tiers t{}; return t; }
// (the memory types the stand-in driver has: 5, for a request that allows it; else the first one of the request's bits)
int vmaFindMemoryTypeIndex(int, uint32_t bits, const VmaAllocationCreateInfo* info, uint32_t* type) {
    find_calls++;
    if (!(info->requiredFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) || !bits) return -1;
    *type = bits >> 5 & 1 ? 5 : 0;
    return VK_SUCCESS;
}
int vmaCreatePool(int, const VmaPoolCreateInfo* info, VmaPool* pool) {
    pool_calls++;
    if (fail_pool) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    pools[0].info = *info;
    *pool = &pools[0];
    return VK_SUCCESS;
}
int vmaAllocateMemory(int, const VkMemoryRequirements* r, const VmaAllocationCreateInfo* ai, VmaAllocation* out, VmaAllocationInfo* info) {
    alloc_calls++;
    if ((full_pool && ai->pool) || full_all) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    allocations[made] = {ai->pool, r->size, ai->flags};
    *out = &allocations[made++];
    info->deviceMemory = out, info->offset = 0;
    return VK_SUCCESS;
}
void buffer_count(VmaAllocation, bool) {}
VmaPool sparse_pool{}, texture_pool{}, utility_pool{};   // (the textures' pool when they have one, the images' pool when made)
VmaPool image_pool_if_made() { return utility_pool; }
uint32_t sparse_pool_type = UINT32_MAX;
std::atomic<uint32_t> sparse_pool_refused{};
#include "cut/sparse_blocks_pool.inc"
VkMemoryRequirements req_of_test() { return {65536, 65536, 1u << 5 | 1u}; }
#define REQ(x) do { if (!(x)) { std::printf("FAIL %s: %s\n", c, #x); return 1; } } while (0)
static int run_case(const char* c) {
    if (!std::strcmp(c, "off")) block_env = "0";
    if (!std::strcmp(c, "sized")) block_env = "4";
    fail_pool = !std::strcmp(c, "failed-pool");
    // (a value that is not 0 or 1 to 256 MB: logged, and the measured 8 MB kept; not atoi's 0 (off), -3 or 100000 MB blocks)
    for (const char* bad : {"abc", "-3", "100000", "4MB"}) {
        if (std::strcmp(c, bad)) continue;
        block_env = bad;
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        REQ(pool_calls == 1 && pools[0].info.blockSize == 8ull << 20 && allocations[0].pool == &pools[0]);
        REQ(size_logged == 1);
                return 0;
    }
    // (a write-back shadow's page: in VMA's default blocks, the pool not even made for it)
    if (!std::strcmp(c, "shadow")) {
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::shadow));
        REQ(made == 1 && allocations[0].pool == nullptr && pool_calls == 0);
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::shadow));
        REQ(made == 3 && allocations[1].pool == &pools[0] && allocations[2].pool == nullptr && pool_calls == 1);
        return 0;
    }
    // (the room in VMA's blocks that lets the 97% squeeze wait: not the sparse pool's free space, which no texture takes. A 6 GB
    // allowance wants 768 MB; 800 MB free in all, 200 of it the sparse pool's, is 600 a texture can take: squeezed)
    if (!std::strcmp(c, "reusable")) {
        const uint64_t allowed = 6144ull << 20, used = 5980ull << 20, block_free = 800ull << 20;
        REQ(reusable_block_free(block_free) == block_free);   // (no pool made yet)
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        pool_block_bytes = 256ull << 20, pool_allocation_bytes = 56ull << 20;
        REQ(vram_compact::room_in_blocks(used, allowed, block_free, false));
        REQ(reusable_block_free(block_free) == 600ull << 20);
        REQ(!vram_compact::room_in_blocks(used, allowed, reusable_block_free(block_free), false));
        pool_block_bytes = 1024ull << 20, pool_allocation_bytes = 0;   // (more free there than counted in all: none left, not a wrap)
        REQ(reusable_block_free(block_free) == 0);
        // (the images' pool: its free space is left out of the textures' only when they have a pool of their own; with the textures
        // made in it, RX_VK_COMPACT=0, it stays counted)
        pool_block_bytes = 256ull << 20, pool_allocation_bytes = 56ull << 20;   // (200 MB free in the sparse pool)
        Pool utility{};
        utility_pool = &utility;
        REQ(reusable_block_free(block_free) == 600ull << 20);   // (no texture pool: the utility pool's is not taken off, same stand-in numbers)
        Pool textures{};
        texture_pool = &textures;
        REQ(reusable_block_free(block_free) == 400ull << 20);   // (taken off twice: the stand-in gives both pools the same statistics)
        REQ(!vram_compact::room_in_blocks(used, allowed, reusable_block_free(block_free), false));
        texture_pool = nullptr;
        REQ(reusable_block_free(block_free) == 600ull << 20);
        // (the eviction line, an 8th of the allowance, 768 MB: 1000 MB free in all, the sparse pool's 200 off is 800, room; the
        // utility pool's 200 off as well, once the textures have a pool of their own, is 600, none: the squeeze goes on)
        const uint64_t wide = 1000ull << 20;
        utility_pool = nullptr;
        REQ(vram_compact::room_in_blocks(used, allowed, reusable_block_free(wide), false));
        utility_pool = &utility;
        REQ(vram_compact::room_in_blocks(used, allowed, reusable_block_free(wide), false));   // (no texture pool: still room)
        texture_pool = &textures;
        REQ(reusable_block_free(wide) == 600ull << 20);
        REQ(!vram_compact::room_in_blocks(used, allowed, reusable_block_free(wide), false));
        texture_pool = nullptr;
        return 0;
    }
    // (the pool made, the driver refusing it a new block: the page asked again of VMA's default blocks, which may still hold room)
    if (!std::strcmp(c, "full-pool")) {
        full_pool = true;
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        REQ(pool_calls == 1 && alloc_calls == 2 && made == 1 && a == &allocations[0] && allocations[0].pool == nullptr);
        REQ(allocations[0].size == 65536 && m == (VkDeviceMemory)&a);
        REQ(sparse_pool_refused == 1 && allocations[0].flags == VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT);   // (the budget asked again)
        // (refused there too: no memory, and not counted as a page made in VMA's blocks)
        full_all = true;
        REQ(!alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        REQ(a == nullptr && alloc_calls == 4 && made == 1 && sparse_pool_refused == 1);
        return 0;
    }
    const VkMemoryRequirements req{65536, 65536, 1u << 5 | 1u};
    const VkMemoryRequirements elsewhere{65536, 65536, 1u << 2};
    for (int i = 0; i < 3; i++) {
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(req, a, m, off, SparseBlock::mirror));
    }
    const bool in_pool = std::strcmp(c, "off") && std::strcmp(c, "failed-pool");
    // (the blocks are 64 KB of the request, from the pool when there is one: one pool made for all of them, not one a block)
    REQ(made == 3 && pool_calls == (std::strcmp(c, "off") ? 1 : 0));
    for (int i = 0; i < 3; i++) REQ(allocations[i].pool == (in_pool ? &pools[0] : nullptr) && allocations[i].size == 65536);
    if (in_pool) {
        REQ(pools[0].info.blockSize == (std::strcmp(c, "sized") ? 8ull << 20 : 4ull << 20));
        REQ(pools[0].info.memoryTypeIndex == 5 && pools[0].info.minBlockCount == 0);
        // (the priority VMA's own blocks get: no pool left at its zero, the lowest)
        REQ(pools[0].info.priority == memory_tiers().rest);
        // (a buffer that cannot use the pool's memory type is not given its blocks)
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        REQ(alloc_sparse_block(elsewhere, a, m, off, SparseBlock::mirror));
        REQ(allocations[3].pool == nullptr && pool_calls == 1);
    }
    return 0;
}

TEST_CASE("the sparse blocks' pool: which pool a block is asked from, RX_VK_SPARSE_BLOCK_MB, the squeeze's room") {
    for (const char* c : {"default", "off", "sized", "failed-pool", "full-pool", "shadow", "reusable", "abc", "-3", "100000", "4MB"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
