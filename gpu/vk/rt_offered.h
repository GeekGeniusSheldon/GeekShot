// Whether the Graphics tab offers the Ray tracing rows (LS_CAP_RAY_TRACING, settings/caps.cpp): the device traces (the scene part
// enabled acceleration structures and ray queries, vk_rt.h scene_supported), and, from NVIDIA, it is an RTX card. NVIDIA's
// driver lists ray queries on its cards with no ray tracing cores too (the GTX 10 and 16 series, TITAN Xp and TITAN V, Quadro
// P and T, "NVIDIA T1000") and runs them in software: the rows would cost many times what they cost on an RTX card. Every
// NVIDIA card with the cores says RTX in its name ("NVIDIA GeForce RTX 3090", "Quadro RTX 5000", "NVIDIA RTX A4000",
// "NVIDIA RTX 6000 Ada Generation"), so a name without it is not offered the rows: a name the rule does not know is left
// out rather than offered at software speed. Pure:
// gpu/vk/tests/rt/rt_scene_rules.cpp. RX_VK_RT still turns the parts on there (vk_rt.h mode).
#pragma once

#include <cstdint>
#include <cstring>

namespace mkwvk {

inline bool rt_rows_offered(bool traces, uint32_t vendor, const char* device_name) {
    if (!traces) return false;
    constexpr uint32_t kNvidia = 0x10de;
    return vendor != kNvidia || !device_name || std::strstr(device_name, "RTX");
}

}   // namespace mkwvk
