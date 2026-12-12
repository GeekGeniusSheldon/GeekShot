// When the ray tracing scene refits a bottom level instead of building it again (vk_rt_scene.cpp scene_tlas): a skinned
// character's, built again every frame from its new pose, and a terrain patch's with no holes, built again when the camera's
// distance morphs its vertices. Their triangles are the same from frame to frame (the same index stream and vertex count),
// only the vertices move, so VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR keeps the tree and moves its boxes: the rays hit
// the same triangles, the tree's boxes are only looser where the pose stretched them. A full build every kFullEvery frames
// keeps that from growing. Nothing of Vulkan here, so that gpu/vk/tests/rt/rt_kept.cpp can build and run it without the game.
#pragma once

#include <cstdint>

namespace mkwvk::rt::refit {

/// Frames at most between a bottom level's full builds: refits in between
constexpr uint64_t kFullEvery = 16;

/// What a bottom level was last fully built from (the source an update must match)
struct Shape {
    uint32_t prims = 0;       // (triangles)
    uint32_t max_vertex = 0;  // (the build's maxVertex)
    uint64_t index = 0;       // (the index stream's device address)
    uint32_t index_type = 0;  // (VkIndexType)
    bool operator==(const Shape&) const = default;
};

/// What the bottom level holds now
struct Held {
    bool made = false;        // (it exists and its last build was recorded: b.as and b.built)
    bool updatable = false;   // (built with ALLOW_UPDATE and a full build since it was made)
    Shape shape;              // (its last full build's)
    uint64_t full_at = 0;     // (the frame of that build)
};

/// Whether this frame's build of it may be an update. indices_written: the index stream's memory written since the full
/// build (its triangles may be others now: an update keeps the old ones' tree, and a triangle must stay active or inactive
/// as it was). cut: an opacity micromap over it, built again with it (left to full builds)
inline bool may_update(const Held& h, const Shape& now, bool indices_written, bool cut, uint64_t frame, bool on = true) {
    return on && h.made && h.updatable && !cut && !indices_written && h.shape == now && frame >= h.full_at &&
           frame - h.full_at < kFullEvery;
}

}  // namespace mkwvk::rt::refit
