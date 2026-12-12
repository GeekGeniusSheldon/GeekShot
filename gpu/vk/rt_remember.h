// The ray tracing scene's rule for a kept model the game no longer draws (vk_rt_scene.cpp): the scene keeps the static models
// the camera drew and now does not, since out of its view they still cast. But one whose place is in the camera's view and
// that the game has not drawn for kUnseen frames is no longer drawn there by the game, and is let go. Kokiri Forest's houses
// and shop are rooms of the forest's own map, entered with no loading screen and no camera jump: the forest's models stayed
// in the top level inside them, and every ray crossed them. Nothing of Vulkan here, so that gpu/vk/tests/rt/rt_kept.cpp can
// build and run it without the game.
#pragma once

#include <cmath>
#include <cstdint>

namespace mkwvk::rt {

constexpr uint32_t kUnseen = 30;   // (frames a kept model in the camera's view goes undrawn before it goes)

/// Whether a place is in the camera's view: clip = vp * (place, 1) (row major) in front of the camera and inside `margin` of
/// the screen's half-sizes (a model at the edge, which may be out of the picture, is not judged)
inline bool in_view(const float vp[16], const float p[3], float margin = 0.9f) {
    float c[4];
    for (int r = 0; r < 4; r++) c[r] = vp[r * 4] * p[0] + vp[r * 4 + 1] * p[1] + vp[r * 4 + 2] * p[2] + vp[r * 4 + 3];
    return c[3] > 0.1f && std::fabs(c[0]) <= margin * c[3] && std::fabs(c[1]) <= margin * c[3];
}


}  // namespace mkwvk::rt
