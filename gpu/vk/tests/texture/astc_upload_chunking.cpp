// Large GPU ASTC uploads split across bounded queue submissions (#1040, #1730): upload_astc_gpu() and the recording's upload
// state, cut out of vk_texture.cpp into a Vulkan spy, flush the upload command buffer every RX_VK_ASTC_CHUNK_MPX million
// decoded texels (16 by default, 0 never), write every slice once in order, and keep the barriers and pipelines right after a
// flush. Each case runs in a process of its own: the switches are read once, into statics.
#include "self_run.h"
#include "std_all.h"
#include <optional>
#include <tuple>
#include <utility>
#include <sstream>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
struct VkCommandBuffer_T { int id; };
struct VkImage_T { int id; };
struct VkImageView_T { uint32_t level, base_layer, layer_count; bool scratch; };
struct VkBuffer_T { int id; };
struct VkPipeline_T { int id; };
struct VkPipelineLayout_T { int id; };
struct VmaAllocation_T { int id; };
using VmaAllocation = VmaAllocation_T*;

struct TexDesc {
    uint32_t width = 1, height = 1, depth = 1, levels = 1;
    int block_w = 8, block_h = 8, bpb = 16;
};
struct Texture {
    int type = VK_IMAGE_TYPE_2D;
    int samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t width = 1, height = 1, depth = 1, levels = 1, layers = 1, skip = 0;
    int block_w = 8, block_h = 8, bpb = 16, nvn_format = 0;
    bool bc = true, bc_resized = false;
    uint64_t gpu = 0x100000;
    VkImage image = nullptr;
    struct { uint64_t layer_size = 0; } L;
    TexDesc d;
};

struct HostStub {
    uint64_t (*tex_level_offset)(const TexDesc* d, uint32_t level);
    void (*tex_level_tiles)(const TexDesc* d, uint32_t level, unsigned* th, unsigned* td);
};
static uint64_t stub_level_offset(const TexDesc* d, uint32_t level) {
    uint64_t off = 0;
    for (uint32_t l = 0; l < level; ++l) {
        const uint32_t w = std::max(1u, d->width >> l), h = std::max(1u, d->height >> l);
        const uint32_t tw = (w + d->block_w - 1) / d->block_w, th = (h + d->block_h - 1) / d->block_h;
        const uint64_t gobs_x = ((uint64_t)tw * d->bpb + 63) / 64;
        const uint64_t rows_y = (th + 7ull) / 8ull;
        off += gobs_x * rows_y * 512ull;
    }
    return off;
}
static void stub_level_tiles(const TexDesc*, uint32_t, unsigned* th, unsigned* td) {
    *th = 0;
    *td = 0;
}
static const HostStub host_impl{stub_level_offset, stub_level_tiles};
static const HostStub* host = &host_impl;

struct {
    struct {
        struct {
            uint64_t minStorageBufferOffsetAlignment = 256;
            uint64_t maxStorageBufferRange = 128ull << 20;
            uint32_t maxComputeWorkGroupCount[3] = {65535, 65535, 65535};
        } limits;
    } props;
    struct {
        bool bc_copy_per_layer = false;
    } policy;
} dev;

static VkPipeline_T pipe_astc_obj{1}, pipe_bc_obj{2}, pipe_bc7_obj{3};
static VkPipelineLayout_T layout_astc_obj{1}, layout_bc_obj{2};
static VkImage_T scratch_img1{10}, scratch_img2{11};
static VkImageView_T scratch_view1{0, 0, 8, true}, scratch_view2{0, 0, 8, true};
static VkImageView_T small_views[8] = {{0,0,1,true}, {0,1,1,true}, {0,2,1,true}, {0,3,1,true},
                                      {0,4,1,true}, {0,5,1,true}, {0,6,1,true}, {0,7,1,true}};
static VkBuffer_T bc_out_obj{20}, staging_buf_obj{21};
static VmaAllocation_T staging_alloc_obj{30};

static VkPipeline astc_pipe = &pipe_astc_obj, bc_pipe = &pipe_bc_obj, bc7_pipe = &pipe_bc7_obj;
static VkPipelineLayout astc_layout = &layout_astc_obj, bc_layout = &layout_bc_obj;
static VkImage bc_scratch = &scratch_img1, bc_scratch2 = &scratch_img2;
static VkImageView bc_scratch_view = &scratch_view1, bc_scratch2_view = &scratch_view2;
static VkImageView bc_scratch_uview = &scratch_view1;   // (the decoder writes the scratch through its UINT views)
static VkBuffer bc_out = &bc_out_obj;
static bool bc7_enabled() { return false; }
constexpr uint32_t kBcDim = 2048, kBcLayers = 8;
static std::atomic<int64_t> step_ns[8];
static int64_t step_now() { return 0; }

[[maybe_unused]] static thread_local VkCommandBuffer last_barrier_cmd = VK_NULL_HANDLE;
[[maybe_unused]] static thread_local VkCommandBuffer last_pass_end_cmd = VK_NULL_HANDLE;
static thread_local const char* astc_fail = nullptr;

// ---- spy state ----
struct SubmitRec {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    uint32_t dispatches = 0;
    uint32_t astc_dispatches = 0;
    uint32_t bc_dispatches = 0;
    uint32_t barriers = 0;
    uint64_t decoded_texels = 0;
};

static std::vector<VkCommandBuffer_T> cb_pool;
static std::vector<VkImageView_T> view_pool;
static VkCommandBuffer active_cb = VK_NULL_HANDLE;
static VkPipeline bound_pipe = VK_NULL_HANDLE;
static VkImageView bound_astc_view = VK_NULL_HANDLE;
static VkImageView bound_bc_view = VK_NULL_HANDLE;
static uint32_t last_astc_blocks_x = 0, last_astc_blocks_y = 0;
static uint32_t pending_scratch_layers = 0;
static bool pending_resized_blit = false;
static uint32_t flushes = 0;
static bool noop_flush = false;
static SubmitRec cur_submit;
static std::vector<SubmitRec> submits;
static std::vector<std::tuple<VkImage, uint32_t, uint32_t>> written_slices;
static std::vector<std::string> errors;
static std::vector<uint32_t> encoded_offsets;
static std::vector<VkImageView> decoded_views, encoded_views;
static std::vector<char> events;

static void fail(const std::string& msg) {
    if (errors.size() < 16) errors.push_back(msg);
}

static VkCommandBuffer alloc_cb() {
    cb_pool.push_back({(int)cb_pool.size() + 1});
    return &cb_pool.back();
}

static void full_barrier(VkCommandBuffer cmd) {
    if (cmd != active_cb) fail("full_barrier on inactive command buffer");
    if (cmd == last_barrier_cmd) return;
    last_barrier_cmd = cmd;
    cur_submit.barriers++;
    events.push_back('B');
}
static void descriptors_disturbed() {}
static void replay_upload_begin() {}   // (vk_replay.cpp: the recording's upload command buffer begun, RX_VK_PART_ADAPTIVE)
static int tex_btree_fast_refresh_mode() { return 0; }   // (vk_texture.cpp, RX_VK_TEX_BTREE_GET_FAST: off)
static int tex_btree_fast_last_begin_mode = -1;
static void sync_gpu_wrote_mode(int) {}
static void sync_gpu_owned_mode(int) {}
static void memory_table_begin() {}
static void memory_rb_recording_begun() {}
static bool memory_rb_refresh(VkCommandBuffer) { return false; }
static bool memory_table_flush() { return false; }
namespace rec { static uint64_t ring_mark() { return 0; } }   // (vk_recorder.h: the recorder's write position, none here)
struct Arena { uint64_t value = 0, ring = UINT64_MAX; };   // (vk_texture.cpp's staging arenas: the fields the uploads' end marks)
static std::vector<Arena> arenas;

static std::vector<uint8_t> staging_bytes;
static int staging_calls = 0, fail_staging_at = 0;
#include "cut/tex_staging_struct.inc"
;
static Staging staging(uint64_t n, uint64_t) {
    if (++staging_calls == fail_staging_at) return {};
    if (staging_bytes.size() < n) staging_bytes.resize((size_t)n);
    return {&staging_buf_obj, 0, staging_bytes.data(), &staging_alloc_obj};
}
static const uint8_t* guest_bytes(uint64_t, uint64_t n, std::vector<uint8_t>& scratch) {
    scratch.assign((size_t)n, 0x5Au);
    return scratch.data();
}
static void flush_mapped_range(VmaAllocation, uint64_t, uint64_t) {}
static bool astc_ready() { return true; }
static VkPipeline astc_pipe_for(uint32_t, uint32_t) { return astc_pipe; }   // (the decoder a footprint: one pipeline here)
static bool bc3t_ready() { return false; }   // (the texel route: off here, the image route's chunks are what is checked)
static bool is_bc5(const Texture&) { return false; }   // (BC5 goes by the texel route only)
template<class... A> static bool upload_texel_route(A&&...) { return false; }
void bc3_group_flush() {}
static bool bc_scratch_layout(VkCommandBuffer cmd, bool) {
    if (cmd != active_cb) fail("bc_scratch_layout on inactive command buffer");
    return true;
}
static VkImageView astc_level_view(Texture* tex, uint32_t level, uint32_t layer) {
    const uint32_t base = layer == ~0u ? 0u : layer;
    const uint32_t count = layer == ~0u ? tex->layers : 1u;
    view_pool.push_back({level, base, count, false});
    return &view_pool.back();
}

static void vkCmdBindPipeline(VkCommandBuffer cmd, int, VkPipeline pipe) {
    if (cmd != active_cb) fail("vkCmdBindPipeline on inactive command buffer");
    bound_pipe = pipe;
}
static void vkCmdPushDescriptorSetKHR(VkCommandBuffer cmd, int, VkPipelineLayout, uint32_t, uint32_t count,
                                      const VkWriteDescriptorSet* writes) {
    if (cmd != active_cb) fail("vkCmdPushDescriptorSetKHR on inactive command buffer");
    if (bound_pipe == astc_pipe && count >= 2 && writes[1].pImageInfo) {
        bound_astc_view = writes[1].pImageInfo->imageView;
    }
    if ((bound_pipe == bc_pipe || bound_pipe == bc7_pipe) && count >= 2 && writes[0].pImageInfo)
        bound_bc_view = writes[0].pImageInfo->imageView;
}
#include "cut/tex_astc_push.inc"
;
#include "cut/tex_bc_push.inc"
;
static void vkCmdPushConstants(VkCommandBuffer cmd, VkPipelineLayout layout, int, uint32_t, uint32_t size, const void* p) {
    if (cmd != active_cb) fail("vkCmdPushConstants on inactive command buffer");
    if (layout == astc_layout && size == sizeof(AstcPush)) {
        const auto* pc = static_cast<const AstcPush*>(p);
        last_astc_blocks_x = pc->blocks_x;
        last_astc_blocks_y = pc->blocks_y;
    }
    if (layout == bc_layout && size == sizeof(BcPush))
        encoded_offsets.push_back(static_cast<const BcPush*>(p)->out_offset);
}

static Texture* active_tex = nullptr;
static std::vector<uint32_t> decoded_layers;
static std::vector<std::vector<uint64_t>> copy_offsets;
static void vkCmdDispatch(VkCommandBuffer cmd, uint32_t, uint32_t, uint32_t gz) {
    if (cmd != active_cb) fail("vkCmdDispatch on inactive command buffer");
    if (cur_submit.barriers == 0) fail("command recorded without prior barrier (stale last_barrier_cmd?)");
    if (bound_pipe != astc_pipe && bound_pipe != bc_pipe && bound_pipe != bc7_pipe) {
        fail("vkCmdDispatch without compute pipeline bound on current command buffer");
        return;
    }
    cur_submit.dispatches++;
    if (bound_pipe == astc_pipe) {
        events.push_back('D');
        cur_submit.astc_dispatches++;
        if (!bound_astc_view) {
            fail("ASTC dispatch without target image view");
            return;
        }
        if (bound_astc_view->scratch) {
            decoded_layers.push_back(bound_astc_view->base_layer);
            decoded_views.push_back(bound_astc_view);
            pending_scratch_layers = gz;
            uint32_t mip_w = 0, mip_h = 0;
            if (active_tex) {
                for (uint32_t l = 0; l < active_tex->levels; ++l) {
                    const uint32_t w = std::max(1u, active_tex->d.width >> (l + active_tex->skip));
                    const uint32_t h = std::max(1u, active_tex->d.height >> (l + active_tex->skip));
                    if ((w + active_tex->block_w - 1) / active_tex->block_w == last_astc_blocks_x &&
                        (h + active_tex->block_h - 1) / active_tex->block_h == last_astc_blocks_y) {
                        mip_w = w, mip_h = h;
                        break;
                    }
                }
            }
            cur_submit.decoded_texels += (uint64_t)mip_w * mip_h * gz;
        } else {
            if (bound_astc_view->layer_count != gz) {
                fail("RGBA8 ASTC dispatch z != target view layer_count");
            }
            const uint32_t l = bound_astc_view->level;
            const uint32_t w = active_tex ? std::max(1u, active_tex->d.width >> (l + active_tex->skip)) : 0;
            const uint32_t h = active_tex ? std::max(1u, active_tex->d.height >> (l + active_tex->skip)) : 0;
            cur_submit.decoded_texels += (uint64_t)w * h * gz;
            for (uint32_t z = 0; z < gz; ++z) {
                written_slices.emplace_back(active_tex ? active_tex->image : VK_NULL_HANDLE, l, bound_astc_view->base_layer + z);
            }
        }
    } else {
        cur_submit.bc_dispatches++;
        encoded_views.push_back(bound_bc_view);
        if (pending_scratch_layers != gz) fail("BC encode layer count != decoded scratch layers");
    }
    last_barrier_cmd = VK_NULL_HANDLE;
}
static void vkCmdBlitImage(VkCommandBuffer cmd, VkImage, int, VkImage, int, uint32_t, const VkImageBlit* bl, int) {
    if (cmd != active_cb) fail("vkCmdBlitImage on inactive command buffer");
    if (cur_submit.barriers == 0) fail("command recorded without prior barrier (stale last_barrier_cmd?)");
    if (bl->srcSubresource.layerCount != pending_scratch_layers) fail("resized blit layer count mismatch");
    pending_resized_blit = true;
    last_barrier_cmd = VK_NULL_HANDLE;
}
static void vkCmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer, VkImage dst, int, uint32_t count, const VkBufferImageCopy* c) {
    if (cmd != active_cb) fail("vkCmdCopyBufferToImage on inactive command buffer");
    if (cur_submit.barriers == 0) fail("command recorded without prior barrier (stale last_barrier_cmd?)");
    std::vector<uint64_t> offsets;
    for (uint32_t i = 0; i < count; ++i) {
        if (c[i].imageSubresource.layerCount != pending_scratch_layers) fail("BC copy layer count != encoded layers");
        offsets.push_back(c[i].bufferOffset);
        // (a group's copy: the buffer's rows and height given, in whole blocks covering the level, as bc_encode_into's, #2015)
        if (count > 1 && (c[i].bufferRowLength % 4 || c[i].bufferImageHeight % 4 || c[i].bufferRowLength < c[i].imageExtent.width ||
                          c[i].bufferImageHeight < c[i].imageExtent.height))
            fail("a grouped BC copy leaves the buffer's pitch to the driver");
        for (uint32_t z = 0; z < c[i].imageSubresource.layerCount; ++z)
            written_slices.emplace_back(dst, c[i].imageSubresource.mipLevel, c[i].imageSubresource.baseArrayLayer + z);
    }
    copy_offsets.push_back(offsets);
    pending_scratch_layers = 0;
    last_barrier_cmd = VK_NULL_HANDLE;
}

bool replay_flush_upload(VkCommandBuffer& cur);

// (the settings as the game sets them from their switches: astc_chunk_mpx is RX_VK_ASTC_CHUNK_MPX plus one where it is a
// whole number from 0 to 4096, else Auto (a value the setting refuses); bc_layers its Auto)
struct { int astc_chunk_mpx = 0, bc_layers = 0; } fixture_settings;
static const auto& settings_start() {
    const char* e = std::getenv("RX_VK_ASTC_CHUNK_MPX");
    char* end = nullptr;
    const long v = e && *e ? std::strtol(e, &end, 10) : -1;
    fixture_settings.astc_chunk_mpx = e && *e && !*end && v >= 0 && v <= 4096 ? (int)v + 1 : 0;
    return fixture_settings;
}

#include "cut/tex_upload_state.inc"
#include "cut/tex_upload_hooks.inc"
// (#1843's small scratch: not made here, every level through the first; RX_VK_PASS_TIMING's spans off)
static VkImage bc_small = VK_NULL_HANDLE;
static VkImageView bc_small_view = VK_NULL_HANDLE;
static VkImageView bc_small_layer[8] = {};
static VkImageView bc_small_uview = VK_NULL_HANDLE, bc_small_layer_u[8] = {};
static bool bc_levels_on() { return std::getenv("RX_VK_BC_LEVELS") != nullptr; }
constexpr uint32_t kBcSmallDim = 1024;
static uint32_t bc_small_px = kBcSmallDim;
static uint32_t bc_small_layers() { return 8; }
struct GprofSpan {
    uint64_t bytes = 0;
    GprofSpan(VkCommandBuffer, const char*) {}
};
#include "cut/tex_chunk_helpers.inc"
#include "cut/tex_bc_layers.inc"
#include "cut/tex_bc_encode.inc"
#include "cut/tex_level_geo_struct.inc"
;
#include "cut/tex_level_geo.inc"
using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
#include "cut/tex_overlaps.inc"
#include "cut/tex_astc_nvn_srgb_chunk.inc"
#include "cut/tex_upload_astc_gpu.inc"

bool replay_flush_upload(VkCommandBuffer& cur) {
    if (cur != active_cb) fail("replay_flush_upload handed stale command buffer");
    if (!up_used) fail("replay_flush_upload called with up_used == false");
    flushes++;
    if (noop_flush) return false;
    full_barrier(cur);
    submits.push_back(cur_submit);
    bound_pipe = VK_NULL_HANDLE;
    bound_astc_view = VK_NULL_HANDLE;
    cb_pool.push_back({(int)cb_pool.size() + 1});
    active_cb = &cb_pool.back();
    cur = active_cb;
    cur_submit = {active_cb, 0, 0, 0, 0, 0};
    return true;
}

static Texture make_tex(int img_id, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, bool bc, bool resized = false) {
    static std::vector<VkImage_T> imgs;
    imgs.push_back({img_id});
    Texture t{};
    t.type = VK_IMAGE_TYPE_2D;
    t.samples = VK_SAMPLE_COUNT_1_BIT;
    t.width = resized ? ((w + 3u) & ~3u) : w;
    t.height = resized ? ((h + 3u) & ~3u) : h;
    t.depth = 1;
    t.levels = levels;
    t.layers = layers;
    t.block_w = 8;
    t.block_h = 8;
    t.bpb = 16;
    t.bc = bc;
    t.bc_resized = resized;
    t.image = &imgs.back();
    t.d = {w, h, 1, levels, 8, 8, 16};
    t.L.layer_size = stub_level_offset(&t.d, levels);
    return t;
}

static void reset_spy() {
    cb_pool.clear();
    cb_pool.reserve(256);
    view_pool.clear();
    view_pool.reserve(4096);
    submits.clear();
    written_slices.clear();
    errors.clear();
    flushes = 0;
    noop_flush = false;
    pending_scratch_layers = 0;
    pending_resized_blit = false;
    decoded_layers.clear(); decoded_views.clear(); encoded_views.clear(); encoded_offsets.clear(); copy_offsets.clear(); events.clear();
    staging_calls = fail_staging_at = 0;
}

static void begin_rec(uint64_t value) {
    active_cb = alloc_cb();
    bound_pipe = VK_NULL_HANDLE;
    bound_astc_view = VK_NULL_HANDLE;
    bound_bc_view = VK_NULL_HANDLE;
    cur_submit = {active_cb, 0, 0, 0, 0, 0};
    texture_begin_recording(active_cb, value);
}

static void end_rec() {
    const bool uploads = texture_uploads_recorded();
    if (cur_submit.dispatches > 0 && !uploads) {
        fail("trailing upload command buffer recorded dispatches with texture_uploads_recorded() == false");
    }
    if (uploads) submits.push_back(cur_submit);
    active_cb = VK_NULL_HANDLE;
}

static bool verify_all_slices(const std::vector<Texture*>& texs) {
    std::vector<std::tuple<VkImage, uint32_t, uint32_t>> want;
    for (Texture* t : texs) {
        for (uint32_t l = 0; l < t->levels; ++l)
            for (uint32_t layer = 0; layer < t->layers; ++layer)
                want.emplace_back(t->image, l, layer);
    }
    if (written_slices != want) {
        fail("slices written (" + std::to_string(written_slices.size()) + ") != expected (" + std::to_string(want.size()) + ") in order");
        return false;
    }
    return true;
}

static int run_case(const char* name) {
    const std::string mode = name;

    if (mode == "levels" || mode == "levels_split" || mode == "failure") {
        reset_spy();
        bc_small = &scratch_img2;
        bc_small_view = &scratch_view2;
        bc_small_uview = &scratch_view2;
        for (unsigned i = 0; i < 8; ++i) bc_small_layer[i] = bc_small_layer_u[i] = &small_views[i];
        Texture tex = mode == "levels_split" ? make_tex(31, 1024, 1024, 11, 1, true) : make_tex(31, 64, 64, 7, 1, true);
        begin_rec(1);
        active_tex = &tex;
        if (mode == "failure") {
            dev.props.limits.minStorageBufferOffsetAlignment = 1024;
            fail_staging_at = 2;
            uint64_t payload = 0;
            if (upload_astc_gpu(tex, tex.L.layer_size * tex.layers, nullptr, &payload)) fail("late staging failure was accepted");
            if (payload) fail("abandoned staging counted as an upload");
            if (events != std::vector<char>{'B', 'D', 'D', 'B'} || decoded_layers != std::vector<uint32_t>{0, 1})
                fail("wrong dispatch or barrier sequence before staging failure");
            fail_staging_at = 0;
            Texture next = make_tex(32, 64, 64, 7, 1, true);
            active_tex = &next;
            const uint64_t bytes = next.L.layer_size * next.layers;
            if (!upload_astc_gpu(next, bytes, nullptr, &payload)) fail("next texture failed");
            if (payload != bytes) fail("payload includes alignment gaps");
            if (events.size() < 5 || events[4] != 'D' || decoded_layers.size() < 3 || decoded_layers[2] != 0)
                fail("scratch was reused without ordering after failure");
        } else if (mode == "levels_split") {
            if (!upload_astc_gpu(tex, 0, nullptr)) fail("split level upload failed");
            verify_all_slices({&tex});
            if (!flushes || copy_offsets.size() < 2) fail("level group did not split");
        } else {
            if (!upload_astc_gpu(tex, 0, nullptr)) fail("level upload failed");
            verify_all_slices({&tex});
            const bool grouped = std::getenv("RX_VK_BC_LEVELS") != nullptr;
            if (copy_offsets.size() != (grouped ? 1u : 7u)) fail("wrong copy grouping");
            if (decoded_layers.size() != 7 || (grouped && copy_offsets.size() == 1 && copy_offsets[0].size() != 7))
                fail("wrong number of mip levels");
            if (cur_submit.barriers != (grouped ? 4u : 22u)) fail("wrong barrier count");
            uint64_t offset = 0;
            for (unsigned l = 0; l < 7 && l < decoded_layers.size() && copy_offsets.size() == (grouped ? 1u : 7u) &&
                                 (!grouped || copy_offsets[0].size() == 7); ++l) {
                if (decoded_layers[l] != (grouped ? l : 0)) fail("wrong scratch layer");
                if (l >= encoded_views.size() || encoded_views[l] != decoded_views[l]) fail("encoder bound wrong scratch view");
                const uint64_t actual = grouped ? copy_offsets[0][l] : copy_offsets[l][0];
                if (actual != (grouped ? offset : 0)) fail("wrong BC output range");
                if (l >= encoded_offsets.size() || encoded_offsets[l] * 8ull != actual) fail("encoder offset differs from copy");
                const uint32_t dim = std::max(1u, 64u >> l);
                offset += ((dim + 3) / 4) * ((dim + 3) / 4) * 16;
            }
        }
        end_rec();
        for (const auto& e : errors) std::printf("ERROR: %s\n", e.c_str());
        return errors.empty() ? 0 : 1;
    }

    if (mode == "terrain_bc3_default" || mode == "terrain_bc3_resized" || mode == "terrain_rgba8_default" ||
        mode == "terrain_bc3_off" || mode == "terrain_bc3_4mpx" || mode == "terrain_bc3_neg" ||
        mode == "terrain_bc3_noop_flush") {
        reset_spy();
        if (mode == "terrain_bc3_noop_flush") noop_flush = true;
        const bool bc = mode != "terrain_rgba8_default";
        const bool resized = mode == "terrain_bc3_resized";
        Texture tex = make_tex(1, 1365, 1365, 11, 90, bc, resized);
        begin_rec(1);
        active_tex = &tex;
        const bool ok = upload_astc_gpu(tex, 0, nullptr);
        end_rec();
        if (!ok) fail(std::string("upload_astc_gpu returned false: ") + (astc_fail ? astc_fail : "?"));
        verify_all_slices({&tex});
        if (resized && !pending_resized_blit) fail("bc_resized upload never blitted into scratch2");

        uint32_t max_disp = 0, total_disp = 0;
        uint64_t max_texels = 0;
        for (const SubmitRec& s : submits) {
            max_disp = std::max(max_disp, s.dispatches);
            total_disp += s.dispatches;
            max_texels = std::max(max_texels, s.decoded_texels);
        }
        std::printf("mode=%s flushes=%u submits=%zu total_dispatches=%u max_dispatches=%u max_texels=%llu errors=%zu\n",
                    mode.c_str(), flushes, submits.size(), total_disp, max_disp,
                    (unsigned long long)max_texels, errors.size());
        for (const std::string& e : errors) std::printf("ERROR: %s\n", e.c_str());
        return errors.empty() ? 0 : 1;
    }

    if (mode == "cumulative_and_reset") {
        // Five 2048 x 2048 x 1 BC3 textures in one recording (~4.19M texels each = ~20.97M total) must cross the
        // 16M bound and flush before the 5th texture; after texture_begin_recording(), three more (~12.58M) must not flush.
        reset_spy();
        std::vector<Texture> a, b;
        a.reserve(5);
        b.reserve(3);
        for (int i = 0; i < 5; ++i) a.push_back(make_tex(10 + i, 2048, 2048, 1, 1, true));
        for (int i = 0; i < 3; ++i) b.push_back(make_tex(20 + i, 2048, 2048, 1, 1, true));

        begin_rec(1);
        std::vector<Texture*> ptrs;
        for (Texture& t : a) {
            active_tex = &t;
            if (!upload_astc_gpu(t, 0, nullptr)) fail("upload in rec 1 failed");
            ptrs.push_back(&t);
        }
        end_rec();
        const uint32_t rec1_flushes = flushes;

        begin_rec(2);
        for (Texture& t : b) {
            active_tex = &t;
            if (!upload_astc_gpu(t, 0, nullptr)) fail("upload in rec 2 failed");
            ptrs.push_back(&t);
        }
        end_rec();
        const uint32_t rec2_flushes = flushes - rec1_flushes;

        verify_all_slices(ptrs);
        std::printf("mode=%s rec1_flushes=%u rec2_flushes=%u submits=%zu errors=%zu\n",
                    mode.c_str(), rec1_flushes, rec2_flushes, submits.size(), errors.size());
        for (const std::string& e : errors) std::printf("ERROR: %s\n", e.c_str());
        return errors.empty() ? 0 : 1;
    }

    return 2;
}

LS_SELF_MAIN(run_case)

namespace {
std::map<std::string, long long> kv(const std::string& out) {
    std::map<std::string, long long> m;
    std::istringstream in(out);
    std::string part;
    while (in >> part) {
        const size_t eq = part.find('=');
        if (eq != std::string::npos && part.find_first_not_of("-0123456789", eq + 1) == std::string::npos)
            m[part.substr(0, eq)] = std::stoll(part.substr(eq + 1));
    }
    return m;
}
// (a case with RX_VK_ASTC_CHUNK_MPX set or not, RX_VK_BC_LEVELS=1 or not: the rest of the RX_VK_ switches as they are here)
std::map<std::string, long long> run(const char* mode, const char* chunk, bool levels = false) {
    ScopedEnv c("RX_VK_ASTC_CHUNK_MPX", chunk), l("RX_VK_BC_LEVELS", levels ? "1" : nullptr);
    const SelfRun r = run_self(mode);
    CAPTURE(mode);
    CAPTURE(r.out);
    REQUIRE(r.status == 0);
    return kv(r.out);
}
}  // namespace

TEST_CASE("mip levels re-encode through the scratch in groups, and a late staging failure leaves it ordered") {
    run("levels", "0", false);
    run("levels", "0", true);
    run("levels_split", "1", true);
    run("failure", "0", true);
}

TEST_CASE("a 1365 x 1365 x 90 11-mip array splits across bounded submissions") {
    // (990 slices, 1,980 dispatches, ~223M texels; 9 layers of mip 0 reach 16,769,025 texels before a flush)
    const auto d = run("terrain_bc3_default", nullptr);
    CHECK(d.at("total_dispatches") == 1980);
    CHECK(d.at("flushes") >= 10);
    CHECK(d.at("submits") == d.at("flushes") + 1);
    CHECK(d.at("max_texels") <= 17000000);
    CHECK(d.at("max_dispatches") <= 600);
    SUBCASE("a resized BC3 array splits the same") {
        const auto r = run("terrain_bc3_resized", nullptr);
        CHECK(r.at("flushes") == d.at("flushes"));
        CHECK(r.at("max_texels") <= 17000000);
    }
    SUBCASE("an RGBA8 array (no BC) splits its huge mips too") {
        const auto r = run("terrain_rgba8_default", nullptr);
        CHECK(r.at("flushes") >= 10);
        CHECK(r.at("max_texels") <= 17000000);
    }
    SUBCASE("RX_VK_ASTC_CHUNK_MPX=0: no splitting") {
        const auto r = run("terrain_bc3_off", "0");
        CHECK(r.at("flushes") == 0);
        CHECK(r.at("submits") == 1);
        CHECK(r.at("total_dispatches") == 1980);
    }
    SUBCASE("a negative RX_VK_ASTC_CHUNK_MPX keeps the default bound") {
        const auto r = run("terrain_bc3_neg", "-5");
        CHECK(r.at("flushes") == d.at("flushes"));
        CHECK(r.at("max_texels") <= 17000000);
    }
    SUBCASE("RX_VK_ASTC_CHUNK_MPX=4 splits at ~4M texels") {
        const auto r = run("terrain_bc3_4mpx", "4");
        CHECK(r.at("flushes") > d.at("flushes") * 2);
        CHECK(r.at("max_texels") <= 6000000);
    }
    SUBCASE("a flush with no upload buffer to flush encodes every slice in one submission") {
        const auto r = run("terrain_bc3_noop_flush", nullptr);
        CHECK(r.at("flushes") >= 10);
        CHECK(r.at("submits") == 1);
        CHECK(r.at("total_dispatches") == 1980);
    }
}

TEST_CASE("decoded texels add up across a recording's uploads and start again with the next recording") {
    const auto r = run("cumulative_and_reset", nullptr);
    CHECK(r.at("rec1_flushes") == 1);
    CHECK(r.at("rec2_flushes") == 0);
}
