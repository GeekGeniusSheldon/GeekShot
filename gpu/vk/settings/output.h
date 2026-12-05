// The picture the run draws and the 3D's size at a share of it (gpu/vk/settings/output.cpp). The Output resolution's
// sizes and the Aspect ratio's shapes are the game's (game/crates/api/src/services/output.rs).
#pragma once

#include <cstdint>

namespace mkwvk {
struct Out {
    uint32_t w, h;
};

// (the picture the run shows: the host's, the Handheld profile's 1536x864; and the 3D's size at a share of it, in its
// twelfths)
Out shown_output();
int twelfths(float scale);
void game_size(float scale, uint32_t& w, uint32_t& h);
bool render_size_of(int v, uint32_t& w, uint32_t& h);   // (Render resolution value v's 3D size now: false at Auto)
} // namespace mkwvk
