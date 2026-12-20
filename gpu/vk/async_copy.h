// (longshot, the map-change proposal 04's B1) RX_VK_ASYNC_IMPORT's copy: a read binding in a chunk being imported in the
// background is served from a copy in the recording's stream meanwhile (vk_memory.cpp async_copy_binding). What it decides,
// apart from the pools and the GPU:
//
// - late(): whether the range has a page the copy cannot take now. A page whose write-back the GPU has not finished holds older
//   bytes in guest memory than the import would read in queue order; a page whose copy in a capture is late (one the GPU's late
//   fix rewrites, or one left to its reads) would make the read as submitted wait for the GPU, the wait the copy is there to
//   avoid. Such a range takes the synchronous path, which waits for the import instead.
// - Memo: the copies made in a recording, by range. A binding of a range already copied in the same recording, as of the same
//   capture, takes that copy: up to 4 MB a binding, copied again for every draw it would have filled the stream.
//
// Pure: no Vulkan. Tests: tests/test_async_copy.py (tests/async_copy_test.cpp).
#pragma once
#include <cstdint>

namespace async_copy {

inline constexpr uint64_t kPageShift = 12;

/// Any page of [guest, guest + size) the copy cannot take now: wb_max(first, last), the newest write-back of pages first..last
/// (0: none), past `done` (the GPU's progress); or held(page): its capture copy is late. A range past the address space's end is
/// refused
template <class WbMax, class Held>
bool late(uint64_t guest, uint64_t size, uint64_t done, WbMax wb_max, Held held) {
    if (!size) return false;
    if (guest > UINT64_MAX - (size - 1)) return true;
    const uint64_t first = guest >> kPageShift, last = (guest + size - 1) >> kPageShift;
    if (wb_max(first, last) > done) return true;
    for (uint64_t p = first; p <= last; p++)
        if (held(p)) return true;
    return false;
}

/// The recording's copies by range. `rec` is the recording's number (never 0, never reused) and `view` the capture view the copy
/// was read as of: a copy is taken again only by a binding of the same range in that recording, as of that view
template <class Ref, unsigned kSlots = 64>
struct Memo {
    static_assert((kSlots & (kSlots - 1)) == 0, "a power of two");
    struct Slot {
        uint64_t guest = 0, size = 0, rec = 0, view = 0;
        Ref ref{};
    };
    Slot slots[kSlots];

    static unsigned slot_of(uint64_t guest, uint64_t size) {
        uint64_t h = (guest >> 8) ^ (size * 0x9E3779B97F4A7C15ull);
        h *= 0x9E3779B97F4A7C15ull;
        return (unsigned)(h >> 40) & (kSlots - 1);
    }
    const Ref* find(uint64_t guest, uint64_t size, uint64_t rec, uint64_t view) const {
        const Slot& s = slots[slot_of(guest, size)];
        return rec && s.rec == rec && s.view == view && s.guest == guest && s.size == size ? &s.ref : nullptr;
    }
    void put(uint64_t guest, uint64_t size, uint64_t rec, uint64_t view, const Ref& ref) {
        slots[slot_of(guest, size)] = Slot{guest, size, rec, view, ref};
    }
};

}  // namespace async_copy
