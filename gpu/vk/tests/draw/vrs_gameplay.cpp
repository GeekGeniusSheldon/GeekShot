// RX_VK_VRS gameplay gating (vk_draw.cpp, cut): vrs_gameplay_active_locked stays false without a confirmed
// gameplay upscale (menus/movies/loading), holds true for up to 2 frames after one, and vrs_note_upscale_dispatch
// stamps post_bloom = true and last_gameplay_frame for both known gameplay networks and matching dlss=0 scene upscales.
#include "check.h"
#include "std_all.h"
#include "vrs_adaptive.h"
#include <vulkan/vulkan_core.h>

namespace pre_bloom {
struct Frame {};
struct Trigger {};
}
struct Texture {
    uint32_t width = 0, height = 0;
    VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
};
struct Desc { uint32_t handle = 0; VkFormat format = VK_FORMAT_UNDEFINED; bool is_written = false; };
struct StageInfo {
    bool stores_global_memory = false;
    bool stores_frag_depth = false;
    bool stores_sample_mask = false;
    bool uses_derivatives = false;
    bool uses_quad_shuffles = false;
    std::vector<Desc> texture_descriptors;
    std::vector<Desc> storage_buffers_descriptors;
    std::vector<Desc> image_buffer_descriptors;
    std::vector<Desc> image_descriptors;
};
struct Stage { VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT; StageInfo info; };
struct Program {
    uint64_t key = 0;
    bool upscale = false;
    std::vector<Stage> stages;
};
struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T*;
struct VrsRetiredImage {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint64_t retire_val = 0;
    uint64_t ring = UINT64_MAX;
};
struct VrsAttachImage {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t tw = 0, th = 0;
    bool has_storage = false;
    uint64_t attached_frame = 0;
    uint64_t lru_seq = 0;
};
#include "cut/vrs_adaptive_image_struct.inc"
;
struct VrsCache {
    std::mutex mu;
    std::unordered_map<uint64_t, VrsAttachImage> entries;
    std::unordered_map<uint64_t, VrsAdaptiveImage> adaptive;
    uint64_t last_hist_key = 0;
    uint64_t seq = 0;
    std::vector<VrsRetiredImage> retired;
    std::atomic<uint32_t> retired_count{0};
};
static VrsCache g_vrs_cache;
static VrsCache& vrs_cache() { return g_vrs_cache; }
static uint64_t g_timeline_done = 0;
static std::vector<VrsRetiredImage> g_drained;
static uint64_t vk_timeline_completed() { return g_timeline_done; }
static void vrs_drain_retired(std::vector<VrsRetiredImage>& ready) {
    g_drained.insert(g_drained.end(), ready.begin(), ready.end());
}
struct NvnState {};
enum class ViewUse { Sample, Storage };

static bool g_temporal_scene = false;
static uint64_t g_frame = 1;
static Texture* g_in = nullptr;
static Texture* g_out = nullptr;
static uint32_t g_level = 0;
static bool g_pair_ok = true;
static VkImageView g_in_view = (VkImageView)(uintptr_t)0x1234;
static VkFormat g_in_view_format = VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
static VkFormat last_view_format = VK_FORMAT_UNDEFINED;

static bool temporal_scene_now() { return g_temporal_scene; }
static uint64_t texture_frame_no() { return g_frame; }
static bool upscale_program(const Program& p) { return p.upscale; }
static bool gameplay_network(uint64_t key) { return key == 0x1001; }
static bool fixed_share_network(uint64_t key) { return key == 0x1002; }
static uint32_t handle_of(const NvnState&, const Stage&, const Desc& d, uint32_t) { return d.handle; }
static VkFormat image_format(VkFormat f) { return f; }
static bool temporal_sharpen_pair(VkFormat, VkFormat) { return g_pair_ok; }
static VkImageView texture_view_of(uint32_t h, VkImageViewType, ViewUse, VkFormat, Texture** out, uint32_t* level = nullptr) {
    last_view_format = VK_FORMAT_UNDEFINED;
    if (h == 1) {
        *out = g_in;
        last_view_format = g_in_view_format;
        return g_in_view;
    } else if (h == 2) {
        *out = g_out;
        if (level) *level = g_level;
        return (VkImageView)(uintptr_t)0x5678;
    } else {
        *out = nullptr;
        return VK_NULL_HANDLE;
    }
}

#include "cut/vrs_state_struct.inc"
;
#include "cut/vrs_gameplay_active.inc"
static VrsState& vrs_state() { static VrsState s; return s; }
static void vrs_sync_frame_locked(VrsState& v, uint64_t frame) {
    if (frame == v.frame) return;
    v.frame = frame;
    v.scene = nullptr;
    v.scene_w = v.scene_h = 0;
    v.post_bloom = false;
}
static std::atomic<uint64_t> g_vrs_state_epoch{1};
#include "cut/vrs_note_upscale.inc"
#include "cut/vrs_overlay_mask.inc"

static Program make_prog(uint64_t key, bool upscale = true) {
    Program p;
    p.key = key;
    p.upscale = upscale;
    Stage st;
    st.info.texture_descriptors.push_back({1, VK_FORMAT_B10G11R11_UFLOAT_PACK32});
    st.info.image_descriptors.push_back({2, VK_FORMAT_R16G16B16A16_SFLOAT});
    p.stages.push_back(st);
    return p;
}

TEST_CASE("vrs_gameplay_active_locked stays false without upscale and holds for 2 frames") {
    VrsState v{};
    g_temporal_scene = false;
    CHECK(!vrs_gameplay_active_locked(v, 0));
    CHECK(!vrs_gameplay_active_locked(v, 10));

    v.last_gameplay_frame = 10;
    CHECK(!vrs_gameplay_active_locked(v, 9));
    CHECK(vrs_gameplay_active_locked(v, 10));
    CHECK(vrs_gameplay_active_locked(v, 11));
    CHECK(vrs_gameplay_active_locked(v, 12));
    CHECK(!vrs_gameplay_active_locked(v, 13));

    g_temporal_scene = true;
    CHECK(vrs_gameplay_active_locked(v, 100));
    g_temporal_scene = false;
}

static void reset_vrs(VrsState& v, uint64_t frame) {
    v.frame = frame;
    v.scene = nullptr;
    v.scene_w = v.scene_h = 0;
    v.post_bloom = false;
    v.last_gameplay_frame = 0;
}

TEST_CASE("vrs_note_upscale_dispatch stamps post_bloom and last_gameplay_frame") {
    VrsState& v = vrs_state();
    NvnState s{};
    Texture in{1920, 1080, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    Texture out{2880, 1800, VK_FORMAT_R16G16B16A16_SFLOAT};
    g_in = &in;
    g_out = &out;
    g_level = 0;
    g_pair_ok = true;
    g_temporal_scene = false;

    // Non-upscale program ignored.
    reset_vrs(v, 5);
    g_frame = 5;
    const uint64_t epoch0 = g_vrs_state_epoch.load(std::memory_order_relaxed);
    vrs_note_upscale_dispatch(s, make_prog(0x1001, false));
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);
    CHECK(g_vrs_state_epoch.load(std::memory_order_relaxed) == epoch0);

    // Unknown dlss=0 upscale with no matching scene ignored.
    reset_vrs(v, 6);
    g_frame = 6;
    vrs_note_upscale_dispatch(s, make_prog(0x2002, true));
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);

    // Unknown dlss=0 upscale matching v.scene dimensions (ow > in.width) activates and sets post_bloom.
    reset_vrs(v, 7);
    g_frame = 7;
    v.scene = &in;
    v.scene_w = 1920;
    v.scene_h = 1080;
    vrs_note_upscale_dispatch(s, make_prog(0x2002, true));
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 7);
    CHECK(g_vrs_state_epoch.load(std::memory_order_relaxed) > epoch0);
    CHECK(vrs_gameplay_active_locked(v, 7));
    CHECK(vrs_gameplay_active_locked(v, 9));
    CHECK(!vrs_gameplay_active_locked(v, 10));

    // Same-size unknown dispatch must not stamp even when scene matches.
    out.width = 1920;
    out.height = 1080;
    reset_vrs(v, 8);
    g_frame = 8;
    v.scene = &in;
    v.scene_w = 1920;
    v.scene_h = 1080;
    vrs_note_upscale_dispatch(s, make_prog(0x2002, true));
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);

    // Known gameplay network stamps even at same size (e.g. 100% network).
    vrs_note_upscale_dispatch(s, make_prog(0x1001, true));
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 8);

    // Known fixed-share network stamps via dispatch path and forwards the resolved RGB9E5 view & format (not raw in->format).
    reset_vrs(v, 9);
    g_frame = 9;
    Texture* noted_in = nullptr;
    VkImageView noted_view = VK_NULL_HANDLE;
    VkFormat noted_fmt = VK_FORMAT_UNDEFINED;
    vrs_note_upscale_dispatch(s, make_prog(0x1002, true), &noted_in, &noted_view, &noted_fmt);
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 9);
    CHECK(noted_in == &in);
    CHECK(noted_view == g_in_view);
    CHECK(noted_fmt == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
    CHECK(noted_fmt != in.format);
}

TEST_CASE("vrs_note_upscale_pair handles upscale fallback stub path") {
    VrsState& v = vrs_state();
    Texture in{1280, 720, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    Texture out{1920, 1080, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    g_pair_ok = true;
    g_temporal_scene = false;

    // Known gameplay/fixed-share pair stamps even without v.scene.
    reset_vrs(v, 20);
    g_frame = 20;
    vrs_note_upscale_pair(true, &in, &out, 0);
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 20);
    CHECK(vrs_gameplay_active_locked(v, 22));
    CHECK(!vrs_gameplay_active_locked(v, 23));

    // Unknown pair with no matching v.scene is ignored.
    reset_vrs(v, 21);
    g_frame = 21;
    vrs_note_upscale_pair(false, &in, &out, 0);
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);

    // Unknown pair matching v.scene and growing in width stamps.
    v.scene = &in;
    v.scene_w = 1280;
    v.scene_h = 720;
    vrs_note_upscale_pair(false, &in, &out, 0);
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 21);

    // Unknown same-size pair is ignored even when v.scene matches.
    Texture same{1280, 720, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    reset_vrs(v, 22);
    g_frame = 22;
    v.scene = &in;
    v.scene_w = 1280;
    v.scene_h = 720;
    vrs_note_upscale_pair(false, &in, &same, 0);
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);

    // Non-sharpen pair (e.g. movie RGBA8) and null pointers are ignored even when known.
    g_pair_ok = false;
    reset_vrs(v, 23);
    g_frame = 23;
    vrs_note_upscale_pair(true, &in, &out, 0);
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);
    g_pair_ok = true;
    vrs_note_upscale_pair(true, nullptr, &out, 0);
    vrs_note_upscale_pair(true, &in, nullptr, 0);
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);
}

#include "cut/vrs_retired_and_memwrite.inc"

TEST_CASE("vrs_collect_retired retains sentinel zero forever and drains completed entries") {
    auto& c = vrs_cache();
    c.retired.clear();
    c.retired.push_back({(VkImage)(uintptr_t)1, nullptr, (VkImageView)(uintptr_t)11, 0, 0});   // sentinel: keep forever
    c.retired.push_back({(VkImage)(uintptr_t)2, nullptr, (VkImageView)(uintptr_t)22, 5, 1});   // due once done >= 5
    c.retired.push_back({(VkImage)(uintptr_t)3, nullptr, (VkImageView)(uintptr_t)33, 10, 2});  // not yet due
    c.retired_count.store((uint32_t)c.retired.size(), std::memory_order_relaxed);
    g_drained.clear();

    g_timeline_done = 7;
    vrs_collect_retired();
    CHECK(g_drained.size() == 1);
    CHECK(g_drained[0].retire_val == 5);
    CHECK(c.retired.size() == 2);
    CHECK(c.retired_count.load(std::memory_order_relaxed) == 2);

    g_timeline_done = UINT64_MAX - 1;
    vrs_collect_retired();
    CHECK(g_drained.size() == 2);
    CHECK(g_drained[1].retire_val == 10);
    CHECK(c.retired.size() == 1);
    CHECK(c.retired[0].retire_val == 0);
    CHECK(c.retired_count.load(std::memory_order_relaxed) == 1);
}

TEST_CASE("vrs_frag_keeps_1x1 detects fragment storage, global writes, derivatives, and quad shuffles") {
    Program ro;
    Stage vert{VK_SHADER_STAGE_VERTEX_BIT, {}};
    vert.info.stores_global_memory = true;
    Stage frag_ro{VK_SHADER_STAGE_FRAGMENT_BIT, {}};
    frag_ro.info.storage_buffers_descriptors.push_back({1, VK_FORMAT_UNDEFINED, false});
    frag_ro.info.image_descriptors.push_back({2, VK_FORMAT_UNDEFINED, false});
    ro.stages = {vert, frag_ro};
    CHECK(!vrs_frag_keeps_1x1(ro));

    Program gmem = ro;
    gmem.stages[1].info.stores_global_memory = true;
    CHECK(vrs_frag_keeps_1x1(gmem));

    Program ssbo = ro;
    ssbo.stages[1].info.storage_buffers_descriptors[0].is_written = true;
    CHECK(vrs_frag_keeps_1x1(ssbo));

    Program img = ro;
    img.stages[1].info.image_descriptors[0].is_written = true;
    CHECK(vrs_frag_keeps_1x1(img));

    Program vert_depth = ro;
    vert_depth.stages[0].info.stores_frag_depth = true;
    vert_depth.stages[0].info.stores_sample_mask = true;
    CHECK(!vrs_frag_keeps_1x1(vert_depth));

    Program frag_depth = ro;
    frag_depth.stages[1].info.stores_frag_depth = true;
    CHECK(vrs_frag_keeps_1x1(frag_depth));

    Program sample_mask = ro;
    sample_mask.stages[1].info.stores_sample_mask = true;
    CHECK(vrs_frag_keeps_1x1(sample_mask));

    Program imgbuf = ro;
    imgbuf.stages[1].info.image_buffer_descriptors.push_back({3, VK_FORMAT_UNDEFINED, true});
    CHECK(vrs_frag_keeps_1x1(imgbuf));

    Program vert_deriv = ro;
    vert_deriv.stages[0].info.uses_derivatives = true;
    vert_deriv.stages[0].info.uses_quad_shuffles = true;
    CHECK(!vrs_frag_keeps_1x1(vert_deriv));

    Program frag_deriv = ro;
    frag_deriv.stages[1].info.uses_derivatives = true;
    CHECK(vrs_frag_keeps_1x1(frag_deriv));

    Program frag_quad = ro;
    frag_quad.stages[1].info.uses_quad_shuffles = true;
    CHECK(vrs_frag_keeps_1x1(frag_quad));
}

TEST_CASE("vrs pass_cache_hit validates epoch, post_bloom learned state, and empty depth draws") {
    using mkwvk::vrs_adaptive::pass_cache_hit;
    // (a) Same frame & epoch hits for repeated scene-pass draw, learned post-bloom, or empty depth-only draw.
    CHECK(pass_cache_hit(10, 5, true, false, 10, 5, 1, false));
    CHECK(pass_cache_hit(10, 5, false, true, 10, 5, 1, false));
    CHECK(pass_cache_hit(10, 5, false, false, 10, 5, 0, true));

    // (b) Epoch or frame bump forces a miss so cross-thread pre_bloom late detection always runs.
    CHECK(!pass_cache_hit(10, 5, true, false, 10, 6, 1, false));
    CHECK(!pass_cache_hit(10, 5, false, true, 11, 5, 1, false));

    // (c) Premature post_bloom without pre.ran (post_bloom_learned=false) must miss so pre_bloom::learn() runs.
    CHECK(!pass_cache_hit(10, 5, false, false, 10, 5, 1, false));
    CHECK(!pass_cache_hit(10, 5, false, false, 10, 5, 0, false));
}

TEST_CASE("vrs_debug_pick_mask_locked displays only the mask attached for the current frame") {
    VrsCache& c = vrs_cache();
    c.entries.clear();
    c.adaptive.clear();
    c.last_hist_key = 0;
    c.seq = 0;

    const uint32_t w = 1600, h = 900;
    const uint64_t key = ((uint64_t)w << 32) | h;
    VrsAttachImage stat{};
    stat.image = (VkImage)(uintptr_t)0x900;
    stat.view = (VkImageView)(uintptr_t)0x901;
    stat.tw = 200;
    stat.th = 113;
    stat.has_storage = true;
    c.entries[key] = stat;

    VrsAdaptiveImage e{};
    e.image[0] = (VkImage)(uintptr_t)0x100;
    e.view[0] = (VkImageView)(uintptr_t)0x101;
    e.image[1] = (VkImage)(uintptr_t)0x200;
    e.view[1] = (VkImageView)(uintptr_t)0x201;
    e.tw = 200;
    e.th = 113;
    c.adaptive[key] = e;

    VkImage img = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t mw = 0, mh = 0;

    // Frame 1 (cold miss): scene renders at 1x1, then adaptive dispatch publishes slot 0.
    CHECK(vrs_adaptive_view(w, h, 1) == VK_NULL_HANDLE);
    c.adaptive[key].layout[0] = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    c.adaptive[key].ready_slot = 0;
    c.adaptive[key].ready_frame = 1;
    CHECK(!vrs_debug_pick_mask_locked(c, key, 6, 1, img, view, mw, mh));

    // Frame 2: scene attaches slot 0, then adaptive dispatch publishes slot 1.
    // Overlay for frame 2 must display slot 0 (actually attached), not slot 1 (next frame's).
    CHECK(vrs_adaptive_view(w, h, 2) == e.view[0]);
    c.adaptive[key].layout[1] = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    c.adaptive[key].ready_slot = 1;
    c.adaptive[key].ready_frame = 2;
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(vrs_debug_pick_mask_locked(c, key, 6, 2, img, view, mw, mh));
    CHECK(img == e.image[0]);
    CHECK(view == e.view[0]);
    CHECK(mw == 200);
    CHECK(mh == 113);

    // Frame 3 (cold DRS resize / unattached frame): stale attached_frame=2 must not show on frame 3.
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(!vrs_debug_pick_mask_locked(c, key, 6, 3, img, view, mw, mh));

    // Mode 5 (static foveated): cached mask from an earlier frame must NOT tint an unattached frame.
    CHECK(!vrs_debug_pick_mask_locked(c, key, 5, 3, img, view, mw, mh));

    // Mode 5 (static foveated): displays the static mask once attached for frame 3.
    c.entries[key].attached_frame = 3;
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(vrs_debug_pick_mask_locked(c, key, 5, 3, img, view, mw, mh));
    CHECK(img == stat.image);
    CHECK(view == stat.view);

    // Mode 6 pipeline-creation fallback (unsupported=false, static mask attached for frame 4) displays static mask.
    c.entries[key].attached_frame = 4;
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(vrs_debug_pick_mask_locked(c, key, 6, 4, img, view, mw, mh));
    CHECK(img == stat.image);
    CHECK(view == stat.view);

    // Mode 6 with unsupported adaptive entry shows static mask only when attached for that frame.
    c.adaptive[key].unsupported = true;
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(!vrs_debug_pick_mask_locked(c, key, 6, 5, img, view, mw, mh));
    c.entries[key].attached_frame = 5;
    img = VK_NULL_HANDLE; view = VK_NULL_HANDLE; mw = mh = 0;
    CHECK(vrs_debug_pick_mask_locked(c, key, 6, 5, img, view, mw, mh));
    CHECK(img == stat.image);
    CHECK(view == stat.view);
}

TEST_CASE("mode_from_setting and preset_from_setting map all 5 UI options and clamp when unsupported") {
    using mkwvk::vrs_adaptive::mode_from_setting;
    using mkwvk::vrs_adaptive::preset_from_setting;

    CHECK(mode_from_setting(0, false, false) == 0);
    CHECK(mode_from_setting(1, false, false) == 6);
    CHECK(mode_from_setting(2, false, false) == 6);
    CHECK(mode_from_setting(3, false, false) == 6);
    CHECK(mode_from_setting(4, false, false) == 5);   // Fixed focal -> static radial foveated (not adaptive)
    CHECK(mode_from_setting(5, false, false) == 0);
    CHECK(mode_from_setting(-1, false, false) == 0);

    CHECK(mode_from_setting(1, true, true) == 6);
    CHECK(mode_from_setting(4, true, true) == 5);
    CHECK(mode_from_setting(1, true, false) == 0);
    CHECK(mode_from_setting(2, true, false) == 0);
    CHECK(mode_from_setting(3, true, false) == 0);
    CHECK(mode_from_setting(4, true, false) == 0);

    CHECK(preset_from_setting(0) == 1);
    CHECK(preset_from_setting(1) == 0);   // Quality
    CHECK(preset_from_setting(2) == 1);   // Balanced
    CHECK(preset_from_setting(3) == 2);   // Performance
    CHECK(preset_from_setting(4) == 1);   // Fixed focal (unused, balanced default)
}
