// (longshot) SegXfer: a transfer's bytes over a span's pieces (vk_internal.h SpanRef; docs/dev/reference/segmented-binding.md).
//
// A guest range across a segment's cut is bound piece by piece (gpu_span_bind / gpu_span): pieces ascending in guest order,
// adjacent, covering [0, size) of the range exactly, piece i's bytes at its buffer's [offset, offset + size). A copy, fill,
// update or diagnostic read of that range is recorded per piece; a buffer copy between two such ranges per region where either
// side's piece ends. This header holds only that arithmetic, no Vulkan: S is any span type with .count and .at(i) giving a
// piece with .buffer, .offset and .size (SpanRef, or a fixture's). tests/test_seg_xfer.py checks it exhaustively.
//
// split(s, at, n, each)
//   Calls each(i, piece, offset, from, bytes) for the parts of the range's bytes [at, at + n) in each piece i, ascending: offset
//   is where the part starts in piece i's buffer, from where it starts in [at, at + n) (0 for the first part), bytes its length.
//   The parts are adjacent and cover [at, at + n) exactly. False before any call: n 0, or [at, at + n) not inside the pieces.
// regions(a, b, size, out)
//   The regions of a copy of [0, size) from a's pieces to b's, cut wherever either side's piece ends, ascending: out gets
//   {a's piece, b's piece, offset in a's buffer, offset in b's buffer, bytes}. False (out empty): size 0 or past either side.
// groups<C>(a, b, regions, each)
//   Calls each(a_buffer, b_buffer, copies, n) once per distinct (a's buffer, b's buffer) pair, in the order each pair is first
//   met: its regions as C{offset in a, offset in b, bytes} (VkBufferCopy), in ascending order.
// whole<S>(b, gpu, size)
//   A range bound whole (b: BufferRef's buffer, offset and address), as a span S of its one piece: guest gpu, size bytes. For a
//   copy whose other side is across a cut.
// aligned(s, a)
//   Every piece's offset and size is a multiple of a (a power of two), and there is at least one piece.
// block_at(offset, block)
//   The least at >= 0 with (offset + at) a multiple of block (block >= 1): where a texel copy's bytes start in an arena take
//   so that bufferOffset is a multiple of the texel block (any block size, 12 bytes included).
#pragma once
#include <cstdint>
#include <optional>   // (the consumers keep a span in a std::optional: made only on the span path, never on the common one)
#include <vector>

namespace span_xfer {

template <class S, class F>
inline bool split(const S& s, uint64_t at, uint64_t n, F&& each) {
    if (!n) return false;
    uint64_t total = 0;
    for (uint32_t i = 0; i < s.count; i++) total += s.at(i).size;
    if (at > total || n > total - at) return false;
    uint64_t lo = 0, from = 0;
    for (uint32_t i = 0; i < s.count && from < n; i++) {
        const auto& q = s.at(i);
        const uint64_t hi = lo + q.size;
        const uint64_t a = at + from;
        if (a < hi) {
            const uint64_t k = (hi - a < n - from) ? hi - a : n - from;
            each(i, q, q.offset + (a - lo), from, k);
            from += k;
        }
        lo = hi;
    }
    return true;
}

struct Region {
    uint32_t a = 0, b = 0;                   // the pieces of either side
    uint64_t a_offset = 0, b_offset = 0;     // where the bytes start in each piece's buffer
    uint64_t size = 0;
};

template <class A, class B>
inline bool regions(const A& a, const B& b, uint64_t size, std::vector<Region>& out) {
    out.clear();
    if (!size) return false;
    uint64_t ta = 0, tb = 0;
    for (uint32_t i = 0; i < a.count; i++) ta += a.at(i).size;
    for (uint32_t i = 0; i < b.count; i++) tb += b.at(i).size;
    if (size > ta || size > tb) return false;
    uint32_t i = 0, j = 0;
    uint64_t ia = 0, jb = 0;   // (bytes of piece i, j already taken)
    for (uint64_t done = 0; done < size;) {
        while (i < a.count && ia == a.at(i).size) i++, ia = 0;
        while (j < b.count && jb == b.at(j).size) j++, jb = 0;
        uint64_t k = size - done;
        if (a.at(i).size - ia < k) k = a.at(i).size - ia;
        if (b.at(j).size - jb < k) k = b.at(j).size - jb;
        out.push_back({i, j, a.at(i).offset + ia, b.at(j).offset + jb, k});
        ia += k, jb += k, done += k;
    }
    return true;
}

template <class C, class A, class B, class F>
inline void groups(const A& a, const B& b, const std::vector<Region>& rs, F&& each) {
    std::vector<C> copies;
    std::vector<char> done(rs.size(), 0);
    for (size_t r = 0; r < rs.size(); r++) {
        if (done[r]) continue;
        const auto ab = a.at(rs[r].a).buffer;
        const auto bb = b.at(rs[r].b).buffer;
        copies.clear();
        for (size_t q = r; q < rs.size(); q++)
            if (!done[q] && a.at(rs[q].a).buffer == ab && b.at(rs[q].b).buffer == bb) {
                copies.push_back(C{rs[q].a_offset, rs[q].b_offset, rs[q].size});
                done[q] = 1;
            }
        each(ab, bb, copies.data(), (uint32_t)copies.size());
    }
}

template <class S, class B>
inline S whole(const B& b, uint64_t gpu, uint64_t size) {
    S s;
    s.guest = gpu, s.size = size;
    s.push({b.buffer, b.offset, size, b.address, gpu});
    return s;
}

template <class S>
inline bool aligned(const S& s, uint64_t a) {
    if (!s.count) return false;
    for (uint32_t i = 0; i < s.count; i++)
        if ((s.at(i).offset | s.at(i).size) & (a - 1)) return false;
    return true;
}

inline uint64_t block_at(uint64_t offset, uint64_t block) {
    const uint64_t r = offset % block;
    return r ? block - r : 0;
}

}  // namespace span_xfer
