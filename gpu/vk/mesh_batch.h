// (longshot, MeshBatch: reports/2026-11-14-mesh-batch.md) MoltenVK only: the mesh fallback's draws of one render pass drawn in that
// pass, their dispatches first. Without it each fallback draw ends the pass for its task and mesh dispatches (and for an indirect draw's
// argument conversion before them) and begins it again: on Apple's tile GPUs a store and a load of every attachment, and a Metal render
// encoder, a draw (run #31: 74.8 of 76.9 fallback draws a frame split their pass, 72.2 of them in runs one pass could hold).
//
// With it, the first fallback draw of a pass records its dispatches as before and opens the pass in a secondary command buffer; the
// draws after it, on the same attachments, are recorded there too. A later fallback draw that may join (join() below) records its
// conversion and dispatches into the primary, which the pass's rendering has not begun in yet, into a records set of its own (its draw
// reads it after every member's dispatches have run), and its draw into a new secondary: a segment a member, begun at a virtual split
// (where the replay without batching ends and begins the pass). When the pass ends, the primary begins its rendering, executes the
// segments and ends it, with a real split (the rendering ended, a full barrier, begun again) where a segment must be a pass of its own.
//
// Every pass end with batching is one the replay without it makes too (the virtual splits left out), so what must be shown is that no
// read across a virtual split left out sees other bytes, and that the dispatches moved before the pass change no read:
// - the dispatches write the member's records set (no other draw reads it: each member has its own), the shared payload buffer (read
//   only by the member's own mesh dispatch, before the next member's task dispatch, full barriers between), its conversion's ring entry
//   (read only by its mesh dispatch) and the census's host counters (atomic sums). A program that may write memory (global stores,
//   written storage buffers, texel buffers or images) never joins;
// - they read the game's memory and textures, the ring and their records. The pass's draws before them write only its attachments (a
//   draw that may write memory seals the batch: no member after it), so only a read of an attachment written in the pass could differ:
//   such a fallback draw does not join (Refuse::Sampled);
// - draws on either side of a virtual split in one pass: their attachment writes, blending and depth tests are in API order either way
//   (a pass begun again loads what the last stored). A texture read of an attachment is not: in one pass it may see the tiles' bytes
//   before they are stored, or bytes a later draw's tiles stored. So a segment is a pass of its own when a draw in it samples (or loads
//   as an image) an attachment written in the segments before it since the last real split, writes one sampled there, or may write
//   memory (its storage writes against the attachments' stores, and the barrier the replay puts between passes). Within a segment the
//   replay's hazard rule (vk_draw.cpp draw_hazards) decides as without batching: a segment begins as the replay's pass would (its
//   written and sampled targets and its draws from nothing).
// What the CPU decides, apart from Vulkan, for tests/mesh_batch_test.cpp.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <vector>

namespace mesh_batch {

constexpr int kMembers = 8;       // (the fallback draws a batch holds by default, the first included: 7 records sets more, a records
                                  // area each, 64 MB at the first area; made as runs need them, within the renderer's allowance)
constexpr int kMostMembers = 64;  // (RX_VK_MESH_BATCH=<n> at most)

/// RX_VK_MESH_BATCH, read once: unset, kMembers; 0, off (0); 2 to kMostMembers, that many members; anything else, kMembers and *bad
inline int parse_members(const char* e, bool* bad) {
    *bad = false;
    if (!e || !*e) return kMembers;
    char* end = nullptr;
    const long v = std::strtol(e, &end, 10);
    if (end == e || *end || (v != 0 && (v < 2 || v > kMostMembers))) {
        *bad = true;
        return kMembers;
    }
    return (int)v;
}

/// Why a fallback draw did not join the open batch (its pass ends before its dispatches, as without batching)
enum class Refuse : int { None, Sealed, Targets, Writes, Sampled, Members, Slot, Recording, N };
inline const char* refuse_name(Refuse r) {
    switch (r) {
    case Refuse::Sealed: return "a draw of the pass may write memory";
    case Refuse::Targets: return "other targets";
    case Refuse::Writes: return "its program may write memory";
    case Refuse::Sampled: return "it samples an attachment the pass wrote";
    case Refuse::Members: return "the batch is full";
    case Refuse::Slot: return "no records set (the allowance)";
    case Refuse::Recording: return "another command buffer, or its bindings not known";
    default: return "none";
    }
}
constexpr int kRefusals = (int)Refuse::N;

/// Attachments as Pass::written holds them: colour i bit i, depth bit 8 (stencil writes counted on it too)
struct State {
    bool open = false;
    bool sealed = false;          // (a draw in the pass may write memory: no later member's dispatches may go before it)
    int members = 0;              // (fallback draws whose dispatches went before the pass, the first included)
    uint16_t written = 0;         // (attachments written in the segments before the current one)
    uint16_t written_real = 0;    // (of those, the ones written since the last real split)
    uint16_t sampled_real = 0;    // (attachments sampled in the segments before the current one since the last real split)
    uint16_t seg_written = 0, seg_sampled = 0;   // (the current segment's, from its draws and clears)
    std::vector<uint8_t> real;    // (segment i begins an emitted pass of its own; segment 0 always does)

    /// The first fallback draw's dispatches are recorded and its pass opens in segment 0
    void begin() {
        open = true, sealed = false, members = 1, written = written_real = sampled_real = seg_written = seg_sampled = 0;
        real.assign(1, 1);
    }
    /// Whether a fallback draw's argument conversion may go before the open pass: no draw of it may write the game's records
    bool holds() const { return open && !sealed; }
    /// Whether a fallback draw may join. same: its targets are the pass's; writes: its program may write memory; sampled: the pass's
    /// attachments it samples or loads as images, in any stage (its dispatches read them before the pass, where no draw of the pass may
    /// have written them); most: the members a batch may hold
    Refuse join(bool same, bool writes, uint16_t sampled, int most) const {
        if (sealed) return Refuse::Sealed;
        if (!same) return Refuse::Targets;
        if (writes) return Refuse::Writes;
        if (sampled & (written | seg_written)) return Refuse::Sampled;
        if (members >= most) return Refuse::Members;
        return Refuse::None;
    }
    /// A member joined, its dispatches recorded: a virtual split before its draw, which begins a segment (the replay's Pass is reset
    /// then as begin_pass resets it)
    void split() {
        written |= seg_written, written_real |= seg_written, sampled_real |= seg_sampled;
        seg_written = seg_sampled = 0;
        real.push_back(0);
        members++;
    }
    /// A draw (or a clear: sampled 0) of the current segment: the attachments it samples or loads as images, those it writes (stencil
    /// included), whether it may write memory. Any of them against the segments before it since the last real split makes the current
    /// segment's split real. One that may write memory seals the batch
    void draw(uint16_t sampled, uint16_t writes, bool memory) {
        if (!open) return;
        if (real.size() >= 2 && !real.back() && (memory || (sampled & written_real) || (writes & sampled_real))) {
            real.back() = 1;
            written_real = sampled_real = 0;
        }
        seg_written |= writes, seg_sampled |= sampled;
        if (memory) sealed = true;
    }
    /// The real splits after segment 0
    int splits() const {
        int n = 0;
        for (size_t i = 1; i < real.size(); i++) n += real[i] != 0;
        return n;
    }
    /// The emitted passes: f(first, end) for each run of segments [first, end) that begins at a real split
    template <class F>
    void runs(F&& f) const {
        size_t first = 0;
        for (size_t i = 1; i <= real.size(); i++)
            if (i == real.size() || real[i]) f(first, i), first = i;
    }
    void close() {
        open = false, sealed = false, members = 0, written = written_real = sampled_real = seg_written = seg_sampled = 0;
        real.clear();
    }
};

}   // namespace mesh_batch
