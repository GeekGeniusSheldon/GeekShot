// What the scene's unlit draws give the lantern lights (vk_rt_emitters.cpp, rt_emit_spirv.h, docs/dev/reference/ray-tracing.md, Lantern lights): a fragment program is read
// once from its SPIR-V, and a draw of an unlit program whose colour is its draw's own words is folded with them. It reads and tells only: no Vulkan call, nothing drawn.
#pragma once

#include <vector>

#include "vk_rt.h"
#include "vk_shader.h"

namespace mkwvk::rt::emit {

/// A draw's bounds (the position stream's vertices the index range names, up to 384 of them, through the object block's matrix: block ubo[0][1]). `origin` is the block's words 16 to 18
/// as they were read, added to the matrix' place when `add_origin` is true (the lit programs' vertex stages add it, the bulbs' own does not). ok: an indexed triangle list with a
/// position of RGB32F or RGBA16F and a block that is there
struct Bounds {
    bool ok = false;
    float centre[3] = {0, 0, 0}, radius = 0, m[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, origin[3] = {0, 0, 0};
};
Bounds bounds_of(const NvnState& s, const DrawArgs& d, bool add_origin);

/// What an unlit program with nothing but draw words in its colour gives a draw (rt_emit_spirv.h: verdict unlit, dependence solid): its colour folded with the draw's words, the alpha,
/// and the blend state
struct Unlit {
    float rgb[3] = {0, 0, 0}, alpha = 1.0f;
    bool exact = false, alpha_exact = true, blended = false;
    int src = 0, dst = 0;
};
/// kNo: any other program (a lit one, one with textures or storage blocks, or a varying in its colour); kUnread: its code could not be had (counted, asked again later)
enum class UnlitAnswer { kNo, kUnread, kYes };
UnlitAnswer unlit_of(const NvnState& s, const Program& p, Unlit& out);

/// What a LIT program that glows by its own words gives a draw (rt_emit_spirv.h: verdict emits, class solid with nothing per pixel, or the window's view-dependent kind): the colour of the glow
/// folded with the draw's words, the texture taken as 1 (an upper bound: `exact` is false then), and whether it depends on the view (a window: taken head-on)
struct Lit {
    float rgb[3] = {0, 0, 0};
    bool exact = false, view = false;
    uint64_t shape = 0;   // (the program's tree's shape hash: its family's key, for the log)
};
/// kNo: not such a program; kPending: its code is not read yet (a lit program a frame: the reads are spread, or its code is not in a file yet); kYes
enum class LitAnswer { kNo, kPending, kYes };
LitAnswer lit_of(const NvnState& s, const Program& p, Lit& out);

/// A key for a draw's geometry as the world has it: its mesh and the object block's matrix and winding, 0 where the draw is not an indexed triangle list with a position. A static draw has the same
/// key every frame
uint64_t geometry_key(const NvnState& s, const DrawArgs& d);
/// The draw's triangles through the object block's matrix (the origin the lit programs' vertex stages add when `add_origin`), nine floats each, at most `max_tris` of them (a larger draw is not
/// read). false: not an indexed triangle list with a position of RGB32F or RGBA16F, or a block that is not there
bool triangles_of(const NvnState& s, const DrawArgs& d, bool add_origin, uint32_t max_tris, std::vector<float>& out);

}  // namespace mkwvk::rt::emit
