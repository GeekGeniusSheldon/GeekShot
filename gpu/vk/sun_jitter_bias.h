// (longshot) A slope bias on the sun's shadow maps while the temporal upscalers' camera jitter is on (vk_draw.cpp
// dynamic_state; RX_VK_SUN_JITTER_BIAS=0 turns it off). Plain code with no Vulkan calls: tests/draw/sun_jitter_bias.cpp.
//
// The game's sun shadow pass (590952439f58fc96, in the Market d8180bd8c6ecc77b) rebuilds each pixel's position from the
// scene's depth and moves it along a normal it rebuilds from the neighbouring depths, which keeps a surface from shadowing
// itself: the game gives the sun's maps no bias of their own. It knows nothing of the jitter, so its positions are off by up
// to a pixel's half, another way each frame; and where the rebuilt normal is far off (the castle's wall from Hyrule Field, a
// low sun along it) the move is too short to cover that, and the whole wall flickers between lit and shadowed. A slope of 2
// covers it at 960 lines; the jitter is half a pixel of the internal picture at most, so with half the lines it moves a
// position twice as far, and the slope follows (4 at 480 lines, 1.3 at 1440). Casters that read a texture (leaves
// and other cut-outs, thin and never the wall that shadows itself) are left as they are, so they lose no shadow; so is a map
// that has a bias of the game's or a mod's.
#pragma once

#include <cstdint>

namespace mkwvk::sun_jitter {

constexpr float kSlope = 2.0f, kSlopeLines = 960.0f;   // (the slope at that internal height)
constexpr float kSlopeMax = 6.0f;                      // (320 lines and fewer)
constexpr uint32_t kCharacterMapMax = 768;   // (square depth-only maps up to this side are the characters': game/mods/shadows)

/// Whether a draw's targets are a sun map: 16-bit depth alone, square, past the characters' maps. The format keeps the scene's
/// own depth pass out where that is square (a headset's 1080x1080): it is 32-bit float (as vk_rt_scene.cpp tells the two)
inline bool sun_map(int colors, bool depth16, uint32_t width, uint32_t height) {
    return colors == 0 && depth16 && width == height && width > kCharacterMapMax;
}

/// A sun map's draw as dynamic_state sees it
struct Draw {
    bool jittered = false;   // (a temporal upscaler's jitter is on the scene's camera)
    bool own_bias = false;   // (the game's polygon offset is on and not 0, or a mod's bias override matched it)
    bool cut_out = false;    // (its fragment stage reads a texture)
};

inline bool wanted(const Draw& d) { return d.jittered && !d.own_bias && !d.cut_out; }

/// The slope for a scene drawn lines high (its jitter is on: never 0)
inline float slope(uint32_t lines) {
    const float s = kSlope * kSlopeLines / (float)(lines ? lines : 1);
    return s < kSlopeMax ? s : kSlopeMax;
}

}  // namespace mkwvk::sun_jitter
