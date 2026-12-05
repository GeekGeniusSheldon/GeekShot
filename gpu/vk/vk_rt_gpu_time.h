// GPU time of the ray tracing passes, by name (RX_VK_RT_LOG=1): a pair of timestamps around each pass, in a ring of query slots read
// back a few frames later (never waited for), averaged and logged every 600 timed frames as "vk: rt gpu: ..." and "vk: rt cpu: ..."
// lines. Off (one load) without RX_VK_RT_LOG. Each timestamp is written at ALL_COMMANDS, so it waits for the work before it, as
// RX_VK_PASS_TIMING's do (the rt passes are ordered by full barriers anyway): read a number as "this pass, alone on the GPU".
//
// Every GprofSpan whose label starts with "rt " (vk_gprof.h) is timed by this too, so the passes already named for RX_VK_PASS_TIMING
// are in the report with no change at their sites; a pass without a span calls begin / end or holds a Span. Spans may nest (the scene's
// whole "rt scene" span holds its bottom level and top level builds): the report lists each and marks the inner ones "in:".
#pragma once

#include <cstdint>

#include "vk_internal.h"

namespace mkwvk::rt::gpu_time {

/// RX_VK_RT_LOG is set (read once): the timing is on
bool on();
/// A timed span opens / closes in cmd (a timestamp is legal inside a render pass or outside). end closes the latest open span of that
/// name. Both do nothing when off, with no query pool, or when the frame's slot is still unread (that frame is not timed)
void begin(VkCommandBuffer cmd, const char* name);
void end(VkCommandBuffer cmd, const char* name);

struct Span {
    VkCommandBuffer cmd;
    const char* name;
    Span(VkCommandBuffer c, const char* n) : cmd(c), name(n) { begin(c, n); }
    ~Span() { end(cmd, name); }
    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;
};

/// CPU time of a function, ns, added to the report as "vk: rt cpu: <name>" (a no-op when off)
void cpu_add(const char* name, int64_t ns);

}  // namespace mkwvk::rt::gpu_time
