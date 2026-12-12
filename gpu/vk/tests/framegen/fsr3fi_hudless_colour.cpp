// fg_hud.comp hudless_colour as C++: the presented frame's own pixel, to the bit, where nothing was drawn over the picture
// (else FSR 3.1 showed every game frame again), and under the HUD the copy sRGB-encoded (native HDR: clamped). With
// glslang, fg_hud.comp compiles.
#include "check.h"
#include "std_all.h"
struct vec3 {
    float r = 0, g = 0, b = 0;
    vec3() = default;
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
    bool operator==(const vec3&) const = default;
};
static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static vec3 clamp(vec3 v, float lo, float hi) { return {clamp(v.r, lo, hi), clamp(v.g, lo, hi), clamp(v.b, lo, hi)}; }
using std::pow;
#include "cut/fg_hudless_colour.inc"
static double ref(double v) {   // IEC 61966-2-1
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

TEST_CASE("the frame's pixel where no HUD is, the encoded copy under it") {
    const float vals[] = {0.0f, 0.001f, 0.0031308f, 0.004f, 0.018f, 0.1f, 0.2140f, 0.5f, 0.7354f, 0.99f, 1.0f, 1.5f, 8.0f};
    for (float s : vals)
        for (float f : vals)
            for (int pq = 0; pq < 2; pq++) {
                const vec3 scene(s, s * 0.5f, s * 0.25f), shown(f, f * 0.75f, 1.0f - (f > 1 ? 1 : f));
                const vec3 out = hudless_colour(scene, scene, shown, pq != 0);
                CHECK(std::memcmp(&out, &shown, sizeof out) == 0);
                const vec3 hud = hudless_colour(scene, vec3(s + 0.25f, s, s), shown, pq != 0);
                const float in[3] = {scene.r, scene.g, scene.b}, got[3] = {hud.r, hud.g, hud.b};
                for (int c = 0; c < 3; c++) CHECK(std::fabs(got[c] - (pq ? clamp(in[c], 0.0f, 1.0f) : ref(in[c]))) <= 2e-6);
            }
    CHECK(std::fabs(srgb1(0.5f) - 0.735357f) < 1e-5);
    CHECK(std::fabs(srgb1(0.214041f) - 0.5f) < 1e-5);
    CHECK(std::fabs(srgb1(0.0031307f) - srgb1(0.0031309f)) < 1e-5);
    CHECK(srgb1(-1.0f) == 0.0f);
    CHECK(srgb1(4.0f) == 1.0f);
}

TEST_CASE("fg_hud.comp compiles") {
    if (!*LS_GLSLANG) return;
    TempDir dir;
    CHECK(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 -o \"" + dir / "o.spv" + "\" \"" +
                      repo_path("gpu/vk/shaders/fg_hud.comp") + "\" > \"" + dir / "log" + "\"") == 0);
}
