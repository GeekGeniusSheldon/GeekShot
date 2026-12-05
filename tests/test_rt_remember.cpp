// The ray tracing scene's rule for a kept model the game no longer draws (gpu/vk/rt_remember.h), run on an invented camera.
// tests/test_rt_remember.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_remember.h"

#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace rt = mkwvk::rt;

int main() {
    // (a camera at the origin looking down -z, row major: clip x = x, clip y = y, clip w = -z)
    const float vp[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -1, 0};
    const float ahead[3] = {0, 0, -10}, behind[3] = {0, 0, 10}, left[3] = {-20, 0, -10}, edge[3] = {-9.5f, 0, -10};
    const float inside[3] = {-8.5f, 0, -10}, close_up[3] = {0, 0, -0.05f}, high[3] = {0, 9.5f, -10};
    CHECK("straight ahead", rt::in_view(vp, ahead));
    CHECK("behind the camera", !rt::in_view(vp, behind));
    CHECK("off to the left", !rt::in_view(vp, left));
    CHECK("at the screen's edge: not judged", !rt::in_view(vp, edge));
    CHECK("inside the margin", rt::in_view(vp, inside));
    CHECK("at the edge with the whole screen as margin", rt::in_view(vp, edge, 1.0f));
    CHECK("too near the camera's plane", !rt::in_view(vp, close_up));
    CHECK("above the margin", !rt::in_view(vp, high));

    CHECK("the default is 30 frames", rt::kUnseen == 30);
    std::puts("ok");
    return 0;
}
