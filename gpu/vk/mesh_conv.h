// (longshot) The indirect mesh draws' arguments in Vulkan's layout (vk_draw.cpp mesh_indirect_convert): where a draw's
// {count, 1, 1} records go in the ring, and which draws after a barrier of the game's have theirs converted there all at once
// (RX_VK_MESH_CONV=2, vk_replay.cpp NOP_BARRIER). No Vulkan here: tests/mesh_conv_test.cpp runs it on a model of the stream.
//
// RX_VK_MESH_CONV:
//   0  each draw: its pass ended, a full drain, a fill of 1s, a barrier, the copy of its counts, a barrier, the pass begun again
//      with a full barrier (4 barriers, 3 of them drains, and a pass split a draw: the vegetation, ~39 draws a frame at the market)
//   1  the ring filled with 1s once, when it is made: a draw's copy writes only its x words, so the fill and its barrier go;
//      the copy sits between two full barriers, and the pass start right after the second is left out (full_barrier's dedupe)
//   2  as 1, and at each barrier of the game's (already a full one, with the pass ended), the indirect mesh draws up to the next
//      barrier are converted there at once, one full barrier after their copies: those draws no longer end their passes.
//      A draw the batch could not see (after an op that may write memory, a part's end) converts as in 1.
//   3  as 2, and the batch goes on over the game's next barriers, over an op that writes a range it names itself (a counter's
//      report, an event's signal, a buffer's copy or clear) clear of the arguments, and over a part's end: the arguments are
//      copied again only where something may have written them. The Market: 24 batches a frame, 20 of the 34 draws in them
//      after a counter's report
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mesh_conv {

constexpr uint64_t kRecord = 12;   // {x, y, z}: VkDrawMeshTasksIndirectCommandEXT
// (a slot's offset is a multiple of 48, the least common multiple of 16 and 12: every record's x word then lies at a ring byte
// that is 0 mod 12, its y and z words at 4 and 8 mod 12, whichever draw had the slot before. With slots at 16 bytes, a draw's
// x words landed on an earlier draw's y and z words (offset 0, then 16: byte 24 is the first's third x and the second's z), and
// a ring filled with 1s once would have drawn its counts as y = 7 workgroups)
constexpr uint64_t kSlotAlign = 48;
constexpr uint32_t kMaxRecords = 4096;   // (a draw's records: the game's max, clamped as vk_draw.cpp always did)

/// A draw's n records: their bytes in the ring, rounded up to a slot's alignment
constexpr uint64_t slot_bytes(uint32_t n) { return ((uint64_t)n * kRecord + kSlotAlign - 1) / kSlotAlign * kSlotAlign; }

/// The ring's next slot of n records. pos counts every byte the ring ever gave out (and the tail left over where a slot would
/// not fit before the ring's end): it never comes round, so a slot is known to be untouched while pos <= its start + ring
/// (still_holds). Returns the slot's offset in the ring; *start: its start on pos's count
inline uint64_t take(uint64_t& pos, uint64_t ring, uint32_t n, uint64_t* start) {
    const uint64_t bytes = slot_bytes(n);
    uint64_t off = pos % ring;
    if (off + bytes > ring) pos += ring - off, off = 0;   // (the tail: skipped, the slot at the ring's start)
    if (start) *start = pos;
    pos += bytes;
    return off;
}
/// No slot given out since the one that started at start has come round onto it (pos: the ring's count now)
constexpr bool still_holds(uint64_t pos, uint64_t start, uint64_t ring) { return pos <= start + ring; }

// ---- the batch at a barrier of the game's (RX_VK_MESH_CONV=2) ----

/// An indirect mesh draw the batch converts: its op in the stream (what identifies it when draw() gets to it) and its arguments
struct Item {
    const void* op = nullptr;
    uint64_t indirect = 0;
    int32_t max = 0, stride = 0;
};

/// What a stream op does to the batch's arguments read early, at the barrier, instead of at the draw. (Stop is 0, so that a
/// table entry nobody set is Stop)
enum class OpKind : uint8_t {
    Stop,   // may write buffer memory on the GPU, or ends the stretch: a barrier, a dispatch, a copy, a buffer or texture clear,
            // an event's signal or wait, a counter's report, the stream's end; and any op not known here
    Pass,   // records no GPU write to buffers in stream order: state, binds, draws, attachment clears, uniform updates (below)
    Draw,   // an indirect mesh draw (if it has an indirect address): converted with the batch
};
/// The opcodes the table answers: rx_nvn.h's NOP_COUNT_ must not pass it (vk_replay.cpp asserts it); an op at or past it is Stop
constexpr uint32_t kOpTable = 256;
/// opcodes: rx_nvn.h's NOP_* (passed in so that the header needs no NVN types; vk_replay.cpp and the test give the real ones),
/// and each op's kind by opcode. The scan asks for every op of a frame (~1,200 scans a frame), so the kind is one load, not a
/// walk of the list of Pass ops. Made by make_ops only
struct Ops {
    uint32_t end, barrier, draw_mesh;
    OpKind kind[kOpTable];
};
/// The table from the list of the ops that are Pass (vk_replay.cpp's, the one place they are named): draw_mesh is Draw, every
/// other op Stop. constexpr, so the replay's is made at compile time. A listed op at or past kOpTable stays Stop (the safe side:
/// a rescan, never a draw converted before a write)
constexpr Ops make_ops(uint32_t end, uint32_t barrier, uint32_t draw_mesh, const uint32_t* pass, size_t npass) {
    Ops o{end, barrier, draw_mesh, {}};
    for (OpKind& k : o.kind) k = OpKind::Stop;
    for (size_t i = 0; i < npass; i++)
        if (pass[i] < kOpTable) o.kind[pass[i]] = OpKind::Pass;
    if (draw_mesh < kOpTable) o.kind[draw_mesh] = OpKind::Draw;   // (after the list: Draw wins, as the walk asked it first)
    return o;
}
inline OpKind kind_of(const Ops& ops, uint32_t op) { return op < kOpTable ? ops.kind[op] : OpKind::Stop; }

/// Why a scan ended (the replay's counts of them, a log line every 120 frames)
/// An op that writes one range of buffer memory its payload names: the address at byte addr of the payload, the size at byte
/// size_at, or bytes where that is kFixed
struct Known {
    uint32_t op;
    uint32_t addr, size_at, bytes;
};
constexpr uint32_t kFixed = ~0u;
constexpr uint64_t kVirtual = 1ull << 40;   // (from here on two addresses may be the same memory: not told apart)

enum Stop { kStopEnd, kStopBarrier, kStopOp, kStopFull, kStops };

/// The stream from p (the op after a barrier of the game's) on: the indirect mesh draws before the next barrier, the first op
/// that may write buffer memory, the stream's (or the segment's) end at `end` (null: its NOP_END), or the batch's limit
/// (most_bytes of ring slots, most draws). Records are {u32 op, u32 size (header included)} + payload, as in rx_nvn.h;
/// a NOP_DRAW_MESH's payload is {x, y, z, max, stride, kind; u64 indirect, count_addr}. *stop_op: the op it stopped at
/// (kStopOp); *at: where it stopped
inline Stop scan(const Ops& ops, const uint8_t* p, const uint8_t* end, std::vector<Item>& out, uint64_t most_bytes,
                 size_t most, uint32_t* stop_op, const uint8_t** at = nullptr, const Known* known = nullptr, size_t nknown = 0) {
    out.clear();
    uint64_t bytes = 0;
    struct Wrote { uint64_t lo, hi; const uint8_t* op; uint32_t code; size_t items; };
    thread_local std::vector<Wrote> wrote;
    wrote.clear();
    const auto args_end = [](const Item& i) {
        const uint64_t n = (uint64_t)(i.max < 1 ? 1 : i.max > (int32_t)kMaxRecords ? kMaxRecords : i.max);
        return i.indirect + n * (uint64_t)(i.stride > 0 ? i.stride : 8) + 16;
    };
    for (;;) {
        if (p == end) {
            if (at) *at = p;
            return kStopEnd;
        }
        uint32_t h[2];
        std::memcpy(h, p, sizeof h);
        const uint32_t op = h[0], sz = h[1];
        if (op < kOpTable && ops.kind[op] == OpKind::Pass && sz >= 8) [[likely]] {
            p += sz;
            continue;
        }
        if (at) *at = p;
        if (op == ops.end) return kStopEnd;
        if (op == ops.barrier && !known) return kStopBarrier;
        if (sz < 8) return kStopEnd;   // (a broken record: nothing after it is read)
        if (op == ops.barrier) {   // (3: it writes nothing)
            p += sz;
            continue;
        }
        switch (kind_of(ops, op)) {
        case OpKind::Stop: {
            const Known* k = nullptr;
            for (size_t i = 0; i < nknown && !k; i++)
                if (known[i].op == op) k = &known[i];
            uint64_t lo = 0, size = k ? k->bytes : 0;
            bool clear = k && sz - 8 >= k->addr + 8 && (k->size_at == kFixed || sz - 8 >= k->size_at + 8) && wrote.size() < 1024;
            if (clear) {
                std::memcpy(&lo, p + 8 + k->addr, 8);
                if (k->size_at != kFixed) std::memcpy(&size, p + 8 + k->size_at, 8);
                clear = lo < kVirtual && size < kVirtual;
                for (size_t i = 0; i < out.size() && clear; i++) clear = out[i].indirect >= lo + size || args_end(out[i]) <= lo;
            }
            if (!clear) {
                if (stop_op) *stop_op = op;
                return kStopOp;
            }
            wrote.push_back({lo, lo + size, p, op, out.size()});
            break;
        }
        case OpKind::Draw: {
            struct {
                int32_t x, y, z, max, stride, kind;
                uint64_t indirect, count_addr;
            } d{};
            std::memcpy(&d, p + 8, sz - 8 < sizeof d ? sz - 8 : sizeof d);
            if (!d.indirect) break;   // (a direct mesh draw: nothing to convert)
            const uint32_t n = (uint32_t)(d.max < 1 ? 1 : d.max > (int32_t)kMaxRecords ? kMaxRecords : d.max);
            const Item item{p, d.indirect, d.max, d.stride};
            // (its arguments written by an op passed over: the stretch ends at that op, scanned again once it is recorded)
            for (size_t i = wrote.size(); i-- > 0;)
                if (d.indirect >= kVirtual || (d.indirect < wrote[i].hi && args_end(item) > wrote[i].lo)) {
                    if (at) *at = wrote[i].op;
                    if (stop_op) *stop_op = wrote[i].code;
                    out.resize(wrote[i].items);
                    return kStopOp;
                }
            if (out.size() >= most || bytes + slot_bytes(n) > most_bytes) return kStopFull;
            bytes += slot_bytes(n);
            out.push_back(item);
            break;
        }
        case OpKind::Pass: break;
        }
        p += sz;
    }
}

/// The converted draws of the last batch, on the recording thread: taken by draw() in stream order
struct Entry {
    const void* op = nullptr;
    uint64_t off = 0, start = 0;   // (the slot: its ring offset, its start on the ring's count)
    uint64_t lo = 0, hi = 0;       // (its arguments in the game's memory, [lo, hi): Batch::written)
    uint64_t from = 0;             // (the renderer's name for the buffer they were copied from: asked again at the draw)
};
struct Batch {
    const void* cmd = nullptr;   // (the command buffer the copies went into: a draw recorded into another one cannot use them)
    std::vector<Entry> e;
    size_t next = 0;
    void clear() { cmd = nullptr, e.clear(), next = 0; }
    bool live() const { return cmd && next < e.size(); }
    /// Bytes [lo, hi) of the game's memory written by work the scan does not see (the uniform updates a part's end writes):
    /// the draws not yet drawn whose arguments lie there, or cannot be told apart from there (kVirtual), are no longer in
    /// the batch and convert at their draw, as one it never held. Returns how many
    size_t written(uint64_t lo, uint64_t hi) {
        size_t n = 0;
        for (size_t i = next; i < e.size(); i++)
            if (e[i].op && (hi > kVirtual || e[i].hi > kVirtual || (lo < e[i].hi && e[i].lo < hi))) e[i].op = nullptr, n++;
        return n;
    }
    /// The slot of the draw at op recorded into cmd_now, or null: not in the batch, or the batch was dropped. Entries before it
    /// are passed over (draws the replay did not draw: render disabled, rasterizer discard)
    const Entry* take(const void* cmd_now, const void* op) {
        if (!cmd || cmd_now != cmd) return nullptr;
        for (size_t i = next; i < e.size(); i++)
            if (e[i].op == op) {
                next = i + 1;
                return &e[i];
            }
        return nullptr;
    }
};

} // namespace mesh_conv
