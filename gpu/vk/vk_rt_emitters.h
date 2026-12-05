// The lantern lights (docs/dev/reference/ray-tracing.md, Lantern lights): lights of our own for the glowing bulbs the game draws (an unlit ball it blends into the scene; rt_emitters_policy.h
// has the rule and the numbers). They are held in a world grid (rt_light_grid.h) that vk_rt_lights.cpp uploads and vk_rt_di.cpp reads. All of it runs on the replay thread, with the draws.
// Behind the Ray-traced lantern lights row (rt::kLanterns); off, the hooks cost one load (wanted).
#pragma once

#include <vector>

#include "rt_emitters_policy.h"
#include "vk_rt.h"
#include "vk_shader.h"

namespace mkwvk::rt::emitters {

/// The row is on (rt::kLanterns): the draws are looked at
inline bool wanted() { return (mode() & kLanterns) != 0; }

/// A draw into the scene's colour (vk_rt_scene.cpp scene_note_draw, before it is recorded): a light when it is a bulb. Called with the row on only
void draw(const NvnState& s, const Program& p, const DrawArgs& d);

/// The scene's camera at `frame` (vk_rt_scene.cpp scene_tlas): another area (the camera jumped, or frames passed with no scene) lets every light go
void camera(const float eye[3], uint64_t frame);

/// The frame's light grid for the passes (vk_rt_lights.cpp uploads it): the lights with their fades and the gain, and the grid they are entered in. `io` says what the caller has (the
/// versions) and is given what changed: the lights' region when their colours or numbers did, the header, table and index list when the grid was rebuilt. Updated once a frame
struct GridFrame {
    uint64_t lights_version = 0, grid_version = 0;   // (in: the caller's; out: the current)
    bool lights_changed = false, grid_changed = false;
    uint32_t count = 0;                               // (the lights in the region)
    std::vector<uint32_t> head, lights, table, indices;
};
void grid_frame(GridFrame& io);
/// The grid buffer's size in bytes (the header, the lights' region, the largest table and index list)
uint64_t grid_bytes();
/// How many lights are in the light grid the passes read
uint32_t in_grid();

}   // namespace mkwvk::rt::emitters
