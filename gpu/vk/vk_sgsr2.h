// (longshot) Snapdragon Game Super Resolution 2 (Qualcomm's temporal upscaler, 3-pass compute) as an engine of the
// temporal chain (vk_temporal.h): a much lighter upscaler than AMD FSR 3.1, on any GPU with push descriptors. Its passes
// are shaders/sgsr2_*.comp (BSD-3-Clause, shaders/sgsr2.LICENSE).
#pragma once

namespace mkwvk {

struct TemporalEngine;

/// Whether this device can run the passes (push descriptors; the images' formats, r32ui and rgba16f, are ones every
/// Vulkan device stores into). False before the device is made, and not kept
[[nodiscard]] bool sgsr2_supported();
/// The engine (the Upscaler row's value upscaler_rows.h SGSR2)
const TemporalEngine* sgsr2_engine();

} // namespace mkwvk
