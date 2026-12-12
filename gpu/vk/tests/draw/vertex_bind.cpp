// A draw's vertex streams (draw_key.h, which vk_draw.cpp includes): one bound earlier is not looked up again until its
// pool's buffer can change, and only the bindings that changed are bound, not all 16 (1.1 % of the Steam Deck's replay
// thread). Instance divisors over 1 only with vertexAttributeInstanceRateDivisor, clamped to maxVertexAttribDivisor.
#include "check.h"
#include "draw_key.h"
#include <algorithm>
using namespace mkwvk;

TEST_CASE("vertex_bind_reuse: the same stream while the pools' generation holds") {
    CHECK(vertex_bind_reuse(0x1000, 64, 3, 0x1000, 64, 3, 1));
    CHECK(!vertex_bind_reuse(0x1000, 64, 4, 0x1000, 64, 3, 1));
    CHECK(!vertex_bind_reuse(0x1000, 32, 3, 0x1000, 64, 3, 1));
    CHECK(!vertex_bind_reuse(0x2000, 64, 3, 0x1000, 64, 3, 1));
    CHECK(!vertex_bind_reuse(0x1000, 64, 3, 0x1000, 64, 3, 0));
    CHECK(!vertex_bind_reuse(0, 64, 3, 0, 64, 3, 1));
}

TEST_CASE("vertex_bind_range: the bindings that differ from the command buffer's") {
    VkBuffer b[16], lb[16];
    VkDeviceSize o[16], z[16], s[16], lo[16], lz[16], ls[16];
    for (int i = 0; i < 16; i++) b[i] = lb[i] = (VkBuffer)(uintptr_t)(100 + i), o[i] = lo[i] = 8 * i, z[i] = lz[i] = 65536, s[i] = ls[i] = 12;
    uint32_t first = 99, count = 99;
    const auto range = [&](bool valid, uint32_t f, uint32_t n) {
        vertex_bind_range(b, o, z, s, lb, lo, lz, ls, valid, &first, &count);
        CHECK(count == n);
        if (n) CHECK(first == f);
    };
    range(false, 0, 16);   // (nothing bound yet)
    range(true, 0, 0);
    b[3] = (VkBuffer)7;
    range(true, 3, 1);
    o[9] = 4096;
    range(true, 3, 7);
    b[3] = lb[3], o[9] = lo[9], s[0] = 16;
    range(true, 0, 1);
    s[0] = ls[0], z[15] = 1;
    range(true, 15, 1);
    b[0] = (VkBuffer)1;
    range(true, 0, 16);
}
