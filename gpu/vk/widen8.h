// (longshot, Widen8: device_policy.h index8_raw, RX_VK_INDEX8_RAW) MoltenVK widens every 8-bit indexed draw's indices to 16 bits itself, in
// a compute encoder that ends the Metal render pass (its attachments stored) and begins it again with loads (MVKCmdDraw.mm
// convertUint8IndexBuffer, called before every vkCmdDrawIndexed and vkCmdDrawIndexedIndirect with a VK_INDEX_TYPE_UINT8 binding), and
// its public build (the game's) makes 0xFF 0xFFFF whatever the draw's restart state (convertUint8Indices), where Metal restarts: an
// 8-bit draw with restart off that uses vertex 255 loses those primitives. NVN draws vertex 255 there. With index8_raw on, a restart-off
// 8-bit draw binds 16-bit indices LS widened zero-extended (NVN's values; the private-API build's convertUint8IndicesRaw): its own,
// widened at the draw (at_draw()), its pass ended and begun again for it as MoltenVK ends the Metal pass for its own widening, or a
// range so widened for an earlier draw of the same pass (Table::find). A restart-on draw binds its 8-bit indices: MoltenVK's widening
// makes NVN's restart.
//
// Exact by construction:
// - the values: zero-extended, every 8-bit value its own 16-bit value, so Metal's restart at 0xFFFF on the public build never fires;
// - the bytes read: the widening reads the draw's own binding (the same buffer and offset its 8-bit bind would have had; a direct draw
//   its count, an indirect draw everything to the buffer's end, as MoltenVK widens a binding without a size), on the GPU, after a full
//   barrier, right before the pass begins again. Inside one pass LS records only draws (every barrier, dispatch, copy and event ends it),
//   so a later draw of the pass reads the bytes the widening read unless an earlier draw of the same pass may write memory: then it is
//   widened at the draw again (Table::find);
// - which draws: a range serves only draws of the pass instance it was widened for, with the same binding.
#pragma once

#include <cstdint>
#include <vector>

namespace widen8 {

/// Whether a draw's indices are widened at the draw (zero-extended, from its own binding, its pass ended and begun again for it, as
/// MoltenVK ends the Metal pass for its own widening): with index8_raw on (raw), a restart-off 8-bit draw no range of its pass serves
constexpr bool at_draw(bool raw, bool restart, bool served) { return raw && !restart && !served; }

constexpr uint32_t kGroup = 64;                     // (the shader's threads a group; each widens two indices into one word)
constexpr uint64_t kMostDirect = 1ull << 20;        // (a direct draw's indices widened at most: more binds its 8-bit ones as before)
constexpr uint64_t kMostIndirect = 1ull << 20;      // (an indirect draw's extent to its buffer's end widened at most, likewise)
constexpr uint32_t kCensusWords = 1;                // (the census, log-only, host-visible: the 0xFF the widenings met)

/// The 16-bit indices' bytes for n indices (whole words: the odd last one's high half is 0, never read)
constexpr uint64_t dst_bytes(uint64_t n) { return (n * 2 + 3) & ~3ull; }
/// The groups that widen n indices
constexpr uint32_t groups(uint64_t n) { return (uint32_t)(((n + 1) / 2 + kGroup - 1) / kGroup); }

/// The shader's push constants (shaders/widen8.comp's block, word for word)
struct Push {
    uint32_t src_byte;   // (the first index's byte in the source window)
    uint32_t n;          // (indices)
};
static_assert(sizeof(Push) == 8, "widen8::Push is the shader's two words");

/// A draw's 8-bit index binding: a direct one's {ibuf, count}, an indirect one's {ibuf, 0}
struct Want {
    uint64_t ibuf = 0, count = 0;
    bool indirect = false;
};

/// A range widened for a pass: what it read (the binding the draw itself makes) and where its 16-bit indices are
struct Range {
    uint64_t ibuf = 0, count = 0;   // (count: a direct draw's indices; an indirect draw's, every one to its buffer's end)
    bool indirect = false;
    uint64_t src_buffer = 0, src_offset = 0;
    uint64_t dst_buffer = 0, dst_offset = 0;
};

/// The ranges widened for one pass instance (serial, on command buffer cmd), and whether its draws so far may write memory
struct Table {
    uint64_t pass = 0, cmd = 0;
    std::vector<Range> ranges;
    bool writes = false;        // (a draw of the pass before the current one may write memory)
    bool last_writes = false;   // (the current draw may)
    void begin(uint64_t serial, uint64_t c) {
        pass = serial, cmd = c, writes = last_writes = false;
        ranges.clear();
    }
    bool live(uint64_t serial, uint64_t c) const { return pass == serial && cmd == c && !ranges.empty(); }
    /// A draw of the pass, before it is recorded: the draws before it are in writes, its own (w) waits for the next draw
    void drawn(bool w) {
        writes = writes || last_writes;
        last_writes = w;
    }
    /// The range a restart-off draw binds instead of its 8-bit indices: widened for this pass instance, from the binding the draw makes
    /// (src_buffer, src_offset), with no draw before it in the pass that may write memory. nullptr: none
    const Range* find(uint64_t serial, uint64_t c, uint64_t ibuf, uint64_t count, bool indirect, uint64_t src_buffer,
                      uint64_t src_offset) const {
        if (!live(serial, c) || writes) return nullptr;
        for (const Range& r : ranges)
            if (r.ibuf == ibuf && r.indirect == indirect && (indirect || r.count == count) && r.src_buffer == src_buffer &&
                r.src_offset == src_offset)
                return &r;
        return nullptr;
    }
};

} // namespace widen8
