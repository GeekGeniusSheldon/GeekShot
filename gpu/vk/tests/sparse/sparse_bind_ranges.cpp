// The sparse queue submission (vk_memory.cpp sparse_bind_infos, cut) on a fake queue: binds that meet merge, the binds' timeline
// is signalled, and (#1622) RADV never gets an unbind over 8 MiB, each piece in an info of its own, cut on the blocks' edges.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "std_all.h"
#include "check.h"

struct { VkDevice device{}; VkQueue queue{}; std::mutex present_mu; VkDriverId driver_id = VK_DRIVER_ID_MESA_RADV; } dev;
VkDeviceSize sparse_unbind_block = 65536;   // (the mirrors' block, as sparse_fill notes it)
VkSemaphore sparse_tl{};
std::atomic<uint64_t> sparse_tl_value{0};
unsigned st_sparse_binds = 0, flushes = 0, calls = 0;
double st_sparse_bind_ms = 0;
void queue_flush_locked() { ++flushes; }
VkResult vkQueueWaitIdle(VkQueue) { FAIL("the mirrors' binds wait for the queue"); return VK_SUCCESS; }
void logf(const char*, ...) {}
VkResult vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* out) {
    *out = (VkSemaphore)(uintptr_t)1;
    return VK_SUCCESS;
}

constexpr VkDeviceSize page = 65536;
std::vector<std::vector<VkSparseMemoryBind>> expected;
std::vector<uintptr_t> expected_buffers;   // (each info's buffer; empty: the i-th info is buffer i + 1)
bool fail_bind = false;
VkResult vkQueueBindSparse(VkQueue, uint32_t batches, const VkBindSparseInfo* batch, VkFence) {
    ++calls;
    CHECK((flushes == calls && batches == 1 && batch->bufferBindCount == expected.size()));
    CHECK((batch->signalSemaphoreCount == 1 && *batch->pSignalSemaphores == sparse_tl));
    auto* timeline = static_cast<const VkTimelineSemaphoreSubmitInfo*>(batch->pNext);
    CHECK((timeline->signalSemaphoreValueCount == 1 && timeline->pSignalSemaphoreValues[0] == sparse_tl_value+1));
    for (size_t i = 0; i < expected.size(); ++i) {
        const auto& info = batch->pBufferBinds[i];
        CHECK(info.buffer == (VkBuffer)(expected_buffers.empty() ? (uintptr_t)(i+1) : expected_buffers[i]));
        CHECK(info.bindCount == expected[i].size());
        for (size_t j = 0; j < expected[i].size(); ++j) {
            const auto& got = info.pBinds[j];
            const auto& want = expected[i][j];
            CHECK((got.resourceOffset == want.resourceOffset && got.size == want.size && got.memory == want.memory));
            CHECK((got.flags == want.flags && (!want.memory || got.memoryOffset == want.memoryOffset)));
        }
    }
    return fail_bind ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}

#include "cut/sparse_bind_infos.inc"

TEST_CASE("binds that meet merge, the timeline is signalled, RADV's unbinds are cut at 8 MiB on block edges") {
    VkDeviceMemory a = (VkDeviceMemory)(uintptr_t)2, b = (VkDeviceMemory)(uintptr_t)3;
    std::vector<VkSparseMemoryBind> p = {
        {0,page,a,0,0}, {page,page,a,page,0}, {2*page,page,a,4*page,0},
        {3*page,page,b,5*page,0}, {5*page,page,b,6*page,0},
        {6*page,page,{},0,0}, {7*page,page,{},0,0}, {8*page,page,a,0,0},
        {9*page,page,a,page,1}   // Synthetic flag mismatch checks that packing preserves flags.
    };
    std::vector<VkSparseMemoryBind> q = {{0,page,a,2*page,0}, {page,page,a,3*page,0}};
    expected = {
        {{0,2*page,a,0,0}, p[2], p[3], p[4], {6*page,2*page,{},0,0}, p[7], p[8]},
        {{0,2*page,a,2*page,0}}
    };
    std::vector<VkSparseBufferMemoryBindInfo> inputs = {
        {(VkBuffer)(uintptr_t)1, (uint32_t)p.size(), p.data()},
        {(VkBuffer)(uintptr_t)2, (uint32_t)q.size(), q.data()}
    };
    uint64_t signaled = 0;
    CHECK((sparse_bind_infos(inputs,&signaled) && signaled == 1));
    fail_bind = true;
    CHECK((!sparse_bind_infos(inputs,&signaled) && signaled == 0 && sparse_tl_value == 1));
    CHECK((inputs[0].pBinds == p.data() && inputs[0].bindCount == p.size()));
    CHECK((inputs[1].pBinds == q.data() && inputs[1].bindCount == q.size()));
    CHECK((p.front().size == page && q.front().size == page));
    fail_bind = false;
    CHECK((sparse_bind_infos(inputs,&signaled) && signaled == 2 && calls == 3));
    expected = {{p[0]}};
    inputs = {{(VkBuffer)(uintptr_t)1, 1, p.data()}};
    CHECK((sparse_bind_infos(inputs,&signaled) && signaled == 3));
    inputs.clear();
    CHECK((sparse_bind_infos(inputs) && calls == 4));

    // (#1622) Unbinds go in ranges of at most 8 MiB, each piece of a cut one in an info of its own (RADV joins an info's
    // consecutive binds that meet): 160 blocks given back one by one (10 MiB) merge to 8 + 2, a mirror's run of 20 MiB
    // given back in one bind is cut 8 + 8 + 4, a bind with memory stays whole at 16 MiB, and unbinds that do not meet
    // stay in one info
    constexpr VkDeviceSize mib = 1ull << 20;
    std::vector<VkSparseMemoryBind> blocks;
    for (VkDeviceSize at = 0; at < 10 * mib; at += page) blocks.push_back({at, page, {}, 0, 0});
    std::vector<VkSparseMemoryBind> run = {{0, 20 * mib, {}, 0, 0}};
    std::vector<VkSparseMemoryBind> whole = {{0, 16 * mib, a, 0, 0}};
    std::vector<VkSparseMemoryBind> apart = {{0, mib, {}, 0, 0}, {2 * mib, mib, {}, 0, 0}};
    expected = {
        {{0, 8 * mib, {}, 0, 0}}, {{8 * mib, 2 * mib, {}, 0, 0}},
        {{0, 8 * mib, {}, 0, 0}}, {{8 * mib, 8 * mib, {}, 0, 0}}, {{16 * mib, 4 * mib, {}, 0, 0}},
        {whole[0]},
        {apart[0], apart[1]}
    };
    expected_buffers = {1, 1, 2, 2, 2, 3, 4};
    inputs = {
        {(VkBuffer)(uintptr_t)1, (uint32_t)blocks.size(), blocks.data()},
        {(VkBuffer)(uintptr_t)2, (uint32_t)run.size(), run.data()},
        {(VkBuffer)(uintptr_t)3, (uint32_t)whole.size(), whole.data()},
        {(VkBuffer)(uintptr_t)4, (uint32_t)apart.size(), apart.data()}
    };
    CHECK((sparse_bind_infos(inputs, &signaled) && signaled == 4 && calls == 5));
    CHECK((inputs[0].pBinds == blocks.data() && inputs[0].bindCount == blocks.size() && run.front().size == 20 * mib));

    // RADV's only: another driver gets main's ranges, the 160 blocks in one 10 MiB unbind and the 20 MiB run whole
    dev.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    expected = {{{0, 10 * mib, {}, 0, 0}}, {run[0]}, {whole[0]}, {apart[0], apart[1]}};
    expected_buffers = {1, 2, 3, 4};
    CHECK((sparse_bind_infos(inputs, &signaled) && signaled == 5 && calls == 6));

    // A cut falls on a block's edge: with blocks of 3 MiB RADV gets pieces of 6 MiB, with blocks of 16 MiB one block each
    dev.driver_id = VK_DRIVER_ID_MESA_RADV;
    sparse_unbind_block = 3 * mib;
    std::vector<VkSparseMemoryBind> big = {{0, 15 * mib, {}, 0, 0}};
    expected = {{{0, 6 * mib, {}, 0, 0}}, {{6 * mib, 6 * mib, {}, 0, 0}}, {{12 * mib, 3 * mib, {}, 0, 0}}};
    expected_buffers = {5, 5, 5};
    inputs = {{(VkBuffer)(uintptr_t)5, (uint32_t)big.size(), big.data()}};
    CHECK((sparse_bind_infos(inputs, &signaled) && signaled == 6 && calls == 7));
    sparse_unbind_block = 16 * mib;
    std::vector<VkSparseMemoryBind> huge = {{0, 48 * mib, {}, 0, 0}};
    expected = {{{0, 16 * mib, {}, 0, 0}}, {{16 * mib, 16 * mib, {}, 0, 0}}, {{32 * mib, 16 * mib, {}, 0, 0}}};
    inputs = {{(VkBuffer)(uintptr_t)5, (uint32_t)huge.size(), huge.data()}};
    CHECK((sparse_bind_infos(inputs, &signaled) && signaled == 7 && calls == 8));
}
