// coat_view.h: the coat's block puts a pixel where the camera that drew it has it (a turned, moved, jittered one), and refuses a view that
// is not that picture's; the noise tiles, and its slope is its own.
#include "std_all.h"

#include "coat_view.h"

namespace {
/// A scene block for an eye at `at`, turned by `yaw` and `pitch`, w x h, with the jitter in the projection
void scene(float (&c)[coat_view::kSceneWords], const float (&at)[3], float yaw, float pitch, uint32_t w, uint32_t h) {
    std::fill(std::begin(c), std::end(c), 0.0f);
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const float rows[3][3] = {{cy, 0, -sy}, {sy * sp, cp, cy * sp}, {sy * cp, -sp, cy * cp}};
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < 3; i++) c[r * 4 + i] = rows[r][i], c[r * 4 + 3] -= rows[r][i] * at[i];
    }
    float* p = c + 0x70 / 4;
    p[0] = 1.3f, p[5] = 1.3f * static_cast<float>(w) / static_cast<float>(h), p[2] = 0.0007f, p[6] = -0.0011f, p[14] = -1.0f;
    c[0x120 / 4] = static_cast<float>(w), c[0x124 / 4] = static_cast<float>(h);
}
}   // namespace

TEST_CASE("a pixel's place is the camera's") {
    float c[coat_view::kSceneWords];
    const float eye[3] = {120.5f, 33.0f, -87.25f}, corner[3] = {64.0f, 32.0f, -160.0f}, white[3] = {1, 1, 1};
    scene(c, eye, 0.7f, -0.3f, 1920, 1080);
    coat_spirv::Block b;
    REQUIRE(coat_view::block_of(c, 1920, 1080, corner, 128.0f, 0.5f, white, b));
    CHECK(b.across[3] == 1.0f / 128.0f);
    CHECK(b.corner[3] == 0.5f);
    for (const auto& p : std::vector<std::array<float, 3>>{{100, 30, -110}, {118, 31, -95}, {90, 40, -140}}) {
        // (the point through the game's own matrices to its pixel and its 1 / w ...)
        float v[3];
        for (int r = 0; r < 3; r++) v[r] = c[r * 4] * p[0] + c[r * 4 + 1] * p[1] + c[r * 4 + 2] * p[2] + c[r * 4 + 3];
        const float* proj = c + 0x70 / 4;
        const float w = -v[2];
        REQUIRE(w > 0);
        const float x = ((proj[0] * v[0] + proj[2] * v[2]) / w * 0.5f + 0.5f) * 1920, y = (0.5f - (proj[5] * v[1] + proj[6] * v[2]) / w * 0.5f) * 1080;
        // (... and back by the shader's sum)
        for (int i = 0; i < 3; i++)
            CHECK((b.corner[i] + b.across[i] * x + b.down[i] * y) * w + b.eye[i] == doctest::Approx(p[i] - corner[i]).epsilon(0.001));
    }
}

TEST_CASE("another picture's camera is refused") {
    float c[coat_view::kSceneWords];
    const float eye[3] = {0, 1, 0}, corner[3] = {}, white[3] = {1, 1, 1};
    coat_spirv::Block b{};
    scene(c, eye, 0, 0, 1920, 1080);
    CHECK_FALSE(coat_view::block_of(c, 1280, 720, corner, 128.0f, 1.0f, white, b));
    c[0x70 / 4 + 14] = 0, c[0x70 / 4 + 15] = 1;   // (an orthographic one)
    CHECK_FALSE(coat_view::block_of(c, 1920, 1080, corner, 128.0f, 1.0f, white, b));
    scene(c, eye, 0, 0, 1920, 1080);
    c[3] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(coat_view::block_of(c, 1920, 1080, corner, 128.0f, 1.0f, white, b));
    CHECK(b.corner[3] == 0.0f);
}

TEST_CASE("a block's slot is written again once the GPU is done with it") {
    uint64_t used[4] = {};
    CHECK(coat_view::free_slot(used, 4, 0, 0) == 1);   // (never read)
    CHECK(coat_view::free_slot(used, 4, 3, 0) == 0);
    used[1] = 7, used[2] = 6;
    CHECK(coat_view::free_slot(used, 4, 0, 5) == 3);   // (both on their way: passed over)
    CHECK(coat_view::free_slot(used, 4, 0, 6) == 2);
    CHECK(coat_view::free_slot(used, 4, 0, 7) == 1);
    used[0] = used[3] = UINT64_MAX;
    CHECK(coat_view::free_slot(used, 4, 2, 5) == 4);   // (none: the caller's draw takes no coat)
    CHECK(coat_view::free_slot(used, 4, 2, 6) == 2);   // (the last one itself, once done)
}

TEST_CASE("the noise tiles, with its slope and its mips") {
    const auto t = coat_view::noise(128, 8);   // (the size vk_coat.cpp makes)
    size_t texels = 0;
    for (uint32_t s = 128; s; s /= 2) texels += static_cast<size_t>(s) * s;
    REQUIRE(t.size() == texels * 4);
    const auto at = [&](uint32_t x, uint32_t y, int c) { return static_cast<int>(t[((y % 128) * 128 + x % 128) * 4 + c]); };
    int most = 0, low = 255, high = 0;
    for (uint32_t y = 0; y < 128; y++)
        for (uint32_t x = 0; x < 128; x++) {
            most = std::max({most, std::abs(at(x + 1, y, 0) - at(x, y, 0)), std::abs(at(x, y + 1, 0) - at(x, y, 0))});
            low = std::min(low, at(x, y, 0)), high = std::max(high, at(x, y, 0));
            const int step = at(x + 1, y, 0) - at(x + 127, y, 0), slope = at(x, y, 1) - 128;
            if (std::abs(step) > 30 && std::abs(slope) > 10) CHECK((step > 0) == (slope > 0));
        }
    CHECK(most < 60);   // (no seam at the edge)
    CHECK(low < 40);
    CHECK(high > 215);
    CHECK(std::abs(static_cast<int>(t[t.size() - 4]) - 128) < 40);   // (the last mip: the mean)
}
