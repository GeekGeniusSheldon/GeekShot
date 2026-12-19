// (longshot, smoothness) Unified 4-tier onscreen-first texture streaming queue (no Vulkan here; tested by
// gpu/vk/tests/texture/texture_stream_queue.cpp).
//
// Replaces the two disconnected throttles (upload_defer, which missed create() and nuked all descriptor caches via
// gone_note(kGoneAll), and texture_ahead, which slept during gameplay while hundreds of newly announced textures waited)
// with one coordinated priority queue:
//   P0 (Sync immediate): render targets, depth, uncompressed/LUTs, compute, terrain/arrays (>1 layer or >1024x1024),
//      plus the first frame budget (12 ms gameplay / 16 ms loading, >=1 texture guaranteed) of small onscreen ASTC.
//   P1 (DemandQueue - highest queued priority): small single-layer ASTC textures actually requested onscreen right now
//      that overflowed the frame's create+upload budget. Drained FIRST at the start of the next frame (smallest-first)
//      into a single batched GPU ASTC/BC3 decode group, with surgical gone_note(0) invalidation (only id==0 placeholders
//      refresh; all 3,000+ live textures stay hot in handle_hits, TexGetMemo, and tex_desc_memo).
//   P2 (RegisteredQueue - proactive "about to be onscreen"): compact single-layer ASTC textures (<=2048x2048, <=4 MB)
//      the game just bound into its NVN texture pool (JOB_REGISTER_TEXTURE). Drained newest-settled-first (LIFO,
//      age 150 ms..15 s, non-zero storage check) with a frame-time-scaled micro-budget (<=6% prev frame, 250 us..1.5 ms,
//      <=4 textures/frame) when P1 is empty, the previous frame was smooth (<35 ms), and >=256 MB texture headroom remains
//      — pre-warming NPC/stall textures seconds before they enter the camera frustum to eliminate both walk-in hitches
//      and onscreen blip-in.
//   P3 (Load-screen ahead_queue): existing RX_VK_TEX_AHEAD bulk pre-warm during light/loading frames (<200 draws).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace mkwvk::texture_stream {

constexpr size_t kMaxDemand = 512;
constexpr size_t kMaxRegistered = 1024;
constexpr int64_t kRegSettleMs = 150;      // wait 150 ms after pool registration for async CPU texel copies to finish
constexpr int64_t kRegStaleMs = 15000;     // drop registered textures untouched after 15 s (never drawn)
constexpr uint64_t kRegMaxBytes = 4ull << 20;   // <= 4 MB single-layer gameplay-registered ASTC for proactive P2
constexpr uint64_t kRegMinBytes = 256;
constexpr uint64_t kRegReserveBytes = 256ull << 20;  // keep 256 MB under texture cache budget (matches texture_ahead, zero compaction)
constexpr int64_t kGameplayBudgetNs = 12000000;      // 12.0 ms create+upload cap per gameplay frame (P0+P1, matches main's 12 ms cap)
constexpr int64_t kLoadBudgetNs = 16000000;          // 16.0 ms create+upload cap per light/loading frame
constexpr int64_t kProactiveBudgetNs = 1500000;      // 1.5 ms proactive P2 micro-budget per smooth gameplay frame
constexpr int kProactiveMaxPerFrame = 4;             // at most 4 proactive P2 textures per gameplay frame
constexpr double kProactiveMaxPrevFrameMs = 35.0;    // yield proactive P2 if previous frame was already >= 35 ms
constexpr int64_t kLightDraws = 200;

/// Small single-layer ASTC textures eligible for P1 onscreen demand deferral.
/// Terrain arrays (layers > 1), large hero/ground surfaces (> 1024x1024), uncompressed/LUTs, and render targets stay P0 sync.
inline bool eligible_small_astc(bool is_astc, uint32_t width, uint32_t height, uint32_t layers) {
    return is_astc && layers <= 1 && width > 0 && height > 0 && !(width > 1024 && height > 1024);
}

/// Single-layer gameplay-registered ASTC eligible for P2 proactive pre-warming upon NVN texture pool registration.
/// Allows up to 2048x2048 (<= 4 MB) so incoming 1536x1536/2048x2048 building & NPC textures warm before entering view
/// without ever being deferred onscreen.
inline bool eligible_proactive(bool is_astc, uint64_t gpu, uint32_t width, uint32_t height, uint32_t layers,
                               uint64_t guest_size) {
    return is_astc && layers <= 1 && gpu != 0 && gpu < (1ull << 39) &&
           width > 0 && height > 0 && width <= 2048 && height <= 2048 &&
           guest_size >= kRegMinBytes && guest_size <= kRegMaxBytes;
}

/// Fast check that guest ASTC storage is populated (not an all-zero newly allocated buffer).
inline bool storage_looks_populated(const uint8_t* p, uint64_t avail, uint64_t size) {
    if (!p || avail < size || size < 16) return false;
    const uint64_t head = std::min<uint64_t>(64, size);
    for (uint64_t i = 0; i < head; i++)
        if (p[i] != 0) return true;
    if (size >= 128) {
        const uint64_t mid = (size / 2) & ~7ull;
        const uint64_t end = std::min<uint64_t>(mid + 64, size);
        for (uint64_t i = mid; i < end; i++)
            if (p[i] != 0) return true;
    }
    return false;
}

/// Whether proactive P2 pre-warming has enough texture cache headroom without pushing out live textures.
inline bool proactive_has_room(uint64_t cache_bytes, uint64_t budget_bytes) {
    return budget_bytes > kRegReserveBytes && cache_bytes + kRegReserveBytes <= budget_bytes;
}

/// Parse RX_VK_TEX_STREAM_BUDGET_US with trimmed ASCII whitespace:
/// empty / "0" (padded or not) -> 0 (automatic), "off"/"false"/"no"/"none"/"disabled" or < 0 -> -1 (disabled), > 0 -> us.
inline int64_t parse_budget_override_us(const char* e) {
    if (!e) return 0;
    const char* a = e;
    while (*a == ' ' || *a == '\t') a++;
    const char* b = a;
    while (*b) b++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) b--;
    if (a == b) return 0;
    const auto eq_ci = [&](const char* w) {
        size_t k = 0;
        while (a + k < b && w[k]) {
            if ((a[k] | 0x20) != w[k]) return false;
            k++;
        }
        return a + k == b && !w[k];
    };
    if (eq_ci("false") || eq_ci("off") || eq_ci("no") || eq_ci("none") || eq_ci("disabled")) return -1;
    char* end = nullptr;
    const long long n = std::strtoll(a, &end, 10);
    if (end != b) return 0;
    return n < 0 ? -1 : static_cast<int64_t>(n);
}

/// Per-frame create+upload budget for P0+P1 onscreen work.
/// `override_us`: < 0 disables deferral (returns 0), 0 = automatic (gameplay / light), > 0 = explicit budget in us.
inline int64_t frame_work_budget_ns(int64_t last_draws, int64_t override_us) {
    if (override_us < 0) return 0;
    if (override_us > 0) return override_us * 1000;
    return last_draws < kLightDraws ? kLoadBudgetNs : kGameplayBudgetNs;
}

/// Whether an onscreen small ASTC texture should defer to P1 DemandQueue this frame.
/// Always allows at least 1 new texture per frame (`made_this_frame == 0`) to guarantee forward progress.
inline bool should_defer_onscreen(int64_t spent_ns, int made_this_frame, int64_t budget_ns) {
    return budget_ns > 0 && made_this_frame > 0 && spent_ns >= budget_ns;
}

/// Proactive P2 budget for this frame: scales smoothly to <= 6% of previous frame time (clamped to
/// [250 us, 1.5 ms]) on smooth gameplay frames (< 35 ms) when P1 demand is empty — keeping full 1.5 ms
/// on 30–45 fps hardware while protecting 1% lows on 120+ fps desktop GPUs.
/// Returns 0 during loading screens (< 200 draws) so P3 ahead_queue handles loading screens strictly from drawn history
/// without bloating VRAM with thousands of undrawn archive textures.
inline int64_t proactive_budget_ns(int64_t last_draws, double last_frame_ms, bool demand_empty, int64_t /*load_budget_ns*/) {
    if (!demand_empty || last_draws < kLightDraws) return 0;
    if (!(last_frame_ms > 0.0 && last_frame_ms < kProactiveMaxPrevFrameMs)) return 0;
    const int64_t scaled = (int64_t)(last_frame_ms * 60000.0);   // 6% of previous frame in ns
    return std::clamp<int64_t>(scaled, 250000, kProactiveBudgetNs);
}

/// Cap proactive P2 items per gameplay frame according to frame cadence (1 at >=85 fps, 2 at 50–85 fps, 4 below 50 fps).
inline int proactive_max_items(int64_t last_draws, double last_frame_ms) {
    if (last_draws < kLightDraws) return 64;
    if (last_frame_ms > 0.0 && last_frame_ms < 12.0) return 1;
    if (last_frame_ms > 0.0 && last_frame_ms < 20.0) return 2;
    return kProactiveMaxPerFrame;
}

/// Priority 1: Deduplicated onscreen demand queue, draining smallest guest_size first (FIFO tie-break).
template <class Item>
class DemandQueue {
public:
    bool push(uint64_t gpu, uint64_t guest_size, const Item& item) {
        if (!gpu) return false;
        const auto it = idx_.find(gpu);
        if (it != idx_.end()) {
            Entry& e = items_[it->second];
            e.guest_size = guest_size;
            e.item = item;
            return false;
        }
        if (items_.size() >= kMaxDemand) return false;
        idx_.emplace(gpu, items_.size());
        items_.push_back({gpu, guest_size, ++seq_, item});
        return true;
    }

    bool remove(uint64_t gpu) {
        const auto it = idx_.find(gpu);
        if (it == idx_.end()) return false;
        erase_at(it->second);
        return true;
    }

    bool take_smallest(Item* out, uint64_t* out_gpu = nullptr) {
        if (items_.empty()) return false;
        size_t best = 0;
        for (size_t i = 1; i < items_.size(); i++) {
            const Entry& a = items_[i];
            const Entry& b = items_[best];
            if (a.guest_size < b.guest_size || (a.guest_size == b.guest_size && a.seq < b.seq)) best = i;
        }
        if (out) *out = items_[best].item;
        if (out_gpu) *out_gpu = items_[best].gpu;
        erase_at(best);
        return true;
    }

    bool empty() const { return items_.empty(); }
    size_t size() const { return items_.size(); }
    void clear() { items_.clear(), idx_.clear(); }

private:
    struct Entry {
        uint64_t gpu;
        uint64_t guest_size;
        uint64_t seq;
        Item item;
    };
    void erase_at(size_t i) {
        const uint64_t key = items_[i].gpu;
        const size_t last = items_.size() - 1;
        if (i != last) {
            items_[i] = items_[last];
            idx_[items_[i].gpu] = i;
        }
        items_.pop_back();
        idx_.erase(key);
    }
    std::vector<Entry> items_;
    std::unordered_map<uint64_t, size_t> idx_;
    uint64_t seq_ = 0;
};

/// Priority 2: Deduplicated "about to be onscreen" registered-texture queue, draining newest-settled-first (LIFO).
template <class Item>
class RegisteredQueue {
public:
    void push(uint64_t gpu, int64_t now_ms, uint64_t guest_size, const Item& item) {
        if (!gpu) return;
        const auto it = idx_.find(gpu);
        if (it != idx_.end()) {
            // Refresh timestamp and move to newest so re-bound actors stay at the front of LIFO.
            Entry e = items_[it->second];
            e.reg_ms = now_ms;
            e.guest_size = guest_size;
            e.seq = ++seq_;
            e.item = item;
            erase_at(it->second);
            idx_.emplace(gpu, items_.size());
            items_.push_back(e);
            return;
        }
        if (items_.size() >= kMaxRegistered) {
            // Evict oldest sequence entry.
            size_t oldest = 0;
            for (size_t i = 1; i < items_.size(); i++)
                if (items_[i].seq < items_[oldest].seq) oldest = i;
            erase_at(oldest);
        }
        idx_.emplace(gpu, items_.size());
        items_.push_back({gpu, guest_size, ++seq_, now_ms, item});
    }

    bool remove(uint64_t gpu) {
        const auto it = idx_.find(gpu);
        if (it == idx_.end()) return false;
        erase_at(it->second);
        return true;
    }

    int trim(int64_t now_ms) {
        int expired = 0;
        for (size_t i = 0; i < items_.size();) {
            if (now_ms - items_[i].reg_ms > kRegStaleMs) {
                erase_at(i);
                expired++;
            } else {
                i++;
            }
        }
        return expired;
    }

    /// Pops the newest entry whose age is in [kRegSettleMs, kRegStaleMs].
    bool take_newest_settled(int64_t now_ms, Item* out, uint64_t* out_gpu = nullptr) {
        constexpr size_t kNone = ~size_t(0);
        size_t best = kNone;
        for (size_t i = 0; i < items_.size();) {
            const int64_t age = now_ms - items_[i].reg_ms;
            if (age > kRegStaleMs) {
                erase_at(i);
                continue;
            }
            if (age >= kRegSettleMs) {
                if (best == kNone || items_[i].seq > items_[best].seq) best = i;
            }
            i++;
        }
        if (best == kNone) return false;
        if (out) *out = items_[best].item;
        if (out_gpu) *out_gpu = items_[best].gpu;
        erase_at(best);
        return true;
    }

    bool empty() const { return items_.empty(); }
    size_t size() const { return items_.size(); }
    void clear() { items_.clear(), idx_.clear(); }

private:
    struct Entry {
        uint64_t gpu;
        uint64_t guest_size;
        uint64_t seq;
        int64_t reg_ms;
        Item item;
    };
    void erase_at(size_t i) {
        const uint64_t key = items_[i].gpu;
        const size_t last = items_.size() - 1;
        if (i != last) {
            items_[i] = items_[last];
            idx_[items_[i].gpu] = i;
        }
        items_.pop_back();
        idx_.erase(key);
    }
    std::vector<Entry> items_;
    std::unordered_map<uint64_t, size_t> idx_;
    uint64_t seq_ = 0;
};

}  // namespace mkwvk::texture_stream
