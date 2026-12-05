// The lantern lights' grid on the GPU (vk_rt_lights.h). vk_rt_emitters.cpp holds the lights and builds the grid on the CPU when the set of lights changes; this writes what
// changed into one device buffer with vkCmdUpdateBuffer, 64 KB at a time (its most). The colours alone change most frames (the fades), the grid when a light comes or goes.
#include "vk_rt_lights.h"

#include <algorithm>

#include "rt_light_grid.h"
#include "vk_rt_emitters.h"
#include "vk_shader.h"
#include "vk_texture.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk::rt::lights {
namespace {

struct State {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    bool tried = false;
    emitters::GridFrame io;
};
State& st() {
    static State s;
    return s;
}

/// Words into a buffer by vkCmdUpdateBuffer, 64 KB at a time (its most)
void update_words(VkCommandBuffer cmd, VkBuffer buffer, uint64_t word_offset, const uint32_t* data, size_t words) {
    constexpr size_t kChunk = 16384;
    for (size_t at = 0; at < words; at += kChunk) vkCmdUpdateBuffer(cmd, buffer, (word_offset + at) * 4, std::min(kChunk, words - at) * 4, data + at);
}

}  // namespace

VkBuffer grid(VkCommandBuffer cmd) {
    State& S = st();
    if (!S.buffer) {
        if (S.tried) return VK_NULL_HANDLE;
        S.tried = true;
        if (!create_device_buffer(emitters::grid_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, S.buffer, S.memory)) {
            S.buffer = VK_NULL_HANDLE;
            logf("vk: rt lanterns: the light grid's buffer was not made: no lantern lights");
            return VK_NULL_HANDLE;
        }
        S.io = {};   // (a new buffer holds nothing: everything is written)
    }
    emitters::GridFrame& io = S.io;
    emitters::grid_frame(io);
    bool wrote = false;
    if (io.grid_changed && io.head.size() == 8) {
        update_words(cmd, S.buffer, 0, io.head.data(), 8);
        update_words(cmd, S.buffer, io.head[4], io.table.data(), io.table.size());
        update_words(cmd, S.buffer, io.head[5], io.indices.data(), io.indices.size());
        wrote = true;
    }
    if (io.lights_changed || io.grid_changed) {   // (a rebuilt grid has new numbers: the lights' words are made again with it)
        update_words(cmd, S.buffer, 8, io.lights.data(), std::min<size_t>(io.lights.size(), static_cast<size_t>(io.count) * rt_grid::kLightWords));
        wrote = true;
    }
    if (wrote) full_barrier(cmd, "barrier (rt lanterns: the grid)");
    return S.buffer;
}

}   // namespace mkwvk::rt::lights
