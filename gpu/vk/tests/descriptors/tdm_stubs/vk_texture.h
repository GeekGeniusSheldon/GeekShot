#pragma once
#include <cstdint>
namespace mkwvk {
struct Texture {
    uint32_t id = 0;
    bool gpu_written = false;
    bool depth = false;
    uint32_t levels = 1;
    uint32_t touched_epoch = 0;
};
} // namespace mkwvk
