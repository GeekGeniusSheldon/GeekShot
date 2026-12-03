#pragma once
// Per-thread L2-resident memos for build_descriptors (vk_draw.cpp):
// 1. 2048 x 4-way Combined-Image-Sampler memo (with RX_VK_EXACT_STALE per-entry destroy_gen checks and non-zero dummy slots).
// 2. 256 x 2-way read-only SSBO BufferRef memo (keyed on aligned base, size, and gpu_bind_stamp) plus inline c0 SSBO read.

#include <cstdint>
#include <cstring>

#include "vk_internal.h"
#include "vk_shader.h"
#include "vk_state.h"
#include "vk_texture.h"

namespace mkwvk::tex_desc_memo {

constexpr size_t kSets = 2048;
constexpr size_t kWays = 4;
constexpr size_t kSsboSets = 256;
constexpr size_t kSsboWays = 2;

enum : uint8_t {
    kOutDepth = 1u << 0,
    kOutDummy = 1u << 1,
};

[[gnu::always_inline]] inline uint8_t pack_key_flags(VkImageViewType vt, bool is_depth, bool defer_ok) {
    return (uint8_t)(0x80u | ((uint8_t)vt & 7u) | (is_depth ? 8u : 0u) | (defer_ok ? 16u : 0u));
}

struct Entry {
    VkSampler sampler;
    VkImageView view;
    Texture* tex;
    uint64_t destroy_gen;
    uint64_t reg_checked;
    uint32_t handle;
    uint32_t gen_tag;
    uint32_t slot_ver;
    uint32_t tex_epoch;
    uint32_t tex_id;
    uint8_t key_flags;
    uint8_t out_flags;
    uint8_t pad[2];
};
static_assert(sizeof(Entry) == 64);

struct SsboEntry {
    uint64_t base;
    uint64_t n;
    uint64_t stamp;
    BufferRef ref;
};

struct State {
    uint64_t reg_gen;
    uint64_t samp_gen;
    uint32_t gen_tag;
    uint32_t slot0_ver;
    VkSampler zero_sampler[2];
    Entry ways[kSets][kWays];
    uint8_t next_victim[kSets];
    SsboEntry ssbo_ways[kSsboSets][kSsboWays];
    uint8_t ssbo_mru[kSsboSets];
};

struct HitResult {
    VkDescriptorImageInfo img;
    Texture* sampled_tex;
    Texture* depth_tex;
    uint64_t fp_word;
    bool fp_dummy;
    bool nonzero_dummy;
};

struct PeekResult {
    bool hit;
    VkDescriptorImageInfo img;
    Texture* tex;
    bool depth_img;
    uint64_t fp_word;
    bool fp_dummy;
    bool nonzero_dummy;
    uint32_t tex_epoch;
};

[[gnu::always_inline]] inline uint32_t c2_read_word(const NvnState& s, int stage, uint32_t offset) {
    if ((unsigned)stage >= (unsigned)kNvnStages || offset + 4 > 0xA00u || (offset & 7u)) return 0;
    if (offset >= 0x568u && offset < 0x568u + 8u * 128u) return (uint32_t)s.samp[stage][(offset - 0x568u) >> 3];
    if (offset >= 0x168u && offset < 0x168u + 8u * 128u) return (uint32_t)s.tex[stage][(offset - 0x168u) >> 3];
    if (offset >= 0x120u && offset < 0x120u + 8u * 9u) return (uint32_t)s.img[stage][(offset - 0x120u) >> 3];
    if (offset >= 0x20u && offset < 0x20u + 8u * 32u) return (uint32_t)s.tex[stage][(offset - 0x20u) >> 3];
    return 0;
}

[[gnu::always_inline]] inline bool c2_can_read(int ns, const Shader::TextureDescriptor& d) {
    return (unsigned)ns < (unsigned)kNvnStages && d.handle_program == ~0U && d.cbuf_index == 2 &&
           d.size_shift < 32u &&
           (!d.has_secondary ||
            (d.secondary_cbuf_index == 2 && d.shift_left < 32u && d.secondary_shift_left < 32u)) &&
           (d.has_secondary || !d.shift_single_word || d.shift_left < 32u);
}

[[gnu::always_inline]] inline uint32_t c2_handle_of(const NvnState& s, int ns, const Shader::TextureDescriptor& d,
                                                      uint32_t k) {
    const uint32_t step = 1u << d.size_shift;
    uint32_t h = c2_read_word(s, ns, d.cbuf_offset + k * step);
    if (d.has_secondary) {
        h = (h << d.shift_left) | (c2_read_word(s, ns, d.secondary_cbuf_offset + k * step) << d.secondary_shift_left);
    } else if (d.shift_single_word) {   // (as vk_draw.cpp's handle_of)
        h <<= d.shift_left;
    }
    return h;
}

inline constexpr uint32_t kSsboTable[kNvnStages] = {0x110, 0x510, 0x410, 0x210, 0x310, 0, 0x670, 0x770};

[[gnu::always_inline]] inline bool c0_ssbo_can_read(int ns, uint32_t cbuf_index, uint32_t off) {
    if ((unsigned)ns >= (unsigned)kNvnStages || cbuf_index != 0) return false;
    const uint32_t base = kSsboTable[ns];
    return base != 0 && off >= base && off + 16u <= base + 256u && ((off - base) & 15u) == 0;
}

[[gnu::always_inline]] inline void c0_ssbo_read(const NvnState& s, int ns, uint32_t off, uint64_t* addr_out,
                                                uint64_t* size_out) {
    const nvn_p_bind_buf& e = s.ssbo[ns][(off - kSsboTable[ns]) >> 4];
    *addr_out = e.addr;
    *size_out = (uint32_t)e.size;
}

template <typename SlotVerFn>
[[gnu::noinline]] inline void sync_generations_slow(State& st, uint64_t reg_gen, uint64_t samp_gen,
                                                    SlotVerFn&& slot_ver_fn, bool non_wiping = false) {
    if (!non_wiping || st.gen_tag == 0 || st.samp_gen != samp_gen) {
        st.gen_tag++;
        if (st.gen_tag == 0) {
            std::memset(st.ways, 0, sizeof st.ways);
            st.gen_tag = 1;
        }
        st.zero_sampler[0] = VK_NULL_HANDLE;
        st.zero_sampler[1] = VK_NULL_HANDLE;
    }
    st.reg_gen = reg_gen;
    st.samp_gen = samp_gen;
    st.slot0_ver = slot_ver_fn(0);
}

template <typename SlotVerFn>
[[gnu::always_inline]] inline void sync_generations(State& st, uint64_t reg_gen, uint64_t samp_gen,
                                                    SlotVerFn&& slot_ver_fn, bool non_wiping = false) {
    if (st.gen_tag == 0 || st.reg_gen != reg_gen || st.samp_gen != samp_gen) {
        sync_generations_slow(st, reg_gen, samp_gen, slot_ver_fn, non_wiping);
    }
}

template <typename StillResolvedFn, typename ZeroSampFn, typename TouchFn, typename SlotVerFn>
[[gnu::always_inline]] inline bool lookup(State& st, uint32_t handle, VkImageViewType vt, bool is_depth, bool defer_ok,
                                          uint32_t build_tex_epoch, uint64_t cur_destroy_gen, bool exact_stale,
                                          VkImageView dummy_view, HitResult& out, StillResolvedFn&& still_resolved_fn,
                                          ZeroSampFn&& zero_samp_fn, TouchFn&& touch_fn, SlotVerFn&& slot_ver_fn) {
    if (handle == 0) {
        VkSampler zs = st.zero_sampler[is_depth ? 1 : 0];
        if (!zs) {
            zs = zero_samp_fn(is_depth);
            if (!zs) return false;
            st.zero_sampler[is_depth ? 1 : 0] = zs;
        }
        out.img = {zs, dummy_view, VK_IMAGE_LAYOUT_GENERAL};
        out.sampled_tex = nullptr;
        out.depth_tex = nullptr;
        out.fp_word = ((uint64_t)st.slot0_ver << 20);
        out.fp_dummy = true;
        out.nonzero_dummy = false;
        return true;
    }
    const uint8_t kf = pack_key_flags(vt, is_depth, defer_ok);
    const uint32_t set = ((handle * 0x9E3779B1u) >> 21) & (uint32_t)(kSets - 1);
    for (uint8_t w = 0; w < kWays; w++) {
        Entry& e = st.ways[set][w];
        if (e.handle == handle && e.gen_tag == st.gen_tag && e.key_flags == kf) {
            if (e.reg_checked != st.reg_gen) {
                if (slot_ver_fn((int)(handle & 0xFFFFFu)) != e.slot_ver) {
                    return false;
                }
                e.reg_checked = st.reg_gen;
            }
            if (e.destroy_gen != cur_destroy_gen) {
                if ((e.out_flags & kOutDummy) == 0 && exact_stale && e.tex_id != 0 &&
                    still_resolved_fn(e.tex_id, e.destroy_gen, cur_destroy_gen)) {
                    e.destroy_gen = cur_destroy_gen;
                } else {
                    return false;
                }
            }
            if (e.out_flags & kOutDummy) {
                out.img = {e.sampler, dummy_view, VK_IMAGE_LAYOUT_GENERAL};
                out.sampled_tex = nullptr;
                out.depth_tex = nullptr;
                out.fp_word = ((uint64_t)e.slot_ver << 20) | (handle & 0xFFFFFu);
                out.fp_dummy = false;
                out.nonzero_dummy = true;
                return true;
            }
            if (e.tex && e.tex_epoch != build_tex_epoch) touch_fn(st, e, build_tex_epoch, defer_ok);
            const bool depth_img = (e.out_flags & kOutDepth) != 0;
            out.img = {e.sampler, e.view,
                       depth_img ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL};
            out.sampled_tex = (e.tex && e.tex->gpu_written) ? e.tex : nullptr;
            out.depth_tex = depth_img ? e.tex : nullptr;
            out.fp_word = ((uint64_t)e.slot_ver << 20) | (handle & 0xFFFFFu);
            out.fp_dummy = false;
            out.nonzero_dummy = false;
            return true;
        }
    }
    return false;
}

template <typename StillResolvedFn, typename ZeroSampFn, typename TouchFn>
[[gnu::always_inline]] inline bool lookup(State& st, uint32_t handle, VkImageViewType vt, bool is_depth, bool defer_ok,
                                          uint32_t build_tex_epoch, uint64_t cur_destroy_gen, bool exact_stale,
                                          VkImageView dummy_view, HitResult& out, StillResolvedFn&& still_resolved_fn,
                                          ZeroSampFn&& zero_samp_fn, TouchFn&& touch_fn) {
    return lookup(st, handle, vt, is_depth, defer_ok, build_tex_epoch, cur_destroy_gen, exact_stale, dummy_view, out,
                  still_resolved_fn, zero_samp_fn, touch_fn, [](int) -> uint32_t { return 0; });
}

template <typename StillResolvedFn, typename SlotVerFn>
inline PeekResult peek(const State& st, uint32_t handle, VkImageViewType vt, bool is_depth, bool defer_ok,
                       uint64_t cur_destroy_gen, bool exact_stale, VkImageView dummy_view,
                       StillResolvedFn&& still_resolved_fn, SlotVerFn&& slot_ver_fn) {
    PeekResult r{};
    if (handle == 0) {
        VkSampler zs = st.zero_sampler[is_depth ? 1 : 0];
        if (!zs) return r;
        r.hit = true;
        r.img = {zs, dummy_view, VK_IMAGE_LAYOUT_GENERAL};
        r.tex = nullptr;
        r.depth_img = false;
        r.fp_word = ((uint64_t)st.slot0_ver << 20);
        r.fp_dummy = true;
        r.nonzero_dummy = false;
        return r;
    }
    const uint8_t kf = pack_key_flags(vt, is_depth, defer_ok);
    const uint32_t set = ((handle * 0x9E3779B1u) >> 21) & (uint32_t)(kSets - 1);
    for (uint8_t w = 0; w < kWays; w++) {
        const Entry& e = st.ways[set][w];
        if (e.handle == handle && e.gen_tag == st.gen_tag && e.key_flags == kf) {
            if (e.reg_checked != st.reg_gen && slot_ver_fn((int)(handle & 0xFFFFFu)) != e.slot_ver) {
                return r;
            }
            if (e.destroy_gen != cur_destroy_gen) {
                if ((e.out_flags & kOutDummy) != 0 || !exact_stale || e.tex_id == 0 ||
                    !still_resolved_fn(e.tex_id, e.destroy_gen, cur_destroy_gen)) {
                    return r;
                }
            }
            if (e.out_flags & kOutDummy) {
                r.hit = true;
                r.img = {e.sampler, dummy_view, VK_IMAGE_LAYOUT_GENERAL};
                r.tex = nullptr;
                r.depth_img = false;
                r.fp_word = ((uint64_t)e.slot_ver << 20) | (handle & 0xFFFFFu);
                r.fp_dummy = false;
                r.nonzero_dummy = true;
                return r;
            }
            const bool depth_img = (e.out_flags & kOutDepth) != 0;
            r.hit = true;
            r.img = {e.sampler, e.view,
                     depth_img ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL};
            r.tex = e.tex;
            r.tex_epoch = e.tex_epoch;
            r.depth_img = depth_img;
            r.fp_word = ((uint64_t)e.slot_ver << 20) | (handle & 0xFFFFFu);
            r.fp_dummy = false;
            r.nonzero_dummy = false;
            return r;
        }
    }
    return r;
}

template <typename StillResolvedFn>
inline PeekResult peek(const State& st, uint32_t handle, VkImageViewType vt, bool is_depth, bool defer_ok,
                       uint64_t cur_destroy_gen, bool exact_stale, VkImageView dummy_view,
                       StillResolvedFn&& still_resolved_fn) {
    return peek(st, handle, vt, is_depth, defer_ok, cur_destroy_gen, exact_stale, dummy_view, still_resolved_fn,
                [](int) -> uint32_t { return 0; });
}

[[gnu::noinline]] inline void store(State& st, uint32_t handle, VkImageViewType vt, bool is_depth, bool defer_ok,
                                    VkSampler sampler, VkImageView raw_view, Texture* tex, bool depth_img,
                                    uint64_t destroy_gen, uint32_t slot_ver, uint32_t tex_epoch) {
    if (!handle || !sampler) return;
    const bool is_dummy = (raw_view == VK_NULL_HANDLE);
    if (is_dummy && tex != nullptr) return;
    const uint8_t kf = pack_key_flags(vt, is_depth, defer_ok);
    const uint32_t set = ((handle * 0x9E3779B1u) >> 21) & (uint32_t)(kSets - 1);
    uint8_t w = (uint8_t)kWays;
    for (uint8_t probe = 0; probe < kWays; probe++) {
        const Entry& cur = st.ways[set][probe];
        if (cur.gen_tag != st.gen_tag || (cur.handle == handle && cur.key_flags == kf)) {
            w = probe;
            break;
        }
    }
    if (w == kWays) {
        w = st.next_victim[set] & 3u;
        st.next_victim[set] = (uint8_t)((w + 1u) & 3u);
    }
    Entry& e = st.ways[set][w];
    e.sampler = sampler;
    e.view = is_dummy ? VK_NULL_HANDLE : raw_view;
    e.tex = is_dummy ? nullptr : tex;
    e.destroy_gen = destroy_gen;
    e.reg_checked = st.reg_gen;
    e.handle = handle;
    e.gen_tag = st.gen_tag;
    e.slot_ver = slot_ver;
    e.tex_epoch = tex_epoch;
    e.tex_id = (tex && !is_dummy) ? tex->id : 0;
    e.key_flags = kf;
    e.out_flags = is_dummy ? kOutDummy : (depth_img ? kOutDepth : 0);
    std::memset(e.pad, 0, sizeof e.pad);
}

[[gnu::always_inline]] inline uint32_t ssbo_hash(uint64_t base, uint64_t n) {
    uint64_t h = (base >> 4) ^ (n * 0x9e3779b97f4a7c15ull);
    h ^= h >> 27;
    h *= 0xbf58476d1ce4e5b9ull;
    return (uint32_t)(h >> 32) & (uint32_t)(kSsboSets - 1);
}

[[gnu::always_inline]] inline bool ssbo_lookup(State& st, uint64_t base, uint64_t n, uint64_t stamp,
                                               BufferRef& out_ref) {
    // Virtual pools must be translated and checked for a contiguous range on every bind.
    if (base >= (1ull << 40)) return false;
    const uint32_t set = ssbo_hash(base, n);
    const uint8_t first = st.ssbo_mru[set] & 1u;
    for (uint8_t probe = 0; probe < 2; probe++) {
        const uint8_t w = first ^ probe;
        const SsboEntry& e = st.ssbo_ways[set][w];
        if (e.base == base && e.n == n && e.stamp == stamp && e.ref.buffer != VK_NULL_HANDLE) {
            st.ssbo_mru[set] = w;
            out_ref = e.ref;
            return true;
        }
    }
    return false;
}

[[gnu::noinline]] inline void ssbo_store(State& st, uint64_t base, uint64_t n, uint64_t stamp,
                                         const BufferRef& ref) {
    if (base >= (1ull << 40) || ref.buffer == VK_NULL_HANDLE) return;
    const uint32_t set = ssbo_hash(base, n);
    uint8_t w = (st.ssbo_mru[set] & 1u) ^ 1u;
    for (uint8_t probe = 0; probe < 2; probe++) {
        const SsboEntry& cur = st.ssbo_ways[set][probe];
        if (cur.ref.buffer == VK_NULL_HANDLE || cur.stamp != stamp || (cur.base == base && cur.n == n)) {
            w = probe;
            break;
        }
    }
    st.ssbo_ways[set][w] = {base, n, stamp, ref};
    st.ssbo_mru[set] = w;
}

} // namespace mkwvk::tex_desc_memo
