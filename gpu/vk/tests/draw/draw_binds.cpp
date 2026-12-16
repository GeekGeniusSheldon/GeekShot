// A draw does not bind vertex streams or an index buffer already on the command buffer: draw_key.h's vertex_set_same and
// index_bind_same (what vk_draw.cpp's draw runs) compared on made-up bindings, and, in draw's and bind_index's scope, the
// set looked for before the streams, forgotten across a mirror or a stream that did not bind, and by a new recording.
#include <cstdint>
#include "check.h"
#include "gpu/vk/draw_key.h"
using namespace mkwvk;

TEST_CASE("vertex_set_same and index_bind_same") {
    uint64_t addr[16]{}, size[16]{}, caddr[16]{}, csize[16]{};
    uint32_t stride[16]{}, cstride[16]{};
    addr[0] = 0x1000; size[0] = 64; stride[0] = 12;
    caddr[0] = 0x1000; csize[0] = 64; cstride[0] = 12;
    CHECK(vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    CHECK(!vertex_set_same(4, addr, size, stride, 3, caddr, csize, cstride, 1));
    CHECK(!vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 0));
    stride[0] = 16;
    CHECK(!vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    stride[0] = 12;
    caddr[2] = 0x2000;
    CHECK(!vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    caddr[2] = 0;
    size[0] = 0; csize[0] = 1;
    CHECK(vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    csize[0] = 0;
    CHECK(!vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    size[0] = 64; csize[0] = 64;
    addr[15] = 0x9999;
    CHECK(vertex_set_same(3, addr, size, stride, 3, caddr, csize, cstride, 1));
    addr[15] = 0;
    CHECK(index_bind_same(0x10, 32, 256, 1, 0x10, 32, 256, 1, 1));
    CHECK(!index_bind_same(0x10, 64, 256, 1, 0x10, 32, 256, 1, 1));
    CHECK(!index_bind_same(0x10, 32, 256, 2, 0x10, 32, 256, 1, 1));
    CHECK(!index_bind_same(0x20, 32, 256, 1, 0x10, 32, 256, 1, 1));
    CHECK(!index_bind_same(0x10, 32, 256, 1, 0x10, 32, 256, 1, 0));
    CHECK(!index_bind_same(0, 0, 256, 1, 0, 0, 256, 1, 1));
    CHECK(!index_bind_same(0x10, 32, 256, 1, 0x10, 32, 128, 1, 1));   // (another size: bound again)
}
