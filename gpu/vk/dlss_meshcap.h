// (longshot, #1449) The mesh capture: what the draw recording (vk_draw.cpp mesh_capture_after), the temporal chain
// (vk_temporal.cpp meshcap_motion) and the patched modules (mesh_capture_spirv.h) share about the arena, with no Vulkan in
// it, so the checks run it (gpu/vk/tests/dlss/meshcap.cpp).
//
// A mesh program whose corners move by its own rule each frame (the decorative short blades' wind and push, in their
// mesh stage) is drawn twice more after the game's draw, nothing rasterized, by a patched copy of it: run A with this
// frame's constant buffers c4 and c5, run B with the frame before's (copies of ours). Each run writes what every mesh
// workgroup made into a slot of the arena; run A's slots carry the workgroup's key (its task's number x 32 + its own), run
// B writes key -> its slot + 1 into the map. At the upscale every slot of run A is drawn with its corners as they are,
// and the same corners of run B's slot as where they were (shaders/dlss_meshcap.vert).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace dlss_meshcap {

/// The arena, in words: the upscale's draw arguments, run B's counter, the status line's counts, run A's counter, the
/// trash (where a workgroup with no slot writes), the map, run A's slots, run B's slots. The draw's instance count is not
/// run A's counter: a workgroup counts there whether a slot was left for it or not, so the counter can pass max_slots.
/// The count pass (shaders/dlss_meshcap_count.comp) writes the instance count as run A's counter held to max_slots
constexpr uint32_t kDrawArgs = 0, kInstances = kDrawArgs + 1, kCounterB = 4, kCounterA = 14, kTrash = 16, kTrashWords = 512,
                   kMap = kTrash + kTrashWords;
/// The status line's counts (shaders/dlss_meshcap_count.comp), after run B's counter: the slots, those with no partner,
/// those whose counts differ, those paired, their corners that moved under 1, 4 and 16 pixels and more between the runs,
/// and the largest move x 16
constexpr uint32_t kStats = 5, kStatWords = 9;
static_assert(kStats + kStatWords <= kCounterA && kCounterA < kTrash, "the counts, then run A's counter, before the trash");
static_assert(kCounterB > kDrawArgs + 3 && kCounterB < kStats, "run B's counter after the draw arguments");

/// The instance count the upscale draws: run A's slots, never more than the arena has
constexpr uint32_t instances(uint32_t counter_a, uint32_t max_slots) { return counter_a < max_slots ? counter_a : max_slots; }
constexpr uint32_t kCorners = 96, kHead = 4;
constexpr uint32_t kSlotWordsA = kHead + kCorners * 4 + kCorners;   // (the header, the corners, a word of indices a triangle)
constexpr uint32_t kSlotWordsB = kHead + kCorners * 4;
constexpr uint32_t kVerticesPerSlot = kCorners * 3;                 // (the upscale's vertices a slot: 96 triangles)
constexpr uint32_t kMeshPerTask = 32;

struct Layout {
    uint32_t max_tasks = 0, max_slots = 0;
    uint32_t map = kMap, slots_a = 0, slots_b = 0;
    uint64_t words = 0;
};
/// The arena for this many task workgroups and slots a run
constexpr Layout layout(uint32_t max_tasks, uint32_t max_slots) {
    Layout l;
    l.max_tasks = max_tasks, l.max_slots = max_slots;
    l.slots_a = kMap + max_tasks * kMeshPerTask;
    l.slots_b = l.slots_a + max_slots * kSlotWordsA;
    l.words = (uint64_t)l.slots_b + (uint64_t)max_slots * kSlotWordsB;
    return l;
}
constexpr Layout kLayout = layout(4096, 8192);
static_assert(kLayout.words * 4 < (64ull << 20), "the arena stays under 64 MB");
static_assert(kTrashWords >= kSlotWordsA, "a workgroup with no slot writes a whole slot's words into the trash");

/// A run's parameters (mesh_capture_spirv.h: set 1, binding 3; nine words in this order)
struct Params {
    uint32_t run = 0, max_slots = 0, max_tasks = 0, slots_at = 0, slot_words = 0, counter = 0, map_write = 0, map_at = 0,
             trash = 0;
};
static_assert(sizeof(Params) == 36, "nine words");
constexpr Params params(const Layout& l, bool b) {
    Params p;
    p.run = b ? 1 : 0, p.max_slots = l.max_slots, p.max_tasks = l.max_tasks;
    p.slots_at = b ? l.slots_b : l.slots_a, p.slot_words = b ? kSlotWordsB : kSlotWordsA;
    p.counter = b ? kCounterB : kCounterA, p.map_write = b ? 1 : 0, p.map_at = l.map, p.trash = kTrash;
    return p;
}

/// The upscale's push constants (shaders/dlss_meshcap.vert and .frag)
struct Push {
    float reproject[16]{};   // (this frame's jittered clip space to the frame before's without its jitter)
    uint64_t arena = 0;      // (its device address)
    uint32_t slots_a = 0, slots_b = 0, map = 0, tolerance = 0;
    uint32_t show = 0;
    float limit = 0;   // (the guard: a triangle with a corner that moved more pixels than this between the runs is not drawn)
};
static_assert(sizeof(Push) == 96, "dlss_meshcap.vert's push constants");

/// The counts' push constants (shaders/dlss_meshcap_count.comp)
struct CountPush {
    uint64_t arena = 0;
    uint32_t slots_a = 0, slots_b = 0, map = 0, max_slots = 0;
    float half_w = 0, half_h = 0, limit = 0;
    uint32_t pad = 0;
};
static_assert(sizeof(CountPush) == 40, "dlss_meshcap_count.comp's push constants");

/// The guard's limit (RX_VK_DLSS_MESHCAP_LIMIT, render pixels; unset or not a number over 0: kLimit). A blade's own move
/// in a frame is a pixel or two; a pairing of two different blades moves a corner further
constexpr float kLimit = 6.0f;
inline float limit_of(const char* text) {
    if (!text || !*text) return kLimit;
    char* end = nullptr;
    const float v = std::strtof(text, &end);
    return end && !*end && v > 0.0f && v < 1.0e6f ? v : kLimit;
}

/// RX_VK_DLSS_MESHCAP: the mesh programs captured, as key prefixes in hex with a comma between (as RX_VK_DLSS_CAPTURE);
/// 0 or -: none. Unset: the decorative short blades' depth pre-pass
constexpr const char* kDefault = "8a8304edb7bdf4bf";

/// What the program's mesh stage reads of its constant buffers c4 and c5, in bytes at most: the copies' room. The
/// default program's c4 is bound with 16,960 bytes (seen in the game, 2026-12-16): 16 KB cut its last 576, which then
/// read as zeros; 32 KB holds it, and stays far under every GPU's uniform range (the translator binds 64 KB ones)
constexpr uint32_t kCopyBytes = 0x8000;

/// The host copies of c4 and c5 and their two descriptor sets are a ring of this many frames, as the chain's other host
/// rings (vk_temporal.cpp uploads[6]: what a frame wrote stays as it is for a few frames, as later() frees after more
/// than four). A frame's copy is read by its own run A and by the next frame's run B, and the CPU can record frames
/// before the GPU has run the ones before: a ring of three let a copy and its sets be written again while a frame that
/// reads them was still to run
constexpr uint32_t kRing = 6;
/// A frame's slot of the ring, and the frame before's
constexpr uint32_t ring_of(uint64_t frame) { return (uint32_t)(frame % kRing); }
constexpr uint32_t ring_before(uint64_t frame) { return (uint32_t)((frame + kRing - 1) % kRing); }

/// Whether this frame's runs can be drawn: run B took the constants of the frame just before (frame - 1), so the
/// engine's history must be that frame (history; last: the frame it is from). An upscale left out makes the history two
/// frames old, and run B's blades would be moved by one frame against the camera of the one before
constexpr bool history_fits(bool history, uint64_t last, uint64_t frame) { return history && last != 0 && last + 1 == frame; }

/// A program's capture runs only when its draw is one draw (no count buffer of several), its task count can be had, and
/// the frame before has copies of this program's c4 and c5
constexpr bool wanted(bool listed, bool fallback, bool one_draw, bool scene_depth) {
    return listed && !fallback && one_draw && scene_depth;
}

}   // namespace dlss_meshcap
