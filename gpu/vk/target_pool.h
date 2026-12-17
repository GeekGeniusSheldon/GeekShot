// The render target pool's bound by default (vk_texture.cpp pool_cap): a twelfth of what the driver allows the process, from 256 MB
// to 768 MB. The game makes its transient targets (a 384 x 384 depth target, 1280 x 720, 640 x 360 and 2560 x 1440 ones) at shifted
// offsets of a scratch heap every frame; a dead one is reusable a frame or two after it is let go, once the GPU is done with it, so
// the pool has to hold two or three frames of them. At 256 MB it held less than that at 2560 x 1440: in Castle Town's market at
// night it destroyed ~22,000 images in 100 s for being over its bound and the replay made as many again, two a frame (vkDestroyImage
// and vmaCreateImage ~20 % of the render thread). On a small card a twelfth stays near the old 256 MB.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <utility>
#include <vector>

namespace mkwvk::target_pool {

inline constexpr uint64_t kMinMB = 256, kMaxMB = 768;
// Maximum working-set cap kept in the render-target pool under high VRAM (97% < used <= 100% of driver allowance) or moderate
// Linux UMA RAM pressure (RX_VK_TARGET_POOL_FLOOR_MB / target_pool_floor_mb, default 48 MB, bounded by full_cap / 2; 0 disables).
// Emptying the pool to 0 MB before a genuine memory emergency (used > allowed, driver OOM / submit refusal, or critical Linux RAM)
// forces vkCreateImage/vkDestroyImage every frame for transient targets while the reaper queue and 16 MB VMA image blocks hold
// ~19+ MB in flight anyway. Inspired by Veix's dynamic pool hold (#2895) and #4025 review discussion.
inline constexpr uint64_t kPressureFloorMB = 48;
// How long an image waits in the pool for the next target of its shape, in presents (RX_VK_POOL_IDLE). The dead targets come
// back to the pool every present (dead_targets.h), and a shape the game makes every frame is taken again within a present or two.
// One that waits longer is a shape that is not coming back: the game gives each character near the camera a depth map whose side it
// computes anew every frame (397, 439, 479 ...), each a pool key of its own. At 120 presents those filled the pool to its bound.
inline constexpr uint64_t kIdlePresents = 8;

/// The default bound in MB for a driver allowance of `allowed` bytes (0: not known, the minimum)
inline uint64_t default_mb(uint64_t allowed) {
    if (!allowed) return kMinMB;
    return std::clamp<uint64_t>((allowed >> 20) / 12, kMinMB, kMaxMB);
}

/// Minimum target-pool floor in bytes kept under high VRAM (97% < used <= 100%) or moderate Linux UMA pressure
/// (RX_VK_TARGET_POOL_FLOOR_MB): default kPressureFloorMB (48 MB); <= 0 disables the floor (restores 0 MB flush under pressure).
inline uint64_t floor_bytes(const char* env) {
    if (!env || !*env) return kPressureFloorMB << 20;
    const long long v = std::strtoll(env, nullptr, 10);
    return v <= 0 ? 0 : ((uint64_t)std::min<long long>(v, (long long)kMaxMB) << 20);
}

/// Whether the driver's VRAM count has passed its allowance (used > allowed, where the driver pages VRAM out to system memory,
/// matching vram_compact::floor_within): the pressure floor gives way to 0 MB immediately.
inline bool emergency_vram(bool known, uint64_t used, uint64_t allowed) { return known && allowed && used > allowed; }

/// Whether an image put into the pool at present `since` has waited too long at present `now`
inline bool idle_out(uint64_t now, uint64_t since, uint64_t idle) { return now - since > idle; }

/// Effective pool byte cap under VRAM and Linux UMA pressure:
/// - 0 when the pool is disabled (full_cap == 0) or under a memory emergency (used > allowed, driver OOM / submit refusal,
///   or critical Linux RAM).
/// - Under high VRAM pressure (level >= 2, >97% within allowance) without emergency: keeps min(full_cap / 2, floor).
/// - Under moderate Linux UMA pressure (linux_cap): caps at min(cap, min(full_cap / 2, floor)).
/// - Under moderate VRAM pressure (level == 1, >90% allowance): halves full_cap.
/// - Normal (0): full_cap. Monotonically non-increasing from level 0 -> 1 -> 2 -> emergency for all full_cap and floor.
inline uint64_t pressure_cap(uint64_t full_cap, uint8_t pressure, bool linux_cap,
                             uint64_t floor = kPressureFloorMB << 20, bool emergency = false) {
    if (!full_cap || emergency) return 0;
    const uint64_t half = full_cap / 2;
    const uint64_t floored = std::min(half, floor);
    if (pressure >= 2) return floored;
    const uint64_t cap = (pressure == 1) ? half : full_cap;
    return linux_cap ? std::min(cap, floored) : cap;
}

/// Effective idle wait (presents) for pool_trim: tightened to at most kIdlePresents (8) while floored or in emergency so unheld
/// one-off shapes trim promptly while dynamically held shapes stay warm inside the floor.
inline uint64_t pressure_idle(uint64_t base_idle, bool floored_pressure) {
    return floored_pressure ? std::min(base_idle, kIdlePresents) : base_idle;
}

/// Whether size-class rounding (RX_VK_TARGET_REUSE_MEMORY=2) may allocate new render targets: never when the effective pool cap
/// is 0 (disabled or draining under emergency), always at normal pressure (0) when the cap is positive, and under moderate Linux
/// UMA pressure (1) when VRAM itself is not pressed so varying shadow-map sizes keep reusing pooled memory inside the capped pool.
inline bool size_classes_allowed(uint8_t pressure, bool linux_cap_vram_ok, uint64_t effective_cap = 1) {
    if (!effective_cap) return false;
    return pressure == 0 || (linux_cap_vram_ok && pressure == 1);
}

// ---- (longshot, RX_VK_DYNAMIC_TARGET_POOL_HOLD, on unless 0) the dynamic hold: a shape's images kept by its use and size ----
// The idle rule above lets an image go after 8 presents unused, and the take by size gives its memory to another shape after
// one. But shapes come back: the frame's fixed targets when the game moves its scratch heap (10-40 made new in one present, each
// a stall), and the set a layout move needs, which is the one put back at the move before, maybe hundreds of presents ago. The
// hold keeps a shape's images by how much the shape is used, and longer the smaller they are, since a burst costs by the number
// of images made, not their bytes (2026-11-28: +0.16 ms a new image, the same at twice the MB).
// Once a present each shape is told how many of its render targets are alive. Over the last kHoldWindow presents: in_use = in
// how many it had targets alive, most = the most alive at once. An image of the shape may wait
//     max(base, kHoldWait * (in_use / kHoldWindow)^kHoldCurve * min(kHoldBoostMax, max(1, kHoldSmallBytes / its bytes)))
// presents unused (base: RX_VK_POOL_IDLE), while the pool has no more than `most` of the shape; and then no take by size gets
// it. A shape used every present with images of kHoldSmallBytes or more waits kHoldWait, one of a quarter of that size 4 times
// as long (kHoldBoostMax at most); a shape alive in a present or two waits the base. The kept images stay inside the pool's
// bound, and VRAM pressure halves or empties the pool as before. Dynamic resolution: when the render scale changes, the shapes of the
// old size are not alive two presents later; their use is forgotten, so their images wait the base and the take by size may
// have their memory for the new size (the renderer's pool_trim). Game-free (2026-11-30, the market at 4K, two recordings):
// presents making 20+ new images 16/16 with #2843's fixed hold, 7/7 with this one; the pool's mean 100/92 -> 138/121 MB.
inline constexpr uint64_t kHoldWindow = 500;              // (the presents over which a shape's use is counted)
inline constexpr uint64_t kHoldWait = 100;                // (the wait of a shape in use every present, kHoldSmallBytes or more)
inline constexpr double kHoldCurve = 2.0;                 // (a shape in use half the window waits a quarter of kHoldWait)
inline constexpr uint64_t kHoldSmallBytes = 16ull << 20;  // (under it an image waits kHoldSmallBytes / its bytes times longer)
inline constexpr double kHoldBoostMax = 10.0;             // (that factor at most)
// (a render scale change: two presents later the shapes with none alive forget their use; a shape still alive then forgets
// it when its last target goes, if that is within this many presents: an old size's target the game frees a few presents
// after the first look. Short, since a shape not tied to the scale that goes in it forgets its use too, as at the first look)
inline constexpr uint64_t kHoldScaleSettle = 8;

/// One shape's use over the last kHoldWindow presents
struct Use {
    std::vector<uint16_t> ring;   // (how many were alive in each of the last kHoldWindow presents, by present % kHoldWindow)
    uint32_t in_use = 0;          // (in how many of them any was alive)
    uint64_t last_seen = 0;       // (the last present it was alive or asked for: where forgetting it counts from)
    std::deque<std::pair<uint64_t, uint32_t>> peaks;   // (a present and how many were alive in it: presents rising, counts falling)

    /// Once a present: `alive` of its render targets are alive at present `now`
    void tick(uint64_t now, uint32_t alive) {
        if (ring.size() != kHoldWindow) ring.assign(kHoldWindow, 0), in_use = 0;
        uint16_t& slot = ring[now % kHoldWindow];
        in_use -= slot != 0;
        slot = (uint16_t)std::min<uint32_t>(alive, 65535);
        in_use += slot != 0;
        if (alive) {
            last_seen = now;
            while (!peaks.empty() && peaks.back().second <= alive) peaks.pop_back();
            peaks.push_back({now, alive});
        }
        // (a peak leaves with its present's slot of the ring: the window is the last kHoldWindow presents, now among them)
        while (!peaks.empty() && now - peaks.front().first >= kHoldWindow) peaks.pop_front();
    }
    /// The most alive at once in the window: how many of its images the pool may keep
    uint32_t most() const { return peaks.empty() ? 0 : peaks.front().second; }
    /// Its use forgotten (a render scale change left the shape behind): it waits the base until it is used again
    void reset() { std::fill(ring.begin(), ring.end(), uint16_t{0}), in_use = 0, peaks.clear(); }
    /// How long an image of `bytes` may wait unused (base: RX_VK_POOL_IDLE)
    uint64_t wait(uint64_t base, uint64_t bytes) const {
        const double share = (double)in_use / (double)kHoldWindow;
        const double boost = bytes ? std::min(kHoldBoostMax, std::max(1.0, (double)kHoldSmallBytes / (double)bytes)) : 1.0;
        return std::max<uint64_t>(base, (uint64_t)std::llround((double)kHoldWait * std::pow(share, kHoldCurve) * boost));
    }
    /// Neither alive nor asked for in the window: forgotten
    bool stale(uint64_t now) const { return now - last_seen > kHoldWindow; }
};

// ---- (longshot, RX_VK_TARGET_REUSE_MEMORY) a render target whose create info missed the pool takes a pooled image's memory ----

/// RX_VK_TARGET_REUSE_MEMORY: 0 off (every target that misses the pool a new allocation of its size, as before), 1 a pooled
/// image's memory taken by size, 2 also the size classes below. Unset: 2 on an integrated GPU, the configuration measured there
/// (a Steam Deck OLED, Minimum preset, Render 50%: every run of the camera turn above every control of its block); 1 on a discrete
/// GPU, where the take costs nothing it does not save and the classes' memory is not measured. Level 1 with the integrated GPU's
/// hold is less measured, not shown worse
inline int reuse_level(const char* env, bool integrated) {
    if (!env || !*env) return integrated ? 2 : 1;
    const int v = atoi(env);
    return v <= 0 ? 0 : v >= 2 ? 2 : 1;
}

enum class Fit : uint8_t { fits, own_memory, type, alignment, too_small, too_big };
/// Whether a pooled render target's allocation can hold a new image whose create info missed the pool, or why not: a memory type
/// the new image can use, an offset its alignment divides, at least its size and at most 1.5 times it (what is left over is held as
/// long as the image is; or its own size class, which under 1 MB may be more), and not memory of its own, which Vulkan binds to the
/// one image it was made for (VkMemoryDedicatedAllocateInfo). The game's shadow maps are the case: a side new every frame (397, 439,
/// 479 ...), so the pool's keys never match while one of nearly the same size waits in it.
inline Fit verdict(uint64_t pooled_bytes, uint64_t pooled_offset, uint32_t pooled_memory_type, bool pooled_dedicated,
                   uint64_t need_bytes, uint64_t need_alignment, uint32_t need_memory_type_bits);
inline bool fits(uint64_t pooled_bytes, uint64_t pooled_offset, uint32_t pooled_memory_type, bool pooled_dedicated,
                 uint64_t need_bytes, uint64_t need_alignment, uint32_t need_memory_type_bits) {
    return need_bytes && verdict(pooled_bytes, pooled_offset, pooled_memory_type, pooled_dedicated, need_bytes, need_alignment,
                                 need_memory_type_bits) == Fit::fits;
}

/// How many presents an image waits in the pool before a target of another shape may take its memory (pool_take_memory). A shape
/// the game makes every frame takes its image back within the present it came in, mostly: taking that one by size would only make
/// the next target of its shape miss and allocate in its place. Those that wait longer are the shapes not coming back
inline constexpr uint64_t kSizeTakeIdle = 1;

/// Whether an image put into the pool at present `since` may give its memory to another shape at present `now`
inline bool takeable_by_size(uint64_t now, uint64_t since, uint64_t min_idle) { return now - since >= min_idle; }

/// Why a render target whose create info missed the pool was not given a pooled image's memory either (the status line's "not
/// reused by size"): the pool empty (and whether targets of the pooled kind still waited in the dead queue for the GPU), none in
/// it a present yet, none of a kind it can use (memory of its own, memory type, alignment), all smaller, all over 1.5 times, some
/// of each, the image over a block of the targets' pool (memory of its own whatever waits), the driver's requirements refused,
/// or the image not bound; or every one that fit kept for its own shape (RX_VK_DYNAMIC_TARGET_POOL_HOLD)
enum class Miss : uint8_t {
    empty, empty_dead_waiting, too_new, unusable, too_small, too_big, between, over_block, requirements, not_bound, held, count
};
/// What the scan of the pool saw, for miss_reason
struct Tally {
    uint32_t too_new = 0, unusable = 0, too_small = 0, too_big = 0, held = 0;
    uint64_t largest_small = 0;   // (bytes: the largest of the smaller ones, how far short the nearest was)
};
inline void add(Tally& t, bool takeable, Fit f, uint64_t pooled_bytes) {
    if (!takeable) t.too_new++;
    else if (f == Fit::too_small) t.too_small++, t.largest_small = std::max(t.largest_small, pooled_bytes);
    else if (f == Fit::too_big) t.too_big++;
    else if (f != Fit::fits) t.unusable++;
}
/// A scan of a pool that was not empty, none of it taken
inline Miss miss_reason(const Tally& t) {
    if (t.held) return Miss::held;   // (one would have fit)
    if (t.too_small || t.too_big) return !t.too_big ? Miss::too_small : !t.too_small ? Miss::too_big : Miss::between;
    return t.unusable ? Miss::unusable : Miss::too_new;
}

// The pool's hold while a pooled image's memory can be taken by size, on an integrated GPU: a shape not coming back is then no
// longer memory held for nothing, it is the next new shape's allocation, and there each allocation is a kernel call. On a Steam
// Deck in a camera turn, 8 presents let 2,255-2,946 images go idle and 1,006-1,104 new targets found the pool empty; 64 left
// 22-29 empty, took 1,058-1,108 by size instead of 425-516, and the turn's frame rate rose past the control's spread. What bounds it
// then is the pool's byte cap (default_mb), halved or given back under pressure (pool_pressure). Holding without the take measured
// worse; on a discrete card the pool would fill to its cap, up to 768 MB of VRAM, for a gain measured only where an allocation is a
// kernel call
inline constexpr uint64_t kIdlePresentsReuse = 64;

/// How long an image waits in the pool for a target of its shape, in presents: RX_VK_POOL_IDLE as set (at least 1), else
/// kIdlePresentsReuse while the take by size is on (`reuse_level` 1 or 2) on an integrated GPU, kIdlePresents otherwise
inline uint64_t idle_presents(const char* env, int reuse_level, bool integrated) {
    if (env && *env) return (uint64_t)std::max(1, atoi(env));
    return reuse_level >= 1 && integrated ? kIdlePresentsReuse : kIdlePresents;
}

/// Size classes for the render targets' allocations (RX_VK_TARGET_REUSE_MEMORY=2): a target of the pooled kind is made on an
/// allocation of its requirement rounded up to a class, from 64 KiB in steps of a quarter, each a multiple of the 64 KiB the class
/// allocations are aligned to (so the class is all it takes in its block), the largest the block; its image takes what it needs of
/// it. The game's shadow maps change side by a few texels a frame, mostly growing as a character nears: the image let go of last frame
/// was a few percent too small for this frame's. In a class, any image of it fits any pooled allocation of it. Where fewer than 8
/// fit a block, a class holds no fewer to a block than the requirement rounded to 64 KiB would (a 1280 x 800 RGBA16F target: two
/// to a 16 MB block, with or without). What it costs, over the requirement rounded to 64 KiB: at most a quarter, 6% on average over
/// sizes spread evenly from 64 KiB to 16 MB, 8.7% over square D32 shadow maps of 384 to 1920; over the exact requirement 16.5% on
/// average (the small ones' 64 KiB steps). Counted where the memory is: the budget (x.pad) and the pool's bytes take the class
inline constexpr uint64_t kClassFloor = 64 << 10, kClassAlign = 64 << 10;
/// The class of a requirement of `need` bytes in blocks of `block`: 0 for none (nothing, or over a block: memory of its own)
inline uint64_t class_bytes(uint64_t need, uint64_t block) {
    if (!need || need > block) return 0;
    const auto up = [](uint64_t x) { return (x + kClassAlign - 1) / kClassAlign * kClassAlign; };
    uint64_t c = kClassFloor;
    while (c < need) c = up(c * 5 / 4);
    const uint64_t per_block = block / up(need);
    if (per_block < 8) c = std::min(c, block / per_block / kClassAlign * kClassAlign);
    return std::min(c, block);
}
/// The pool's index of class allocations: by memory type and class
inline uint64_t class_key(uint32_t memory_type, uint64_t class_bytes) { return class_bytes << 6 | (memory_type & 63); }

inline Fit verdict(uint64_t pooled_bytes, uint64_t pooled_offset, uint32_t pooled_memory_type, bool pooled_dedicated,
                   uint64_t need_bytes, uint64_t need_alignment, uint32_t need_memory_type_bits) {
    if (pooled_dedicated) return Fit::own_memory;
    if (pooled_memory_type >= 32 || !(need_memory_type_bits >> pooled_memory_type & 1)) return Fit::type;
    if (need_alignment > 1 && pooled_offset % need_alignment) return Fit::alignment;
    if (!need_bytes || pooled_bytes < need_bytes) return Fit::too_small;
    return pooled_bytes * 2 <= need_bytes * 3 || pooled_bytes <= class_bytes(need_bytes, UINT64_MAX) ? Fit::fits : Fit::too_big;
}

}  // namespace mkwvk::target_pool
