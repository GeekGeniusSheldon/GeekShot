// (longshot) A mod's coat over whatever faces the sky (snow; game/game.h's game_coat, gfx.coat on the game side), in the game's own lit
// programs: which draws take it, the variant's patch (coat_spirv.h; the variants themselves are vk_rt_lit.cpp's), and what a variant
// reads, a descriptor set of its own: the frame's block, the shelter map and a small noise. Nothing is asked of a draw while no mod
// has a coat on: wanted() is one relaxed load. The rules: docs/dev/reference/architecture.md#the-coat
#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "vk_internal.h"

namespace mkwvk {
struct NvnState;
struct Program;

namespace coat {

extern std::atomic<bool> on;   // (a coat is asked for, its amount above 0, RX_VK_COAT not 0, and this device can)
inline bool wanted() { return on.load(std::memory_order_relaxed); }

/// Once a present (vk_replay.cpp do_present, beside program_hooks_poll), on the thread that presents: the game side's coat taken
void poll();
/// Whether this draw takes the coat (asked only while wanted()): opaque, or another layer of a surface already there (blended, its depth
/// test EQUAL), into a target of the scene's kind and size, its vertices not skinned (Link, the characters)
bool takes(const NvnState& s, int colours, VkFormat format, uint32_t width, uint32_t height);
/// The coat into a fragment module (coat_spirv.h), before any other patch; patched_set then gives its set the number it has after
/// theirs. False: left as it was, and the device has no such set. Any thread
bool patch_fragment(std::vector<uint32_t>& spirv, bool plant);
bool patched_set(std::vector<uint32_t>& spirv, uint32_t set);
/// The set's layout, made once (null: it could not be)
VkDescriptorSetLayout set_layout();
/// Whether a variant with it can be drawn: what its set names is uploaded (before_draw). Until then the draw goes without
bool drawable();
/// Before a draw that takes the coat is recorded, with a variant or without (the pass may be open: ended here when something is recorded): the noise
/// uploaded the first time, a new shelter map when there is one
void before_draw(VkCommandBuffer cmd);
/// After the draw's own descriptors are bound: the coat's set, the block of the draw's camera at the program's fade (Program::coat_fade).
/// kept: the draw before was the same program's and what it bound still is
void bind_set(VkCommandBuffer cmd, const NvnState& s, const Program& p, uint32_t width, uint32_t height, bool kept);

}   // namespace coat
}   // namespace mkwvk
