// The lantern lights' grid on the GPU (docs/dev/reference/ray-tracing.md, Lantern lights): one storage buffer holding rt_light_grid.h's header, lights, table and index list,
// which shaders/rt_lights.glsl reads. Made the first time the passes ask, kept for the run.
#pragma once

#include "vk_rt.h"

namespace mkwvk::rt::lights {

/// The grid's buffer, current for this frame: what changed since the last call is written into `cmd` (outside a render pass), with a barrier after it. VK_NULL_HANDLE: the buffer
/// could not be made. The lights held are vk_rt_emitters.h's
VkBuffer grid(VkCommandBuffer cmd);

}   // namespace mkwvk::rt::lights
