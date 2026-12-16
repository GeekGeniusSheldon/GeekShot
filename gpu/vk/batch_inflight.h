#pragma once
// Pure rules for in-flight batch flushing (RX_VK_BATCH_INFLIGHT). Zero Vulkan calls so standalone tests
// and recorder_sources.cpp include it cleanly.

#include <cctype>
#include <cstdint>
#include <cstdlib>

namespace mkwvk::batch_inflight {

constexpr uint32_t kDefault = 1;       // desktop RADV default: flush when idle (no change outside Steam Deck)
constexpr uint32_t kDeckDefault = 2;   // Steam Deck APU default: keep 2 batches queued in flight under batch_submits
constexpr uint32_t kMax = 8;

/// Parses RX_VK_BATCH_INFLIGHT: unset/empty -> default_val; integer clamped to [1, 8].
inline uint32_t parse(const char* raw, uint32_t default_val = kDefault) {
    if (!raw) return default_val;
    while (*raw && std::isspace(static_cast<unsigned char>(*raw))) raw++;
    if (!*raw) return default_val;
    char* end = nullptr;
    const long long v = std::strtoll(raw, &end, 10);
    if (end == raw) return default_val;
    if (v <= 1) return 1;
    if (v >= static_cast<long long>(kMax)) return kMax;
    return static_cast<uint32_t>(v);
}

/// True when the GPU has fewer than `min_inflight` submitted batches still executing, so the
/// currently pending batch should flush immediately to avoid starving the GPU queue.
inline bool should_flush(uint64_t done, uint64_t flushed, uint32_t min_inflight) {
    if (min_inflight <= 1) return done >= flushed;
    return flushed < done || (flushed - done) < static_cast<uint64_t>(min_inflight);
}

} // namespace mkwvk::batch_inflight
