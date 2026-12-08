"""The sparse mirrors' blocks are made in a pool of 8 MB blocks of their own, not in VMA's default blocks.

A sparse mirror (RX_VK_MIRROR_SPARSE) is 64 KB blocks of device memory bound where a game pool is and given back as it
cools: 14,000 of them (1 GB) in Hyrule Field, 4,136 given back in a minute. Made in the default blocks (32 MB on a card of 8 GB
or less, 64 above) beside the whole mirrors, the shadows and the staging buffers, each one given back left a hole in a block
that stayed, as VMA gives a block back only when none of its allocations is left: 0.19-0.33 GB of free space in 55-100 ranges
there, with 6 GB of VRAM simulated at 1920x1080 (the driver's count of the process: 85-86 % of what it allows). In blocks of
their own 8 MB wide the default blocks hold 0.01 GB free and the pool 0.16 GB.

This compiles the real alloc_sparse_block(), sparse_blocks_pool(), sparse_block_mb() and reusable_block_free() of
gpu/vk/vk_vma.cpp against a stand-in allocator and checks which pool each block is asked from (a write-back shadow's never
the pool's; a page the driver refuses the pool a new block for asked again of VMA's default blocks), RX_VK_SPARSE_BLOCK_MB's values (a malformed
one keeps 8), and that the pool's free space is not room the 97% squeeze waits for (vram_compact::room_in_blocks). No GPU or
game.

python -I -B tests/test_sparse_blocks_pool.py [--cxx g++] [--source /path/to/source/tree]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


FIXTURE = r'''
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <system_error>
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
VmaPool sparse_pool{};
uint32_t sparse_pool_type = UINT32_MAX;
std::atomic<uint32_t> sparse_pool_refused{};
@FUNCTIONS@
VkMemoryRequirements req_of_test() { return {65536, 65536, 1u << 5 | 1u}; }
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s: %s\n", argv[1], #x); return 1; } } while (0)
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const char* c = argv[1];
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
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        CHECK(pool_calls == 1 && pools[0].info.blockSize == 8ull << 20 && allocations[0].pool == &pools[0]);
        CHECK(size_logged == 1);
        std::printf("PASS sparse blocks: RX_VK_SPARSE_BLOCK_MB=%s\n", c);
        return 0;
    }
    // (a write-back shadow's page: in VMA's default blocks, the pool not even made for it)
    if (!std::strcmp(c, "shadow")) {
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::shadow));
        CHECK(made == 1 && allocations[0].pool == nullptr && pool_calls == 0);
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::shadow));
        CHECK(made == 3 && allocations[1].pool == &pools[0] && allocations[2].pool == nullptr && pool_calls == 1);
        std::printf("PASS sparse blocks: %s\n", c);
        return 0;
    }
    // (the room in VMA's blocks that lets the 97% squeeze wait: not the sparse pool's free space, which no texture takes. A 6 GB
    // allowance wants 768 MB; 800 MB free in all, 200 of it the sparse pool's, is 600 a texture can take: squeezed)
    if (!std::strcmp(c, "reusable")) {
        const uint64_t allowed = 6144ull << 20, used = 5980ull << 20, block_free = 800ull << 20;
        CHECK(reusable_block_free(block_free) == block_free);   // (no pool made yet)
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        pool_block_bytes = 256ull << 20, pool_allocation_bytes = 56ull << 20;
        CHECK(vram_compact::room_in_blocks(used, allowed, block_free, false));
        CHECK(reusable_block_free(block_free) == 600ull << 20);
        CHECK(!vram_compact::room_in_blocks(used, allowed, reusable_block_free(block_free), false));
        pool_block_bytes = 1024ull << 20, pool_allocation_bytes = 0;   // (more free there than counted in all: none left, not a wrap)
        CHECK(reusable_block_free(block_free) == 0);
        std::printf("PASS sparse blocks: %s\n", c);
        return 0;
    }
    // (the pool made, the driver refusing it a new block: the page asked again of VMA's default blocks, which may still hold room)
    if (!std::strcmp(c, "full-pool")) {
        full_pool = true;
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        CHECK(alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        CHECK(pool_calls == 1 && alloc_calls == 2 && made == 1 && a == &allocations[0] && allocations[0].pool == nullptr);
        CHECK(allocations[0].size == 65536 && m == (VkDeviceMemory)&a);
        CHECK(sparse_pool_refused == 1 && allocations[0].flags == VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT);   // (the budget asked again)
        // (refused there too: no memory, and not counted as a page made in VMA's blocks)
        full_all = true;
        CHECK(!alloc_sparse_block(req_of_test(), a, m, off, SparseBlock::mirror));
        CHECK(a == nullptr && alloc_calls == 4 && made == 1 && sparse_pool_refused == 1);
        std::printf("PASS sparse blocks: %s\n", c);
        return 0;
    }
    const VkMemoryRequirements req{65536, 65536, 1u << 5 | 1u};
    const VkMemoryRequirements elsewhere{65536, 65536, 1u << 2};
    for (int i = 0; i < 3; i++) {
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        CHECK(alloc_sparse_block(req, a, m, off, SparseBlock::mirror));
    }
    const bool in_pool = std::strcmp(c, "off") && std::strcmp(c, "failed-pool");
    // (the blocks are 64 KB of the request, from the pool when there is one: one pool made for all of them, not one a block)
    CHECK(made == 3 && pool_calls == (std::strcmp(c, "off") ? 1 : 0));
    for (int i = 0; i < 3; i++) CHECK(allocations[i].pool == (in_pool ? &pools[0] : nullptr) && allocations[i].size == 65536);
    if (in_pool) {
        CHECK(pools[0].info.blockSize == (std::strcmp(c, "sized") ? 8ull << 20 : 4ull << 20));
        CHECK(pools[0].info.memoryTypeIndex == 5 && pools[0].info.minBlockCount == 0);
        // (the priority VMA's own blocks get: no pool left at its zero, the lowest)
        CHECK(pools[0].info.priority == memory_tiers().rest);
        // (a buffer that cannot use the pool's memory type is not given its blocks)
        VmaAllocation a{};
        VkDeviceMemory m{};
        uint64_t off{};
        CHECK(alloc_sparse_block(elsewhere, a, m, off, SparseBlock::mirror));
        CHECK(allocations[3].pool == nullptr && pool_calls == 1);
    }
    std::printf("PASS sparse blocks: %s\n", c);
}
'''


def compile_fixture(source, cxx, tmp):
    vma = (source / "gpu/vk/vk_vma.cpp").read_text(encoding="utf-8")
    functions = []
    for marker in ("static int sparse_block_mb(", "static VmaPool sparse_blocks_pool(", "bool alloc_sparse_block(",
                   "uint64_t reusable_block_free("):
        if marker in vma:
            functions.append(block(vma, marker))
    fixture = tmp / "sparse.cpp"
    fixture.write_text(FIXTURE.replace("@FUNCTIONS@", "\n".join(functions)), encoding="utf-8")
    exe = tmp / "sparse"
    subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(source / "gpu/vk"),
                    str(fixture), "-o", str(exe)], check=True)
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "g++", help="C++ compiler (default: $CXX, else g++)")
    parser.add_argument("--source", type=Path, default=ROOT, help="source tree whose alloc_sparse_block is tested")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="sparse-blocks-") as tmp:
        exe = compile_fixture(args.source.resolve(), args.cxx, Path(tmp))
        cases = ("default", "off", "sized", "failed-pool", "full-pool", "shadow", "reusable", "abc", "-3", "100000", "4MB")
        failures = sum(subprocess.run([str(exe), case]).returncode != 0 for case in cases)
        if failures:
            raise SystemExit(f"{failures} sparse block cases failed")


if __name__ == "__main__":
    main()
