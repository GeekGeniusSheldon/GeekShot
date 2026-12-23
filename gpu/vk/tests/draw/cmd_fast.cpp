// RX_VK_CMD_FAST (vk_draw.cpp, cut): descriptor update templates, push-constant dedup, the pass's rt_serial shortcut and
// draw_hazards' empty-sample exit, each with the switch off as before; and where the recorder and loader carry them.
#include "gpu/vk/perf_lines.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "std_all.h"
#include <iterator>
#include <array>
#include <vulkan/vulkan_core.h>
#define EXPECT(x) CHECK_MESSAGE((x), #x)
namespace Shader::Backend::SPIRV {
constexpr uint32_t RENDERAREA_LAYOUT_OFFSET = 0;
constexpr uint32_t RESCALING_LAYOUT_DOWN_FACTOR_OFFSET = 16;
constexpr uint32_t GUEST_PAGES_PUSH_OFFSET = 24;
constexpr uint32_t MESH_FIRST_PUSH_OFFSET = 32;
constexpr uint32_t MESH_DRAW_ID_PUSH_OFFSET = MESH_FIRST_PUSH_OFFSET + 4;   // (emit_spirv.h, MeshCountDraws)
constexpr uint32_t DRAW_BASE_PUSH_OFFSET = MESH_DRAW_ID_PUSH_OFFSET;   // (emit_spirv.h)
constexpr uint32_t MESH_FALLBACK_PAYLOAD_PUSH_OFFSET = 40;
constexpr uint32_t MESH_FALLBACK_RECORDS_PUSH_OFFSET = 48;
constexpr uint32_t MESH_FALLBACK_INDIRECT_INPUT_PUSH_OFFSET = 56;
constexpr uint32_t MESH_FALLBACK_PUSH_END = 72;
}
constexpr uint32_t kPushSize = Shader::Backend::SPIRV::MESH_FALLBACK_PUSH_END;
static bool g_cmd_fast = true;
bool cmd_fast_on() { return g_cmd_fast; }
struct Texture { uint32_t id = 0; VkImage image = VK_NULL_HANDLE; VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
                 VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT; uint32_t levels = 1, layers = 1, width = 64, height = 64; };
struct StageInfo { bool uses_global_memory = false; };
struct Stage { StageInfo info; int nvn_stage = 0; VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT; };
struct Program {
    uint64_t key = 0x1234;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderStageFlags push_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bool uses_push = true, uses_render_area = false, fallback = false, fallback_task = false, compute = false;
    bool draw_base = false;
    uint32_t presence_words = 0;   // (TexelDesc: no presence range here)
    std::vector<Stage> stages;
};
static void push_presence(VkCommandBuffer, const Program&) {}   // (TexelDesc)
struct NvnState { uint64_t rt_serial = 1; };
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
#include "cut/cmdfast_pending.inc"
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
    bool vrs_attached = false;
    uint64_t vrs_cache_frame = ~0ull;
    uint64_t vrs_cache_epoch = 0;
    bool vrs_cache_post_bloom = false;
    bool vrs_cache_post_bloom_learned = false;
    bool vrs_cache_gameplay_ok = false;
    int vrs_cache_mode = 0;
    bool vrs_cache_writes_scene = false;
    PendingClears pending;
};
struct DescWriter {
    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorBufferInfo> bufs;
    std::vector<VkDescriptorImageInfo> imgs;
    std::vector<VkBufferView> views;
    std::vector<uint8_t> tpl_data;
};
struct CmdBound {
    VkPipelineLayout push_layout = VK_NULL_HANDLE;
    VkShaderStageFlags push_stages = 0;
    uint8_t push_data[kPushSize]{};
    bool push_valid = false;
    void reset_keeping_index() {
        push_valid = false, push_layout = VK_NULL_HANDLE, push_stages = 0;
    }
    void reset() { reset_keeping_index(); }
};
static CmdBound g_cb;
static CmdBound& bound() { return g_cb; }
static void push_constants_disturbed() { bound().push_valid = false; }
static Pass g_pass;
static Pass& pass() { return g_pass; }
static std::vector<const Texture*> g_gfx_sampled;
static std::vector<Texture*> g_gfx_depth_sampled;
static std::vector<const Texture*>& gfx_sampled() { return g_gfx_sampled; }
static std::vector<Texture*>& gfx_depth_sampled() { return g_gfx_depth_sampled; }
static int g_push_calls = 0;
static VkPipelineLayout g_last_push_layout = VK_NULL_HANDLE;
static VkShaderStageFlags g_last_push_stages = 0;
static std::array<uint8_t, kPushSize> g_last_push_data{};
static void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages,
                               uint32_t offset, uint32_t size, const void* values) {
    EXPECT(offset == 0 && size == kPushSize);
    g_push_calls++;
    g_last_push_layout = layout;
    g_last_push_stages = stages;
    std::memcpy(g_last_push_data.data(), values, kPushSize);
}
#define FINE_N(c, n) ((void)0)
static void checkpoint(VkCommandBuffer, const Program&, char) {}
static void frame_overlap_op(bool) {}
static uint64_t memory_guest_pages() { return 0x1122334455667788ull; }
static bool mesh_args_ready() { return false; }
static uint64_t mesh_args_address = 0;
static thread_local uint64_t fallback_payload_address = 0, fallback_records_address = 0, fallback_indirect_input = 0;
static thread_local uint32_t fallback_draw_id = 0;   // (MeshCountDraws: a single draw)
static int g_begin_calls = 0, g_end_calls = 0;
static struct { bool vrs_attach = false; } dev;
static bool vrs_begin_pass(VkCommandBuffer, const Targets&, VkRenderingFragmentShadingRateAttachmentInfoKHR&) { return false; }
static void end_pass(VkCommandBuffer) { if (g_pass.open) { g_pass.open = false; g_end_calls++; } }
static void full_barrier(VkCommandBuffer, const char* = "") {}
static void pass_start_barrier(VkCommandBuffer) {}
static void copy_block_attachment(VkCommandBuffer, const Texture&, VkImage, uint32_t, uint32_t, bool) {}
static void texture_transition_layout(VkCommandBuffer, Texture*, VkImageLayout, bool = false) {}
static void texture_written(Texture*, const char*) {}
static void texture_rendered(Texture*) {}
static void gprof_begin(VkCommandBuffer) {}
static uint64_t w8_serial = 0;
static void widen8_before_pass(VkCommandBuffer, uint64_t) {}
// (vk_draw.cpp begin_pass: Widen8 and MeshBatch are MoltenVK's, the perf timeline off)
struct MeshBp { std::vector<VkCommandBuffer> segs; };
static MeshBp& mesh_bp() { static MeshBp b; return b; }
template <class T, class R> static bool mesh_batch_open(VkCommandBuffer, const T&, const R&) { return false; }
static bool perf_timeline_on() { return false; }
template <class T> static void perf_pass_begins(VkCommandBuffer, const T&, const VkRenderingAttachmentInfo*, VkImageAspectFlags) {}
static bool depth_aspect(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT; }
static bool has_stencil(VkFormat) { return false; }
static int64_t st_passes = 0;
static bool work_since_barrier = false;
static void vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo*) { g_begin_calls++; }
static void logf(const char*, ...) {}
static uint16_t g_fake_color_mask = 0x1;
static bool g_fake_depth_write = false;
static bool target_write_mask(const Program&, const NvnState&, int i) { return (g_fake_color_mask >> i) & 1; }
static bool depth_writes_enabled(const NvnState&, const Targets& at) { return g_fake_depth_write && at.depth != nullptr; }
static bool writes_sampled_target(uint16_t writes, uint16_t sampled_targets) { return (writes & sampled_targets) != 0; }
// (async DLSS: no frame's tail is recorded here)
enum TailMiss { TAIL_POINTERS };
[[maybe_unused]] static bool memory_tail_open() { return false; }
[[maybe_unused]] static void memory_tail_in_place(TailMiss, uint64_t, uint64_t) {}
#include "cut/cmdfast_tpl.inc"
#include "cut/cmdfast_push.inc"
#include "cut/cmdfast_match.inc"
#include "cut/cmdfast_pass.inc"
#include "cut/cmdfast_hazards.inc"
template <class T> static T H(uint64_t v) { return (T)(uintptr_t)v; }

TEST_CASE("descriptor update templates: entries and packed data match the writes") {
    std::vector<VkDescriptorSetLayoutBinding> bindings = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 2, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 0, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // 0-count skipped
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    std::vector<VkDescriptorUpdateTemplateEntry> entries;
    const size_t data_bytes = build_desc_template_entries(bindings, entries);
    const size_t buf = sizeof(VkDescriptorBufferInfo), view = sizeof(VkBufferView), img = sizeof(VkDescriptorImageInfo);
    const VkDescriptorUpdateTemplateEntry expected[] = {
        {0, 0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0, buf},
        {1, 0, 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * buf, buf},
        {2, 0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 5 * buf, view},
        {4, 0, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * buf + 2 * view, img},
        {5, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * buf + 2 * view + 2 * img, img},
    };
    EXPECT(entries.size() == std::size(expected));
    EXPECT(data_bytes == 5 * buf + 2 * view + 3 * img);
    for (size_t i = 0; i < entries.size(); i++) {
        const auto& e = entries[i];
        const auto& x = expected[i];
        EXPECT(e.dstBinding == x.dstBinding && e.dstArrayElement == x.dstArrayElement);
        EXPECT(e.descriptorCount == x.descriptorCount && e.descriptorType == x.descriptorType);
        EXPECT(e.offset == x.offset && e.stride == x.stride);
    }
    DescWriter wr;
    wr.bufs = {
        {H<VkBuffer>(0x10), 64, 256}, {H<VkBuffer>(0x11), 128, 512},
        {H<VkBuffer>(0x20), 0, 1024}, {H<VkBuffer>(0x21), 256, 2048}, {H<VkBuffer>(0x22), 512, 4096},
    };
    wr.views = {H<VkBufferView>(0x30), H<VkBufferView>(0x31)};
    wr.imgs = {
        {H<VkSampler>(0x40), H<VkImageView>(0x50), VK_IMAGE_LAYOUT_GENERAL},
        {H<VkSampler>(0x41), H<VkImageView>(0x51), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, H<VkImageView>(0x60), VK_IMAGE_LAYOUT_GENERAL},
    };
    auto mk = [](uint32_t b, VkDescriptorType t, uint32_t c) {
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstBinding = b, w.descriptorType = t, w.descriptorCount = c;
        return w;
    };
    VkWriteDescriptorSet w0 = mk(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2); w0.pBufferInfo = &wr.bufs[0];
    VkWriteDescriptorSet w1 = mk(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3); w1.pBufferInfo = &wr.bufs[2];
    VkWriteDescriptorSet w2 = mk(2, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 2); w2.pTexelBufferView = &wr.views[0];
    VkWriteDescriptorSet w3 = mk(3, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 0);
    VkWriteDescriptorSet w4 = mk(4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2); w4.pImageInfo = &wr.imgs[0];
    VkWriteDescriptorSet w5 = mk(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1); w5.pImageInfo = &wr.imgs[2];
    wr.writes = {w0, w1, w2, w3, w4, w5};
    wr.tpl_data.assign(data_bytes, 0xA5);
    pack_template_data(wr, wr.tpl_data.data());
    const VkWriteDescriptorSet* by_binding[6] = {&w0, &w1, &w2, &w3, &w4, &w5};
    for (const auto& e : entries) {
        const VkWriteDescriptorSet& w = *by_binding[e.dstBinding];
        EXPECT(w.descriptorCount == e.descriptorCount && w.descriptorType == e.descriptorType);
        for (uint32_t k = 0; k < e.descriptorCount; k++) {
            const uint8_t* ptr = wr.tpl_data.data() + e.offset + (size_t)k * e.stride;
            if (w.pBufferInfo) EXPECT(std::memcmp(ptr, &w.pBufferInfo[k], sizeof(VkDescriptorBufferInfo)) == 0);
            else if (w.pImageInfo) EXPECT(std::memcmp(ptr, &w.pImageInfo[k], sizeof(VkDescriptorImageInfo)) == 0);
            else EXPECT(std::memcmp(ptr, &w.pTexelBufferView[k], sizeof(VkBufferView)) == 0);
        }
    }
}

TEST_CASE("push constants pushed again only when layout, stages or data change; every time with the switch off") {
    g_cmd_fast = true;
    g_cb.reset();
    g_push_calls = 0;
    Program p1;
    p1.layout = H<VkPipelineLayout>(0x100);
    p1.push_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    p1.uses_push = true;
    p1.uses_render_area = true;
    Targets at1{};
    at1.width = 1280, at1.height = 720;
    VkCommandBuffer cmd = H<VkCommandBuffer>(0x1);
    push_constants(cmd, p1, &at1);
    EXPECT(g_push_calls == 1 && g_last_push_layout == p1.layout);
    push_constants(cmd, p1, &at1);
    EXPECT(g_push_calls == 1);
    at1.width = 1920;
    push_constants(cmd, p1, &at1);
    EXPECT(g_push_calls == 2);
    push_constants(cmd, p1, &at1);
    EXPECT(g_push_calls == 2);
    Program p2 = p1;
    p2.layout = H<VkPipelineLayout>(0x200);
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 3 && g_last_push_layout == p2.layout);
    p2.push_stages = VK_SHADER_STAGE_FRAGMENT_BIT;
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 4 && g_last_push_stages == p2.push_stages);
    g_cb.reset_keeping_index();
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 5);
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 5);
    push_constants_disturbed();
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 6);
    g_cb.reset();
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 7);
    g_cmd_fast = false;
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 8);
    push_constants(cmd, p2, &at1);
    EXPECT(g_push_calls == 9);
}

TEST_CASE("a pass kept by its targets' serial; draw_hazards' empty-sample exit still ends a pass an earlier draw sampled") {
    g_cmd_fast = true;
    g_pass = Pass{};
    g_begin_calls = 0, g_end_calls = 0;
    g_gfx_sampled.clear(), g_gfx_depth_sampled.clear();
    VkCommandBuffer cmd = H<VkCommandBuffer>(0x1);
    Texture col0{1, H<VkImage>(0x10)};
    Texture dep0{2, H<VkImage>(0x20)};
    Targets at{};
    at.n = 1, at.color[0] = &col0, at.color_view[0] = H<VkImageView>(0x11);
    at.depth = &dep0, at.depth_view = H<VkImageView>(0x21);
    at.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    at.width = 1280, at.height = 720;
    at.rt_serial = 42;
    begin_pass(cmd, at);
    EXPECT(g_begin_calls == 1 && g_end_calls == 0 && g_pass.open && g_pass.rt_serial == 42);
    Targets at_alias = at;
    at_alias.color_view[0] = H<VkImageView>(0x9999);
    begin_pass(cmd, at_alias);
    EXPECT(g_begin_calls == 1 && g_end_calls == 0);
    at_alias.depth_layout = VK_IMAGE_LAYOUT_GENERAL;
    begin_pass(cmd, at_alias);
    EXPECT(g_begin_calls == 2 && g_end_calls == 1);
    at.rt_serial = 43;
    begin_pass(cmd, at);
    EXPECT(g_begin_calls == 3 && g_end_calls == 2 && g_pass.rt_serial == 43);
    at.rt_serial = ~0ull;
    begin_pass(cmd, at);
    EXPECT(g_begin_calls == 3 && g_end_calls == 2);
    at.color_view[0] = H<VkImageView>(0x12);
    begin_pass(cmd, at);
    EXPECT(g_begin_calls == 4 && g_end_calls == 3 && g_pass.rt_serial == ~0ull);
    g_cmd_fast = false;
    at.rt_serial = 77;
    begin_pass(cmd, at);
    EXPECT(g_begin_calls == 4 && g_end_calls == 3);
    at_alias = at;
    at_alias.color_view[0] = H<VkImageView>(0x7777);
    begin_pass(cmd, at_alias);
    EXPECT(g_begin_calls == 5 && g_end_calls == 4);
    g_cmd_fast = true;
    g_pass = Pass{};
    at.rt_serial = 100;
    at.color_view[0] = H<VkImageView>(0x11);
    begin_pass(cmd, at);
    const int ends_before = g_end_calls;
    Program p{};
    NvnState s{};
    uint16_t samples = 0xFFFF;
    g_fake_color_mask = 0x1;
    uint16_t writes = draw_hazards(cmd, p, s, at, samples);
    EXPECT(writes == 0x1 && samples == 0 && g_end_calls == ends_before);
    g_pass.sampled_targets = 0x1;
    writes = draw_hazards(cmd, p, s, at, samples);
    EXPECT(writes == 0x1 && samples == 0 && !g_pass.open && g_end_calls == ends_before + 1);
}
