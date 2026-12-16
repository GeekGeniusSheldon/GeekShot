// (longshot, IndirectQuads) Quads, which Vulkan has no topology for, drawn as two triangles each. This header holds the triangles a
// quad becomes, shared by every path that makes them (vk_draw.cpp draw(): a direct draw's indices made in the stream; quad_rewrite:
// an indirect draw's records and triangles made on the GPU by shaders/quad_draws.comp) and what the CPU decides for the GPU path, all
// tested on the CPU by tests/quad_draws_test.cpp (which runs the shader's own code, shaders/quad_draws_record.glsl).
//
// The two triangles of quad q (corners c0..c3, the vertices 4q..4q+3 of the draw or the indices at those positions) are
// {c0, c1, c2} and {c0, c2, c3}: the split along c0-c2 LS has always drawn. Flat-interpolated inputs take the provoking vertex's
// values. LS's pipelines provoke the last vertex of a triangle where the device has VK_EXT_provoking_vertex (NVN's and OpenGL's
// convention, vk_draw.cpp build_graphics), so the two triangles provoke c2 and c3. A device without the extension provokes the
// first vertex: MoltenVK 1.4.2 offers it only with Metal's private API (MVKDevice.mm:3579), so the Mac's triangles provoked c0 and
// c0. There (Apple only) each triangle is rotated, which keeps its winding and its edges, so that its first vertex is the corner
// the other devices' last one is: {c2, c0, c1} and {c3, c0, c2}. The same triangles, the same corners provoking, on every platform.
// (OpenGL's own rule for a quad, the fourth vertex for both halves under the last-vertex convention, is not what any LS path
// draws: EXT_provoking_vertex Table 2.12. That would move the split to c1-c3 everywhere: not done here.)
#pragma once

#include <cstdint>

#include "count_draws.h"   // (count_draws::Window: a storage binding at the alignment)

namespace quad_draws {

/// A quad's six corners, two triangles, where the pipeline provokes the last vertex of each
constexpr uint32_t kLastVertex[6] = {0, 1, 2, 0, 2, 3};
/// The same two triangles, each rotated so that its first vertex is the corner kLastVertex's triangle provokes with its last
constexpr uint32_t kFirstVertex[6] = {2, 0, 1, 3, 0, 2};

/// Whether the triangles are rotated: on Apple (the Mac's drivers), where the device provokes the first vertex. Elsewhere a device
/// without the extension keeps the triangles LS has always drawn there
constexpr bool rotated(bool apple, bool provokes_last) { return apple && !provokes_last; }

/// The six corners for this device
constexpr const uint32_t* corners(bool rotate) { return rotate ? kFirstVertex : kLastVertex; }

/// The provoking corner of triangle t (0 or 1) of a quad drawn with these corners, where the pipeline provokes the first vertex
/// (first) or the last
constexpr uint32_t provoking(const uint32_t* c, uint32_t t, bool first) { return c[3 * t + (first ? 0 : 2)]; }

/// The triangles of `quads` quads into out, 6 a quad: corner k of quad q is v(4q + k), the vertex (first + 4q + k) or the index at
/// that position. What a direct draw's stream gets
template <class V>
void triangles(uint32_t quads, const uint32_t* c, V&& v, uint32_t* out) {
    for (uint32_t q = 0; q < quads; q++)
        for (uint32_t k = 0; k < 6; k++) out[6 * (uint64_t)q + k] = v(4 * q + c[k]);
}

// ---- An indirect quad draw (vk_draw.cpp quad_rewrite), with or without a count, on every driver: quad_draws.comp rewrites its
// records on the GPU into indexed triangle-list records, maxDrawCount of them, which one vkCmdDrawIndexedIndirect draws: record i with
// draw index i, its instances and first instance the game's, and (indexed) its vertex offset. Records past the count the GPU reads
// are written all zero and never read, as in the count draw (count_draws_record.glsl's rule); without a count every record is.
//  - Not indexed {vertexCount V, instanceCount, firstVertex, firstInstance}: {6 floor(V / 4), instanceCount, 0, firstVertex,
//    firstInstance} over the device's pattern, a static index buffer whose quad q is 4q + corner(k): the vertex index is pattern +
//    vertexOffset = firstVertex + 4q + corner(k), a direct draw's. (BaseVertex reads firstVertex, as Vulkan's and NVN's non-indexed
//    draws give it; the direct quad path gives 0.) The pattern holds the quads the draw's per-vertex streams can address (their
//    bytes over their stride), grown on demand; a record asking more draws nothing and is counted on the GPU, and the most such a
//    record asked grows the pattern for the draws after.
//  - Indexed {n, instanceCount, f, vertexOffset, firstInstance}: its triangles are made from its indices. Quad j of the record reads
//    positions f + 4j .. + 3, which are quad (f >> 2) + j of phase f & 3 (positions 4q + phase .. + 3). Records of one phase share
//    that phase's triangles, so a draw needs one slot of triangles a phase it uses, at most min(maxDrawCount, 4), each of 6 ceil(K / 4)
//    indices for the K positions of the index extent the draw may read (vk_draw.cpp index_extent): the bound the CPU knows. Mode 1
//    notes each phase's quads [lo, hi) with atomics; mode 2 writes the records ({6 quads, instanceCount, the slot's first index +
//    6 (f >> 2), vertexOffset, firstInstance}) and each expansion dispatch's size; mode 3 (vkCmdDispatchIndirect) makes the quads of
//    those spans only. Quads past the extent (not all four positions in it) are not drawn and are counted on the GPU. 8-bit indices
//    become 16-bit triangles, 16- and 32-bit ones 32-bit triangles, as the direct path's: no index value becomes another type's
//    all-ones (Metal restarts there whatever Vulkan says).
//  - Primitive restart is not applied to quads, on either path: a triangle list never restarts (vk_draw.cpp dynamic_state), and
//    the direct path makes its triangles from the indices as they are. NVN's restart for quads is LS's list-restart gap, not here.
// The pattern's and the triangles' corners are corners(): the direct path's triangles, index for index.

/// quad_draws.comp's push constants, word for word
struct Push {
    uint32_t mode;           // kPlainRecords, kIndexedSpans, kIndexedRecords, kExpand
    uint32_t first;          // the chunk's first record (modes 0-2); the piece (mode 3)
    uint32_t n;              // the chunk's records
    uint32_t src_word;       // the chunk's first record's first word in the source binding
    uint32_t stride_words;   // the game's record stride in words
    uint32_t count_word;     // the count's word in the count binding
    uint32_t has_count;      // 0: every record is drawn (no count)
    uint32_t dst_word;       // the chunk's first record's first word in the destination (modes 0, 2); the piece's first triangle's
                             // first word in its slot's window (mode 3)
    uint32_t corners;        // corners(), 2 bits a corner
    uint32_t pattern_quads;  // the quads the pattern holds (mode 0)
    uint32_t positions;      // K: the index extent's positions (modes 1-3)
    uint32_t unit;           // an index's bytes, 1, 2 or 4 (mode 3)
    uint32_t index_byte;     // the piece's first position's byte in its index window (mode 3)
    uint32_t out16;          // 1: the triangles are 16-bit (8-bit indices), 0: 32-bit
    uint32_t slot_entries;   // the indices a slot holds: 6 ceil(K / 4)
    uint32_t slot;           // the slot (mode 3)
    uint32_t slots;          // the slots (mode 2)
    uint32_t piece_quads;    // the quads a piece holds
    uint32_t pieces;         // the pieces (mode 2)
    uint32_t max_groups;     // maxComputeWorkGroupCount[0] (mode 2: an expansion dispatch's x)
    uint32_t state_word;     // the draw's state's first word in the state binding
};
static_assert(sizeof(Push) == 84, "quad_draws.comp's push constant block is 21 words");

enum : uint32_t { kPlainRecords = 0, kIndexedSpans = 1, kIndexedRecords = 2, kExpand = 3 };
constexpr uint32_t kGroup = 64;   // (quad_draws.comp's local_size_x)
/// The bytes a record is read as (VkDrawIndirectCommand, VkDrawIndexedIndirectCommand) and written as (always the indexed one)
constexpr uint32_t record_in(bool indexed) { return indexed ? 20u : 16u; }
constexpr uint32_t kRecordOut = 20;
/// corners(), 2 bits a corner, as the shader reads them
constexpr uint32_t packed(const uint32_t* c) {
    uint32_t p = 0;
    for (uint32_t k = 0; k < 6; k++) p |= c[k] << (2 * k);
    return p;
}
/// The census words the shader counts in (a device-wide buffer the CPU reads for the report and the pattern's growth): records past
/// the pattern, the most quads such a record asked for, records with quads past the index extent, and those quads
enum : uint32_t { kPastPattern = 0, kMostAsked = 1, kPastExtent = 2, kQuadsPastExtent = 3, kCensusWords = 4 };
/// The state's words (in the recording's arena): the phases used (a mask), each phase's first quad, its end, then 3 a dispatch
/// (slot, piece)
constexpr uint32_t kStateHead = 9;
constexpr uint64_t state_words(uint32_t slots, uint32_t pieces) { return kStateHead + 3ull * slots * pieces; }
/// The byte of dispatch (slot, piece)'s arguments from the state's start
constexpr uint64_t args_byte(uint32_t slot, uint32_t piece, uint32_t pieces) {
    return 4ull * (kStateHead + 3ull * ((uint64_t)slot * pieces + piece));
}

/// One dispatch over records: [first, first + n), read through src (a record every stride bytes) and written through dst
struct Chunk {
    uint32_t first = 0, n = 0;
    count_draws::Window src, dst;
};
/// The records [0, max_draws), read `read` bytes each `stride` apart from src_at and written `write` bytes each from dst_at, as
/// dispatches whose bindings fit max_range (maxStorageBufferRange) and whose workgroups fit max_groups (maxComputeWorkGroupCount[0]):
/// count_draws::each_chunk with the bytes read and written apart. False, nothing given: no record fits, or the arguments are not words
template <class F>
bool each_chunk(uint64_t src_at, uint32_t stride, uint32_t max_draws, uint32_t read, uint32_t write, uint64_t dst_at, uint64_t align,
                uint64_t max_range, uint32_t max_groups, F&& f) {
    if (!max_draws || !read || !write || stride < read || (stride & 3) || (src_at & 3) || (read & 3) || (write & 3) || (dst_at & 3) ||
        align < 4 || (align & (align - 1)) || !max_groups)
        return false;
    const uint64_t pad = align - 4;   // (a window's padding below its first byte: every address here is a multiple of 4)
    if (max_range < pad + read || max_range < pad + write) return false;
    const uint64_t by_src = (max_range - pad - read) / stride + 1, by_dst = (max_range - pad - write) / write + 1,
                   by_groups = (uint64_t)max_groups * kGroup;
    uint64_t most = by_src < by_dst ? by_src : by_dst;
    if (by_groups < most) most = by_groups;
    for (uint64_t first = 0; first < max_draws; first += most) {
        const uint64_t left = max_draws - first;
        const uint32_t n = (uint32_t)(left < most ? left : most);
        Chunk c;
        c.first = (uint32_t)first, c.n = n;
        c.src = count_draws::window(src_at + first * stride, (uint64_t)(n - 1) * stride + read, align);
        c.dst = count_draws::window(dst_at + first * write, (uint64_t)n * write, align);
        f(c);
    }
    return true;
}
/// The workgroups of a chunk
constexpr uint32_t groups(const Chunk& c) { return (c.n + kGroup - 1) / kGroup; }

/// An indexed draw's triangles: K positions of its extent, slots of 6 ceil(K / 4) indices, cut into pieces whose index window and
/// slot window each fit a binding and whose quads one dispatch's workgroups hold
struct Expansion {
    uint32_t positions = 0;     // K
    uint32_t quads = 0;         // ceil(K / 4): the quads a slot holds
    uint32_t slots = 0;         // min(maxDrawCount, 4)
    uint32_t slot_entries = 0;  // 6 quads
    uint32_t out_unit = 0;      // the triangles' index bytes: 2 for 8-bit indices, 4 otherwise
    uint32_t piece_quads = 0, pieces = 0;
    uint64_t out_bytes = 0;     // slots x slot_entries x out_unit
};
/// The positions a draw's indices may use: what keeps every slot's indices addressable by a 32-bit firstIndex + indexCount
constexpr uint64_t most_positions(uint32_t slots) { return (0xFFFFFFFFull / (6ull * slots)) * 4; }
/// The plan for an extent of `bytes` of `unit`-byte indices drawn by maxDrawCount `max_draws` records. False: no quad to draw from,
/// or no piece fits a binding
inline bool expansion(uint64_t bytes, uint32_t unit, uint32_t max_draws, uint64_t align, uint64_t max_range, uint32_t max_groups_x,
                      uint32_t max_groups_y, Expansion& e) {
    e = {};
    if (!unit || !max_draws || align < 4 || (align & (align - 1)) || !max_groups_x || !max_groups_y) return false;
    e.slots = max_draws < 4 ? max_draws : 4;
    uint64_t k = bytes / unit;
    if (k > most_positions(e.slots)) k = most_positions(e.slots);
    if (k < 4) return false;
    e.positions = (uint32_t)k;
    e.quads = (uint32_t)((k + 3) / 4);
    e.slot_entries = 6 * e.quads;
    e.out_unit = unit == 1 ? 2 : 4;
    // (a piece's index window: up to align - 1 bytes before its first position, 4 positions a quad and 3 more, rounded up to a word;
    // its slot window: up to align - 4 bytes, then 6 indices a quad)
    const uint64_t by_index = max_range > align + 3ull * unit + 3 ? (max_range - align - 3ull * unit - 3) / (4ull * unit) : 0;
    const uint64_t by_out = max_range > align ? (max_range - align) / (6ull * e.out_unit) : 0;
    // (the workgroups x by y, 64 threads each, saturated: MoltenVK's limits are 2^30 by 2^30, whose product times 64 is past 2^64)
    const uint64_t groups_xy = (uint64_t)max_groups_x * max_groups_y;
    const uint64_t by_groups = groups_xy > UINT64_MAX / kGroup ? UINT64_MAX : groups_xy * kGroup;
    uint64_t pq = e.quads;
    if (by_index < pq) pq = by_index;
    if (by_out < pq) pq = by_out;
    if (by_groups < pq) pq = by_groups;
    if (!pq) return false;
    e.piece_quads = (uint32_t)pq;
    e.pieces = (uint32_t)((e.quads + pq - 1) / pq);
    e.out_bytes = (uint64_t)e.slots * e.slot_entries * e.out_unit;
    return true;
}
/// Piece j's index window: from its first position (`at`: the extent's position 0 in its buffer) to its last quad's last position,
/// inside the extent's `bytes`, rounded up to a word (a buffer's size is a multiple of 4: pools are pages, the arena's buffers MiB)
inline count_draws::Window index_window(const Expansion& e, uint32_t unit, uint64_t at, uint64_t bytes, uint32_t j, uint64_t align) {
    const uint64_t from = 4ull * j * e.piece_quads * unit;
    uint64_t span = (4ull * e.piece_quads + 3) * unit;
    if (span > bytes - from) span = bytes - from;
    count_draws::Window w = count_draws::window(at + from, span, align);
    w.range = (w.range + 3) & ~3ull;
    return w;
}
/// The byte of piece j's first position in its index window
inline uint32_t index_byte(const Expansion& e, uint32_t unit, uint64_t at, uint32_t j, uint64_t align) {
    const uint64_t first = at + 4ull * j * e.piece_quads * unit;
    return (uint32_t)(first - (first & ~(align - 1)));
}
/// Slot s's window for piece j: its quads' triangles in the triangles buffer
inline count_draws::Window out_window(const Expansion& e, uint32_t s, uint32_t j, uint64_t align) {
    const uint64_t first = (uint64_t)s * e.slot_entries + 6ull * j * e.piece_quads;
    uint64_t entries = 6ull * e.piece_quads;
    const uint64_t end = (uint64_t)(s + 1) * e.slot_entries;
    if (entries > end - first) entries = end - first;
    return count_draws::window(first * e.out_unit, entries * e.out_unit, align);
}

/// The pattern's size: the quads a non-indexed draw's per-vertex streams can address (`vertices`: the most any holds; 0, none) or
/// the most a record past the pattern asked for (`asked`), whichever is more, in steps, at most what a 32-bit index count draws
constexpr uint32_t kPatternStep = 1u << 16;
constexpr uint32_t kMostPatternQuads = 0xFFFFFFFFu / 6;
constexpr uint32_t pattern_quads(uint64_t vertices, uint32_t asked) {
    uint64_t q = vertices / 4;
    if (q < asked) q = asked;
    q = (q + kPatternStep - 1) / kPatternStep * kPatternStep;
    if (q < kPatternStep) q = kPatternStep;
    return (uint32_t)(q > kMostPatternQuads ? kMostPatternQuads : q);
}
/// The pattern's indices: quad q's corner k is 4q + c[k]
inline void pattern(uint32_t quads, const uint32_t* c, uint32_t* out) {
    triangles(quads, c, [](uint32_t i) { return i; }, out);
}

}   // namespace quad_draws
