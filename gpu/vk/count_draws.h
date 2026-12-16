// (longshot, CountDraws) An indirect draw with a count buffer (vkCmdDrawIndirectCount, vkCmdDrawIndexedIndirectCount) on a device
// without the drawIndirectCount feature. MoltenVK 1.4.2 is one: it reports the feature off and its two functions are empty
// (vulkan.mm:2390-2414), so every such draw was dropped without a word. There vk_draw.cpp rewrites the draw's records first: a
// compute pass (shaders/count_draws.comp, outside the render pass, between two full barriers) copies records [0, n) of the game's
// buffer into the recording's arena, n = min(the count the GPU reads, maxDrawCount), and writes all-zero records for [n,
// maxDrawCount). Then a plain vkCmdDraw(Indexed)Indirect draws maxDrawCount records from the arena. A zero record has
// instanceCount 0: it draws nothing. Record i is drawn with draw index i in both forms, and its words (counts, firsts, vertex
// offset, first instance) are the game's own, so the draws are the ones the count draw makes. The records past n are never read,
// as the specification says. Devices with the feature are not touched: the rewrite is asked of drawIndirectCount alone, and on
// macOS only (vk_draw.cpp count_rewrite_on; Windows and Linux give count draws to the driver as before).
// (MeshCountDraws) The same plan and shader serve the mesh fallback's count draws (MultiDrawMeshTasksIndirectCount on a device
// without mesh shaders, where no dispatch takes a count), on every device the fallback draws on: there a record's count word is
// copied and two words of 1 written after it, {count, 1, 1}, a VkDispatchIndirectCommand of the record's task (or mesh)
// workgroups, and {0, 0, 0} at or past the count, a dispatch of nothing (Layout: the words read apart from the record written).
// The count draws' records come out word for word as before (Layout plain: everything read is copied, no ones).
// This header holds what the CPU decides (the dispatches, their bindings and push constants); the shader's own work is
// shaders/count_draws_record.glsl, compiled into the shader and into tests/count_draws_test.cpp.
#pragma once

#include <cstdint>

namespace count_draws {

constexpr uint32_t kGroup = 64;   // (count_draws.comp's local_size_x)

/// count_draws.comp's push constants, word for word
struct Push {
    uint32_t src_word;       // the chunk's first record's first word read in the source binding
    uint32_t stride_words;   // the game's record stride in words
    uint32_t count_word;     // the count's word in the count binding
    uint32_t first;          // the chunk's first record: its draw index
    uint32_t n;              // the chunk's records
    uint32_t copy_words;     // the words copied from a record under the count: 4, 5 (Layout plain), 1 (Layout mesh)
    uint32_t ones;           // the words of 1 written after them under the count (0 at or past it): 0, 2 (Layout mesh)
    uint32_t dst_word;       // the chunk's first record's first word in the destination binding
};
static_assert(sizeof(Push) == 32, "count_draws.comp's push constant block is eight words");

/// The rewrite instead of the driver's count draw: on a device without drawIndirectCount, or (forced, RX_VK_COUNT_REWRITE=1) on one
/// with it, to compare the two there
constexpr bool rewrite(bool draw_indirect_count, bool forced) { return !draw_indirect_count || forced; }

/// The bytes of one record: VkDrawIndirectCommand or VkDrawIndexedIndirectCommand
constexpr uint32_t record_bytes(bool indexed) { return indexed ? 20u : 16u; }

/// What a record is read as and written as: its first copy_words words read (from where the caller's source address points into
/// it) and copied, then `ones` words of 1, a written record of copy_words + ones words
struct Layout {
    uint32_t copy_words = 0, ones = 0;
    constexpr uint32_t read() const { return 4 * copy_words; }             // (the bytes read of a record)
    constexpr uint32_t record() const { return 4 * (copy_words + ones); }   // (the bytes written a record)
};
/// A count draw's records: VkDraw(Indexed)IndirectCommand, copied whole
constexpr Layout plain(bool indexed) { return {record_bytes(indexed) / 4, 0}; }
/// (MeshCountDraws) A mesh count draw's records on the fallback: NVN's count word, then {count, 1, 1}, a VkDispatchIndirectCommand
constexpr Layout mesh() { return {1, 2}; }

/// Whether the records and the count can be read as words: Vulkan's own rule for the count draw (its offset, countBufferOffset and
/// stride are multiples of 4). A draw that breaks it is invalid on every driver
constexpr bool words(uint64_t args_at, uint64_t stride, uint64_t count_at) {
    return (args_at & 3) == 0 && (stride & 3) == 0 && (count_at & 3) == 0;
}

/// A storage buffer binding that holds [at, at + bytes): from `at` rounded down to `align` (minStorageBufferOffsetAlignment, a
/// power of two of at least 4), with the bytes asked for starting at word `word` of it
struct Window {
    uint64_t offset = 0, range = 0;
    uint32_t word = 0;
};
constexpr Window window(uint64_t at, uint64_t bytes, uint64_t align) {
    const uint64_t base = at & ~(align - 1);
    return {base, at - base + bytes, (uint32_t)((at - base) / 4)};
}

/// One dispatch: records [first, first + n), read through src and written through dst
struct Chunk {
    uint32_t first = 0, n = 0;
    Window src, dst;
};

/// The records [0, max_draws), each `stride` bytes apart from src_at in the game's buffer, `read` bytes of each read, and `record`
/// bytes apart from dst_at in the arena, as dispatches whose bindings fit max_range (maxStorageBufferRange) and whose workgroups fit
/// max_groups (maxComputeWorkGroupCount[0]); each is given to f(const Chunk&). One chunk unless a range or the group count says
/// otherwise. False, nothing given: no record fits (a range under align + a record's bytes), a stride under the bytes read, or the
/// arguments are not words
template <class F>
bool each_chunk(uint64_t src_at, uint32_t stride, uint32_t max_draws, uint32_t read, uint32_t record, uint64_t dst_at, uint64_t align,
                uint64_t max_range, uint32_t max_groups, F&& f) {
    if (!max_draws || !read || !record || stride < read || !words(src_at, stride, 0) || (read & 3) || (record & 3) || (dst_at & 3) ||
        align < 4 || (align & (align - 1)) || !max_groups)
        return false;
    // (a window's padding below its first byte is at most align - 4: every address here is a multiple of 4)
    const uint64_t pad = align - 4;
    if (max_range < pad + read || max_range < pad + record) return false;
    // (the bytes past the first record's start left for the others, in each binding)
    const uint64_t src_room = max_range - pad - read, dst_room = max_range - pad - record;
    const uint64_t by_src = src_room / stride + 1, by_dst = dst_room / record + 1, by_groups = (uint64_t)max_groups * kGroup;
    uint64_t most = by_src < by_dst ? by_src : by_dst;
    if (by_groups < most) most = by_groups;
    for (uint64_t first = 0; first < max_draws; first += most) {
        const uint64_t left = max_draws - first;
        const uint32_t n = (uint32_t)(left < most ? left : most);
        Chunk c;
        c.first = (uint32_t)first, c.n = n;
        c.src = window(src_at + first * stride, (uint64_t)(n - 1) * stride + read, align);
        c.dst = window(dst_at + first * record, (uint64_t)n * record, align);
        f(c);
    }
    return true;
}

/// The push constants of one chunk
constexpr Push push(const Chunk& c, uint32_t stride, uint32_t count_word, Layout l) {
    return {c.src.word, stride / 4, count_word, c.first, c.n, l.copy_words, l.ones, c.dst.word};
}

/// The workgroups of one chunk
constexpr uint32_t groups(const Chunk& c) { return (c.n + kGroup - 1) / kGroup; }

}   // namespace count_draws
