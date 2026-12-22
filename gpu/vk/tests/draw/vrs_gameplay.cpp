// RX_VK_VRS gameplay gating (vk_draw.cpp, cut): vrs_gameplay_active_locked stays false without a confirmed
// gameplay upscale (menus/movies/loading), holds true for up to 2 frames after one, and vrs_note_upscale_dispatch
// stamps post_bloom = true and last_gameplay_frame for both known gameplay networks and matching dlss=0 scene upscales.
#include "check.h"
#include "std_all.h"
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
struct VrsCache {
    std::mutex mu;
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

static bool temporal_scene_now() { return g_temporal_scene; }
static uint64_t texture_frame_no() { return g_frame; }
static bool upscale_program(const Program& p) { return p.upscale; }
static bool gameplay_network(uint64_t key) { return key == 0x1001; }
static bool fixed_share_network(uint64_t key) { return key == 0x1002; }
static uint32_t handle_of(const NvnState&, const Stage&, const Desc& d, uint32_t) { return d.handle; }
static VkFormat image_format(VkFormat f) { return f; }
static bool temporal_sharpen_pair(VkFormat, VkFormat) { return g_pair_ok; }
static void texture_view_of(uint32_t h, VkImageViewType, ViewUse, VkFormat, Texture** out, uint32_t* level = nullptr) {
    if (h == 1) *out = g_in;
    else if (h == 2) {
        *out = g_out;
        if (level) *level = g_level;
    } else {
        *out = nullptr;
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
#include "cut/vrs_note_upscale.inc"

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
    vrs_note_upscale_dispatch(s, make_prog(0x1001, false));
    CHECK(!v.post_bloom);
    CHECK(v.last_gameplay_frame == 0);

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

    // Known fixed-share network stamps via dispatch path.
    reset_vrs(v, 9);
    g_frame = 9;
    vrs_note_upscale_dispatch(s, make_prog(0x1002, true));
    CHECK(v.post_bloom);
    CHECK(v.last_gameplay_frame == 9);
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

TEST_CASE("vrs_frag_writes_memory detects fragment storage and global writes only") {
    Program ro;
    Stage vert{VK_SHADER_STAGE_VERTEX_BIT, {}};
    vert.info.stores_global_memory = true;
    Stage frag_ro{VK_SHADER_STAGE_FRAGMENT_BIT, {}};
    frag_ro.info.storage_buffers_descriptors.push_back({1, VK_FORMAT_UNDEFINED, false});
    frag_ro.info.image_descriptors.push_back({2, VK_FORMAT_UNDEFINED, false});
    ro.stages = {vert, frag_ro};
    CHECK(!vrs_frag_writes_memory(ro));

    Program gmem = ro;
    gmem.stages[1].info.stores_global_memory = true;
    CHECK(vrs_frag_writes_memory(gmem));

    Program ssbo = ro;
    ssbo.stages[1].info.storage_buffers_descriptors[0].is_written = true;
    CHECK(vrs_frag_writes_memory(ssbo));

    Program img = ro;
    img.stages[1].info.image_descriptors[0].is_written = true;
    CHECK(vrs_frag_writes_memory(img));

    Program imgbuf = ro;
    imgbuf.stages[1].info.image_buffer_descriptors.push_back({3, VK_FORMAT_UNDEFINED, true});
    CHECK(vrs_frag_writes_memory(imgbuf));
}
