// (longshot) The GPU's clock on the Steam Deck (vk_gpu_clock.cpp; the rules: gpu_clock.h): amdgpu's stable power state, asked
// by an amdgpu context of the renderer's own and held while the game runs.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

#include "gpu_clock.h"

namespace mkwvk {

/// (RX_VK_GPU_CLOCK=adaptive: gpu_clock.h Adapt) on while the state follows the game's waits: they are timed only then
extern std::atomic<bool> gpu_clock_adapting;
/// (the same) the game's waits for the GPU as one span (gpu_clock.h WaitSpan): begun and ended by the game's threads as they
/// wait, without a lock; its total, the time waited so far in ns, read by the rule's thread
inline gpu_clock::WaitSpan gpu_clock_waits;
/// The waits' clock: ns from the process's start (gpu_clock_origin, set before main), so WaitSpan's 56 bits of it last 834 days
/// of the game running, whatever the system's uptime or its steady clock's origin
inline const std::chrono::steady_clock::time_point gpu_clock_origin = std::chrono::steady_clock::now();
inline int64_t gpu_clock_now() {
    const auto since = std::chrono::steady_clock::now() - gpu_clock_origin;
    return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(since).count();
}
/// One of the game's waits for the GPU (vk_replay.cpp game_wait: nvnSyncWait's; game_skip_tail_wait: the frame limiter's),
/// timed while the clock follows them, whatever it answers: the frame limiter's -1 after a part of a wait too (no part to
/// stop at after all, or out of time: the host then makes the game's own wait, game_wait, for what is left, which counts
/// its own time). A poll (no timeout) is not a wait. Otherwise one relaxed load
template <class Wait>
int gpu_clock_timed(uint64_t timeout_ns, Wait&& wait) {
    if (!timeout_ns || !gpu_clock_adapting.load(std::memory_order_relaxed)) return wait();
    if (gpu_clock_waits.begin(gpu_clock_now()) < 0) return wait();   // (255 under way: this one not counted, and no end)
    const int r = wait();
    gpu_clock_waits.end(gpu_clock_now());
    return r;
}

/// Once, after the device is made: when RX_VK_GPU_CLOCK asks for it, read the device's power level and, where gpu_clock::choose
/// says so, hold amdgpu's stable power state until the game ends (Linux; elsewhere nothing); adaptive: the state then follows
/// the game's waits for the GPU (gpu_clock.h Adapt) on a thread of its own. drm: the device has VK_EXT_physical_device_drm,
/// which says which render node is its own. One log line either way on an AMD GPU when asked; adaptive, one at each change
void gpu_clock_device_created(bool drm);

/// Check the Vulkan render node and its driver without allocating a power context.
bool gpu_clock_probe(bool drm);

} // namespace mkwvk
