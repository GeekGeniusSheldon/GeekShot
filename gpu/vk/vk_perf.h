// (longshot, PerfInstr) The measurement lines of perf_lines.h: switches, Vulkan calls and log lines (vk_perf.cpp). All off unless
// RX_VK_PERF_LINES=1 (L1-L6) or RX_VK_GPU_TIMELINE=1|2 (T1) is set; RX_VK_BENCH_AB=<name> gives RX_VK_BENCH's replays a B arm.
#pragma once

#include <cstdint>
#include <vector>

#include "perf_lines.h"
#include "perf_op.h"
#include "vk_internal.h"

namespace mkwvk {

struct Texture;

/// The switches, read once (at the device's making, before the first replay; again harmlessly)
void perf_start();
/// T1: the calibrated-timestamp extension to make the device with (nullptr: none, RX_VK_GPU_TIMELINE off or not offered)
const char* perf_timeline_extension(const std::vector<VkExtensionProperties>& exts);
/// T1: the device is made: its functions, the CPU clock's domain and the first calibration
void perf_device_made();
/// Whether the host should time its sleeps (the present poll's, for L5 and T1): with the FPS counter's Breakdown, or these
bool perf_wants_sleep_timing();

// ---- T1's hooks (vk_replay.cpp) ----
void perf_part_begin(int slot, VkCommandBuffer cmd);   // (begin_recording, after its timestamp)
void perf_part_submit(int slot);                       // (submit_recording, part_submit: at the queue's submit call)
void perf_part_held(int slot);                         // (a recording held in the batch, dev.present_mu held: its submit is the batch's)
void perf_batch_sent();                                // (queue_flush_locked: the held batch submitted, dev.present_mu held)
void perf_part_done(int slot, uint64_t b, uint64_t e); // (gpu_time_collect: its two timestamps, 0 0 when not read)
int64_t perf_present_called();                         // (present(): the game's present call on the CPU clock, carried with its job; 0 off)
void perf_frame_end(int64_t game_barriers, int64_t present_host);   // (do_present, at presents++: the game's barriers so far, its present's call)
void perf_report_line(int64_t presents);                    // (log_frame_stats, every 120 presents)
/// (vk_draw.cpp: a render pass begins, and a dispatch) the span's shape: the frame type and, at RX_VK_GPU_TIMELINE=2, its timing
void perf_span_begin(VkCommandBuffer cmd, const perf_lines::Shape& s);
void perf_span_end(VkCommandBuffer cmd);
void perf_span_prog(VkCommandBuffer cmd, uint64_t prog);   // (the pass's first draw's program: its label)
inline bool perf_timeline_on() { return perf_lines::g_timeline != 0; }

// ---- L5 (vk_replay.cpp invalidate) ----
/// A readback waited ns (kind); w0_asleep: the present poll's sleep clock at the wait's start
void perf_readback(perf_lines::Wait kind, int64_t ns, int64_t w0_asleep);
/// The present poll's sleep so far, ns (the host's clock: what it slept, and the sleep it is in); 0 when not timed
int64_t perf_poll_asleep();

// ---- B1 (RX_VK_BENCH) ----
/// The bench replays now (T1 leaves its recordings out); b: its B arm (perf_lines::bench_b)
void perf_bench(bool running, bool b);
/// The window texture's level 0 copied into a host buffer at the end of cmd (after its full barrier): false when it cannot be
bool perf_bench_copy(Texture* tex, VkCommandBuffer cmd);
void perf_bench_release();   // (bench_frame, on the replay thread once its last idle wait succeeded: the readback buffer let go)
/// Once that recording is done: the copy's 64-bit FNV-1a, 0 when none was made
uint64_t perf_bench_read();

} // namespace mkwvk
