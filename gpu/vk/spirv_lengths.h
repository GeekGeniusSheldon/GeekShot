// (longshot) Whether SPIR-V reads a storage buffer's length (OpArrayLength): each program stage's note (vk_shader.h
// Stage::array_length), made where the program cache writes or reads its SPIR-V (vk_progcache.cpp), for MoltenVK's set_for_lengths
// (device_policy.h; vk_draw.cpp layout_pushes). Plain code over the words, no Vulkan, as fallback_size_policy.h's phis beside it.
// tests/test_set_for_lengths.py
#pragma once
#include <cstddef>
#include <cstdint>

namespace spirv_lengths {

/// 1 when the words have an OpArrayLength (opcode 68), 0 when they have none, and 1 too for words that do not walk as a module,
/// which nothing is pushed on the strength of
inline int8_t array_length(const uint32_t* words, size_t count) {
    if (count < 5 || words[0] != 0x07230203u) return 1;
    for (size_t at = 5; at < count;) {
        const uint32_t op = words[at] & 0xFFFFu, length = words[at] >> 16;
        if (length == 0 || length > count - at) return 1;
        if (op == 68u) return 1;   // (OpArrayLength)
        at += length;
    }
    return 0;
}

} // namespace spirv_lengths
