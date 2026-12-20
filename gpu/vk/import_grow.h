// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, the map-change proposal 04, after B1/B2) RX_VK_ASYNC_IMPORT's read binding next to an import: the range grown over
// the imports it overlaps, as pool_lookup's plan grows a synchronous import, and sent to the background thread too; once it is
// in (bg_drain), the imports it holds whole taken in, as pool_lookup's merge takes them in. Before, such a binding imported on
// the replay thread: a tour Hyrule Field <-> Market twice left 51 of them there, 588 ms, with the switch on. Nothing of Vulkan
// here: tests/import_grow_test.cpp.
#pragma once
#include <cstdint>
#include <vector>

namespace import_grow {

struct Import {
    uint64_t lo, hi;
    bool gpu_only;   // (Pool::gpu_only: the GPU wrote it past what is copied back, so those bytes are in its mirror alone)
    // (Pool::gpu_written: the GPU wrote it through a binding of its mirror. Copied back at the submission's end, or not at all
    // when the write-back was left out (wb_leave_out: large buffers the CPU never reads), so its mirror can be newer than guest
    // memory as gpu_only's is)
    bool gpu_written;
    // (its mirror is made (Pool::MIRROR_ON): the page table points shaders at the mirror, filled from the captures as submitted.
    // The drain takes it in only where it can make the new pool's mirror at once, in the recording's uploads, as a binding
    // makes one: at a binding (takes_in's may_mirror). Elsewhere the new pool would have none until a binding of it made one,
    // and the table would point at guest memory meanwhile, which the game's threads write for their next frames. One whose
    // mirror is only wanted has the table at guest memory already. No reason not to grow: the drain is what waits, and grow
    // does not ask it)
    bool mirrored = false;
    // (the GPU writes it in place in a submission not done yet (Pool::direct_write_value past mem_completed): the copy the
    // binding is served meanwhile reads guest memory when it is recorded, before that write lands, where the synchronous
    // path's binding reads the pool in queue order, after it. Noted by note_direct_write and a storage texel buffer's
    // gpu_buffer. RX_VK_FOLLOW_STORES' stores through the page table are noted nowhere: growth is off under it, async_grow_on)
    bool writing = false;
    // (the GPU writes it in place in this part (Pool::direct_write_epoch is mirror_epoch): no mirror is made of it, nor of a pool
    // that takes it in, until the next part (mirror_make's guard): one made now copies guest memory before that write lands)
    bool written_this_part = false;
    // (Pool::heat: the bytes bound from it lately, decayed. mirror_make keeps the last of the mirrors' budget for hot pools
    // (mirror_small_cap), so a pool grown over it is asked about with the heat of what it takes in)
    uint64_t heat = 0;
};

enum class Why { kGrown, kOff, kGpuOnly, kGpuWritten, kTooLarge, kWriting, kNoRoom, kHeld };
constexpr int kWhys = (int)Why::kHeld + 1;   // (the last: vk_memory.cpp counts each, st_bg_grow_refused)
struct Range {
    uint64_t lo, hi;
    Why why;
    bool over = false;   // (it overlaps an import: grown over it, or holding it whole as it is. Before growth: not sent)
};

/// The most a range grows to (pool_lookup's merge takes up to 1 GB): the background thread holds the import gate
/// (import_gate.h) for its whole import, and a replay import asking meanwhile waits for it
constexpr uint64_t kMost = 64ull << 20;

/// [lo, hi), the binding's chunks, grown over every import it overlaps until none reaches past it (overlapping(lo, hi): the imports
/// that overlap [lo, hi), as a std::vector<Import>). Not grown, and the binding left to the synchronous path as before: with
/// RX_VK_ASYNC_GROW=0 (on false); over an import the GPU wrote past what is copied back or through its mirror, or writes in place
/// now (the copy the binding is served meanwhile reads guest memory, which may not have those bytes yet, where the synchronous
/// path's pool inherits that mirror or reads in queue order); or past most. Over one with a mirror it grows: the copy served
/// is the range as submitted, as that mirror has it, and the drain takes it in only where the new pool's mirror is made at
/// once (takes_in). Grown to a range the driver refused not long ago (held(lo, hi): ImportHolds): kHeld, and the caller serves
/// the binding its copy and sends nothing (the background's import would be held at once; the synchronous path's narrow plan
/// is the same range, held, and its spanned plan holds it, most likely refused too). Else, not where the new pool's mirror
/// would not fit (fits(lo, hi, heat): mirror_fits, with the heat of the imports it grows over): kNoRoom, left to the
/// synchronous path as before growth. The drain would drop it, and the next binding there send it again, an import of up to
/// 64 MB in the driver each time (the cold review of BeanBot's L1 fix on #3412). With no import there: [lo, hi) as it is, sent
/// as before growth whatever its size or hold
template <class Overlapping, class Held, class Fits>
Range grow(uint64_t lo, uint64_t hi, bool on, uint64_t most, Overlapping overlapping, Held held, Fits fits) {
    bool over = false, mirrored = false;
    uint64_t heat = 0;   // (the last pass's: it overlaps every import the range holds)
    for (bool grew = true; grew;) {
        grew = false, mirrored = false, heat = 0;
        for (const Import& o : overlapping(lo, hi)) {
            over = true;
            if (!on) return {lo, hi, Why::kOff, over};
            if (o.gpu_only) return {lo, hi, Why::kGpuOnly, over};
            if (o.gpu_written) return {lo, hi, Why::kGpuWritten, over};
            if (o.writing) return {lo, hi, Why::kWriting, over};
            if (o.lo < lo) lo = o.lo, grew = true;
            if (o.hi > hi) hi = o.hi, grew = true;
            mirrored |= o.mirrored, heat += o.heat;
        }
        if (over && hi - lo > most) return {lo, hi, Why::kTooLarge, over};
    }
    // (held first: a held range is served its copy and nothing is sent, so the drain never sees it; left to the synchronous
    // path, the same range is held there too and the binding gets nothing)
    if (over && held(lo, hi)) return {lo, hi, Why::kHeld, over};
    if (mirrored && !fits(lo, hi, heat)) return {lo, hi, Why::kNoRoom, over};
    return {lo, hi, Why::kGrown, over};
}
/// (no mirror budget asked: every mirror fits)
template <class Overlapping, class Held>
Range grow(uint64_t lo, uint64_t hi, bool on, uint64_t most, Overlapping overlapping, Held held) {
    return grow(lo, hi, on, most, overlapping, held, [](uint64_t, uint64_t, uint64_t) { return true; });
}

enum class Take { kIn, kDrop, kLater };

/// An import the background made, [lo, hi), against the imports it overlaps when it is drained. kIn when it holds each whole
/// (they are taken in). kDrop, and it is dropped, the imports left as they are: one reaches past it (a chunk imported ahead that
/// an import made since covers in part, or one grown over an import that a synchronous one has grown further meanwhile), or one
/// changed since the range was sent as grow would refuse it: the GPU wrote it past its copy or through its mirror. kLater, kept
/// for a later drain, the imports left as they are: one has a mirror made and this drain cannot make the new pool's
/// (may_mirror false: not at a binding, in a recording), or one was written in place in this part (mirror_make's guard: the
/// new pool's mirror waits for the next part). Over a mirror whose new one would not fit (mirror_fits false: the budget, the
/// hot pools' share): kDrop, the pools and their mirrors left as they are. Taken in, the old mirrors would be retired and the
/// page table pointed at guest memory, which the game's threads write for their next frames, until a mirror was made. With
/// RX_VK_ASYNC_GROW=0 (on false) only an import at its own start is taken in, as before growth (a chunk imported ahead over a
/// smaller one there), and not one the GPU wrote either (before growth it was taken in all the same)
inline Take takes_in(uint64_t lo, uint64_t hi, const std::vector<Import>& overlapping, bool on, bool may_mirror,
                     bool mirror_fits = true) {
    bool mirrored = false, written_this_part = false;
    for (const Import& o : overlapping) {
        if (!on && o.lo != lo) return Take::kDrop;
        if (o.lo < lo || o.hi > hi || o.gpu_only || o.gpu_written) return Take::kDrop;
        mirrored |= o.mirrored, written_this_part |= o.written_this_part;
    }
    if (!mirrored) return Take::kIn;
    if (!may_mirror || written_this_part) return Take::kLater;
    return mirror_fits ? Take::kIn : Take::kDrop;
}

/// Whether an import under way, [x, end), is one a lookup of [lo, hi) (chunks [want_lo, want_hi)) waits for rather than import
/// again: the range's own, a chunk of it imported ahead (queued or not, as before growth: one grown from a chunk of the range
/// too), or one grown that holds it while that one is being made (started: one still queued may wait behind up to 15 others,
/// the lookup with pools_mu held all along; the lookup imports its own range instead, and the drain then takes it in or drops
/// the grown one). Chunked: only import_in_background grows, and only in chunks; by pool, the lookup finds its import by its
/// own start after the wait, which a grown one is not
inline bool waited_for(uint64_t x, uint64_t end, uint64_t lo, uint64_t hi, uint64_t want_lo, uint64_t want_hi, bool chunked,
                       bool started) {
    return x == lo || (chunked && x >= want_lo && x < want_hi) || (chunked && started && x <= lo && end >= hi);
}

}   // namespace import_grow
