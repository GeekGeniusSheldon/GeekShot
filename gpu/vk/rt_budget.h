// The ray tracing scene's default memory budget for its bottom levels (vk_rt_scene.cpp, RX_VK_RT_BLAS_MB sets it): a share of the
// card's video memory. Castle Town's market wants about 1200 MB (15000 bottom levels) on a 16 GB card: under the old 768 MB the
// least recently used thousands were let go and rebuilt every few seconds, and shadow casters came and went; 3072 MB held them.
// An eighth of the video memory gives 2 GB on 16 GB and 1.5 GB on 12 GB, at most 4 GB; a card of 8 GB or less has no room to
// spare and keeps 768 MB. Nothing of Vulkan here, so that gpu/vk/tests/rt/rt_budget.cpp can build and run it without the game.
#pragma once

#include <algorithm>
#include <cstdint>

namespace mkwvk::rt {

/// The default budget in MB for a card with that much video memory in MB (0: not known, 768)
inline uint32_t default_blas_mb(uint64_t vram_mb) {
    return vram_mb <= 8192 ? 768u : static_cast<uint32_t>(std::clamp<uint64_t>(vram_mb / 8, 768, 4096));
}

}  // namespace mkwvk::rt
