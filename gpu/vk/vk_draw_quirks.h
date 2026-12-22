// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) What vk_draw.cpp's draw() and the mesh fallback call in vk_draw_quirks.cpp (the draw-side driver workarounds:
// CountDraws, DrawIdDirect, IndirectQuads, FanIndirect, ProvokingFirst, Widen8), and the draw state both files share
#pragma once

#include "vk_internal.h"
#include "vk_draw.h"
#include "count_draws.h"
#include "drawid_direct.h"
#include "fan_indirect.h"

namespace mkwvk {

// (ProvokingFirst with MeshCountDraws: provoking_fallback's decision for a mesh fallback draw; vk_draw.cpp fallback_rotation)
struct FallbackRotation {
    VkBuffer list = VK_NULL_HANDLE;
    uint64_t corners = 0;
    const char* kept = nullptr;
    uint64_t area = 0, records = 0;
    FallbackRotation() = default;
    explicit FallbackRotation(uint64_t area_words) : area(area_words), records(area_words) {}
};

/// What an indirect quad draw is drawn from: its rewritten records and the index buffer they index
inline bool draw_reports_on() {   // (RX_VK_DRAW_REPORTS)
    static const bool on = env_on("RX_VK_DRAW_REPORTS");
    return on;
}
/// A diagnostic count: kept (relaxed) only with draw_reports_on, so the replay threads share no written cache line otherwise
template <typename T> struct DiagCount {
    std::atomic<T> v{0};
    void operator++(int) { if (draw_reports_on()) v.fetch_add(1, std::memory_order_relaxed); }
    void operator++() { if (draw_reports_on()) v.fetch_add(1, std::memory_order_relaxed); }
    void operator+=(T n) { if (draw_reports_on()) v.fetch_add(n, std::memory_order_relaxed); }
    T load(std::memory_order o = std::memory_order_relaxed) const { return v.load(o); }
    bool compare_exchange_weak(T& expect, T want) { return !draw_reports_on() || v.compare_exchange_weak(expect, want, std::memory_order_relaxed); }
};

struct QuadTally {
    DiagCount<int64_t> direct, indirect, flat, prim_id, counted, indexed, breaks, dispatches;   // (draw_reports_on only)
    std::atomic<int64_t> lost{0};   // (always: quad_lost's error lines are throttled by it)
    DiagCount<uint64_t> max_sum, max_most;
};
extern QuadTally quad_tally;

struct QuadDraw {
    BufferRef records;
    VkBuffer index = VK_NULL_HANDLE;
    VkIndexType type = VK_INDEX_TYPE_UINT32;
};

std::vector<uint8_t>& provoking_spare();
struct ProvokingList {
    bool made = false;
    std::vector<uint8_t> raw;   // (an indexed draw's indices as submitted, d.count of them)
    ProvokingList() = default;
    ProvokingList(const ProvokingList&) = delete;
    ProvokingList& operator=(const ProvokingList&) = delete;
    ProvokingList(ProvokingList&& o) noexcept : made(o.made), raw(std::move(o.raw)) {}
    ~ProvokingList() {
        if (!kMacPaths) return;   // (mac_paths.h: no list is made off Apple)
        std::vector<uint8_t>& spare = provoking_spare();
        if (raw.capacity() > spare.capacity()) raw.clear(), spare.swap(raw);
    }
};

/// (the fix) The room a made list takes in the stream of the recording its draw is recorded in: its buffer, offset and mapping
/// (buffer VK_NULL_HANDLE: none)
struct ProvokingRoom {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t at = 0;
    uint8_t* mapped = nullptr;
    explicit operator bool() const { return kMacPaths && buffer != VK_NULL_HANDLE; }   // (mac_paths.h: none is taken off Apple)
};

/// (Widen8, index8_raw) Where a direct or indirect restart-off 8-bit indexed draw binds 16-bit indices instead of its 8-bit ones from ib,
/// the binding it makes: a range widened zero-extended for its pass (restart: the primitive restart dynamic_state set for it; a restart-on
/// draw binds its 8-bit indices, which MoltenVK's widening gives NVN's restart). None: it binds its 8-bit indices as before (counted)

// (vk_draw.cpp: the recording state the workarounds use, kept there)
namespace draw_glue {
bool into_recording(VkCommandBuffer cmd);           // (records_into_recording)
uint64_t alloc(uint64_t n, uint64_t align);          // (UINT64_MAX: none)
bool reserve(uint64_t n, uint64_t align);
VkBuffer stream();                                   // (the recording's stream, VK_NULL_HANDLE without one)
uint8_t* stream_mapped();                            // (its mapping, nullptr without one)
bool pass_open();
bool drawn_16bit();                                  // (Widen8: the draw binds widened indices)
bool writes_memory(const Program& p);
const std::vector<const Texture*>& sampled();       // (the draw's sampled attachments)
uint64_t index_extent(const DrawArgs& d);
} // namespace draw_glue

ProvokingList provoking_kept(const DrawArgs& d, const char* why);
#if LS_MAC_PATHS
bool count_rewrite_on();
#else
inline bool count_rewrite_on() { return false; }   // (mac_paths.h: Windows and Linux give a count draw to the driver, as before)
#endif
bool count_rewrite_records(VkCommandBuffer cmd, const BufferRef& args, uint64_t at, uint32_t stride, uint32_t max_draws,
                           const BufferRef& cnt, count_draws::Layout l, std::atomic<int64_t>& dispatches, BufferRef& out,
                           const char** why);
bool count_rewrite(VkCommandBuffer cmd, const DrawArgs& d, const BufferRef& args, const BufferRef& cnt, VkPrimitiveTopology topo,
                   BufferRef& out);
void draw_count_report(const char* when, double frames);
#if LS_MAC_PATHS
bool drawid_indirect(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const drawid_direct::Record& r);
#else
// (mac_paths.h: MoltenVK's alone, dev.policy.drawid_indirect; elsewhere the direct draw, as there at run time)
inline bool drawid_indirect(VkCommandBuffer, const Program&, VkPrimitiveTopology, const drawid_direct::Record&) { return false; }
#endif
void draw_drawid_report(const char* when, double frames);
void perf_drawn(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo, int pass_draws);
bool quad_rotated();
void quad_drawn(const Program& p, bool indirect);
bool quad_lost(const DrawArgs& d, const char* why);
uint32_t quad_draw_most();
bool quad_rewrite(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const BufferRef& args,
                  const BufferRef& cnt, const BufferRef& ib, QuadDraw& out);
void draw_quad_report(const char* when, double frames);
#if LS_MAC_PATHS
fan_indirect::Way fan_indirect_way(const Program& p, VkPrimitiveTopology topo, const DrawArgs& d);
#else
// (mac_paths.h: MoltenVK's alone, dev.policy.fan_indirect; elsewhere fan_indirect::choose's answer off MoltenVK)
inline fan_indirect::Way fan_indirect_way(const Program&, VkPrimitiveTopology, const DrawArgs&) { return fan_indirect::Way::Driver; }
#endif
void fan_indirect_split(VkCommandBuffer cmd, bool indexed, const BufferRef& records, uint32_t stride, int max);
#if LS_MAC_PATHS
void fan_indirect_note(fan_indirect::Way w, const Program& p, const DrawArgs& d, bool rewrote);
#else
inline void fan_indirect_note(fan_indirect::Way, const Program&, const DrawArgs&, bool) {}   // (mac_paths.h: MoltenVK's census)
#endif
void draw_fan_indirect_report(const char* when, double frames);
#if LS_MAC_PATHS
bool provoking_first();
void provoking_note(const NvnState& s, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo);
ProvokingList provoking_list(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo);
/// Whether it may make one for this draw: what it asks before it looks at the recording
bool provoking_may(const Program& p, const DrawArgs& d, VkPrimitiveTopology topo);
#else
// (mac_paths.h: provoking_first is macOS's alone, so off Apple nothing is counted or converted, as there at run time)
inline bool provoking_first() { return false; }
inline void provoking_note(const NvnState&, const Program&, const DrawArgs&, VkPrimitiveTopology) {}
inline ProvokingList provoking_list(VkCommandBuffer, const Program&, const DrawArgs&, VkPrimitiveTopology) { return {}; }
inline bool provoking_may(const Program&, const DrawArgs&, VkPrimitiveTopology) { return false; }
#endif
uint32_t provoking_write(const NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo, const ProvokingList& l,
                         const ProvokingRoom& room);
FallbackRotation provoking_fallback(const Program& p, const DrawArgs& d, uint64_t area_words);   // (FallbackBuffers::area_words)
#if LS_MAC_PATHS
void provoking_fallback_drawn(const Program& p, const DrawArgs& d, const FallbackRotation& r);
#else
inline void provoking_fallback_drawn(const Program&, const DrawArgs&, const FallbackRotation&) {}   // (mac_paths.h: provoking_first's)
#endif
void draw_provoking_report(const char* when, double frames);

} // namespace mkwvk
