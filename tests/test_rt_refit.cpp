// When the ray tracing scene refits a skinned bottom level instead of building it again (gpu/vk/rt_refit.h), on invented
// cases. tests/test_rt_refit.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_refit.h"

#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace refit = mkwvk::rt::refit;

int main() {
    const refit::Shape shape{1200, 799, 0x10000, 1};
    const refit::Held held{true, true, shape, 100};
    CHECK("the same triangles, the frame after", refit::may_update(held, shape, false, false, 101));
    CHECK("the last frame before a full build", refit::may_update(held, shape, false, false, 100 + refit::kFullEvery - 1));
    CHECK("a full build every kFullEvery frames", !refit::may_update(held, shape, false, false, 100 + refit::kFullEvery));
    CHECK("switched off", !refit::may_update(held, shape, false, false, 101, false));
    CHECK("never built", !refit::may_update({false, true, shape, 100}, shape, false, false, 101));
    CHECK("built without ALLOW_UPDATE", !refit::may_update({true, false, shape, 100}, shape, false, false, 101));
    CHECK("its indices written since", !refit::may_update(held, shape, true, false, 101));
    CHECK("a micromap over it", !refit::may_update(held, shape, false, true, 101));
    refit::Shape other = shape;
    other.prims = 1199;
    CHECK("another count of triangles", !refit::may_update(held, other, false, false, 101));
    other = shape, other.max_vertex = 800;
    CHECK("another count of vertices", !refit::may_update(held, other, false, false, 101));
    other = shape, other.index = 0x20000;
    CHECK("another index stream", !refit::may_update(held, other, false, false, 101));
    other = shape, other.index_type = 2;
    CHECK("another index type", !refit::may_update(held, other, false, false, 101));
    CHECK("a frame before its full build (a counter gone back)", !refit::may_update(held, shape, false, false, 99));
    std::puts("ok");
    return 0;
}
