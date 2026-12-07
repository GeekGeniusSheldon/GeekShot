// (longshot) Under V-Sync On (FIFO), which present the presenter thread waits for until it is shown: its own, or the one
// before. Plain functions, no Vulkan (tests/present_depth_test.cpp).
//
// The render thread hands a frame over only once the presenter has made the present before and its wait has ended
// (present_thread_drain, before the next image's acquire: vkWaitForPresentKHR and vkAcquireNextImageKHR may not run on one
// swapchain at once). Waiting for its own present, the presenter holds the render thread, which records and submits the
// game's GPU work, until the frame before is on the screen. Where Skip Upscaler Wait runs (skip_tail_on: the game starts
// its next frame while the upscale of the last is still on the GPU), the render thread comes to the next hand-over early
// and waits there, and the GPU runs out of work: on a 120 Hz screen the route at 4K DLSS Quality ran at 82 fps with the
// render thread 4.4 ms a frame in that wait, against 95 fps waiting for the present before (the GPU's own rate). Without
// the skip the game waits for the GPU anyway, inside which the presenter's wait falls: 84.8 against 85.1 fps.
//
// Waiting for the present before (depth 2, as triple buffering): a game slower than the display never waits, as the
// present before is on the screen by its next hand-over; one faster is held to the display's rate with a frame queued
// behind the one shown, a refresh more from present to screen than waiting for its own (depth 1). So the present before
// where the skip runs, its own elsewhere (no gain there, and the lower latency kept).
#pragma once

#include <cstdint>

namespace mkwvk::present_depth {

/// RX_VK_PRESENT_SHOWN_WAIT: unset the rule (the present before where the skip runs), "1" its own present always (as before)
enum class Switch { rule, own };
inline Switch switch_of(const char* v) { return v && v[0] == '1' && !v[1] ? Switch::own : Switch::rule; }

/// How many presents back the presenter waits for under FIFO: 1 the present before its own, 0 its own. An output
/// resolution's trial frame waits for its own (its acknowledgement is that present's)
inline int wait_back(Switch sw, bool skip_runs, bool trial) { return sw == Switch::rule && skip_runs && !trial ? 1 : 0; }

/// The present waited for: id itself (back 0), else the present made before it on this swapchain, prev_id (0: none, the
/// swapchain's first present: no wait)
inline uint64_t wait_target(uint64_t id, int back, uint64_t prev_id) { return back ? prev_id : id; }

}  // namespace mkwvk::present_depth
