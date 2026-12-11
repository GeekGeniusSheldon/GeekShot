// (tests/test_gpu_clock_device.cpp) The renderer's settings as gpu/vk/vk_gpu_clock.cpp reads them, made up: the gpu_clock
// setting alone (0 Auto, 1 Off, 2 Peak, 3 Standard, 4 Adaptive)
#pragma once

#include <cstdint>

namespace mkwvk {
struct Settings {
    int32_t gpu_clock = 0;
};
const Settings& settings_start();
} // namespace mkwvk
