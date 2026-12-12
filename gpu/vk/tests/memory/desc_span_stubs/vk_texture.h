// (desc_span_fast check: the part of gpu/vk/vk_texture.h tex_desc_memo.h and the cut code use, without Vulkan)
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
}
