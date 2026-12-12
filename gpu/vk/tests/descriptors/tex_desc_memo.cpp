// RX_VK_TEX_DESC_MEMO (gpu/vk/tex_desc_memo.h, whole, over tdm_stubs/'s headers) with the real driver_bank_word and
// handle_of (cut): c2_handle_of and c0_ssbo_read equal them; zero and dummy handles, view type and depth, gpu_written
// flips, exact-stale, generations, touches, the SSBO stamp, and a 3,000-step trace against a slow oracle.
#include "check.h"
#include "std_all.h"
#include "vk_state.h"
#include "vk_internal.h"
#include "vk_shader.h"
#include "vk_texture.h"
namespace mkwvk {
struct PointerEntry { uint64_t addr, size; };
static PointerEntry g_ptrs[16]{};
const PointerEntry* pointer_table(const NvnState&, int) { return g_ptrs; }
constexpr uint32_t kPointerTable = 0x900;
constexpr uint32_t kPointerEntries = 8;
struct CsLayout {
    uint32_t ubo_at() const { return 0x80; }
    uint32_t ssbo_at() const { return 0x180; }
    uint32_t tex_at() const { return 0x280; }
    uint32_t img_at() const { return 0x680; }
    uint32_t end() const { return 0x780; }
};
CsLayout cs_layout(const NvnState&) { return {}; }
#include "cut/tdm_bank.inc"
uint32_t stage_cbuf_word(const NvnState& s, const Stage& st, uint32_t index, uint32_t offset) {
    if (index == 2) return driver_bank_word(s, 2, st.nvn_stage, offset);
    if (index >= 3) return (uint32_t)(s.ubo[st.nvn_stage][index - 3].addr & 0xFFFFFFFFu);
    return 0;
}
uint32_t stage_handle(const NvnState&, const Stage&, uint32_t, uint32_t) { return 0; }
#include "cut/hb_handle_of.inc"
} // namespace mkwvk
#include "cut/tdm_memo.inc"
namespace mkwvk {
static uint64_t g_reg_gen = 1;
static uint64_t g_destroy_gen = 1;
static uint64_t g_samp_gen = 1;
static uint32_t g_tex_epoch = 1;
static uint32_t g_slot_vers[256]{};
static Texture g_textures[256]{};
static int g_slot_tex_idx[256]{};
static int g_touch_evict_at = 0;
static int g_memo_touch_calls = 0;
static uint32_t g_gone_log[256]{};
static uint64_t g_tex_view_gen[256]{};
static void bump_destroy_gen(uint32_t gone_tex_id) {
    g_destroy_gen++;
    g_gone_log[g_destroy_gen & 255u] = gone_tex_id;
    if (gone_tex_id < 256u) g_tex_view_gen[gone_tex_id]++;
}
static bool fake_still_resolved(uint32_t id, uint64_t since, uint64_t now) {
    if (!id || now - since >= 128u) return false;
    for (uint64_t g = since + 1; g <= now; g++) {
        if (g_gone_log[g & 255u] == id) return false;
    }
    return true;
}
static uint32_t fake_slot_ver(int slot) {
    return (slot >= 0 && slot < 256) ? g_slot_vers[slot] : 1;
}
static VkSampler fake_sampler_for(int id, bool is_depth, bool one_level) {
    return (VkSampler)(0xA0000000ull + (uint64_t)g_samp_gen * 10000ull + (uint64_t)(id & 0xFFF) * 4ull +
                       (is_depth ? 2ull : 0ull) + (one_level ? 1ull : 0ull));
}
static VkSampler zero_sampler_cb(bool is_depth) {
    return fake_sampler_for(0, is_depth, false);
}
static void touch_cb(tex_desc_memo::State& st, tex_desc_memo::Entry& e, uint32_t build_epoch, bool defer_ok) {
    (void)defer_ok;
    g_memo_touch_calls++;
    e.tex->touched_epoch = build_epoch;
    if (g_touch_evict_at > 0 && --g_touch_evict_at == 0) {
        bump_destroy_gen(e.tex_id);
        e.destroy_gen = g_destroy_gen;
        (void)st;
    }
    e.tex_epoch = build_epoch;
}
struct OracleOut {
    VkDescriptorImageInfo img;
    bool has_sampled;
    Texture* sampled;
    bool has_depth;
    Texture* depth_tex;
    uint64_t fp_word;
    bool fp_dummy;
};
static OracleOut oracle_resolve(uint32_t handle, VkImageViewType vt, bool is_depth, VkImageView dummy_view) {
    OracleOut o{};
    const uint32_t slot = handle & 0xFFFFFu;
    o.fp_word = ((uint64_t)fake_slot_ver((int)slot) << 20) | slot;
    o.fp_dummy = (handle == 0);
    Texture* tex = nullptr;
    VkImageView raw_view = VK_NULL_HANDLE;
    if (handle != 0 && slot < 256 && g_slot_tex_idx[slot] > 0) {
        tex = &g_textures[g_slot_tex_idx[slot]];
        tex->touched_epoch = g_tex_epoch;
        raw_view = (VkImageView)(0xB0000000ull + (uint64_t)tex->id * 100ull + (uint64_t)vt * 10ull +
                                 (tex->id < 256u ? g_tex_view_gen[tex->id] : 0ull));
    }
    const bool depth_img = raw_view && tex && tex->depth;
    if (raw_view && tex && tex->gpu_written) o.has_sampled = true, o.sampled = tex;
    if (depth_img) o.has_depth = true, o.depth_tex = tex;
    const VkImageView view = raw_view ? raw_view : dummy_view;
    const VkSampler samp = fake_sampler_for((int)(handle >> 20), is_depth, tex && tex->levels <= 1);
    o.img = {samp, view, depth_img ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL};
    return o;
}
static uint32_t xorshift(uint32_t& rng) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
} // namespace mkwvk

TEST_CASE("the memo answers as the real resolution does") {
    using namespace mkwvk;
    auto memo = std::make_unique<tex_desc_memo::State>();
    std::memset(memo.get(), 0, sizeof(*memo));
    for (int i = 0; i < 256; i++) {
        g_slot_vers[i] = 1;
        g_slot_tex_idx[i] = (i % 8 == 0) ? 0 : i; // multiples of 8 simulate unregistered/missing slots
        g_textures[i].id = (uint32_t)i;
        g_textures[i].gpu_written = (i % 3 == 0);
        g_textures[i].depth = (i % 5 == 0);
        g_textures[i].levels = (i % 2 == 0) ? 1 : 4;
    }
    // 1. Check c2_handle_of == real handle_of AND c0_ssbo_read == real driver_bank_word(s, 0, ns, off)
    NvnState s{};
    for (int st = 0; st < kNvnStages; st++) {
        for (int i = 0; i < 128; i++) {
            s.tex[st][i] = 0x100 + st * 300 + i;
            s.samp[st][i] = 0x10 + ((st + i) & 15);
        }
        for (int i = 0; i < 32; i++) s.img[st][i] = 0x200 + i;
        for (int i = 0; i < 16; i++) {
            s.ssbo[st][i].addr = 0x8000000000ull + ((uint64_t)st << 24) + (uint64_t)i * 0x1000u;
            s.ssbo[st][i].size = 0x400u + (uint64_t)i * 64u;
        }
    }
    Shader::TextureDescriptor d_single{~0U, 2, 0x20, 3, false, 2, 0, 0, 0, false, 4};
    Shader::TextureDescriptor d_sec{~0U, 2, 0x168, 3, true, 2, 0x568, 0, 20, true, 4};
    for (int ns = 0; ns < kNvnStages; ns++) {
        Stage st{ns};
        CHECK(tex_desc_memo::c2_can_read(ns, d_single));
        CHECK(tex_desc_memo::c2_can_read(ns, d_sec));
        for (uint32_t k = 0; k < 4; k++) {
            CHECK(tex_desc_memo::c2_handle_of(s, ns, d_single, k) == handle_of(s, st, d_single, k));
            CHECK(tex_desc_memo::c2_handle_of(s, ns, d_sec, k) == handle_of(s, st, d_sec, k));
            // (one word the program shifts itself; a tracker's guessed shift of one word is not applied)
            Shader::TextureDescriptor d_shift = d_single;
            d_shift.shift_left = 1 + (uint32_t)(k % 4);
            CHECK(tex_desc_memo::c2_handle_of(s, ns, d_shift, k) == handle_of(s, st, d_shift, k));
            d_shift.shift_single_word = true;
            CHECK(tex_desc_memo::c2_handle_of(s, ns, d_shift, k) == handle_of(s, st, d_shift, k));
            CHECK(tex_desc_memo::c2_can_read(ns, d_shift));
            d_shift.shift_left = 32;   // (no shift C++ defines: left to handle_of)
            CHECK(!tex_desc_memo::c2_can_read(ns, d_shift));
        }
        for (uint32_t off = 0; off <= 0x800; off += 4) {
            if (tex_desc_memo::c0_ssbo_can_read(ns, 0, off)) {
                uint64_t addr = 0, size = 0;
                tex_desc_memo::c0_ssbo_read(s, ns, off, &addr, &size);
                const uint32_t lo = driver_bank_word(s, 0, ns, off);
                const uint32_t hi = driver_bank_word(s, 0, ns, off + 4);
                const uint32_t sz = driver_bank_word(s, 0, ns, off + 8);
                CHECK(addr == ((uint64_t)lo | ((uint64_t)hi << 32)));
                CHECK(size == sz);
            }
        }
    }
    // 2. Unit checks: handle == 0, non-zero dummy, key_flags, gpu_written, RX_VK_EXACT_STALE, generations, SSBO stamp
    const VkImageView kDummy2D = 0xDEAD0001ull;
    const VkImageView kDummyCube = 0xDEAD0003ull;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver);
    // Handle 0 fast path
    tex_desc_memo::HitResult hr0{};
    CHECK(tex_desc_memo::lookup(*memo, 0, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr0, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK((hr0.fp_dummy && !hr0.nonzero_dummy && hr0.fp_word == ((uint64_t)g_slot_vers[0] << 20)));
    CHECK((hr0.img.imageView == kDummy2D && hr0.img.sampler == zero_sampler_cb(false)));
    tex_desc_memo::HitResult hr0d{};
    CHECK(tex_desc_memo::lookup(*memo, 0, VK_IMAGE_VIEW_TYPE_CUBE, true, true, g_tex_epoch, g_destroy_gen, true,
                                kDummyCube, hr0d, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK((hr0d.img.imageView == kDummyCube && hr0d.img.sampler == zero_sampler_cb(true)));
    // Non-zero dummy handle (unregistered slot 8 -> raw_view=0, tex=nullptr)
    const uint32_t h_dum = (2u << 20) | 8u;
    VkSampler dum_samp = fake_sampler_for(2, false, false);
    tex_desc_memo::store(*memo, h_dum, VK_IMAGE_VIEW_TYPE_2D, false, true, dum_samp, VK_NULL_HANDLE, nullptr, false,
                         g_destroy_gen, g_slot_vers[8], g_tex_epoch);
    tex_desc_memo::HitResult hr_dum{};
    CHECK(tex_desc_memo::lookup(*memo, h_dum, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr_dum, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK((hr_dum.nonzero_dummy && !hr_dum.fp_dummy && hr_dum.img.imageView == kDummy2D && hr_dum.img.sampler == dum_samp));
    // View type and depth differentiation on same handle
    const uint32_t h1 = (1u << 20) | 3u; // slot 3 (gpu_written=true, tex_id=3)
    OracleOut o2d = oracle_resolve(h1, VK_IMAGE_VIEW_TYPE_2D, false, kDummy2D);
    tex_desc_memo::store(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, o2d.img.sampler, o2d.img.imageView,
                         &g_textures[3], false, g_destroy_gen, g_slot_vers[3], g_tex_epoch);
    tex_desc_memo::HitResult hr_miss{};
    CHECK(!tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D_ARRAY, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK(!tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, true, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    // Dynamic gpu_written flip must reflect on hit
    tex_desc_memo::HitResult hr_hit{};
    CHECK(tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr_hit, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK(hr_hit.sampled_tex == &g_textures[3]);
    g_textures[3].gpu_written = false;
    CHECK(tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr_hit, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK(hr_hit.sampled_tex == nullptr);
    g_textures[3].gpu_written = true;
    // RX_VK_EXACT_STALE: destroy_gen bump for UNRELATED tex_id=99 keeps h1 (and misses h_dum)
    bump_destroy_gen(99);
    CHECK(!tex_desc_memo::lookup(*memo, h_dum, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK(tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr_hit, fake_still_resolved, zero_sampler_cb, touch_cb));
    // destroy_gen bump for tex_id=3 MUST miss h1
    bump_destroy_gen(3);
    CHECK(!tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    // Generation invalidations: reg_gen and samp_gen must miss after sync
    o2d = oracle_resolve(h1, VK_IMAGE_VIEW_TYPE_2D, false, kDummy2D);
    tex_desc_memo::store(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, o2d.img.sampler, o2d.img.imageView,
                         &g_textures[3], false, g_destroy_gen, g_slot_vers[3], g_tex_epoch);
    g_reg_gen++;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver);
    CHECK(!tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    o2d = oracle_resolve(h1, VK_IMAGE_VIEW_TYPE_2D, false, kDummy2D);
    tex_desc_memo::store(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, o2d.img.sampler, o2d.img.imageView,
                         &g_textures[3], false, g_destroy_gen, g_slot_vers[3], g_tex_epoch);
    g_samp_gen++;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver);
    CHECK(!tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr_miss, fake_still_resolved, zero_sampler_cb, touch_cb));
    // Touch callback on new tex_epoch
    o2d = oracle_resolve(h1, VK_IMAGE_VIEW_TYPE_2D, false, kDummy2D);
    tex_desc_memo::store(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, o2d.img.sampler, o2d.img.imageView,
                         &g_textures[3], false, g_destroy_gen, g_slot_vers[3], g_tex_epoch);
    g_tex_epoch++;
    g_touch_evict_at = 1;
    int prev_memo_touch = g_memo_touch_calls;
    CHECK(tex_desc_memo::lookup(*memo, h1, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr_hit, fake_still_resolved, zero_sampler_cb, touch_cb));
    CHECK(g_memo_touch_calls == prev_memo_touch + 1);
    CHECK(g_textures[3].touched_epoch == g_tex_epoch);
    // SSBO lookup / store stamp invalidation
    BufferRef sb_ref{0x50000001ull, 0x400, 0x200, 0};
    BufferRef sb_out{};
    tex_desc_memo::ssbo_store(*memo, 0x8000100000ull, 0x200, 10, sb_ref);
    CHECK(tex_desc_memo::ssbo_lookup(*memo, 0x8000100000ull, 0x200, 10, sb_out));
    CHECK((sb_out.buffer == sb_ref.buffer && sb_out.offset == sb_ref.offset));
    CHECK(!tex_desc_memo::ssbo_lookup(*memo, 0x8000100000ull, 0x200, 11, sb_out));
    CHECK(!tex_desc_memo::ssbo_lookup(*memo, 0x8000100000ull, 0x300, 10, sb_out));
    // Virtual addresses always go through the binder, even after remapping or unmapping.
    const uint64_t virtual_base = 1ull << 40;
    BufferRef mapping = sb_ref;
    auto bind_virtual = [&]() {
        BufferRef result{};
        if (!tex_desc_memo::ssbo_lookup(*memo, virtual_base, 0x200, 10, result)) {
            result = mapping; // The binder translates and validates the current mapping.
            tex_desc_memo::ssbo_store(*memo, virtual_base, 0x200, 10, result);
        }
        return result;
    };
    CHECK(bind_virtual().buffer == sb_ref.buffer);
    mapping = {0x50000002ull, 0x800, 0x200, 0};
    CHECK((bind_virtual().buffer == mapping.buffer && bind_virtual().offset == mapping.offset));
    mapping = {};
    CHECK(!bind_virtual().buffer);
    // 3. 3,000-op randomized A/B trace against oracle
    uint32_t rng = 0xBADC0FFE;
    for (int step = 0; step < 3000; step++) {
        if (step % 150 == 0) g_tex_epoch++;
        if (step % 410 == 0) {
            int sl = 1 + (int)(xorshift(rng) % 200);
            g_slot_vers[sl]++;
            g_slot_tex_idx[sl] = (sl + step) % 240;
            g_reg_gen++;
        }
        if (step % 520 == 0) {
            bump_destroy_gen((uint32_t)(1 + (xorshift(rng) % 240u)));
        }
        if (step % 630 == 0) g_samp_gen++;
        if (step % 90 == 0) {
            int ti = 1 + (int)(xorshift(rng) % 200);
            g_textures[ti].gpu_written = !g_textures[ti].gpu_written;
        }
        tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver);
        const uint32_t slot = (xorshift(rng) % 10 == 0) ? 0u : (1u + (xorshift(rng) % 180u));
        const uint32_t sid = slot ? (xorshift(rng) % 8u) : 0u;
        const uint32_t handle = slot ? ((sid << 20) | slot) : 0u;
        const VkImageViewType vt = (xorshift(rng) % 3 == 0) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        const bool is_depth = (xorshift(rng) % 4 == 0);
        const bool defer_ok = (xorshift(rng) % 5 != 0);
        const VkImageView dummy = (vt == VK_IMAGE_VIEW_TYPE_2D) ? kDummy2D : kDummyCube;
        const bool ab_on = ((step / 25) % 2) == 0;
        OracleOut want = oracle_resolve(handle, vt, is_depth, dummy);
        if (ab_on) {
            tex_desc_memo::HitResult hr{};
            if (tex_desc_memo::lookup(*memo, handle, vt, is_depth, defer_ok, g_tex_epoch, g_destroy_gen, true, dummy,
                                      hr, fake_still_resolved, zero_sampler_cb, touch_cb)) {
                CHECK(hr.img.sampler == want.img.sampler);
                CHECK(hr.img.imageView == want.img.imageView);
                CHECK(hr.img.imageLayout == want.img.imageLayout);
                CHECK(hr.sampled_tex == want.sampled);
                CHECK(hr.depth_tex == want.depth_tex);
                CHECK(hr.fp_word == want.fp_word);
                CHECK(hr.fp_dummy == want.fp_dummy);
                CHECK((hr.nonzero_dummy == (handle != 0 && want.img.imageView == dummy)));
                if (handle && want.img.imageView != dummy) {
                    const uint32_t sl = handle & 0xFFFFFu;
                    CHECK(g_textures[g_slot_tex_idx[sl]].touched_epoch == g_tex_epoch);
                }
            } else if (handle) {
                const uint32_t sl = handle & 0xFFFFFu;
                const bool is_dum = (want.img.imageView == dummy);
                Texture* tex = is_dum ? nullptr : &g_textures[g_slot_tex_idx[sl]];
                VkImageView raw_view = is_dum ? VK_NULL_HANDLE : want.img.imageView;
                tex_desc_memo::store(*memo, handle, vt, is_depth, defer_ok, want.img.sampler, raw_view, tex,
                                     want.has_depth, g_destroy_gen, g_slot_vers[sl], g_tex_epoch);
            }
        }
    }
}
