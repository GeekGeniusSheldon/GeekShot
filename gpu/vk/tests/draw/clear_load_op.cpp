// RX_VK_CLEAR_LOAD_OP (vk_draw.cpp, cut): full-rect colour and depth/stencil clears on a closed pass wait in PendingClears
// and go out as VK_ATTACHMENT_LOAD_OP_CLEAR of the pass that follows. The real PendingClears, pending_targets_match,
// begin_pass, pending_clears, end_pass, clear_after_draws, draw_hazards, clear_color_target, clear_depth_stencil,
// flush_pending_clears, draw_pass_open, draw()'s loop over the depths it samples and the switch's reader, over stand-ins
// that log the Vulkan calls. (run_submit's burst flush, run: replay/occ_report_list.cpp; begin_pass's depth layouts with a
// waiting clear: target/depth_layouts.cpp)
#include "gpu/vk/perf_lines.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/mac_paths.h"   // (kMacPaths: the MeshBatch gates of end_pass and the clears)
using mkwvk::kMacPaths;
#include <vulkan/vulkan_core.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#define EXPECT(cond, msg) CHECK_MESSAGE((cond), msg)

struct Texture {
    uint64_t gpu = 0;
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    uint32_t width = 0, height = 0, levels = 1, layers = 1;
    uint64_t guest_size = 0;
    bool gpu_written = false;   // (what texture_written sets, and build_descriptors reads for gfx_sampled)
    bool pack = false;          // (a texture pack's override, which texture_written detaches)
    int rendered = 0;
};

struct Targets {
    Texture* color[8]{};
    VkImageView color_view[8]{};
    VkImage block_image[8]{};
    VkFormat color_format[8]{};
    uint32_t color_level[8]{}, color_layer[8]{}, depth_level = 0, depth_layer = 0;
    Texture* depth = nullptr;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    int n = 0;
    bool has_block_images = false;
    uint32_t width = 0, height = 0;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    uint64_t rt_serial = ~0ull;
};

#include "cut/clo_pending.inc"
;

struct Pass {
    bool open = false;
    VkImageView color[8]{};
    VkImage block_image[8]{};
    bool has_block_images = false;
    Texture* tex[8]{};
    uint32_t level[8]{}, layer[8]{};
    Texture* depth_tex = nullptr;
    uint32_t depth_level = 0, depth_layer = 0;
    uint64_t prog = 0;
    VkImageView depth = VK_NULL_HANDLE;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    int n = 0;
    uint32_t width = 0, height = 0;
    int draws = 0;
    uint32_t wm_or = 0, wm_n = 0;
    int clears = 0;
    uint64_t first_prog = 0;
    VkFormat format0 = VK_FORMAT_UNDEFINED;
    std::vector<const Texture*> sampled;
    uint16_t sampled_targets = 0;
    uint16_t written = 0;
    uint64_t rt_serial = ~0ull;
    PendingClears pending;
};

struct Program { uint64_t key = 0x1234; bool fallback = false; };
struct DrawArgs { bool mesh = false; };
struct NvnState { VkRect2D scissor{{0, 0}, {0, 0}}; };
struct BufferRef { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0; };
struct CmdBound {
    int resets = 0;
    void reset_keeping_index() { resets++; }
};

static Pass g_pass;
static Targets g_targets;
static CmdBound g_bound;
static bool g_cmd_fast = true;
static bool g_clear_load_op = true;
static bool work_since_barrier = false;
static int64_t st_passes = 0, st_clears = 0, st_masked_clears = 0, st_load_op_clears = 0;
static VkPipelineLayout clear_layout = reinterpret_cast<VkPipelineLayout>(0x9999);
static VkPipeline g_masked_pipe = reinterpret_cast<VkPipeline>(0x8888);

static Pass& pass() { return g_pass; }
static CmdBound& bound() { return g_bound; }
static bool cmd_fast_on() { return g_cmd_fast; }
static bool clear_load_op_on() { return g_clear_load_op; }
static int g_ab = -1;   // (the A/B's value for the switch, -1: no A/B, the normal value)
static bool env_on_or(const char*, int dflt) { return dflt != 0; }
static int ab_value(const char*, int normal) { return g_ab < 0 ? normal : g_ab; }
static struct { int (*ab_value)(const char*, int); } g_host{ab_value}, *host = &g_host;
static Targets targets(NvnState&) { return g_targets; }
static bool g_clip_empty = false;   // (the scissor clips the clear to nothing)
static VkRect2D clear_rect(const NvnState& s, uint32_t w, uint32_t h) {
    if (g_clip_empty) return {{0, 0}, {0, 0}};
    if (s.scissor.extent.width > 0 && s.scissor.extent.height > 0) return s.scissor;
    return {{0, 0}, {w, h}};
}

static std::vector<const Texture*> g_gfx_sampled;
static std::vector<Texture*> g_gfx_depth_sampled;
static std::vector<const Texture*>& gfx_sampled() { return g_gfx_sampled; }
static std::vector<Texture*>& gfx_depth_sampled() { return g_gfx_depth_sampled; }
static std::vector<std::pair<uint64_t, uint64_t>> g_dump_mesh_indirect;
static std::vector<std::pair<uint64_t, uint64_t>>& dump_mesh_indirect() { return g_dump_mesh_indirect; }
static std::vector<Texture*> g_dump_sampled;
static std::vector<Texture*>& dump_sampled() { return g_dump_sampled; }

struct TransRec { Texture* tex; VkImageLayout from, to; bool discard; };
struct BeginRec {
    uint32_t color_count = 0;
    VkImageView color_view[8]{};
    VkAttachmentLoadOp color_load[8]{};
    VkClearColorValue color_val[8]{};
    bool has_depth = false, has_stencil = false;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkAttachmentLoadOp depth_load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentLoadOp stencil_load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkClearDepthStencilValue ds_val{};
};
struct ClearAttRec {
    VkImageAspectFlags aspect = 0;
    uint32_t color_attachment = 0;
    VkClearValue val{};
    VkRect2D rect{};
};
struct EndRec {
    int draws = 0;
    int clears = 0;
    uint16_t written = 0;
};

static std::vector<TransRec> g_trans;
static std::vector<BeginRec> g_begins;
static std::vector<EndRec> g_ends;
static std::vector<ClearAttRec> g_clear_atts;
static int g_masked_draws = 0;
static int g_barriers = 0;
static int g_desc_disturbed = 0;

static void reset_log() {
    g_trans.clear();
    g_begins.clear();
    g_ends.clear();
    g_clear_atts.clear();
    g_masked_draws = 0;
    g_barriers = 0;
    g_desc_disturbed = 0;
}

static bool depth_aspect(VkFormat f) {
    return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D16_UNORM;
}
static bool has_stencil(VkFormat f) {
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_S8_UINT;
}
static int format_kind(VkFormat f) {
    if (f == VK_FORMAT_R32_UINT || f == VK_FORMAT_R8G8B8A8_UINT) return 1;
    return 0;
}
static void full_barrier(VkCommandBuffer, const char* = "") { g_barriers++; }
static void pass_start_barrier(VkCommandBuffer) { g_barriers++; }
static void copy_block_attachment(VkCommandBuffer, const Texture&, VkImage, uint32_t, uint32_t, bool) {}
static void texture_written(Texture* t, const char*) { if (t) t->gpu_written = true, t->pack = false; }
static void texture_rendered(Texture* t) { if (t) t->rendered++; }
static void texture_transition_layout(VkCommandBuffer, Texture* tex, VkImageLayout target, bool discard = false) {
    if (!tex || !(tex->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))) return;
    if (tex->layout == target && !discard) return;
    g_trans.push_back({tex, tex->layout, target, discard});
    tex->layout = target;
}
static void gprof_begin(VkCommandBuffer) {}
static uint64_t w8_serial = 0;
static void widen8_before_pass(VkCommandBuffer, uint64_t) {}
// (vk_draw.cpp begin_pass: Widen8 and MeshBatch are MoltenVK's, the perf timeline off)
struct MeshBatchSt { bool open = false; void draw(int, uint16_t, bool) {} void split() {} };
struct MeshBp { std::vector<VkCommandBuffer> segs; MeshBatchSt st; };
static MeshBp& mesh_bp() { static MeshBp b; return b; }
static bool mesh_bp_open() { return kMacPaths && mesh_bp().st.open; }   // (vk_draw.cpp's: off Apple a constant false)
static thread_local bool mesh_batch_owed = false;
static VkCommandBuffer mesh_batch_cmd(VkCommandBuffer cmd) { return cmd; }
static VkCommandBuffer mesh_batch_emit() { return VK_NULL_HANDLE; }
static void draw_binds_carry(VkCommandBuffer) {}
static void perf_span_end(VkCommandBuffer) {}
template <class... A> static void perf_cleared(A&&...) {}
struct SpanRef { uint32_t count = 0; explicit operator bool() const { return count != 0; } };
static bool gpu_span_any() { return false; }
static SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
static void dump_pieces(VkCommandBuffer, const SpanRef&, const char*) {}
template <class T, class R> static bool mesh_batch_open(VkCommandBuffer, const T&, const R&) { return false; }
static bool perf_timeline_on() { return false; }
template <class T> static void perf_pass_begins(VkCommandBuffer, const T&, const VkRenderingAttachmentInfo*, VkImageAspectFlags) {}
static void gprof_end(VkCommandBuffer, const char*, int) {}
static bool gprof_on() { return false; }
static bool dump_on() { return false; }
static bool probe_on() { return false; }
static bool pass_trace_on() { return false; }
static void probe_image(VkCommandBuffer, Texture*, uint32_t, uint32_t, uint64_t, char, int = -1) {}
static void trace_line(const char*, ...) {}
static void dump_image(VkCommandBuffer, Texture*, uint32_t, uint32_t, const char*) {}
static void dump_buffer(VkCommandBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, const char*) {}
static void texture_log_guest(Texture*) {}
static BufferRef gpu_buffer_bind(uint64_t, uint64_t, bool) { return {}; }
static void pcache_init() {}
static VkPipeline clear_pipeline(const Targets&, int, uint32_t, int) { return g_masked_pipe; }
static void descriptors_disturbed() { g_desc_disturbed++; }
static void logf(const char*, ...) {}

static uint16_t g_draw_color_writes = 0x1;
static bool g_draw_depth_writes = false;
static bool target_write_mask(const Program&, const NvnState&, int i) { return ((g_draw_color_writes >> i) & 1u) != 0; }
static bool depth_writes_enabled(const NvnState&, const Targets& at) { return g_draw_depth_writes && at.depth != nullptr; }
static bool writes_sampled_target(uint16_t writes, uint16_t sampled_targets) { return (writes & sampled_targets) != 0; }

static void vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* ri) {
    BeginRec r{};
    r.color_count = ri->colorAttachmentCount;
    for (uint32_t i = 0; i < ri->colorAttachmentCount && i < 8; i++) {
        r.color_view[i] = ri->pColorAttachments[i].imageView;
        r.color_load[i] = ri->pColorAttachments[i].loadOp;
        r.color_val[i] = ri->pColorAttachments[i].clearValue.color;
    }
    if (ri->pDepthAttachment) {
        r.has_depth = true;
        r.depth_view = ri->pDepthAttachment->imageView;
        r.depth_layout = ri->pDepthAttachment->imageLayout;
        r.depth_load = ri->pDepthAttachment->loadOp;
        r.ds_val = ri->pDepthAttachment->clearValue.depthStencil;
    }
    if (ri->pStencilAttachment) {
        r.has_stencil = true;
        r.depth_view = ri->pStencilAttachment->imageView;
        r.depth_layout = ri->pStencilAttachment->imageLayout;
        r.stencil_load = ri->pStencilAttachment->loadOp;
        r.ds_val.stencil = ri->pStencilAttachment->clearValue.depthStencil.stencil;
    }
    g_begins.push_back(r);
}
static void vkCmdEndRendering(VkCommandBuffer) {
    g_ends.push_back({g_pass.draws, g_pass.clears, g_pass.written});
}
static void vkCmdClearAttachments(VkCommandBuffer, uint32_t n, const VkClearAttachment* a, uint32_t, const VkClearRect* cr) {
    for (uint32_t i = 0; i < n; i++)
        g_clear_atts.push_back({a[i].aspectMask, a[i].colorAttachment, a[i].clearValue, cr->rect});
}
static void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
static void vkCmdSetViewport(VkCommandBuffer, uint32_t, uint32_t, const VkViewport*) {}
static void vkCmdSetScissor(VkCommandBuffer, uint32_t, uint32_t, const VkRect2D*) {}
static void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) {}
static void vkCmdDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) { g_masked_draws++; }

void end_pass(VkCommandBuffer cmd);

#include "cut/clo_pass_open.inc"
#include "cut/clo_match.inc"
#include "cut/clo_begin.inc"
#include "cut/clo_pending_clears.inc"
#include "cut/clo_after_draws.inc"
#include "cut/clo_hazards.inc"
#include "cut/clo_color.inc"
#include "cut/clo_depth.inc"
#include "cut/clo_end.inc"
#include "cut/clo_flush.inc"

static bool is_depth_texture(const Texture* t) {
    return t && (t->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT));
}
// draw()'s own loop over the depths it samples, as it stands there: after draw_hazards, before the draw's begin_pass
static void sampled_depth_layouts(VkCommandBuffer cmd, const Targets& at, bool depth_fb, const Program& p = Program{},
                                  const DrawArgs& d = DrawArgs{}) {
    Pass& ps = pass();
    #include "cut/clo_depth_loop.inc"
    (void)fallback_mesh;
}

#include "cut/clo_reader.inc"

template <class T> static T H(uint64_t v) { return reinterpret_cast<T>(static_cast<uintptr_t>(v)); }

static Targets make_mrt(Texture* c0, Texture* c1, Texture* d, uint32_t w, uint32_t h, uint64_t serial) {
    Targets at{};
    at.n = c1 ? 2 : (c0 ? 1 : 0);
    if (c0) {
        at.color[0] = c0;
        at.color_view[0] = H<VkImageView>(reinterpret_cast<uintptr_t>(c0) | 0x10000);
        at.color_format[0] = c0->format;
    }
    if (c1) {
        at.color[1] = c1;
        at.color_view[1] = H<VkImageView>(reinterpret_cast<uintptr_t>(c1) | 0x20000);
        at.color_format[1] = c1->format;
    }
    if (d) {
        at.depth = d;
        at.depth_view = H<VkImageView>(reinterpret_cast<uintptr_t>(d) | 0x30000);
        at.depth_format = d->format;
        at.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    at.width = w;
    at.height = h;
    at.samples = VK_SAMPLE_COUNT_1_BIT;
    at.rt_serial = serial;
    return at;
}

static const VkCommandBuffer cmd = H<VkCommandBuffer>(0x1);
static Texture c0{0x1000, H<VkImage>(0x10), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, 1280, 720, 1, 1};
static Texture c1{0x2000, H<VkImage>(0x20), VK_FORMAT_R32_UINT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, 1280, 720, 1, 1};
static Texture c_other{0x3000, H<VkImage>(0x30), VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, 640, 360, 1, 1};
static Texture d32{0x4000, H<VkImage>(0x40), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, 1280, 720, 1, 1};
static Texture d24s8{0x5000, H<VkImage>(0x50), VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, 1280, 720, 1, 1};


// 1. Full-rect color clear + depth clear -> ONE vkCmdBeginRendering with LOAD_OP_CLEAR on both, ZERO vkCmdClearAttachments.
TEST_CASE("1. Full-rect color clear + depth clear -> ONE vkCmdBeginRendering with LOAD_OP_CLEAR on both, ZERO vkCmdClearAttachments.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 1);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    const int64_t lo0 = st_load_op_clears;
    const float rgba[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    EXPECT(g_begins.empty() && g_clear_atts.empty() && draw_pass_open(),
           "1a: color clear deferred into pending; draw_pass_open() is true");
    clear_depth_stencil(cmd, s, 0.0f, true, 0, 0);
    EXPECT(g_begins.empty() && g_clear_atts.empty() && g_pass.pending.active,
           "1b: depth clear coalesced into same pending pass");
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_clear_atts.empty() && g_ends.empty(),
           "1c: draw opens ONE pass with LOAD_OP_CLEAR and ZERO vkCmdClearAttachments");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR, "1d: color0 LOAD_OP_CLEAR");
        EXPECT(g_begins[0].color_val[0].float32[0] == 0.25f && g_begins[0].color_val[0].float32[2] == 0.75f,
               "1e: color0 clear value preserved");
        EXPECT(g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR && g_begins[0].ds_val.depth == 0.0f,
               "1f: depth LOAD_OP_CLEAR with value 0.0");
    }
    EXPECT(g_pass.clears == 2 && (g_pass.written & ((1u << 0) | (1u << 8))) == ((1u << 0) | (1u << 8)),
           "1g: pass clears and written bits accounted");
    EXPECT(g_trans.size() == 1 && g_trans[0].discard, "1h: full-aspect D32 clear discards prior layout");
    EXPECT(st_load_op_clears - lo0 == 2, "1i: both queued clears counted as load-op clears");
    end_pass(cmd);
}

// 1 (reverse order): depth clear then color clear -> same single LOAD_OP_CLEAR pass.
TEST_CASE("1 (reverse order): depth clear then color clear -> same single LOAD_OP_CLEAR pass.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 2);
    reset_log();
    NvnState s{};
    const float rgba[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    clear_color_target(cmd, s, 0, rgba, 0xF);
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_clear_atts.empty(), "1rev: depth-then-color coalesced into 1 pass");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR,
               "1rev: both color0 and depth use LOAD_OP_CLEAR");
    }
    end_pass(cmd);
}

// 2. Multi-MRT color(0) + color(1) (raw uint32 bits) + depth + stencil -> 1 LOAD_OP_CLEAR pass.
TEST_CASE("2. Multi-MRT color(0) + color(1) (raw uint32 bits) + depth + stencil -> 1 LOAD_OP_CLEAR pass.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, &c1, &d24s8, 1280, 720, 3);
    d24s8.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    const float rgba0[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    const uint32_t u1[4] = {0xDEADBEEFu, 42u, 0u, 0xFFFFFFFFu};
    float rgba1[4];
    std::memcpy(rgba1, u1, 16);
    clear_color_target(cmd, s, 1, rgba1, 0xF);
    clear_depth_stencil(cmd, s, 0.75f, true, 0x5Au, 0xFF);
    clear_color_target(cmd, s, 0, rgba0, 0xF);
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_clear_atts.empty(), "2a: MRT+DS coalesced into 1 pass");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].color_load[1] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].stencil_load == VK_ATTACHMENT_LOAD_OP_CLEAR,
               "2b: color0, color1, depth, stencil all LOAD_OP_CLEAR");
        EXPECT(g_begins[0].color_val[1].uint32[0] == 0xDEADBEEFu &&
                   g_begins[0].color_val[1].uint32[1] == 42u &&
                   g_begins[0].color_val[1].uint32[3] == 0xFFFFFFFFu,
               "2c: raw uint32 color bits preserved through memcpy");
        EXPECT(g_begins[0].ds_val.depth == 0.75f && g_begins[0].ds_val.stencil == 0x5Au,
               "2d: depth and stencil values preserved");
    }
    EXPECT(g_pass.clears == 3 && g_pass.written == ((1u << 0) | (1u << 1) | (1u << 8)), "2e: written mask and count");
    end_pass(cmd);
}

// 3. Separate depth-only then stencil-only clear -> merges aspects & preserves BOTH clear values + enables discard.
TEST_CASE("3. Separate depth-only then stencil-only clear -> merges aspects & preserves BOTH clear values + enables discard.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d24s8, 1280, 720, 4);
    d24s8.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    clear_depth_stencil(cmd, s, 0.875f, true, 0x11u, 0);    // depth only (stencil=0x11 must be ignored)
    clear_depth_stencil(cmd, s, 0.125f, false, 0x77u, 0xFF); // stencil only (depth=0.125 must NOT clobber 0.875!)
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_clear_atts.empty(), "3a: split depth+stencil coalesced into 1 pass");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD, "3b: uncleared color0 stays LOAD_OP_LOAD");
        EXPECT(g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].stencil_load == VK_ATTACHMENT_LOAD_OP_CLEAR,
               "3c: both depth and stencil use LOAD_OP_CLEAR");
        EXPECT(g_begins[0].ds_val.depth == 0.875f && g_begins[0].ds_val.stencil == 0x77u,
               "3d: depth value NOT clobbered by subsequent stencil-only clear");
    }
    EXPECT(g_trans.size() == 1 && g_trans[0].discard,
           "3e: merged DEPTH+STENCIL equals full D24S8 aspect -> discard enabled");
    end_pass(cmd);
}

// 4. Clear-only pass followed by end_pass(cmd) -> flushes LOAD_OP_CLEAR + vkCmdEndRendering and marks written.
TEST_CASE("4. Clear-only pass followed by end_pass(cmd) -> flushes LOAD_OP_CLEAR + vkCmdEndRendering and marks written.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 5);
    reset_log();
    NvnState s{};
    const float rgba[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    EXPECT(g_begins.empty() && g_ends.empty() && draw_pass_open(), "4a: clear deferred before end_pass");
    end_pass(cmd);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && !draw_pass_open() && !g_pass.pending.active,
           "4b: end_pass flushes clear-only pass");
    if (g_begins.size() == 1 && g_ends.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR, "4c: flushed with LOAD_OP_CLEAR");
        EXPECT(g_ends[0].draws == 0 && g_ends[0].clears == 1 && (g_ends[0].written & 1u) == 1u,
               "4d: flushed pass recorded clears=1 and written bit 0");
    }
}

// 4 (D24S8 depth only): the real end_pass flushes a deferred depth-only clear of a depth+stencil target with the
// depth aspect alone: depth cleared, stencil loaded, and no discard (the stencil is kept).
TEST_CASE("4 (D24S8 depth only): the real end_pass flushes a deferred depth-only clear of a depth+stencil target with the") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d24s8, 1280, 720, 14);
    d24s8.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    EXPECT(g_begins.empty() && g_ends.empty() && g_pass.pending.active, "4e: D24S8 depth-only clear deferred");
    end_pass(cmd);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && g_clear_atts.empty() && !g_pass.pending.active,
           "4f: end_pass flushes clear-only deferred depth clear");
    if (g_begins.size() == 1 && g_ends.size() == 1) {
        EXPECT(g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR && g_begins[0].ds_val.depth == 1.0f &&
                   g_begins[0].stencil_load == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_begins[0].depth_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
               "4g: deferred D24S8 depth-only clear clears depth and loads stencil");
        EXPECT(g_ends[0].clears == 1 && g_ends[0].written == (1u << 8), "4h: flushed pass recorded the depth clear");
    }
    EXPECT(g_trans.size() == 1 && !g_trans[0].discard, "4i: deferred D24S8 depth-only clear must NOT discard");
}

// 5. Clear target A, then clear different target B -> flushes A first, defers B.
TEST_CASE("5. Clear target A, then clear different target B -> flushes A first, defers B.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    const Targets atA = make_mrt(&c0, nullptr, nullptr, 1280, 720, 6);
    const Targets atB = make_mrt(&c_other, nullptr, nullptr, 640, 360, 7);
    reset_log();
    NvnState s{};
    const float rA[4] = {1, 0, 0, 1}, rB[4] = {0, 0, 1, 1};
    g_targets = atA;
    clear_color_target(cmd, s, 0, rA, 0xF);
    EXPECT(g_begins.empty() && g_ends.empty(), "5a: A deferred");
    g_targets = atB;
    clear_color_target(cmd, s, 0, rB, 0xF);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && g_pass.pending.active,
           "5b: clearing B flushed A (begin+end) and deferred B");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_view[0] == atA.color_view[0] && g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR,
               "5c: flushed pass was A with LOAD_OP_CLEAR");
    }
    end_pass(cmd);
    EXPECT(g_begins.size() == 2 && g_ends.size() == 2, "5d: end_pass flushed B");
    if (g_begins.size() == 2) {
        EXPECT(g_begins[1].color_view[0] == atB.color_view[0] && g_begins[1].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[1].color_val[0].float32[2] == 1.0f,
               "5e: second flushed pass was B with LOAD_OP_CLEAR");
    }
}

// 6a. Clear color+depth, then draw with different depth_layout (READ_ONLY) -> flushes clear-only pass first.
TEST_CASE("6a. Clear color+depth, then draw with different depth_layout (READ_ONLY) -> flushes clear-only pass first.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 8);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    const float rgba[4] = {0, 0, 0, 1};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    Targets ro = g_targets;
    ro.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    begin_pass(cmd, ro);
    EXPECT(g_begins.size() == 2 && g_ends.size() == 1 && g_clear_atts.empty(),
           "6a: depth_layout mismatch flushes clear-only pass first then opens READ_ONLY pass");
    if (g_begins.size() == 2) {
        EXPECT(g_begins[0].depth_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
                   g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR,
               "6b: first pass cleared color+depth in ATTACHMENT_OPTIMAL");
        EXPECT(g_begins[1].depth_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL &&
                   g_begins[1].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_begins[1].depth_load == VK_ATTACHMENT_LOAD_OP_LOAD,
               "6c: second pass opened in READ_ONLY_OPTIMAL with LOAD_OP_LOAD");
    }
    end_pass(cmd);
}

// 6a (colour alone). A queued colour clear and a draw that only reads the depth (READ_ONLY), as draw() runs them:
// draw_hazards, the sampled depths' layouts, begin_pass. No depth clear waits, so the depth's layout is the draw's to
// choose: ONE pass, the colour cleared by its load op, the depth changed to READ_ONLY once (not to ATTACHMENT_OPTIMAL
// for a clear-only pass and back).
TEST_CASE("6a (colour alone). A queued colour clear and a draw that only reads the depth (READ_ONLY), as draw() runs them:") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 17);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;   // (written by the pass before)
    reset_log();
    NvnState s{};
    const float rgba[4] = {0, 0, 0, 1};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    g_gfx_sampled.clear();
    g_gfx_depth_sampled = {&d32};
    g_draw_color_writes = 0x1;
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, g_targets, samples);
    Targets ro = g_targets;
    ro.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    sampled_depth_layouts(cmd, ro, false);
    EXPECT(g_begins.empty() && g_pass.pending.active,
           "6l: a colour clear alone waits through the sampled depth's layout change");
    begin_pass(cmd, ro);
    EXPECT((samples & (1u << 8)) && g_begins.size() == 1 && g_ends.empty() && g_clear_atts.empty() && !g_pass.pending.active,
           "6m: colour clear alone + READ_ONLY depth draw is ONE pass");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_begins[0].depth_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
               "6n: that pass clears the colour by its load op and loads the depth READ_ONLY");
    }
    EXPECT(g_pass.clears == 1 && g_pass.written == 1u, "6o: the clear counted in the draw's pass");
    EXPECT(g_trans.size() == 1 && g_trans[0].tex == &d32 && !g_trans[0].discard &&
               g_trans[0].to == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
           "6p: the depth changes layout once, to READ_ONLY");
    end_pass(cmd);
    g_gfx_depth_sampled.clear();
}

// 6b. draw_hazards flushes pending clear when a subsequent draw samples a target just cleared in pending.
TEST_CASE("6b. draw_hazards flushes pending clear when a subsequent draw samples a target just cleared in pending.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, &c1, nullptr, 1280, 720, 9);
    reset_log();
    NvnState s{};
    const float rgba[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    g_gfx_sampled = {&c0};
    g_gfx_depth_sampled.clear();
    g_draw_color_writes = 0x2; // writes c1, samples c0
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, g_targets, samples);
    EXPECT((samples & 1u) == 1u && g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active,
           "6d: draw_hazards flushed pending clear of sampled target c0 before draw pass");
    g_gfx_sampled.clear();
}

// 6b (self-sampling). The same clear, and a draw that samples c0 AND writes it: the hazard is the draw's own (left as
// it is, as in an open pass), so the clear stays for the draw's pass: one pass, cleared by its load op.
TEST_CASE("6b (self-sampling). The same clear, and a draw that samples c0 AND writes it: the hazard is the draw's own (left as") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, &c1, nullptr, 1280, 720, 18);
    reset_log();
    NvnState s{};
    const float rgba[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    g_gfx_sampled = {&c0};
    g_gfx_depth_sampled.clear();
    g_draw_color_writes = 0x1; // writes c0, samples c0
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    const uint16_t writes = draw_hazards(cmd, p, s, g_targets, samples);
    EXPECT((samples & 1u) && (writes & 1u) && g_begins.empty() && g_ends.empty() && g_pass.pending.active,
           "6q: a draw that samples and writes the cleared target does not flush the clear early");
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_ends.empty() && g_clear_atts.empty() &&
               g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR,
           "6r: the self-sampling draw's own pass clears the target by its load op");
    end_pass(cmd);
    g_gfx_sampled.clear();
    g_draw_color_writes = 0x1;
}

// 6c. A queued clear tells its targets at once, as begin_pass did when a clear opened the pass: a fresh colour
// target (never written, a texture pack's override on it) is gpu_written and detached before any pass begins. The
// draw right after builds its descriptors first, and build_descriptors lists a sampled texture only when it is
// gpu_written: with that the draw's hazard is seen and the clear is flushed before the draw's pass.
TEST_CASE("6c. A queued clear tells its targets at once, as begin_pass did when a clear opened the pass: a fresh colour") {
    g_clear_load_op = true;
    g_pass = Pass{};
    Texture fresh{0x6000, H<VkImage>(0x60), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, 1280, 720, 1, 1};
    Texture fresh_d{0x7000, H<VkImage>(0x70), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, 1280, 720, 1, 1};
    fresh.pack = true;
    g_targets = make_mrt(&fresh, &c1, &fresh_d, 1280, 720, 15);
    reset_log();
    NvnState s{};
    const float rgba[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    EXPECT(g_begins.empty() && g_pass.pending.active, "6e: clear of a fresh target deferred, no pass begun");
    EXPECT(fresh.gpu_written && !fresh.pack && fresh.rendered,
           "6f: queued colour clear marks its fresh target written and detaches its pack override before begin_pass");
    EXPECT(fresh_d.gpu_written && fresh_d.rendered, "6g: queued clear marks the pass's writable depth target too");
    g_gfx_sampled.clear();
    g_gfx_depth_sampled.clear();
    if (fresh.gpu_written) g_gfx_sampled.push_back(&fresh);   // (build_descriptors: `if (view && tex && tex->gpu_written)`)
    g_draw_color_writes = 0x2; // writes c1, samples the fresh target
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, g_targets, samples);
    EXPECT((samples & 1u) == 1u && g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active,
           "6h: the draw sampling the fresh cleared target flushed the clear before its own pass");
    if (g_begins.size() == 1) EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR, "6i: flushed as LOAD_OP_CLEAR");
    g_gfx_sampled.clear();
}

// 6d. The same for a fresh depth target a queued depth clear names.
TEST_CASE("6d. The same for a fresh depth target a queued depth clear names.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    Texture fresh_d{0x8000, H<VkImage>(0x80), VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, 1280, 720, 1, 1};
    fresh_d.pack = true;
    g_targets = make_mrt(&c0, nullptr, &fresh_d, 1280, 720, 16);
    reset_log();
    NvnState s{};
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    EXPECT(g_begins.empty() && g_pass.pending.active && fresh_d.gpu_written && !fresh_d.pack && fresh_d.rendered,
           "6j: queued depth clear marks its fresh target written and detaches its pack override before begin_pass");
    g_gfx_sampled.clear();
    if (fresh_d.gpu_written) g_gfx_sampled.push_back(&fresh_d);
    g_draw_color_writes = 0x1;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, g_targets, samples);
    EXPECT((samples & (1u << 8)) && g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active,
           "6k: the draw sampling the fresh cleared depth flushed the clear before its own pass");
    g_gfx_sampled.clear();
}

// 6e. A queued depth clear and a draw to OTHER targets that samples that depth, already READ_ONLY from the frame
// before. The clear's pass leaves the depth in ATTACHMENT_OPTIMAL, so it must be out before draw() checks the layout:
// checked first, the depth looks right, nothing is changed, the draw's begin_pass then flushes the clear and the draw
// samples a depth in ATTACHMENT_OPTIMAL.
TEST_CASE("6e. A queued depth clear and a draw to OTHER targets that samples that depth, already READ_ONLY from the frame") {
    g_clear_load_op = true;
    g_pass = Pass{};
    const Targets atA = make_mrt(&c0, nullptr, &d32, 1280, 720, 19);
    const Targets atB = make_mrt(&c_other, nullptr, nullptr, 640, 360, 20);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    reset_log();
    NvnState s{};
    g_targets = atA;
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    EXPECT(g_begins.empty() && g_pass.pending.active, "6s: depth clear queued");
    g_targets = atB;
    g_gfx_sampled = {&d32};
    g_gfx_depth_sampled = {&d32};
    g_draw_color_writes = 0x1;
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, atB, samples);
    sampled_depth_layouts(cmd, atB, false);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active && g_trans.size() == 2,
           "6t: the queued depth clear is flushed where the sampled depth's layout is checked");
    if (g_begins.size() == 1 && g_trans.size() == 2) {
        EXPECT(g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_trans[0].to == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL && g_trans[0].discard &&
                   g_trans[1].from == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
                   g_trans[1].to == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && !g_trans[1].discard,
               "6u: cleared in ATTACHMENT_OPTIMAL first, changed to READ_ONLY after");
    }
    begin_pass(cmd, atB);
    EXPECT(d32.layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && g_begins.size() == 2,
           "6v: the sampled depth is READ_ONLY when the sampling draw's pass begins");
    end_pass(cmd);
    g_gfx_sampled.clear();
    g_gfx_depth_sampled.clear();
}

// 6f. Colour clears alone, waiting for targets {c0, d32}, and a draw to OTHER targets that samples d32. Their pass
// attaches d32 in ATTACHMENT_OPTIMAL, so they cannot wait as in 6a: left waiting, the draw's begin_pass flushes them
// after d32 was made READ_ONLY, and the draw samples it in ATTACHMENT_OPTIMAL.
TEST_CASE("6f. Colour clears alone, waiting for targets {c0, d32}, and a draw to OTHER targets that samples d32. Their pass") {
    g_clear_load_op = true;
    g_pass = Pass{};
    const Targets atA = make_mrt(&c0, nullptr, &d32, 1280, 720, 24);
    const Targets atB = make_mrt(&c_other, nullptr, nullptr, 640, 360, 25);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    reset_log();
    NvnState s{};
    const float rgba[4] = {0, 0, 0, 1};
    g_targets = atA;
    clear_color_target(cmd, s, 0, rgba, 0xF);
    g_targets = atB;
    g_gfx_sampled = {&d32};
    g_gfx_depth_sampled = {&d32};
    g_draw_color_writes = 0x1;
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, atB, samples);
    sampled_depth_layouts(cmd, atB, false);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active,
           "6w: colour clears waiting for other targets go out before their depth's layout is checked");
    begin_pass(cmd, atB);
    EXPECT(d32.layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && g_begins.size() == 2,
           "6x: the depth other targets' waiting colour clears attach is READ_ONLY when the sampling draw's pass begins");
    end_pass(cmd);
    g_gfx_sampled.clear();
    g_gfx_depth_sampled.clear();
}

// 6g2. Colour clears alone, waiting for this draw's own targets, and a mesh draw on the compute fallback that samples
// their depth (review 131629 F1). The draw has no pass for the clears to go into: fallback_record ends the pass before
// its dispatch, so clears left waiting would go out then, attach the depth in ATTACHMENT_OPTIMAL and leave it so for
// the dispatch. They go out first, and the depth is READ_ONLY when the dispatch samples it.
TEST_CASE("6g2. Colour clears alone, waiting for this draw's own targets, and a mesh draw on the compute fallback that samples") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 26);
    d32.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    reset_log();
    NvnState s{};
    const float rgba[4] = {0, 0, 0, 1};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    g_gfx_sampled.clear();
    g_gfx_depth_sampled = {&d32};
    g_draw_color_writes = 0x1;
    g_draw_depth_writes = false;
    Program p{};
    uint16_t samples = 0;
    (void)draw_hazards(cmd, p, s, g_targets, samples);
    Targets ro = g_targets;
    ro.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    Program fallback{};
    fallback.fallback = true;
    DrawArgs mesh{};
    mesh.mesh = true;
    sampled_depth_layouts(cmd, ro, false, fallback, mesh);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active,
           "6y: a fallback mesh draw's own targets' waiting colour clears go out before its depth's layout");
    end_pass(cmd);   // (fallback_record's, before its dispatch)
    EXPECT(d32.layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL && g_begins.size() == 1,
           "6z: the depth is READ_ONLY when the fallback's dispatch samples it");
    g_gfx_depth_sampled.clear();
}

// 9. A burst's flush before run_submit lets replay_mu go (review 131629 F2): clears waiting go out in a pass of their
// own; an open pass with none waiting stays open, as main leaves it until the burst's next piece or its end.
TEST_CASE("9. A burst's flush before run_submit lets replay_mu go (review 131629 F2): clears waiting go out in a pass of their") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, nullptr, 1280, 720, 27);
    reset_log();
    NvnState s{};
    const float rgba[4] = {0, 0, 0, 1};
    clear_color_target(cmd, s, 0, rgba, 0xF);
    flush_pending_clears(cmd);
    EXPECT(g_begins.size() == 1 && g_ends.size() == 1 && !g_pass.pending.active && !g_pass.open &&
               g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR,
           "9a: a burst's waiting clears go out in a pass of their own");
    begin_pass(cmd, g_targets);
    g_pass.draws = 1;
    flush_pending_clears(cmd);
    EXPECT(g_pass.open && g_ends.size() == 1 && g_begins.size() == 2,
           "9b: an open pass with no clear waiting stays open");
    end_pass(cmd);
    g_clear_load_op = false;
    g_pass = Pass{};
    reset_log();
    clear_color_target(cmd, s, 0, rgba, 0xF);
    const size_t begins = g_begins.size(), ends = g_ends.size();
    flush_pending_clears(cmd);
    EXPECT(g_begins.size() == begins && g_ends.size() == ends && !g_pass.pending.active,
           "9c: with the switch off nothing waits, and the flush does nothing");
    end_pass(cmd);
    g_clear_load_op = true;
}

// 10. The switch's reader: unset, on; a recording the A/B gives 0, off; one it gives 1, on.
TEST_CASE("10. The switch's reader: unset, on; a recording the A/B gives 0, off; one it gives 1, on.") {
    const bool was = g_clear_load_op;
    g_ab = -1, clear_load_op_begin_recording();
    const bool normal = g_clear_load_op;
    g_ab = 0, clear_load_op_begin_recording();
    const bool off = g_clear_load_op;
    g_ab = 1, clear_load_op_begin_recording();
    EXPECT(normal && !off && g_clear_load_op, "10a: on by default, =0 off, =1 on, by recording");
    g_ab = -1, g_clear_load_op = was;
}

// 7a. Full-rect clear followed by partial-rect clear on SAME targets -> full-rect uses LOAD_OP_CLEAR, partial uses vkCmdClearAttachments in same pass.
TEST_CASE("7a. Full-rect clear followed by partial-rect clear on SAME targets -> full-rect uses LOAD_OP_CLEAR, partial uses vkCmdClearAttachments in same pass.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, &c1, nullptr, 1280, 720, 10);
    reset_log();
    NvnState s{};
    const float r0[4] = {0, 0, 0, 1}, r1[4] = {1, 1, 1, 1};
    clear_color_target(cmd, s, 0, r0, 0xF);
    s.scissor = {{10, 20}, {100, 50}};
    clear_color_target(cmd, s, 1, r1, 0xF);
    EXPECT(g_begins.size() == 1 && g_ends.empty() && g_clear_atts.size() == 1,
           "7a: partial clear consumed pending full-rect clear into same pass + 1 vkCmdClearAttachments");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].color_load[1] == VK_ATTACHMENT_LOAD_OP_LOAD,
               "7b: c0 cleared via LOAD_OP_CLEAR, c1 loaded for partial clear");
    }
    EXPECT(g_pass.clears == 2 && g_pass.written == 0x3, "7c: clears=2, written=c0|c1");
    end_pass(cmd);
}

// 7b. Full-rect clear followed by masked clear (mask != 0xF) on SAME targets -> coalesced into 1 pass.
TEST_CASE("7b. Full-rect clear followed by masked clear (mask != 0xF) on SAME targets -> coalesced into 1 pass.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, &c1, nullptr, 1280, 720, 11);
    reset_log();
    NvnState s{};
    const float r0[4] = {0, 0, 0, 1}, r1[4] = {1, 0, 0, 1};
    clear_color_target(cmd, s, 0, r0, 0xF);
    clear_color_target(cmd, s, 1, r1, 0x3); // RG only
    EXPECT(g_begins.size() == 1 && g_ends.empty() && g_clear_atts.empty() && g_masked_draws == 1,
           "7d: masked clear consumed pending full-rect clear into same pass + 1 masked draw");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                   g_begins[0].color_load[1] == VK_ATTACHMENT_LOAD_OP_LOAD,
               "7e: c0 LOAD_OP_CLEAR, c1 LOAD_OP_LOAD for masked draw");
    }
    EXPECT(g_desc_disturbed == 1, "7k: the masked clear's draw invalidates the descriptors once");
    end_pass(cmd);
}

// 7c. clear_after_draws: clear after a draw closes the open pass first, then defers new full-rect clear into next pass.
TEST_CASE("7c. clear_after_draws: clear after a draw closes the open pass first, then defers new full-rect clear into next pass.") {
    g_clear_load_op = true;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 12);
    reset_log();
    begin_pass(cmd, g_targets);
    g_pass.draws = 3;
    NvnState s{};
    const float r0[4] = {0, 0, 0, 1};
    clear_color_target(cmd, s, 0, r0, 0xF);
    EXPECT(g_ends.size() == 1 && g_begins.size() == 1 && g_pass.pending.active,
           "7f: clear_after_draws closed pass with draws and deferred new full-rect clear");
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 2 && g_clear_atts.empty() &&
               g_begins[1].color_load[0] == VK_ATTACHMENT_LOAD_OP_CLEAR,
           "7g: next draw opens new pass with LOAD_OP_CLEAR");
    end_pass(cmd);
}

// 7d. A colour clear clipped to nothing, both ways the switch is: it opens the targets' pass (they are told they
// are written, a texture pack's override detached) and clears nothing, as before the switch. Not queued, not counted.
TEST_CASE("7d. A colour clear clipped to nothing, both ways the switch is: it opens the targets' pass (they are told they") {
    for (int on = 0; on < 2; on++) {
        g_clear_load_op = on != 0;
        g_pass = Pass{};
        Texture fresh{0x9000, H<VkImage>(0x90), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, 1280, 720, 1, 1};
        fresh.pack = true;
        g_targets = make_mrt(&fresh, nullptr, nullptr, 1280, 720, 21 + on);
        reset_log();
        NvnState s{};
        const int64_t n0 = st_clears, lo0 = st_load_op_clears;
        const float r0[4] = {1, 1, 1, 1};
        g_clip_empty = true;
        clear_color_target(cmd, s, 0, r0, 0xF);
        g_clip_empty = false;
        EXPECT(g_begins.size() == 1 && g_ends.empty() && g_clear_atts.empty() && !g_pass.pending.active && g_pass.open &&
                   fresh.gpu_written && !fresh.pack && fresh.rendered == 1,
               "7h: a clear clipped to nothing opens its targets' pass and tells them, either way the switch is");
        if (g_begins.size() == 1) EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD, "7i: and clears nothing");
        EXPECT(st_clears == n0 && st_load_op_clears == lo0 && g_pass.clears == 0 && g_pass.written == 0,
               "7j: a clear clipped to nothing is not counted");
        end_pass(cmd);
    }
}

// 8. RX_VK_CLEAR_LOAD_OP=0 -> reverts to exact old behavior (LOAD_OP_LOAD + vkCmdClearAttachments).
TEST_CASE("8. RX_VK_CLEAR_LOAD_OP=0 -> reverts to exact old behavior (LOAD_OP_LOAD + vkCmdClearAttachments).") {
    g_clear_load_op = false;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 13);
    reset_log();
    NvnState s{};
    const int64_t n0 = st_clears, lo0 = st_load_op_clears;
    const float r0[4] = {0.2f, 0.3f, 0.4f, 1.0f};
    clear_color_target(cmd, s, 0, r0, 0xF);
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_clear_atts.size() == 2 && !g_pass.pending.active,
           "8a: RX_VK_CLEAR_LOAD_OP=0 opens pass immediately and emits 2 vkCmdClearAttachments (color + depth)");
    if (g_begins.size() == 1) {
        EXPECT(g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_LOAD,
               "8b: RX_VK_CLEAR_LOAD_OP=0 uses LOAD_OP_LOAD for color and depth when color cleared first");
    }
    EXPECT(st_clears - n0 == 2 && st_load_op_clears == lo0,
           "8c: RX_VK_CLEAR_LOAD_OP=0, colour first: 2 clears, none by a load op");
    end_pass(cmd);
}

// 8 (depth first). RX_VK_CLEAR_LOAD_OP=0 as before the switch: the depth clear opens the pass at once and is its
// load op (counted as one: it is no vkCmdClearAttachments), the colour clear after it a vkCmdClearAttachments.
TEST_CASE("8 (depth first). RX_VK_CLEAR_LOAD_OP=0 as before the switch: the depth clear opens the pass at once and is its") {
    g_clear_load_op = false;
    g_pass = Pass{};
    g_targets = make_mrt(&c0, nullptr, &d32, 1280, 720, 23);
    reset_log();
    NvnState s{};
    const int64_t n0 = st_clears, lo0 = st_load_op_clears;
    const float r0[4] = {0.2f, 0.3f, 0.4f, 1.0f};
    clear_depth_stencil(cmd, s, 1.0f, true, 0, 0);
    EXPECT(g_begins.size() == 1 && g_clear_atts.empty() && g_pass.open && !g_pass.pending.active,
           "8d: RX_VK_CLEAR_LOAD_OP=0, depth first: the depth clear opens the pass at once, nothing queued");
    clear_color_target(cmd, s, 0, r0, 0xF);
    begin_pass(cmd, g_targets);
    EXPECT(g_begins.size() == 1 && g_ends.empty() && g_clear_atts.size() == 1 && !g_pass.pending.active,
           "8e: RX_VK_CLEAR_LOAD_OP=0, depth first: one pass, the colour by 1 vkCmdClearAttachments");
    if (g_begins.size() == 1 && g_clear_atts.size() == 1) {
        EXPECT(g_begins[0].depth_load == VK_ATTACHMENT_LOAD_OP_CLEAR && g_begins[0].ds_val.depth == 1.0f &&
                   g_begins[0].color_load[0] == VK_ATTACHMENT_LOAD_OP_LOAD &&
                   g_clear_atts[0].aspect == VK_IMAGE_ASPECT_COLOR_BIT,
               "8f: RX_VK_CLEAR_LOAD_OP=0, depth first: depth by the pass's load op, colour loaded then cleared");
    }
    EXPECT(st_clears - n0 == 2 && st_load_op_clears - lo0 == 1,
           "8g: RX_VK_CLEAR_LOAD_OP=0, depth first: 2 clears, the depth's one by a load op");
    end_pass(cmd);
}

// Verify aggregate stats counters were accurately maintained across all cases.
TEST_CASE("the counters over every case before (doctest runs the cases in file order)") {
    EXPECT(work_since_barrier, "stats: work_since_barrier set");
    EXPECT(st_passes > 0 && st_clears > 0 && st_load_op_clears > 0 && st_masked_clears == 1,
           "stats: passes, clears, load_op_clears, masked_clears counters updated");
    EXPECT(st_load_op_clears < st_clears,
           "stats: load_op_clears excludes partial, masked and vkCmdClearAttachments clears");
    EXPECT(g_barriers > 0 && g_desc_disturbed >= 0, "stats: barriers and descriptor invalidation tracked");
}

TEST_CASE("run_submit sends a burst's waiting clears out under replay_mu, ahead of a stop's return") {
    // (run_submit holds replay_mu from its first statement to its return; replay/occ_report_list.cpp runs the flush)
    const std::string run = repo_block("gpu/vk/vk_replay.cpp", "bool run_submit(");
    const std::string body = run.substr(run.find('{') + 1);
    CHECK(body.substr(body.find_first_not_of(" \n")).rfind("std::lock_guard lk(replay_mu);", 0) == 0);
    src_in_order(run, {"std::lock_guard lk(replay_mu);", "else if (rec_cur) flush_pending_clears(rec_cur->cmd);",
                       "if (stop) return false;"});
}

TEST_CASE("draw_begin_recording reads the switch for each recording") {
    src_has_all(repo_block("gpu/vk/vk_draw.cpp", "void draw_begin_recording("), {"clear_load_op_begin_recording();"});
}
