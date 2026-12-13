#ifndef LONGSHOT_GPU_VK_PART_ADAPTIVE_FAST_H
#define LONGSHOT_GPU_VK_PART_ADAPTIVE_FAST_H
// Wave 18A: Adaptive Exponential Part Ramp + Lazy Upload CB (RX_VK_PART_ADAPTIVE).
// Pure C++20 header with standard library includes only so it can be unit-tested standalone.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mkwvk::part_adaptive_fast {

inline bool is_ascii_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

inline char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool ascii_eq_icase(const char* s, size_t len, const char* lit) noexcept {
    const size_t lit_len = std::strlen(lit);
    if (len != lit_len) return false;
    for (size_t i = 0; i < len; ++i) {
        if (ascii_lower(s[i]) != lit[i]) return false;
    }
    return true;
}

/// Parses RX_VK_PART_ADAPTIVE:
///   "0", "off", "false", "no" (trimmed, case-insensitive) -> 0 (off)
///   "2", "check"              (trimmed, case-insensitive) -> 2 (parity check)
///   "5", "feedback" (trimmed, case-insensitive) -> 5 (recording backlog)
///   unset or blank -> 5 (feedback), other values -> 1 (original ramp)
inline int parse_part_adaptive_mode(const char* s) noexcept {
    if (!s) return 5;
    size_t len = std::strlen(s);
    size_t lo = 0;
    while (lo < len && is_ascii_space(s[lo])) ++lo;
    while (len > lo && is_ascii_space(s[len - 1])) --len;
    const char* p = s + lo;
    const size_t n = len - lo;
    if (n == 0) return 5;
    if (ascii_eq_icase(p, n, "0") || ascii_eq_icase(p, n, "off") ||
        ascii_eq_icase(p, n, "false") || ascii_eq_icase(p, n, "no"))
        return 0;
    if (ascii_eq_icase(p, n, "2") || ascii_eq_icase(p, n, "check"))
        return 2;
    if (ascii_eq_icase(p, n, "5") || ascii_eq_icase(p, n, "feedback"))
        return 5;
    return 1;
}

/// Returns the draw/dispatch count threshold before maybe_split() cuts a submission part.
/// Legacy (!enabled): kPartFirst (default 32) on part 0 when non-zero, then kPartMin (default 120).
/// Adaptive (enabled): 32 (part 0) -> 120 (part 1) -> min(kPartMax, 240) (part 2) -> kPartMax (part >= 3).
inline int64_t part_threshold(int rec_parts, int64_t kPartFirst, int64_t kPartMin, int64_t kPartMax,
                              bool enabled) noexcept {
    if (!enabled) return (rec_parts <= 0 && kPartFirst) ? kPartFirst : kPartMin;
    if (rec_parts <= 0) return kPartFirst ? kPartFirst : kPartMin;
    if (rec_parts == 1) return std::min<int64_t>(kPartMax, kPartMin);
    if (rec_parts == 2) {
        const int64_t doubled = (kPartMin > kPartMax / 2) ? kPartMax : (kPartMin * 2);
        return std::min<int64_t>(kPartMax, doubled);
    }
    return kPartMax;
}

// One choice per recording, starting with the third part. The caller samples only
// once the part has enough work to split. A recording can complete during the
// sample, so treat a counter ahead of the last reported submit as an empty queue.
struct PartFeedback {
    uint64_t last_part = 0;
    int level = 1;

    template<class Read>
    int choose(uint64_t part, int parts, Read read) {
        if (parts < 2) return parts;
        if (part == last_part) return level;
        const int prior = parts == 2 || last_part + 1 != part ? 1 : level;
        last_part = part;
        uint64_t sent = 0, done = 0;
        if (!read(sent, done)) return level = std::min(parts, 2);
        const uint64_t pending = sent > done ? sent - done : 0;
        // Grow at 3 and 5 outstanding recordings. Shrink below 2 and 4.
        if (pending < 2 || (pending == 2 && prior == 1)) return level = 1;
        if (pending < 4 || (pending == 4 && prior <= 2)) return level = 2;
        return level = std::min(parts, 3);
    }
};

struct UploadSlotState {
    bool begun = false;
    bool pool_dirty = false;
};

struct BeginUploadPlan {
    bool reset_pool = false;
    bool begin_cb = false;
};

/// Lazy upload CB begin/reset is safe whenever gprof, frame-overlap timestamps, and
/// asynchronous recorder modes (RX_VK_RECORDER=thread / defer) are inactive.
/// In RX_VK_RECORDER=thread, the slot's initial reset/begin scope only covers begin_recording();
/// calling vkBeginCommandBuffer lazily later would trigger rec::boundary() and stall the replay thread.
inline bool lazy_upload_allowed(int mode, bool gprof_active, bool fo_active,
                                bool recorder_thread_or_defer) noexcept {
    return mode != 0 && !gprof_active && !fo_active && !recorder_thread_or_defer;
}

inline BeginUploadPlan plan_begin_recording(UploadSlotState& st, bool lazy_allowed) noexcept {
    if (!lazy_allowed) {
        st.begun = true;
        st.pool_dirty = true;
        return {true, true};
    }
    const bool need_reset = st.pool_dirty;
    st.pool_dirty = false;
    st.begun = false;
    return {need_reset, false};
}

/// Returns true if the caller must call vkBeginCommandBuffer(r.upload) now.
inline bool ensure_upload_begun(UploadSlotState& st) noexcept {
    if (st.begun) return false;
    st.begun = true;
    st.pool_dirty = true;
    return true;
}

/// Returns true if the caller must call vkEndCommandBuffer(r.upload) now, and clears begun.
inline bool take_upload_end(UploadSlotState& st) noexcept {
    const bool was_begun = st.begun;
    st.begun = false;
    return was_begun;
}

/// Records that the upload CB was freshly begun (e.g. after replay_flush_upload chunk advance/reset).
inline void mark_upload_begun(UploadSlotState& st) noexcept {
    st.begun = true;
    st.pool_dirty = true;
}

/// Check-mode invariant: adaptive thresholds remain monotonic and bounded in [first_or_min, kPartMax].
inline bool verify_part_thresholds(int rec_parts, int64_t kPartFirst, int64_t kPartMin,
                                   int64_t kPartMax) noexcept {
    const int64_t lo = kPartFirst ? kPartFirst : kPartMin;
    const int64_t cur = part_threshold(rec_parts, kPartFirst, kPartMin, kPartMax, true);
    const int64_t next = part_threshold(rec_parts + 1, kPartFirst, kPartMin, kPartMax, true);
    const int64_t cap = std::max<int64_t>(lo, kPartMax);
    return cur >= lo && cur <= cap && next >= cur && next <= cap;
}

/// Check-mode invariant: any submitted upload or multi-chunk upload must have begun its CB.
inline bool verify_upload_submit(bool upload_begun, bool uploads_recorded,
                                 size_t upload_idx) noexcept {
    if ((uploads_recorded || upload_idx > 0) && !upload_begun) return false;
    return true;
}

} // namespace mkwvk::part_adaptive_fast

#endif // LONGSHOT_GPU_VK_PART_ADAPTIVE_FAST_H
