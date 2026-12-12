// RX_VK_DRAW_OVERHEAD_LEAN (draw_overhead_lean.h, taken whole as a cut for its mutants, and vk_draw.cpp's lean binds, cut):
// draw()'s fast-skip predicates, the unbindable-image rule, the lean word store and the binds that push only changed writes.
#define VK_NO_PROTOTYPES   // (vkCmdPushDescriptorSetKHR is the fake below)
#include "check.h"
#include <cassert>
#include "std_all.h"
#include <array>
#include <random>
#define EXPECT(x) CHECK_MESSAGE((x), #x)
#define VK_NO_PROTOTYPES   // (vkCmdPushDescriptorSetKHR is the fake below)
#include "draw_key.h"
#include "cut/dol_header.inc"
namespace {
template <typename T>
T fake_handle(uint64_t v) {
    return reinterpret_cast<T>(static_cast<uintptr_t>(v));
}
} // namespace
namespace mkwvk {
struct Program {
    bool push = true;
    bool fallback = false;
    VkPipelineLayout layout = VK_NULL_HANDLE;
};
struct DescWriter {
    std::vector<VkWriteDescriptorSet> writes;
    bool unbindable_image = false;
};
struct Dev {
    bool null_descriptor = true;
} dev;
#include "cut/dol_pushed.inc"
;
DescWriter g_dw;
std::array<Pushed, 2> g_pushed;
DescWriter& dw() { return g_dw; }
std::array<Pushed, 2>& pushed() { return g_pushed; }
int draw_overhead_lean_mode = 1;
bool g_fine = false;
enum { FC_PUSH_FULL, FC_PUSH_WRITES, FC_PUSH_DESCS, FC_PUSH_DELTA, FC_PUSH_NONE, FC_COUNT };
int64_t fine_n[FC_COUNT];
#define FINE_SCOPE(ph) ((void)0)
#define FINE_N(c, n) ((void)0)
bool env_on(const char*) { return false; }
bool ub_snapshot_wanted() { return false; }
int ub_snap_dedup_mode() { return 0; }
int g_lean_mismatches = 0;
void draw_lean_note_check(const char*, bool ok, bool = false, uint64_t = 0, uint64_t = 0) {
    if (!ok) ++g_lean_mismatches;
}
struct Push {
    VkCommandBuffer cmd;
    VkPipelineLayout layout;
    std::vector<VkWriteDescriptorSet> writes;
};
std::vector<Push> g_pushes;
int g_legacy_binds = 0;
void vkCmdPushDescriptorSetKHR(VkCommandBuffer cmd, VkPipelineBindPoint, VkPipelineLayout layout, uint32_t, uint32_t n,
                               const VkWriteDescriptorSet* w) {
    g_pushes.push_back({cmd, layout, std::vector<VkWriteDescriptorSet>(w, w + n)});
}
bool bind_descriptors(VkCommandBuffer, VkPipelineBindPoint, const Program&) {
    ++g_legacy_binds;
    return true;
}
#include "cut/dol_words.inc"
int push_words_bulk_mode = 1;   // (RX_VK_PUSH_WORDS_BULK: gpu/vk/tests/descriptors/push_words.cpp runs its modes)
uint64_t push_words_checks = 0, push_words_mismatches = 0;
void logf(const char*, ...) {}
#include "cut/dol_push_words.inc"
#include "cut/dol_bind.inc"
} // namespace mkwvk
namespace {
TEST_CASE("parse_mode and draw()'s fast-skip predicates") {
    using namespace mkwvk::draw_overhead_lean;
    EXPECT(parse_mode(nullptr) == 1);
    EXPECT(parse_mode("") == 1);
    EXPECT(parse_mode("1") == 1);
    EXPECT(parse_mode("on") == 1);
    EXPECT(parse_mode("true") == 1);
    EXPECT(parse_mode("0") == 0);
    EXPECT(parse_mode("off") == 0);
    EXPECT(parse_mode("OFF") == 0);
    EXPECT(parse_mode("false") == 0);
    EXPECT(parse_mode("FALSE") == 0);
    EXPECT(parse_mode("no") == 0);
    EXPECT(parse_mode("NO") == 0);
    EXPECT(parse_mode("check") == 2);
    EXPECT(parse_mode("2") == 2);
    uint32_t div = 0;
    for (int i = 0; i < 8192; ++i) {
        EXPECT(stats_tick_needed(true, 0, div));
        EXPECT(!stats_tick_needed(false, 0, div));
    }
    div = 0;
    int ticks = 0;
    for (int i = 0; i < 8192; ++i) {
        if (stats_tick_needed(false, 1, div)) ++ticks;
    }
    EXPECT(ticks == 2);
    EXPECT(!mesh_indirect_convert_needed(false, 0));
    EXPECT(!mesh_indirect_convert_needed(false, 0x1000));
    EXPECT(!mesh_indirect_convert_needed(true, 0));
    EXPECT(mesh_indirect_convert_needed(true, 0x1000));
    EXPECT(!scene_draw_ubo_ready(0, 0x230));
    EXPECT(!scene_draw_ubo_ready(0x1000, 0));
    EXPECT(!scene_draw_ubo_ready(0x1000, 0x22f));
    EXPECT(scene_draw_ubo_ready(0x1000, 0x230));
    for (int e = 0; e < 2; ++e) {
        for (int d : {0, 1, 6}) {
            for (int fg : {0, 1, 2}) {
                for (int r = 0; r < 2; ++r) {
                    const bool expect = (e != 0) || (d != 0) || (fg != 0) || (r != 0);
                    EXPECT(temporal_note_scene_needed(e != 0, d, fg, r != 0) == expect);
                }
            }
        }
    }
    for (int e = 0; e < 2; ++e) {
        for (int d : {0, 1, 3, 6, 10}) {
            for (int fg : {0, 1, 2}) {
                const bool expect = (e != 0) || (d == 3) || (fg != 0);
                EXPECT(fsr3_note_scene_needed(e != 0, d, fg, 3) == expect);
                const bool expect_skin = (e != 0) || (d != 0 && d != 6 && d != 10) || (fg != 0);   // (10: MAKO Scaler's row)
                EXPECT(skin_check_needed(e != 0, d, fg, 6, 10) == expect_skin);
                EXPECT(skin_check_needed(e != 0, d, fg, 6) == (expect_skin || (d == 10 && e == 0 && fg == 0)));
            }
        }
    }
    for (int m : {0, 1, 3}) {
        for (int sd = 0; sd < 2; ++sd) {
            for (int ta = 0; ta < 2; ++ta) {
                EXPECT(hidden_depth_draw_needed(m, sd != 0, ta != 0) == (m != 0 && (sd != 0 || ta != 0)));
            }
        }
    }
}
TEST_CASE("image_unbindable refuses what bind_descriptors refuses") {
    using namespace mkwvk::draw_overhead_lean;
    EXPECT(!legacy_unbindable_image(nullptr, 0, false));
    VkDescriptorImageInfo imgs[4] = {
        {fake_handle<VkSampler>(1), fake_handle<VkImageView>(10), VK_IMAGE_LAYOUT_GENERAL},
        {fake_handle<VkSampler>(2), fake_handle<VkImageView>(11), VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, fake_handle<VkImageView>(12), VK_IMAGE_LAYOUT_GENERAL},
        {fake_handle<VkSampler>(3), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL},
    };
    EXPECT(!image_unbindable(imgs[0], false) && !image_unbindable(imgs[0], true));
    EXPECT(image_unbindable(imgs[2], false) && image_unbindable(imgs[2], true));
    EXPECT(image_unbindable(imgs[3], false) && !image_unbindable(imgs[3], true));
    VkDescriptorBufferInfo bufs[1] = {{fake_handle<VkBuffer>(9), 0, 64}};
    VkWriteDescriptorSet writes[3]{};
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].descriptorCount = 1;
    writes[0].pBufferInfo = bufs;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].descriptorCount = 2;
    writes[1].pImageInfo = imgs;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[2].descriptorCount = 2;
    writes[2].pImageInfo = &imgs[2]; // Storage images have no sampler: never refused here.
    EXPECT(!legacy_unbindable_image(writes, 3, false));
    writes[1].descriptorCount = 3; // Now imgs[2] is a combined image sampler with no sampler.
    EXPECT(legacy_unbindable_image(writes, 3, true));
    writes[1].pImageInfo = &imgs[3]; // A combined image sampler with no view.
    writes[1].descriptorCount = 1;
    EXPECT(legacy_unbindable_image(writes, 3, false));
    EXPECT(!legacy_unbindable_image(writes, 3, true));
}
TEST_CASE("words_same_store_lean as draw_key.h words_same_store over 2,000 random writes, and its bounds") {
    using namespace mkwvk;
    using namespace mkwvk::draw_overhead_lean;
    VkDescriptorBufferInfo b[4]{};
    VkDescriptorImageInfo img[4]{};
    VkBufferView tv[4]{};
    std::mt19937_64 rng(20261203ULL);
    for (int iter = 0; iter < 2000; ++iter) {
        const int kind = static_cast<int>(rng() % 4); // 0=buf, 1=img, 2=texel, 3=empty
        const uint32_t count = kind == 3 ? 0u : static_cast<uint32_t>(1u + (rng() % 4));
        VkWriteDescriptorSet w{};
        w.dstBinding = static_cast<uint32_t>(rng() % 32);
        if (kind == 0) {
            w.descriptorType = (rng() & 1) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.descriptorCount = count;
            w.pBufferInfo = b;
            for (uint32_t k = 0; k < count; ++k) {
                b[k] = {fake_handle<VkBuffer>(1 + (rng() % 8)), (rng() % 8) * 16ULL, 64ULL + (rng() % 4) * 64ULL};
            }
        } else if (kind == 1) {
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.descriptorCount = count;
            w.pImageInfo = img;
            for (uint32_t k = 0; k < count; ++k) {
                img[k] = {fake_handle<VkSampler>(1 + (rng() % 6)), fake_handle<VkImageView>(100 + (rng() % 8)),
                          VK_IMAGE_LAYOUT_GENERAL};
            }
        } else if (kind == 2) {
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            w.descriptorCount = count;
            w.pTexelBufferView = tv;
            for (uint32_t k = 0; k < count; ++k) {
                tv[k] = fake_handle<VkBufferView>(200 + (rng() % 6));
            }
        } else {
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            w.descriptorCount = 0;
        }
        std::vector<uint64_t> w_leg, w_lean;
        if ((rng() % 5) == 0) {
            w_leg.assign(1 + count * 3 + 1, 0xDEADBEEFULL);
            w_lean = w_leg;
        } else if ((rng() % 3) == 0) {
            words_append(w, w_leg);
            w_lean = w_leg;
        } else {
            words_append(w, w_leg);
            if (!w_leg.empty()) w_leg[rng() % w_leg.size()] ^= 1ULL;
            w_lean = w_leg;
        }
        const int r_leg = words_same_store(w, w_leg.data(), w_leg.data() + w_leg.size());
        const int r_lean = words_same_store_lean(w, w_lean.data(), w_lean.data() + w_lean.size());
        EXPECT(r_leg == r_lean);
        EXPECT(w_leg == w_lean);
    }
}
struct WriteSet {
    std::vector<VkDescriptorBufferInfo> bufs;
    explicit WriteSet(size_t nw) : bufs(nw) {
        std::vector<VkWriteDescriptorSet>& writes = mkwvk::dw().writes;
        writes.assign(nw, VkWriteDescriptorSet{});
        for (size_t i = 0; i < nw; ++i) {
            bufs[i] = {fake_handle<VkBuffer>(i + 1), i * 16ULL, 64};
            VkWriteDescriptorSet& w = writes[i];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.descriptorType = (i & 1) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.dstBinding = static_cast<uint32_t>(i);
            w.descriptorCount = 1;
            w.pBufferInfo = &bufs[i];
        }
        mkwvk::dw().unbindable_image = false;
    }
};
static bool pushed_exactly(size_t at, const WriteSet& ws, const std::vector<uint32_t>& want) {
    if (mkwvk::g_pushes.size() <= at) return false;
    const std::vector<VkWriteDescriptorSet>& got = mkwvk::g_pushes[at].writes;
    if (got.size() != want.size()) return false;
    for (size_t j = 0; j < want.size(); ++j)
        if (got[j].dstBinding != want[j] || got[j].pBufferInfo != &ws.bufs[want[j]]) return false;
    return true;
}
TEST_CASE("bind_descriptors_lean pushes exactly the changed writes (on the stack and past 64), then nothing") {
    using namespace mkwvk;
    const VkCommandBuffer cmd = fake_handle<VkCommandBuffer>(0x10);
    const VkPipelineBindPoint gfx = VK_PIPELINE_BIND_POINT_GRAPHICS;
    for (int mode : {1, 2}) {   // (=check selects with words_same_store's answer, and compares the two)
        draw_overhead_lean_mode = mode;
        g_lean_mismatches = 0;
        for (size_t nw : {size_t(1), size_t(12), size_t(64), size_t(72)}) {   // (72: past changed_stack[64], the heap list)
            pushed()[0] = Pushed{};
            g_pushes.clear();
            Program p;
            p.layout = fake_handle<VkPipelineLayout>(0x20);
            WriteSet ws(nw);
            std::vector<uint32_t> all;
            for (size_t i = 0; i < nw; ++i) all.push_back(static_cast<uint32_t>(i));
            EXPECT(bind_descriptors_lean(cmd, gfx, p));   // (nothing pushed on this command buffer yet: the whole set)
            EXPECT(g_pushes.size() == 1 && pushed_exactly(0, ws, all));
            EXPECT(bind_descriptors_lean(cmd, gfx, p));   // (the same descriptors: no push)
            EXPECT(g_pushes.size() == 1);
            std::vector<uint32_t> want;   // (every third write and the last one change: the first and the last kept slot)
            for (size_t i = 0; i < nw; ++i) {
                if (i % 3 == 0) ws.bufs[i].offset += 256, want.push_back(static_cast<uint32_t>(i));
                else if (i + 1 == nw) ws.bufs[i].range += 64, want.push_back(static_cast<uint32_t>(i));
            }
            EXPECT(bind_descriptors_lean(cmd, gfx, p));
            EXPECT(g_pushes.size() == 2 && pushed_exactly(1, ws, want));
            EXPECT(bind_descriptors_lean(cmd, gfx, p));   // (what was pushed is kept: nothing again)
            EXPECT(g_pushes.size() == 2);
            ws.bufs[nw / 2].buffer = fake_handle<VkBuffer>(0x777);   // (one handle changed: that write alone)
            EXPECT(bind_descriptors_lean(cmd, gfx, p));
            EXPECT(g_pushes.size() == 3 && pushed_exactly(2, ws, {static_cast<uint32_t>(nw / 2)}));
            p.layout = fake_handle<VkPipelineLayout>(0x21);   // (another layout: the whole set)
            EXPECT(bind_descriptors_lean(cmd, gfx, p));
            EXPECT(g_pushes.size() == 4 && pushed_exactly(3, ws, all) && g_pushes[3].layout == p.layout);
        }
        EXPECT(g_lean_mismatches == 0);
    }
    draw_overhead_lean_mode = 1;
    pushed()[0] = Pushed{};
    g_pushes.clear();
    Program p;
    p.layout = fake_handle<VkPipelineLayout>(0x20);
    {
        WriteSet ws(4);
        dw().unbindable_image = true;
        EXPECT(!bind_descriptors_lean(cmd, gfx, p));
        EXPECT(g_pushes.empty() && pushed()[0].cmd == VK_NULL_HANDLE);
    }
    {   // (=check: the legacy scan decides, and a flag that missed it is a mismatch)
        WriteSet ws(2);
        VkDescriptorImageInfo img{fake_handle<VkSampler>(5), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL};
        dw().writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        dw().writes[1].pBufferInfo = nullptr;
        dw().writes[1].pImageInfo = &img;
        draw_overhead_lean_mode = 2;
        g_lean_mismatches = 0;
        dev.null_descriptor = false;
        EXPECT(!bind_descriptors_lean(cmd, gfx, p));
        EXPECT(g_lean_mismatches == 1 && g_pushes.empty());
        dev.null_descriptor = true;
        draw_overhead_lean_mode = 1;
    }
    {   // (a program bound through a set, not pushed: the legacy path)
        WriteSet ws(3);
        p.push = false;
        g_legacy_binds = 0;
        EXPECT(bind_descriptors_lean(cmd, gfx, p));
        EXPECT(g_legacy_binds == 1 && g_pushes.empty());
        p.push = true;
    }
}
TEST_CASE("bind_descriptors_ubo_delta pushes the changed dirty writes; check mode selects the same") {
    using namespace mkwvk;
    const VkCommandBuffer cmd = fake_handle<VkCommandBuffer>(0x10);
    const VkPipelineBindPoint gfx = VK_PIPELINE_BIND_POINT_GRAPHICS;
    for (int mode : {1, 2}) {
        draw_overhead_lean_mode = mode;
        g_lean_mismatches = 0;
        pushed()[0] = Pushed{};
        g_pushes.clear();
        Program p;
        p.layout = fake_handle<VkPipelineLayout>(0x20);
        WriteSet ws(12);
        std::vector<uint32_t> all;
        for (uint32_t i = 0; i < 12; ++i) all.push_back(i);
        EXPECT(bind_descriptors_ubo_delta(cmd, gfx, p, {}));   // (nothing pushed yet: the whole set, bind_descriptors_lean's)
        EXPECT(g_pushes.size() == 1 && pushed_exactly(0, ws, all));
        ws.bufs[3].offset += 256;
        ws.bufs[7].range += 64;
        const std::vector<uint32_t> dirty{1, 3, 7};   // (1 named dirty but unchanged: left out)
        EXPECT(bind_descriptors_ubo_delta(cmd, gfx, p, dirty));
        EXPECT(g_pushes.size() == 2 && pushed_exactly(1, ws, {3, 7}));
        EXPECT(bind_descriptors_ubo_delta(cmd, gfx, p, dirty));   // (kept: nothing again)
        EXPECT(g_pushes.size() == 2);
        EXPECT(g_lean_mismatches == 0);
    }
    draw_overhead_lean_mode = 1;
}
TEST_CASE("pass_targets_eq over n, depth and size") {
    using namespace mkwvk::draw_overhead_lean;
    VkImageView pc[8]{}, ac[8]{};
    for (int i = 0; i < 8; ++i) pc[i] = ac[i] = fake_handle<VkImageView>(100 + i);
    const VkImageView d = fake_handle<VkImageView>(900);
    EXPECT(pass_targets_eq(pc, 0, d, 1280, 720, ac, 0, d, 1280, 720));
    EXPECT(pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, d, 1280, 720));
    EXPECT(pass_targets_eq(pc, 4, d, 1280, 720, ac, 4, d, 1280, 720));
    EXPECT(!pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, fake_handle<VkImageView>(901), 1280, 720));
    EXPECT(!pass_targets_eq(pc, 1, d, 1280, 720, ac, 2, d, 1280, 720));
    EXPECT(!pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, d, 1920, 720));
    EXPECT(!pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, d, 1280, 1080));
    ac[0] = fake_handle<VkImageView>(999);
    EXPECT(!pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, d, 1280, 720));
    ac[0] = pc[0];
    ac[3] = fake_handle<VkImageView>(998);
    EXPECT(pass_targets_eq(pc, 1, d, 1280, 720, ac, 1, d, 1280, 720));
    EXPECT(!pass_targets_eq(pc, 4, d, 1280, 720, ac, 4, d, 1280, 720));
}
} // namespace
