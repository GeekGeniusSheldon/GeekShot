// (longshot, ProvokingFirst: reports/2026-11-14-provoking-first.md) NVN, as OpenGL, takes a primitive's flat-interpolated values
// (and the layer and viewport a vertex stage writes) from its LAST vertex. LS asks Vulkan for the same with VK_EXT_provoking_vertex
// (vk_draw.cpp's pipelines, VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT, where the device has provokingVertexLast). A device without
// it draws them from Vulkan's default, the FIRST vertex. MoltenVK is one: Metal's [[flat]] takes the first vertex, and MoltenVK
// offers the last only through a private Metal call it is not built with (MVK_USE_METAL_PRIVATE_API, MVKDevice.mm:763, :3573-3582
// at v1.4.2). There a pipeline whose rasterized result depends on the provoking vertex draws other values than on every other
// platform, for every topology.
//
// This header holds what the CPU decides: which draws depend on it (need), how a draw is classed for the frame statistics
// (Topo, Kind), with no GPU work. A device with provokingVertexLast is never asked anything here.
#pragma once
#include <bitset>
#include <cstdint>

namespace provoking {

/// Why a pipeline's rasterized result depends on its primitives' provoking vertex (bits)
enum Need : uint8_t {
    kFlat = 1,    // the fragment stage reads a flat-interpolated generic the last stage before rasterization writes
    kLayer = 2,   // the last stage before rasterization writes the layer, the viewport index or the viewport mask
};

/// Asked of draws only on a device without provokingVertexLast; a device with it draws what LS asks and is never counted
constexpr bool counted(bool provoking_last, uint8_t need) { return !provoking_last && need != 0; }

/// What a draw's primitives are, as draw() gives them to Vulkan (NVN's polygons are fans; its quads are draw()'s own triangle
/// lists, which IndirectQuads orders)
enum class Topo : uint8_t {
    Points, Lines, LineStrip, Tris, TriStrip, TriFan, LinesAdj, LineStripAdj, TrisAdj, TriStripAdj, Patches, Quads, N
};
/// How it is drawn
enum class Kind : uint8_t {
    Direct,         // vkCmdDraw, vkCmdDrawIndexed (or DrawIdDirect's one-record indirect form of them)
    Indirect,       // vkCmdDraw(Indexed)Indirect of the game's records
    Count,          // with a count buffer (CountDraws' rewrite, or the driver's count draw)
    MeshFallback,   // the mesh fallback's vertex draw of its records (no mesh shaders)
    Mesh,           // native mesh shaders
    N
};
constexpr int kTopos = (int)Topo::N, kKinds = (int)Kind::N;

/// The Vulkan topology (VkPrimitiveTopology's number, 0-10) as Topo; quads: draw() drew an NVN quad draw (a triangle list it made)
constexpr Topo topo_of(uint32_t vk_topology, bool quads) {
    if (quads) return Topo::Quads;
    switch (vk_topology) {
    case 0: return Topo::Points;
    case 1: return Topo::Lines;
    case 2: return Topo::LineStrip;
    case 3: return Topo::Tris;
    case 4: return Topo::TriStrip;
    case 5: return Topo::TriFan;
    case 6: return Topo::LinesAdj;
    case 7: return Topo::LineStripAdj;
    case 8: return Topo::TrisAdj;
    case 9: return Topo::TriStripAdj;
    default: return Topo::Patches;
    }
}
constexpr Kind kind_of(bool mesh, bool fallback, bool indirect, bool count) {
    return mesh ? (fallback ? Kind::MeshFallback : Kind::Mesh) : count ? Kind::Count : indirect ? Kind::Indirect : Kind::Direct;
}
constexpr const char* topo_name(Topo t) {
    constexpr const char* names[] = {"points", "lines", "line strips", "triangles", "triangle strips", "fans", "lines with adjacency",
                                     "line strips with adjacency", "triangles with adjacency", "triangle strips with adjacency",
                                     "patches", "quads"};
    return (int)t < kTopos ? names[(int)t] : "?";
}
constexpr const char* kind_name(Kind k) {
    constexpr const char* names[] = {"direct", "indirect", "count", "mesh fallback", "mesh"};
    return (int)k < kKinds ? names[(int)k] : "?";
}

/// The last stage before rasterization, by Vulkan stage bit (VERTEX 0x1, TESSELLATION_EVALUATION 0x4, GEOMETRY 0x8, MESH 0x80):
/// the geometry stage over the tessellation evaluation stage over the vertex or mesh stage. Its rank, -1 for any other stage
constexpr int raster_rank(uint32_t vk_stage) {
    return vk_stage == 0x8 ? 2 : vk_stage == 0x4 ? 1 : vk_stage == 0x1 || vk_stage == 0x80 ? 0 : -1;
}

/// need for a fragment stage's flat inputs and the last stage's outputs: flat (bit i: generic i is flat-interpolated and read by the
/// fragment stage) against stored (bit i: the last stage writes generic i), and whether the last stage writes the layer, viewport
/// index or viewport mask
constexpr uint8_t need(uint32_t flat, uint32_t stored, bool layer) {
    return (uint8_t)(((flat & stored) ? kFlat : 0) | (layer ? kLayer : 0));
}
/// An adjacency topology (drawn without a geometry stage, its adjacency vertices are not rasterized)
constexpr bool adjacency(Topo t) {
    return t == Topo::LinesAdj || t == Topo::LineStripAdj || t == Topo::TrisAdj || t == Topo::TriStripAdj;
}


/// The 32 generics a varying mask (Shader::VaryingState::mask: an attribute a bit, generic i's four components at bits 32 + 4i to
/// 35 + 4i, IR::Attribute::Generic0X = 32) holds any component of, generic i at bit i
inline uint32_t generics(const std::bitset<512>& m) {
    uint32_t out = 0;
    for (uint32_t part = 0; part < 2; part++) {
        const uint64_t w = ((m >> (32 + 64 * part)) & std::bitset<512>(~0ull)).to_ullong();
        for (uint32_t g = 0; g < 16; g++) out |= (uint32_t)(((w >> (4 * g)) & 0xFu) != 0) << (16 * part + g);
    }
    return out;
}

// ---- (the fix for direct draws) A direct triangle draw whose pipeline depends on the provoking vertex, on a device without
// provokingVertexLast, is drawn as the triangle list Vulkan would assemble from it, each triangle's vertices rotated so that its
// LAST vertex (NVN's, Vulkan's LAST mode) comes first: Vulkan's default FIRST mode then takes NVN's vertex. A rotation is cyclic, so
// each triangle keeps its winding (front face, culling); the triangles and their order are the draw's own. PV-01 measured it on
// MoltenVK 1.4.2 (Apple M4 Max): a rotated triangle covers the same pixels with the same primitive, smooth and depth bits, and passes
// a depth-EQUAL test against the unrotated draw's depth. Lines are not converted: a line's only rotation is its reversal, and a
// reversed line covers other pixels there (PV-01: lines, line strips, and without anything flat too), so lines, line strips, their
// adjacency forms and the mesh fallback's lines are counted only and keep their first vertex's flat values.

/// Whether draw() draws t as such a list: triangles, strips, fans, and the two triangle adjacency topologies, whose adjacency
/// vertices are left out as Vulkan rasterizes them without a geometry stage (draw() converts none with one). Not points (one vertex),
/// lines of any kind (their reversal rasterizes differently, above), patches (the tessellator's output order is
/// implementation-defined) or quads (draw()'s own triangles, which IndirectQuads orders). The list is a TRIANGLE_LIST
constexpr bool convertible(Topo t) {
    return t == Topo::Tris || t == Topo::TriStrip || t == Topo::TriFan || t == Topo::TrisAdj || t == Topo::TriStripAdj;
}
/// The most indices convert writes for n positions (a strip's or fan's n - 2 triangles take 3 each)
constexpr uint64_t list_bound(uint64_t n) { return 3 * n; }
/// The index that restarts a draw of 8-, 16- or 32-bit indices (itype 0, 1, 2): Vulkan's, all ones
constexpr uint32_t restart_value(int itype) { return itype == 0 ? 0xFFu : itype == 1 ? 0xFFFFu : 0xFFFFFFFFu; }
/// (the fix for the mesh fallback) Its vertex draw takes one record a corner, its primitives' corners in the mesh program's order;
/// a triangle program's is drawn indexed through this static list instead, position j reads record rotation(j): each triangle's
/// corners {2, 0, 1} (its last first, the winding kept). Lines and points as they are
constexpr uint32_t rotation(uint32_t j) { return j - j % 3 + (j % 3 == 0 ? 2u : j % 3 - 1); }
// ---- (the fix for the mesh fallback, with MeshCountDraws, mesh_area.h) The records area grows past the first 64 MB, and a count
// draw's maxDrawCount commands lie in the recording's arena, record i's drawing [firstVertex, + vertexCount) of the corners its
// workgroups took from the shared allocator, its first vertex the allocator before it: a multiple of 3 for triangles, as each
// workgroup takes whole primitives. A draw's rotation list must cover every corner the epilogue lets it take: its fit, the header's
// area words over a record's words. Then position firstVertex + k of the list reads record firstVertex + rotation(k).
/// The words a record takes in the area as the stages divide it (emit_spirv_mesh.cpp FallbackFit), for a program of `record_words`
/// (Program::fallback_record_words: the validity word, then the vertex and primitive lines) where the Packed4 layout is asked or not
/// (RX_VK_MESH_FB_LAYOUT, vk_shader.cpp mesh_fallback_layout() == 2): a program of vertex lines alone is laid out Packed4, its
/// records without the validity word, one word fewer. One with per-primitive lines is laid out Soa, with it; the host cannot tell
/// the two apart (the program cache keeps no line counts), so its list is sized one word short too: it covers a few corners more
/// than the program can take, never fewer. Sized with the validity word, a Packed4 program's list covered fewer corners than its
/// fit let it take, and its rotated draw read indices past the list's end
constexpr uint32_t fallback_fit_words(uint32_t record_words, bool packed4) {
    return packed4 && record_words > 1 ? record_words - 1 : (record_words ? record_words : 1u);
}
/// The corners a records area of area_words holds for a program whose record takes `words` words (the epilogue's fit,
/// fallback_fit_words): what the rotation list of a draw on it covers
constexpr uint64_t fallback_corners(uint64_t area_words, uint32_t words) { return area_words / (words ? words : 1u); }
/// The area words a rotated draw's header carries (MESH_FALLBACK_AREA_WORD): its records area's, unchanged, when its list of n
/// corners covers every corner the area holds (fallback_corners: the area's last words, fewer than a record's, hold none); else
/// what the list covers, so that no workgroup takes a corner past the list: those are cut as past the area, and the census counts
/// them. No index past the list is read. Fewer words than the area's only when the epilogue's fit is smaller (a cut)
constexpr uint64_t fallback_area(uint64_t area_words, uint64_t n, uint32_t words) {
    const uint64_t w = words ? words : 1u;
    return n < area_words / w ? n * w : area_words;
}
/// A count draw's command in the arena: 16 bytes drawn as it is (a VkDrawIndirectCommand, the header's draw command); 20 rotated (a
/// VkDrawIndexedIndirectCommand: the same four words as {indexCount, instanceCount, firstIndex, vertexOffset 0}, then a first
/// instance of 0)
constexpr uint32_t fallback_command_bytes(bool rotated) { return rotated ? 20u : 16u; }

/// Positions [0, n) of a draw of a convertible topology t as the triangle list with each triangle's last vertex first (any other
/// topology: nothing). src(i): the index at position i (the game's index, or i itself for a draw without indices). restart: a
/// position whose index is restart_value ends the run of primitives before it and starts a new one after it, as Vulkan's primitive
/// restart (draw() enables it for indexed strips, fans and the adjacency topologies, dynamic_state). out(v): each index in order.
/// Returns how many were written. Vulkan's triangles, k counted from a run's first position, and their LAST-mode provoking vertex
/// (VK_EXT_provoking_vertex; OpenGL's table 13.2):
///   triangles  (3k, 3k+1, 3k+2) last 3k+2                            -> (3k+2, 3k, 3k+1)
///   strip      even (k, k+1, k+2), odd (k, k+2, k+1) last k+2      -> even (k+2, k, k+1), odd (k+2, k+1, k)
///   fan        (k+1, k+2, 0) last k+2                                -> (k+2, 0, k+1)
///   tris adj   (6k, 6k+2, 6k+4) last 6k+4                            -> (6k+4, 6k, 6k+2)
///   tristrip adj even (2k, 2k+2, 2k+4), odd (2k+2, 2k, 2k+4) last 2k+4 -> even (2k+4, 2k, 2k+2), odd (2k+4, 2k+2, 2k)
template <class Src, class Out>
uint64_t convert(Topo t, uint32_t n, Src&& src, bool restart, uint32_t restart_value, Out&& out) {
    uint64_t written = 0;
    const auto emit = [&](uint32_t v) { out(v), written++; };
    const auto run = [&](uint32_t b, uint32_t m) {   // (positions [b, b + m): one run of primitives)
        const auto s = [&](uint32_t k) { return src(b + k); };
        switch (t) {
        case Topo::Tris:
            for (uint32_t k = 0; k + 3 <= m; k += 3) emit(s(k + 2)), emit(s(k)), emit(s(k + 1));
            break;
        case Topo::TriStrip:
            for (uint32_t k = 0; k + 3 <= m; k++)
                if (k % 2 == 0) emit(s(k + 2)), emit(s(k)), emit(s(k + 1));
                else emit(s(k + 2)), emit(s(k + 1)), emit(s(k));
            break;
        case Topo::TriFan:
            for (uint32_t k = 0; k + 3 <= m; k++) emit(s(k + 2)), emit(s(0)), emit(s(k + 1));
            break;
        case Topo::TrisAdj:
            for (uint32_t k = 0; k + 6 <= m; k += 6) emit(s(k + 4)), emit(s(k)), emit(s(k + 2));
            break;
        case Topo::TriStripAdj:
            for (uint32_t k = 0; 2 * (uint64_t)k + 6 <= m; k++)
                if (k % 2 == 0) emit(s(2 * k + 4)), emit(s(2 * k)), emit(s(2 * k + 2));
                else emit(s(2 * k + 4)), emit(s(2 * k + 2)), emit(s(2 * k));
            break;
        default:
            break;
        }
    };
    uint32_t start = 0;
    for (uint32_t i = 0; restart && i < n; i++)
        if (src(i) == restart_value) {
            run(start, i - start);
            start = i + 1;
        }
    run(start, n - start);
    return written;
}
} // namespace provoking
