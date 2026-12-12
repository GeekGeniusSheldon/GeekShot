// #1529: vk_draw.cpp skin_check and the lines of draw() that hand its answer to the hidden-mesh rule and actor motion, on
// synthetic draws: skinned by its vertices' joints wherever the palette is bound; actor motion from binding 3 alone; a draw
// left out skipped first; nothing skinned with the Upscaler at Off; every RX_VK_DRAW_OVERHEAD_LEAN mode the same.
#include "check.h"
#include "gpu/render/rx_nvn.h"
#include "dlss_actor.h"
#include "std_all.h"
#define NEED(...) CHECK((__VA_ARGS__))
using VkFormat = int;
constexpr VkFormat VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
using VkQueryPool = void*;
#define VK_NULL_HANDLE nullptr
namespace mkwvk {
struct Texture { int id; };
#include "cut/hm_skinned_draw.inc"
;
constexpr int kNvnStages = 8;
struct NvnState {   // (the fields of vk_state.h's NvnState that skin_check reads)
    nvn_p_bind_buf ubo[kNvnStages][16]{};
    uint32_t vattr[16]{};
    int nvattr = 0;
    nvn_vs_st vstream[16]{};
    NVNbufferRange vbuf[16]{};
};
struct Program { uint64_t key = 0; };
#include "cut/hm_draw_args.inc"
;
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
#include "cut/hm_skin_check.inc"
// (draw()'s gates of RX_VK_DRAW_OVERHEAD_LEAN, cut from draw_overhead_lean.h, and the names the lines below read: the
// Upscaler row above, no frame generation; the mode and whether the hidden-mesh table is following a mesh are set by
// draw_one)
namespace draw_overhead_lean {
#include "cut/hm_lean_gates.inc"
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
#include "cut/hm_draw_part.inc"
    temporal_note_skinned_draw(skinned);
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
            NEED(told != -1 && lean_mismatches == 0);
            if (all_told == -2) all_told = told, all_motions = motions, all_motion = motion;
            NEED(told == all_told && motions == all_motions && same(motion, all_motion));
        }
    told = all_told, motions = all_motions, motion = all_motion;
}
#define DRAW(prog, va, stride, u1, u3, u4) draw_one(prog, va, (int)(sizeof va / sizeof va[0]), stride, u1, u3, u4)

TEST_CASE("skinned draws for the rule by their vertices, wherever the palette is bound (#1529)") {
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
        NEED(told == 1 && motions == 1);
        NEED(motion.bones == palette.addr && motion.bones_size == palette.size && motion.object == object.addr);
        NEED(motion.sets == 2 && motion.weights[0] == 32 && motion.joints[1] == 24 && motion.stride == 44);
    }
    {   // (the same draw when the rule answers that it is a hidden mesh's depth draw: every path leaves it out at once,
        // before actor motion could take it)
        hide = true;
        DRAW(1, two_sets, 44, object, palette, (Ub{}));
        NEED(told == 1 && motions == 0);
        hide = false;
    }
    {   // (a rigid draw with a one-matrix palette in binding 3 and a second palette in binding 4)
        const Va va[] = {{NVN_FORMAT_RGBA16F, 4}, {}, {}, {}, {}, {}, {NVN_FORMAT_R8UI, 12}};
        DRAW(2, va, 16, object, rigid_palette, palette);
        NEED(told == 1 && motions == 1);
        NEED(motion.bones == rigid_palette.addr && motion.bones_size == rigid_palette.size);
        NEED(motion.formats == (dlss_actor::kHalfPosition | dlss_actor::kSingle | dlss_actor::kNoWeight | dlss_actor::kByteJoints));
    }
    {   // (no joints and no weights, with a palette-sized buffer in binding 3: no skinned draw)
        const Va va[] = {{NVN_FORMAT_RGB32F, 0}, {}, {}, {}, {}, {}, {}};
        DRAW(3, va, 12, object, palette, (Ub{}));
        NEED(told == 0 && motions == 0);
    }
    {   // (a draw with an extra single influence and its palette in binding 4, as in #1529)
        DRAW(4, extra_influence, 28, object, view_block, palette);
        NEED(told == 1);
        NEED(motions == 0);   // (and gets no actor motion: its bones are not in binding 3)
    }
    {   // (a single set of four influences with its palette in binding 4)
        const Va va[] = {{NVN_FORMAT_RGB32F, 4}, {}, {}, {}, {NVN_FORMAT_RGBA8, 16}, {}, {NVN_FORMAT_RGBA8UI, 20}};
        DRAW(5, va, 24, object, view_block, (Ub{0x24000, 7 * 48}));
        NEED(told == 1 && motions == 0);
    }
    {   // (the Upscaler row at Off, no frame generation: nothing takes the scene's skinned draws, so in every mode, the
        // lean path's gate included, the rule is told of none and actor motion gets none)
        upscaler_row = upscaler_rows::OFF;
        DRAW(1, two_sets, 44, object, palette, (Ub{}));
        NEED(told == 0 && motions == 0);
        DRAW(4, extra_influence, 28, object, view_block, palette);
        NEED(told == 0 && motions == 0);
        upscaler_row = upscaler_rows::DLAA;
    }
}
