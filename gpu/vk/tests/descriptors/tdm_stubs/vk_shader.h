#pragma once
#include <cstdint>
#include "vk_state.h"
namespace Shader {
struct TextureDescriptor {
    uint32_t handle_program = ~0U;
    uint32_t cbuf_index = 2;
    uint32_t cbuf_offset = 0;
    uint32_t size_shift = 2;
    bool has_secondary = false;
    uint32_t secondary_cbuf_index = 2;
    uint32_t secondary_cbuf_offset = 0;
    uint32_t shift_left = 0;
    uint32_t secondary_shift_left = 0;
    bool is_depth = false;
    uint32_t count = 1;
    bool shift_single_word = false;
};
} // namespace Shader
namespace mkwvk {
struct Stage {
    int nvn_stage = 0;
};
} // namespace mkwvk
