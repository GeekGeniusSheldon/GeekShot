// (longshot) The Sharpness row: AMD's RCAS over the upscaled 3D scene (shaders/sharpen.comp), right after whichever upscaler
// wrote it: before the mods' screen effects, ReShade, the HUD and frame generation, so none of them is sharpened and made
// frames carry it. Menus, movies and loading screens have no such picture and are never sharpened.
#pragma once

#include "vk_internal.h"

namespace mkwvk {

struct Texture;

/// Whether the row is above 0 (the dispatch path asks only this with it at 0)
bool sharpen_on();
/// Whether it also takes the scene's depth: the temporal chain keeps the scene's camera for it then (RX_VK_SHARPEN_DEPTH=0: no)
bool sharpen_depth_wanted();
/// The gameplay upscale's picture (level 0, B10G11R11 or RGBA16F), sharpened in place, outside a pass; in: the upscale's input.
/// True: it recorded commands (the pipelines and descriptors bound are not the caller's any more)
bool sharpen_run(VkCommandBuffer cmd, Texture* picture, const Texture* in);
/// Once a present: the copy let go after a while without a picture to sharpen, what was let go freed once the GPU is done
void sharpen_poll();

} // namespace mkwvk
