// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) Whether ray tracing position fetch is used by default: not on AMD's Windows driver with the proprietary shader
// compiler, where the GI and reflection shaders' rayQueryGetIntersectionTriangleVertexPositionsEXT reads
// invalid memory and the device is lost (#3625). The shaders without it (off-screen hits lose their geometric normals) are used
// there; RX_VK_RT_FETCH=1 still forces it and =0 turns it off. Nothing of Vulkan here: gpu/vk/tests/rt/rt_fetch_rule.cpp.
#pragma once
#include <cstdint>
#include <cstring>

namespace rt_fetch_rule {

/// VK_DRIVER_ID_AMD_PROPRIETARY (kept as a number so this header needs no Vulkan; the policy test checks it against the enum)
constexpr uint32_t kDriverAmdProprietary = 1;

/// driver_id: VkPhysicalDeviceDriverProperties::driverID (VK_DRIVER_ID_AMD_PROPRIETARY is 1); driver_info: its driverInfo
/// (device_policy.h rt_fetch_default_off is this rule's answer, from the device's facts)
inline bool default_on(bool windows, uint32_t driver_id, const char* driver_info) {
    const bool amd_proprietary = driver_id == kDriverAmdProprietary;
    if (windows && amd_proprietary && driver_info && std::strstr(driver_info, "proprietary shader compiler")) return false;
    return true;
}

/// Whether the shaders and the bottom levels use position fetch. feature: the device has rayTracingPositionFetch and the
/// extension was asked for; env_set: RX_VK_RT_FETCH is set (to a number; the switch's other readers take every nonzero
/// value, a negative one included, as on); env: its value; default_off: the device policy's rt_fetch_default_off.
inline bool wanted(bool feature, bool env_set, int env, bool default_off) {
    if (!feature) return false;
    return env_set ? env != 0 : !default_off;
}

}  // namespace rt_fetch_rule
