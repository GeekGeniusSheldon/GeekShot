"""The depth draws of a skinned mesh the game no longer shows are left out (#1370): the camera inside Link.

When the camera is pushed into Link (the crawl tunnels, the top of a vine wall) the game stops drawing his colour but goes
on drawing his 30 meshes into the scene's depth, in draws that write depth alone (its z-prepass). The temporal upscalers
and frame generation take that depth and the actor motion drawn over it, so they follow an invisible body in front of the
room: copies of the background and a drag over the picture. The rule (gpu/vk/hidden_mesh.h) leaves those draws out once a
mesh has had no colour for kHiddenAfter frames in a row after it had colour; vk_draw.cpp draw() asks it right after
skin_check, before the draw is given to actor motion and before its descriptors are built.

A compiled check of the rule's whole decision (Tracker::draw) over frames as the game draws them (each mesh's depth draws
first, then its colour): Link visible, then the camera in him, then out again (the frame his colour comes back is counted);
a mesh that never had colour; meshes the game asks about with occlusion queries (its culling); meshes that blink (colour
every other frame, every other two frames), which the game's EQUAL colour test would otherwise lose, and one with three
frames off, whose first frame back is lost and counted; colour into another target, and from a draw that is not skinned;
depth into another target than the scene's; a draw with no vertex from stream 0; a frame skipped; a mesh missing for a
frame; a full table; the stencil count; the rule off (RX_VK_DLSS_FADED=0: counted, nothing left out); and the frame
summaries the log is written from. Then source checks of what draw() gives the rule, where it asks it, and its switches.

A second compiled check (#1529) runs skin_check() and the lines of draw() that give its answer to the rule and to actor
motion, cut from vk_draw.cpp, on synthetic draws. A draw whose vertices carry joints is skinned for the rule wherever its
program takes the bone palette from. In #1529 the view block in binding 3 kept a mesh with its palette in binding 4 from
being counted, so its depth stayed in the scene with the camera inside Link. Actor motion still reads the palette from
binding 3. A draw with no joints is unskinned even with a palette. A draw the rule leaves out is skipped before actor
motion could take it, in every path. With the Upscaler row at Off no draw is skinned in any mode.
No game, no GPU, no threads.

python -I -B tests/test_hidden_mesh_depth.py [--cxx g++]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import between, block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

FIXTURE = r'''
#include "hidden_mesh.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace mkwvk::hidden_mesh;

constexpr uint64_t kScene = 0x5ce7e, kOther = 0x07e4;   // (the scene's depth target, and another of its size)
static int scene_asks = 0;
static bool is_scene(uint64_t target) { return scene_asks++, target == kScene; }

struct Draws {
    uint64_t key;
    int depth, colour;
    bool query, colour_elsewhere, stencil;
    Draws(uint64_t k, int d, int c, bool q = false, bool e = false, bool st = false)
        : key(k), depth(d), colour(c), query(q), colour_elsewhere(e), stencil(st) {}
};

static Draw depth_draw(uint64_t key, bool query = false, bool stencil = false, uint64_t target = kScene) {
    Draw d;
    d.key = key, d.program = 0x1000 + key, d.target = target, d.skinned = true, d.depth_write = true;
    d.stencil = stencil, d.query = query;
    return d;
}
static Draw colour_draw(uint64_t key, uint64_t target = kScene, bool skinned = true) {
    Draw d;
    d.key = key, d.program = 0x2000 + key, d.target = target, d.skinned = skinned, d.colour = true;
    return d;
}

// (one frame as the game draws it: every mesh's depth draws first, its z-prepass, then the colour. The depth draws left out)
static int frame(Tracker& t, uint64_t f, const std::vector<Draws>& meshes, bool rule = true, Summary* s = nullptr) {
    const Summary sum = t.begin(f);
    if (s) *s = sum;
    int out = 0;
    for (const Draws& m : meshes)
        for (int i = 0; i < m.depth; i++) out += t.draw(depth_draw(m.key, m.query, m.stencil), rule, is_scene);
    for (const Draws& m : meshes)
        for (int i = 0; i < m.colour; i++) t.draw(colour_draw(m.key, m.colour_elsewhere ? kOther : kScene), rule, is_scene);
    return out;
}

// (Link: 30 meshes, one depth draw and one colour draw each)
static std::vector<Draws> link(bool colour, bool query = false, bool stencil = false) {
    std::vector<Draws> v;
    for (uint64_t i = 0; i < 30; i++) v.push_back(Draws(0x7fb0000000ull + i * 0x1100, 1, colour ? 1 : 0, query, false, stencil));
    return v;
}

int main() {
    CHECK(kHiddenAfter == 3);
    {   // (Link visible: nothing left out; the camera in him: drawn for kHiddenAfter frames, then all 30 left out a frame;
        //  out again: the frame his colour comes back still has them left out, and is counted; the next ones none)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 100;
        for (int i = 0; i < 20; i++) CHECK(frame(*t, f++, link(true)) == 0);
        for (uint32_t i = 0; i < kHiddenAfter; i++) CHECK(frame(*t, f++, link(false)) == 0);
        for (int i = 0; i < 10; i++) CHECK(frame(*t, f++, link(false)) == 30);
        Summary s;
        CHECK(frame(*t, f++, link(true), true, &s) == 30);   // (decided before the colour came)
        CHECK(s.frame == f - 2 && s.meshes == 30 && s.bare == 30 && s.coloured == 0 && s.hidden == 30 && s.inherited == 30);
        CHECK(s.f && s.f->left_out == 30 && s.f->depth_draws == 30 && s.f->back == 0 && s.f->stencil == 0);
        CHECK(s.one && s.one->key >= 0x7fb0000000ull && s.f->scene_colour == 0);
        CHECK(frame(*t, f++, link(true), true, &s) == 0);
        CHECK(s.coloured == 30 && s.hidden == 0 && s.inherited == 30 && s.f->back == 30 && s.f->scene_colour == 30);
        for (int i = 0; i < 10; i++) CHECK(frame(*t, f++, link(true), true, &s) == 0);
        CHECK(s.f->back == 0 && s.f->left_out == 0);
        // (and in again: the same; the stencil test of the draws left out is counted)
        for (uint32_t i = 0; i < kHiddenAfter; i++) CHECK(frame(*t, f++, link(false, false, true)) == 0);
        CHECK(frame(*t, f++, link(false, false, true)) == 30);
        CHECK(frame(*t, f++, link(false, false, true), true, &s) == 30);
        CHECK(s.f->stencil == 30);
    }
    {   // (the scene's depth target is asked about once a frame, at its first skinned depth draw)
        auto t = std::make_unique<Tracker>();
        scene_asks = 0;
        for (uint64_t f = 1; f <= 5; f++) frame(*t, f, link(true));
        CHECK(scene_asks == 5);
    }
    {   // (a mesh that never had colour: never left out)
        auto t = std::make_unique<Tracker>();
        for (uint64_t f = 1; f < 40; f++) CHECK(frame(*t, f, {Draws(0x5000, 2, 0)}) == 0);
    }
    {   // (the game's culling: an occluded mesh's depth draws carry its occlusion query and are drawn, however long it is
        //  hidden; the summary counts them)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
        Summary s;
        for (int i = 0; i < 20; i++) CHECK(frame(*t, f++, link(false, true), true, &s) == 0);
        CHECK(s.f && s.f->kept_query == 30 && s.f->left_out == 0 && s.hidden == 30);
    }
    {   // (meshes that blink, their depth drawn every frame: never left out, so the EQUAL colour test still finds it)
        for (int period : {1, 2}) {
            auto t = std::make_unique<Tracker>();
            uint64_t f = 1;
            for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
            for (int i = 0; i < 60; i++) CHECK(frame(*t, f++, link((i / period) % 2 != 0)) == 0);
        }
        // (a colour lost for one frame or two: nothing left out either)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int gap = 1; gap < (int)kHiddenAfter; gap++) {
            for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
            for (int i = 0; i < gap; i++) CHECK(frame(*t, f++, link(false)) == 0);
            CHECK(frame(*t, f++, link(true)) == 0);
        }
    }
    {   // (the limit: a mesh that blinks with kHiddenAfter frames off loses its first frame back each time; the log counts it)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
        int backs = 0;
        for (int cycle = 0; cycle < 5; cycle++) {
            for (uint32_t i = 0; i < kHiddenAfter; i++) frame(*t, f++, link(false));
            CHECK(frame(*t, f++, link(true)) == 30);
            Summary s;
            frame(*t, f, link(false), true, &s);   // (the next frame closes the one with the colour back)
            backs += s.f->back;
            f++;
            frame(*t, f++, link(true));   // (and one frame on, so each cycle starts from colour)
        }
        CHECK(backs == 5 * 30);
    }
    {   // (colour into another target is colour, and so is colour from a draw that is no skinned one (another program,
        //  another target size): a mesh shown there is not hidden)
        for (int how = 0; how < 2; how++) {
            auto t = std::make_unique<Tracker>();
            for (uint64_t f = 1; f < 30; f++) {
                t->begin(f);
                int out = t->draw(depth_draw(0x6000), true, is_scene);
                if (how == 0) t->draw(colour_draw(0x6000, kOther), true, is_scene);
                else t->draw(colour_draw(0x6000, 0, false), true, is_scene);
                CHECK(out == 0);
            }
        }
        // (but a draw that is no skinned one, from a buffer nobody follows, counts nothing)
        auto t = std::make_unique<Tracker>();
        t->begin(1);
        t->draw(colour_draw(0x6100, kScene, false), true, is_scene);
        CHECK(!t->active() && !t->followed(0x6100));
    }
    {   // (depth into another target than the scene's (another view of the scene's size, a shadow): never counted, never
        //  left out, even from a hidden mesh)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
        for (int i = 0; i < 10; i++) {
            const int out = frame(*t, f, link(false));
            CHECK(!t->draw(depth_draw(0x7fb0000000ull, false, false, kOther), true, is_scene));
            CHECK(!t->draw(depth_draw(0x7fb0000000ull, false, false, 0), true, is_scene));
            CHECK(out == (i < (int)kHiddenAfter ? 0 : 30));
            f++;
        }
        // (a draw with no vertex from stream 0 (key 0): nothing)
        Draw none = depth_draw(0);
        CHECK(!t->draw(none, true, is_scene));
        none = colour_draw(0);
        t->draw(none, true, is_scene);
        CHECK(!Tracker::find(t->now, 0));
    }
    {   // (a frame skipped: nothing is known of the frame before, so a hidden mesh is drawn, and stays drawn until it
        //  has colour again; the same for a mesh with no draw at all in a frame)
        for (int missing = 0; missing < 2; missing++) {
            auto t = std::make_unique<Tracker>();
            uint64_t f = 1;
            for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true)) == 0);
            for (uint32_t i = 0; i < kHiddenAfter; i++) CHECK(frame(*t, f++, link(false)) == 0);
            if (missing) CHECK(frame(*t, f++, {Draws(0x9000, 1, 1)}) == 0);   // (another mesh's frame: Link's not followed)
            else f++;                                                          // (no draw at all in that frame)
            for (int i = 0; i < 10; i++) CHECK(frame(*t, f++, link(false)) == 0);
            for (int i = 0; i < 2; i++) CHECK(frame(*t, f++, link(true)) == 0);
            for (uint32_t i = 0; i < kHiddenAfter; i++) CHECK(frame(*t, f++, link(false)) == 0);
            CHECK(frame(*t, f++, link(false)) == 30);
        }
    }
    {   // (a full table: kSlots * 3 / 4 meshes followed, the next ones not, and never left out; the first ones still are)
        auto t = std::make_unique<Tracker>();
        std::vector<Draws> all;
        for (uint64_t i = 0; i < kSlots * 3 / 4; i++) all.push_back(Draws(0x100000 + i * 0x40, 1, 1));
        all.push_back(Draws(0xdead000, 1, 1));
        uint64_t f = 1;
        Summary s;
        for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, all) == 0);
        all.back().colour = 0;
        all.front().colour = 0;
        int out = 0;
        for (int i = 0; i < 10; i++) out += frame(*t, f++, all, true, &s);
        CHECK(out == 10 - (int)kHiddenAfter);   // (the first mesh, from its kHiddenAfter-th frame without colour)
        CHECK(s.f && s.f->over == 1 && s.f->meshes == kSlots * 3 / 4);
        CHECK(!Tracker::find(t->now, 0xdead000) && Tracker::find(t->now, 0x100000));
    }
    {   // (the rule off: everything counted, nothing left out)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        Summary s;
        for (int i = 0; i < 5; i++) CHECK(frame(*t, f++, link(true), false) == 0);
        for (int i = 0; i < 10; i++) CHECK(frame(*t, f++, link(false), false, &s) == 0);
        CHECK(s.hidden == 30 && s.f && s.f->left_out == 0 && s.f->depth_draws == 30);
    }
    {   // (begin: the same frame again is no new frame; what is followed and when)
        auto t = std::make_unique<Tracker>();
        CHECK(!t->active() && t->begin(7).frame == ~0ull && t->begin(7).frame == ~0ull);
        t->draw(colour_draw(0x4000), true, is_scene);
        CHECK(t->active() && t->followed(0x4000) && !t->followed(0x4040) && !t->followed(0));
        CHECK(t->begin(8).frame == 7 && t->followed(0x4000));   // (in the frame before)
        CHECK(t->begin(9).frame == 8 && !t->followed(0x4000) && !t->active());
    }
    std::printf("PASS: the hidden-mesh rule over the game's frames\n");
}
'''

# (#1529) skin_check() and the lines of draw() that give its answer to hidden_depth_draw() and temporal_note_skinned_draw(),
# cut from the source (the markers below), with stand-ins for what they call. The types skin_check reads are the real ones
# where they stand alone (nvn_api.h, rx_nvn.h's three typedefs, SkinnedDraw, DrawArgs) and the fields it reads otherwise
SKIN_FIXTURE = r'''
#include "nvn_api.h"
#include "dlss_actor.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using VkFormat = int;
constexpr VkFormat VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
using VkQueryPool = void*;
#define VK_NULL_HANDLE nullptr
/* RX_NVN */
namespace mkwvk {
struct Texture { int id; };
/* SKINNED_DRAW */;
constexpr int kNvnStages = 8;
struct NvnState {   // (the fields of vk_state.h's NvnState that skin_check reads)
    nvn_p_bind_buf ubo[kNvnStages][16]{};
    uint32_t vattr[16]{};
    int nvattr = 0;
    nvn_vs_st vstream[16]{};
    NVNbufferRange vbuf[16]{};
};
struct Program { uint64_t key = 0; };
/* DRAW_ARGS */;
struct Targets {    // (the fields of vk_draw.cpp's Targets that skin_check reads)
    Texture* color[8]{};
    VkFormat color_format[8]{};
    Texture* depth = nullptr;
    int n = 0;
    uint32_t width = 0, height = 0;
};
// (the Upscaler row: DLAA, a temporal upscaler, unless a check sets Off; no frame generation)
namespace upscaler_rows { enum { DLAA = 2, OFF = 6, MAKO = 10 }; }
static int upscaler_row = upscaler_rows::DLAA;
bool temporal_scene_size(uint32_t, uint32_t) { return true; }
bool temporal_scene_format(VkFormat format) { return format == VK_FORMAT_B10G11R11_UFLOAT_PACK32; }
bool temporal_wanted() { return upscaler_row != upscaler_rows::OFF; }
bool temporal_fg_inputs() { return false; }

/* SKIN_CHECK */

// (draw()'s gates of RX_VK_DRAW_OVERHEAD_LEAN, cut from draw_overhead_lean.h, and the names the lines below read: the
// Upscaler row above, no frame generation; the mode and whether the hidden-mesh table is following a mesh are set by
// draw_one)
namespace draw_overhead_lean {
/* LEAN_GATES */
}
static struct { int framegen = 0; } opts;
static const bool kEnvTemporalOrFg = false;
static int lean_mode = 1;
struct HiddenTable { bool on = false; bool active() const { return on; } };
struct HiddenMeshes { HiddenTable t; };
static HiddenMeshes table;
static HiddenMeshes* hidden_meshes_one = nullptr;
static int temporal_hidden_mesh_mode() { return 1; }
static int lean_mismatches = 0;   // (RX_VK_DRAW_OVERHEAD_LEAN=check: a gate that would have skipped a call that mattered)
static void draw_lean_note_check(const char*, bool ok, bool, uint64_t, uint64_t) { lean_mismatches += !ok; }

static int told = -1;   // (what the rule was told of the draw: 1 skinned, 0 not; -1 not asked)
static int motions = 0;  // (the draws given to actor motion)
static SkinnedDraw motion;
static bool hide = false;   // (the rule's answer: the draw is a hidden mesh's depth draw, to be left out)
static bool hidden_depth_draw(const Program&, const NvnState&, const DrawArgs&, const Targets&, bool skinned) {
    told = skinned;
    return hide;
}
static void temporal_note_skinned_draw(const SkinnedDraw& k) { motions++, motion = k; }
#define SKIP_HERE() return
static void draw_part(const NvnState& s, const Program& p, const DrawArgs& d, const Targets& at) {
/* DRAW_PART */
}
} // namespace mkwvk
using namespace mkwvk;

// A synthetic scene draw with vertex attributes in stream 0 and vertex-stage uniform buffers in bindings 1, 3 and 4.
struct Va { uint32_t fmt, offset; };
struct Ub { uint64_t addr, size; };
static Texture colour{1}, depth{2};
// (two SkinnedDraws the same, field by field: memcmp would also compare their padding)
static bool same(const SkinnedDraw& a, const SkinnedDraw& b) {
    return a.depth == b.depth && a.vbuf == b.vbuf && a.vsize == b.vsize && a.stride == b.stride && a.pos == b.pos &&
           a.joints[0] == b.joints[0] && a.joints[1] == b.joints[1] && a.weights[0] == b.weights[0] &&
           a.weights[1] == b.weights[1] && a.sets == b.sets && a.formats == b.formats && a.ibuf == b.ibuf &&
           a.itype == b.itype && a.count == b.count && a.base_vertex == b.base_vertex && a.bones == b.bones &&
           a.bones_size == b.bones_size && a.object == b.object && a.object_size == b.object_size &&
           a.program == b.program;
}
static void draw_one(uint64_t prog, const Va* va, int nva, uint32_t stride, Ub u1, Ub u3, Ub u4) {
    NvnState s;
    for (int i = 0; i < nva; i++) {
        nvn_va_st a{};
        a.fmt = va[i].fmt, a.offset = va[i].offset, a.stream = 0;
        std::memcpy(&s.vattr[i], &a, sizeof a);
    }
    s.nvattr = nva;
    s.vstream[0].stride = stride;
    s.vbuf[0].address = 0x10000, s.vbuf[0].size = 24 * stride;
    s.ubo[0][1] = {0, 1, u1.addr, u1.size};
    s.ubo[0][3] = {0, 3, u3.addr, u3.size};
    s.ubo[0][4] = {0, 4, u4.addr, u4.size};
    Program p;
    p.key = prog;
    DrawArgs d;
    d.indexed = true, d.itype = NVN_INDEX_TYPE_UNSIGNED_SHORT, d.count = 18, d.ibuf = 0x11000;
    Targets at;
    at.n = 1, at.color[0] = &colour, at.color_format[0] = VK_FORMAT_B10G11R11_UFLOAT_PACK32, at.depth = &depth;
    at.width = 1280, at.height = 720;
    // (each mode of RX_VK_DRAW_OVERHEAD_LEAN, with the table following a mesh or none: the same answer. Mode 1, the
    // default, asks the rule only of a skinned draw while the table follows none: not asked there is "not skinned")
    int all_told = -2, all_motions = -1;
    SkinnedDraw all_motion;
    for (int mode = 0; mode <= 2; mode++)
        for (int active = 0; active <= 1; active++) {
            lean_mode = mode, table.t.on = active != 0, hidden_meshes_one = active ? &table : nullptr;
            told = -1, motions = 0, motion = SkinnedDraw{}, lean_mismatches = 0;
            draw_part(s, p, d, at);
            if (told == -1 && mode == 1 && !active) told = 0;
            CHECK(told != -1 && lean_mismatches == 0);
            if (all_told == -2) all_told = told, all_motions = motions, all_motion = motion;
            CHECK(told == all_told && motions == all_motions && same(motion, all_motion));
        }
    told = all_told, motions = all_motions, motion = all_motion;
}
#define DRAW(prog, va, stride, u1, u3, u4) draw_one(prog, va, (int)(sizeof va / sizeof va[0]), stride, u1, u3, u4)

int main() {
    const Ub object{0x20000, 128};
    const Ub palette{0x21000, 12 * 48};
    const Ub view_block{0x22000, 256};   // (not a whole number of 48-byte bone matrices)
    const Ub rigid_palette{0x23000, 48};
    const Va two_sets[] = {{NVN_FORMAT_RGB32F, 4}, {}, {}, {}, {NVN_FORMAT_RGBA8, 32}, {NVN_FORMAT_RGBA8, 36},
                           {NVN_FORMAT_RGBA16UI, 16}, {NVN_FORMAT_RGBA16UI, 24}};
    const Va extra_influence[] = {{NVN_FORMAT_RGB32F, 0}, {}, {}, {}, {NVN_FORMAT_RGBA8, 16}, {NVN_FORMAT_R8, 24},
                                  {NVN_FORMAT_RGBA8UI, 20}, {NVN_FORMAT_R8UI, 25}};
    {
        DRAW(1, two_sets, 44, object, palette, (Ub{}));
        CHECK(told == 1 && motions == 1);
        CHECK(motion.bones == palette.addr && motion.bones_size == palette.size && motion.object == object.addr);
        CHECK(motion.sets == 2 && motion.weights[0] == 32 && motion.joints[1] == 24 && motion.stride == 44);
    }
    {   // (the same draw when the rule answers that it is a hidden mesh's depth draw: every path leaves it out at once,
        // before actor motion could take it)
        hide = true;
        DRAW(1, two_sets, 44, object, palette, (Ub{}));
        CHECK(told == 1 && motions == 0);
        hide = false;
    }
    {   // (a rigid draw with a one-matrix palette in binding 3 and a second palette in binding 4)
        const Va va[] = {{NVN_FORMAT_RGBA16F, 4}, {}, {}, {}, {}, {}, {NVN_FORMAT_R8UI, 12}};
        DRAW(2, va, 16, object, rigid_palette, palette);
        CHECK(told == 1 && motions == 1);
        CHECK(motion.bones == rigid_palette.addr && motion.bones_size == rigid_palette.size);
        CHECK(motion.formats == (dlss_actor::kHalfPosition | dlss_actor::kSingle | dlss_actor::kNoWeight | dlss_actor::kByteJoints));
    }
    {   // (no joints and no weights, with a palette-sized buffer in binding 3: no skinned draw)
        const Va va[] = {{NVN_FORMAT_RGB32F, 0}, {}, {}, {}, {}, {}, {}};
        DRAW(3, va, 12, object, palette, (Ub{}));
        CHECK(told == 0 && motions == 0);
    }
    {   // (a draw with an extra single influence and its palette in binding 4, as in #1529)
        DRAW(4, extra_influence, 28, object, view_block, palette);
        CHECK(told == 1);
        CHECK(motions == 0);   // (and gets no actor motion: its bones are not in binding 3)
    }
    {   // (a single set of four influences with its palette in binding 4)
        const Va va[] = {{NVN_FORMAT_RGB32F, 4}, {}, {}, {}, {NVN_FORMAT_RGBA8, 16}, {}, {NVN_FORMAT_RGBA8UI, 20}};
        DRAW(5, va, 24, object, view_block, (Ub{0x24000, 7 * 48}));
        CHECK(told == 1 && motions == 0);
    }
    {   // (the Upscaler row at Off, no frame generation: nothing takes the scene's skinned draws, so in every mode, the
        // lean path's gate included, the rule is told of none and actor motion gets none)
        upscaler_row = upscaler_rows::OFF;
        DRAW(1, two_sets, 44, object, palette, (Ub{}));
        CHECK(told == 0 && motions == 0);
        DRAW(4, extra_influence, 28, object, view_block, palette);
        CHECK(told == 0 && motions == 0);
        upscaler_row = upscaler_rows::DLAA;
    }
    std::printf("PASS: skinned draws for the rule by their vertices, wherever the palette is bound; actor motion from binding 3\n");
}
'''


def skin_fixture(draw_cpp, draw):
    """SKIN_FIXTURE with the source's pieces in it"""
    rx_nvn = (ROOT / "gpu" / "render" / "rx_nvn.h").read_text(encoding="utf-8")
    types = []
    for name in ("nvn_va_st", "nvn_vs_st", "nvn_p_bind_buf"):
        m = re.search(r"^typedef struct \{[^\n]*\} %s;" % name, rx_nvn, re.M)
        if not m:
            raise SystemExit("gpu/render/rx_nvn.h: no one-line typedef of %s" % name)
        types.append(m.group(0))
    skinned = block((VK / "vk_temporal.h").read_text(encoding="utf-8"), "struct SkinnedDraw {")
    args = block((VK / "vk_draw.h").read_text(encoding="utf-8"), "struct DrawArgs {")
    m = re.search(r"static \w+ skin_check\(", draw_cpp)
    skin = block(draw_cpp, m.group(0) if m else "static void skin_check(")
    part = between(draw, "SkinnedDraw skinned;", "temporal_note_skinned_draw(skinned);") + "temporal_note_skinned_draw(skinned);"
    lean = (VK / "draw_overhead_lean.h").read_text(encoding="utf-8")
    gates = "\n".join(block(lean, "inline bool %s(" % name) for name in ("skin_check_needed", "hidden_depth_draw_needed"))
    return (SKIN_FIXTURE.replace("/* LEAN_GATES */", gates)
            .replace("/* RX_NVN */", "\n".join(types)).replace("/* SKINNED_DRAW */", skinned)
            .replace("/* DRAW_ARGS */", args).replace("/* SKIN_CHECK */", skin).replace("/* DRAW_PART */", part))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    if not (VK / "hidden_mesh.h").exists():
        raise SystemExit("FAIL: no hidden-mesh rule (gpu/vk/hidden_mesh.h): every depth draw of a skinned mesh the game no "
                         "longer shows is drawn, so with the camera inside Link a temporal upscaler follows his invisible body "
                         "(#1370)")
    draw_cpp = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    temporal = (VK / "vk_temporal.cpp").read_text(encoding="utf-8")
    table = (VK / "switches.def").read_text(encoding="utf-8")

    # (draw() asks the rule right after skin_check, leaves the draw out at once, and only then gives a skinned draw to actor
    # motion and builds its descriptors: a draw left out is neither drawn again for its motion nor given a descriptor set)
    draw = block(draw_cpp, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    # (what it tells them is the compiled check below)
    order = ["skin_check(s, p, d, at, skinned)", "if (hidden_depth_draw(p, s, d, at, ",
             "if (skinned.depth) temporal_note_skinned_draw(skinned);", "build_descriptors(s, p);"]
    at = [draw.find(x) for x in order]
    if -1 in at or at != sorted(at):
        raise SystemExit("vk_draw.cpp draw(): not in this order: " + " / ".join(order))
    skin_head = re.search(r"static \w+ skin_check\(", draw_cpp)
    if "temporal_note_skinned_draw(" in block(draw_cpp, skin_head.group(0) if skin_head else "static void skin_check("):
        raise SystemExit("vk_draw.cpp skin_check(): it gives the draw to actor motion itself, before the rule could leave it out")
    # (what the rule is told of a draw: the mesh only where the draw reads stream 0 and is no mesh-shader draw, its depth
    # target, the query; and one table for every drawing thread, not one each)
    rule = block(draw_cpp, "static bool hidden_depth_draw(")
    for need in ("x.key = !d.mesh && reads_stream0 ? s.vbuf[0].address : 0;", "x.target = (uint64_t)(uintptr_t)at.depth;",
                 "x.skinned = skinned;", "x.colour = target_write_mask(p, s, i) != 0;", "x.depth_write = at.depth && s.ds.dw;",
                 "x.query = d.occ_pool != VK_NULL_HANDLE;", "return h.t.draw(x, (mode & 1) != 0,",
                 "temporal_scene_depth_is(", "temporal_hidden_mesh_mode()"):
        if need not in rule:
            raise SystemExit("vk_draw.cpp hidden_depth_draw(): lost " + need)
    if "TLS_OBJECT(hidden_meshes" in draw_cpp or "thread_local" in rule:
        raise SystemExit("vk_draw.cpp: the hidden-mesh table is one a thread: the game submits from several threads, and a "
                         "mesh's depth and colour from two of them would make it look hidden")

    # (its switches: the rule on unless RX_VK_DLSS_FADED=0, the detailed log only with RX_VK_DLSS_FADED_LOG=1)
    mode = block(temporal, "int temporal_hidden_mesh_mode() {")
    for need in ('env_switch("RX_VK_DLSS_FADED") != 0', 'env_switch("RX_VK_DLSS_FADED_LOG") == 1'):
        if need not in mode:
            raise SystemExit("vk_temporal.cpp temporal_hidden_mesh_mode(): lost " + need)
    for name, kind in (("RX_VK_DLSS_FADED", "kill"), ("RX_VK_DLSS_FADED_LOG", "diag")):
        if "SW(%s, %s, bool, " % (name, kind) not in table:
            raise SystemExit("switches.def: no %s row of kind %s" % (name, kind))

    with tempfile.TemporaryDirectory(prefix="hidden-mesh-") as tmp:
        cpp = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / "fixture"
        cpp.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(VK), str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
        # (#1529: what skin_check and draw() tell the rule and actor motion for synthetic draws)
        skin_cpp = Path(tmp) / "skin.cpp"
        skin_exe = Path(tmp) / "skin"
        skin_cpp.write_text(skin_fixture(draw_cpp, draw), encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(VK),
                        "-isystem", str(ROOT / "gpu" / "render"), str(skin_cpp), "-o", str(skin_exe)], check=True)
        if subprocess.run([str(skin_exe)]).returncode:
            raise SystemExit("FAIL: vk_draw.cpp skin_check() / draw(): a skinned draw whose program takes its bone palette "
                             "from another binding than 3 is not counted skinned by the hidden-mesh rule, actor motion "
                             "takes a draw it cannot read the bones of (#1529: Link's largest mesh, the camera inside him), "
                             "a draw the rule leaves out is not skipped before actor motion, or the lean paths disagree")
    print("PASS: hidden meshes: the rule over the game's frames, what draw() tells it, where it asks it, and its switches")


if __name__ == "__main__":
    main()
