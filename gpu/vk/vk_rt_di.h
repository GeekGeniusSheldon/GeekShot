// The lantern lights as direct light in the final picture (rt::kLanterns, vk_rt_di.cpp, docs/dev/reference/ray-tracing.md, Lantern lights): for every pixel of the scene the diffuse
// irradiance of the lanterns' lights (the light grid, vk_rt_emitters.h), each with one traced shadow ray, added to global illumination's added term, which the lit programs read
// (rt_gi_spirv.h) and multiply with the albedo. Three small hooks in vk_rt_gi.cpp call it: the image the added term needs, the pass, and the present.
#pragma once

#include "vk_rt.h"

namespace mkwvk::rt::di {

/// The row is on and global illumination with it (rt_di_policy.h active): the term has a way into the lit programs
bool wanted();
/// The pass wants global illumination's added image to exist even when its own strength is 0
inline bool wants_added() { return wanted(); }

/// What global illumination hands over after its upsample (vk_rt_gi.cpp compute): the frame's view and depth, and the image the lit programs read as the added term
struct Frame {
    const View* view = nullptr;
    VkImageView depth = VK_NULL_HANDLE;
    VkImage added_image = VK_NULL_HANDLE;
    VkImageView added_view = VK_NULL_HANDLE;
    bool gi_added = false;   // (global illumination wrote the added image this frame: the term is added to it; else the term alone)
};
/// The pass and its upsample, recorded into cmd outside a render pass (its descriptors disturbed by the caller's guard), after the upsample of global illumination. It ends with a
/// barrier: the lit draws sample the added image next. Called every frame global illumination runs: with the row off it only takes back what the row left in the added image
void inject(VkCommandBuffer cmd, const Frame& frame);

/// Once a frame, at the game's present: the status line comes every 600 frames (RX_VK_RT_LOG)
void present();

}  // namespace mkwvk::rt::di
