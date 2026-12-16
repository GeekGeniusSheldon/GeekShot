// (longshot) RX_VK_SKIP_LOG=1: each dispatch left out named, with its program key and why, once per key and reason
// (vk_draw.cpp dispatch, skip_named). The per-frame "skips a frame by vk_draw.cpp line" counts say where dispatches go; this says
// which programs and why: start 18 (reports/2026-11-14-mac-startup-18.md) left out 12 dispatches a frame at one line, and only
// the rejected-compute lines named their programs, the movie upscaler's networks (reports/2026-11-14-loading-stall.md).
// No Vulkan here: tests/loading_stall_test.cpp runs it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace skip_log {

/// The (key, reason) pairs named so far: first() is true once for each, until cap pairs have been named; capped() is true once,
/// for the first pair past the cap (its line says the rest go unnamed)
class Seen {
public:
    explicit Seen(size_t cap = 512) : cap_(cap) {}
    bool first(uint64_t key, const char* reason) {
        std::lock_guard lk(mu_);
        if (seen_.size() >= cap_) return false;
        return seen_.emplace(key, reason ? reason : "").second;
    }
    bool capped() {
        std::lock_guard lk(mu_);
        if (seen_.size() < cap_ || told_) return false;
        return told_ = true;
    }
    size_t size() const {
        std::lock_guard lk(mu_);
        return seen_.size();
    }

private:
    mutable std::mutex mu_;
    const size_t cap_;
    bool told_ = false;
    std::set<std::pair<uint64_t, std::string>> seen_;
};

} // namespace skip_log
