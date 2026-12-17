// The mesh fallback's draws in batches, their compute side by side (vk_draw.cpp, RX_VK_FALLBACK_OVERLAP). gpu/vk/tests/fallback/fallback_overlap.cpp
//
// (longshot) On a GPU without mesh shaders each task and mesh draw runs as compute that writes the draw's vertex records, then
// draws them (issue 640). The game's plants make many small ones: in Zora's River ~175 a frame, most of 2 task and ~7 mesh
// workgroups of 32 threads. One after another, behind the full barriers that order each draw's fills, task stage, mesh stage
// and draw, a GCN GPU of 36 compute units ran each alone and idled: 10.3 ms of a 24.3 ms frame on an RX 580 (RADV).
//
// Batched, up to 2^shift such draws in a row each take a slice of the one records area (its header, then the area's words >>
// shift), and their fills, task stages and mesh stages are recorded at the batch's end, each kind side by side behind one
// barrier, then the draws. The stages find their slice by the records address they are pushed and its size in the slice's
// header (emit_spirv.h MESH_FALLBACK_AREA_WORD: the area's words >> shift, over a record's words: emit_spirv_mesh.cpp
// FallbackFit), so a slice never writes past its end: records past it are left out, as past the whole area they always were.
// The slices are cut from the first area (MESH_FALLBACK_RECORD_WORDS), whatever the records area grew to. A draw takes a slice only when
// every record it may write is sure to fit (records_bound): one whose count the GPU makes (indirect) is drawn alone.
#pragma once
#include <cstdint>

namespace fallback_overlap {

// (the most slices: their payload buffers are a recording thread's each, ~6.5 MB with a task stage)
constexpr uint32_t kMaxShift = 4;
/// The task workgroups a batched draw may have: a batch's slots past the first have a payload for this many (the plants' draws
/// have 1 to 4; the full dispatch's 2048 would be ~6.5 MB a slot)
constexpr uint32_t kSlotTaskGroups = 64;

/// The shift for a batch of up to `draws` draws: the slices are the largest power of two not over it (2 to 16), 0 (none) under 2
inline uint32_t slice_shift(uint32_t draws) {
    uint32_t s = 0;
    while (s < kMaxShift && (2u << s) <= draws) s++;
    return s;
}

/// A slice's bytes: the header and the area's words >> shift. With a header of 8 words and an area a multiple of 64 words each
/// slice starts 16-byte aligned, as the records' vector accesses promise
inline uint64_t slice_bytes(uint32_t header_words, uint32_t area_words, uint32_t shift) {
    return (uint64_t)(header_words + (area_words >> shift)) * 4;
}

/// The records a slice holds of a program with record_words a record: as the stages count them, the slice's area over a record's
/// words ((area >> shift) / words, the same number as (area / words) >> shift)
inline uint64_t slice_fit(uint32_t area_words, uint32_t record_words, uint32_t shift) {
    return (uint64_t)(area_words / (record_words ? record_words : 1)) >> shift;
}

/// The most records a direct draw of `groups` workgroups writes: with a task stage each of a task workgroup's threads starts at
/// most one mesh workgroup; a mesh workgroup writes at most its primitives' corners (per_workgroup)
inline uint64_t records_bound(bool task, int32_t groups, uint32_t task_threads, uint32_t per_workgroup) {
    const uint64_t g = groups > 0 ? (uint64_t)groups : 0;
    const uint64_t workgroups = task ? g * (task_threads ? task_threads : 1) : g;
    return workgroups * per_workgroup;
}

/// Whether a draw takes a slice: direct, and every record it may write fits
inline bool fits_slice(bool indirect, bool task, int32_t groups, uint32_t task_threads, uint32_t per_workgroup,
                       uint32_t record_words, uint32_t area_words, uint32_t shift) {
    return !indirect && records_bound(task, groups, task_threads, per_workgroup) <= slice_fit(area_words, record_words, shift);
}

}   // namespace fallback_overlap
