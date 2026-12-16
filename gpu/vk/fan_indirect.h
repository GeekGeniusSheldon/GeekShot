// (longshot, FanIndirect: reports/2026-11-14-fan-indirect.md) Indirect triangle fans of more than one record on MoltenVK.
// Metal has no fans. MoltenVK 1.4.2 draws a fan pipeline's indirect draw (MVKCmdDraw.mm:731 → :676, and :1052) with one compute
// dispatch for all of the draw's records (:1184-1211), a thread a record (MVKCommandPipelineStateFactoryShaderSource.h:298-332,
// :227-263): thread i writes record i's triangles, 3(n−2) indices for its n, into ONE temporary index buffer shared by the records
// (:1128-1132, 128 Ki indices), starting at record i's own first index (an indexed draw), or at its first vertex (a plain draw,
// through identity indices a first dispatch writes there, :265-284); then record i is drawn from that position. The triangles
// take three times the room of the fan they come from, so two records whose first indices (first vertices) differ by less than the
// earlier one's 3(n−2) write over each other's indices from threads that run together, and a record is drawn from indices another
// record wrote (PV-01: raw_fan_ind, raw_fan_indi16, reports/2026-11-14-provoking-first.md). A record alone has the temporary to
// itself; two records with the same first index write the same indices. MoltenVK main 5189f8de is the same (MVKCmdDraw.mm:892,
// :1265, :1341-1345; the shader unchanged).
// The fix: on MoltenVK, vk_draw.cpp draws an indirect fan of more than one record with one vkCmdDraw(Indexed)Indirect a record,
// record i read by the GPU from its own address (offset + i × stride of the same buffer: the records stay GPU data). Each MoltenVK
// command takes a temporary of its own (:684, :1129), so every record is drawn exactly as MoltenVK draws it alone. A count draw is
// first rewritten into the recording's arena (count_draws.h; on a device that has drawIndirectCount too), so that the records past
// the count are empty records and each call reads its record from the rewrite. A program that reads the draw index keeps its one
// call, counted and logged: a call a record would give every record draw index 0 (MoltenVK gives record i its i only within one
// call, :1138-1145, :1307-1311). Every other driver, every other topology, and one-record draws are recorded as before.
// Cost on MoltenVK: what MoltenVK spends on one fan call (a compute dispatch that ends and restarts the Metal render pass, two for a
// plain draw; a temporary of 128 Ki indices) is spent a record. This header holds what the CPU decides; vk_draw.cpp counts the draws
// (draw_fan_indirect_report, log-only) and tests/test_fan_indirect.py checks both.
#pragma once

#include <cstdint>

namespace fan_indirect {

/// VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN (fixed by the specification; vk_draw.cpp checks it). On MoltenVK a fan always binds a pipeline
/// built as a fan (FanKey, fan_key.h), so the draw's own topology says which path MoltenVK takes
constexpr int kTriangleFan = 5;

/// The records an indirect draw reads, as draw() gives them to the driver: maxDrawCount, at least one (vk_draw.cpp's std::max(d.max, 1))
constexpr uint32_t records(int max_draw_count) { return max_draw_count > 1 ? (uint32_t)max_draw_count : 1u; }

/// Whether an indirect draw is one MoltenVK converts through that shared temporary: on MoltenVK, a fan
constexpr bool counted(bool moltenvk, bool indirect, int topology) { return moltenvk && indirect && topology == kTriangleFan; }

/// How draw() records an indirect draw
enum class Way : uint8_t {
    Driver,      // not MoltenVK: one call, as before
    NotFan,      // not an indirect fan: one call, as before
    One,         // a fan of one record: one call, as before (MoltenVK's temporary is its own)
    DrawIndex,   // a fan of more than one record whose program reads the draw index: one call, as before; counted and logged
    Split,       // a fan of more than one record: one call a record
};

/// The way for one draw. moltenvk: the driver is MoltenVK; indirect: an indirect draw (not a mesh draw); topology: the draw's own;
/// max_draw_count: its maxDrawCount; reads_draw_index: a stage of its program reads gl_DrawID
constexpr Way choose(bool moltenvk, bool indirect, int topology, int max_draw_count, bool reads_draw_index) {
    if (!moltenvk) return Way::Driver;
    if (!counted(moltenvk, indirect, topology)) return Way::NotFan;
    if (records(max_draw_count) < 2) return Way::One;
    if (reads_draw_index) return Way::DrawIndex;
    return Way::Split;
}

/// Record i's offset in the buffer holding the records from offset, stride bytes apart
constexpr uint64_t record_at(uint64_t offset, uint32_t stride, uint32_t i) { return offset + (uint64_t)stride * i; }

/// Whether a count draw's records are rewritten first (count_draws.h): where the device has no drawIndirectCount (rewrite_on, as
/// before), and for a split, whose calls read records the count leaves empty from the rewrite
constexpr bool rewrite_count(bool rewrite_on, Way w) { return rewrite_on || w == Way::Split; }

}   // namespace fan_indirect
