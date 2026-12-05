// The lantern lights in the picture's rules (gpu/vk/rt_di_policy.h), run on invented values. tests/test_rt_di.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_di_policy.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace di = mkwvk::rt_di;

int main() {
    // the bit: it needs global illumination's
    CHECK("the bits", di::kBit == 32 && di::kGiBit == 4);
    CHECK("32 with 4 is on", di::active(32 | 4) && di::active(63) && di::active(36));
    CHECK("32 without 4 is not", !di::active(32) && !di::active(32 | 1 | 2 | 8) && !di::active(33));
    CHECK("no 32: not", !di::active(0) && !di::active(4) && !di::active(15));
    // the calibration: pi times the sum of rt_light_radiance (a lamp's colour at full attenuation straight on is a pixel of 1.0)
    CHECK("the scale is pi", std::fabs(di::kInjectScale - 3.14159265f) < 1e-6f);
    CHECK("a lamp's colour straight on at full attenuation: radiance = colour / pi, the term is the colour", std::fabs(di::injected(1.0f / 3.14159265f) - 1.0f) < 1e-6f);
    const float sums[] = {0.0f, 0.001f, 0.1f, 0.318309886f, 1.0f, 7.5f};
    for (float s : sums) {
        CHECK("linear in the sum (the gain's way in: it is in the lights' colours)", std::fabs(di::injected(2.0f * s) - 2.0f * di::injected(s)) < 1e-5f);
        CHECK("an albedo scales it, as the lit programs do", std::fabs(di::lit(0.25f, s) - 0.25f * di::injected(s)) <= 1e-6f * (1.0f + di::injected(s)));
    }
    // the size
    CHECK("half", di::kDiv == 2);
    CHECK("the pass's size is rounded up, as GI's half-size passes are", di::size_of(3840) == 1920 && di::size_of(1921) == 961 && di::size_of(1) == 1 && di::size_of(7, 1) == 7);
    CHECK("a texel's source stays inside the scene (the shader's t * div)", (di::size_of(1921) - 1) * 2 <= 1921 - 1 && (di::size_of(1920) - 1) * 2 <= 1920 - 1);
    // the rays: the lamp shadows' own rules
    CHECK("the numbers", di::kBias == 0.04f && di::kBiasView == 0.003f && di::kBiasRay == 0.01f && di::kBiasMax == 0.6f && di::kStop == 0.15f && di::kLength == 100.0f && di::kEmitterMargin == 0.1f);
    CHECK("a lantern's ray stops its radius and 0.1 m short of it", std::fabs(di::stop_of(0.15f) - 0.25f) < 1e-6f);
    CHECK("never less than the lamp shadows' stop", di::stop_of(0.0f) == di::kStop && std::fabs(di::stop_of(0.01f) - 0.15f) < 1e-6f);
    CHECK("the start grows with the distance from the camera and from the light, to a most", std::fabs(di::start_of(0, 0) - 0.04f) < 1e-6f && di::start_of(10, 0) > di::start_of(0, 0) && di::start_of(1000, 1000) == di::kBiasMax);
    CHECK("the end stops short, and is capped", std::fabs(di::end_of(5.0f, 0.25f) - 4.75f) < 1e-6f && di::end_of(500.0f, 0.25f) == di::kLength);
    CHECK("a light closer than its stop casts no ray", !(di::end_of(0.2f, di::stop_of(0.15f)) > di::start_of(1.0f, 0.2f)));
    // the mask: with micromaps or the bits, the cut classes stay; without, they go
    CHECK("the mask with cuts", di::ray_mask(true, false) == (0x01 | 0x02 | 0x04 | 0x10 | 0x80) && di::ray_mask(false, true) == di::ray_mask(true, false));
    CHECK("without cuts or bits the cut-outs and the foliage go", di::ray_mask(false, false) == (0x01 | 0x04 | 0x80) && (di::ray_mask(false, false) & (0x02 | 0x10 | 0x08)) == 0);
    // the status line
    const std::string on = di::status_line(3840, 2160, 4, di::Why::kNone, 590, 600);
    CHECK("the line starts as the log's", on.rfind("vk: rt di: half size (1920x1080), 4 lights in the grid; ", 0) == 0);
    CHECK("the line says the term was added", on.find("the term was added this frame") != std::string::npos && on.find("590 of 600 frames") != std::string::npos);
    const std::string off = di::status_line(2560, 1440, 0, di::Why::kNoLights, 0, 600);
    CHECK("and why not", off.find("was not added this frame (no lights in the grid)") != std::string::npos);
    const di::Why all[] = {di::Why::kNoGi, di::Why::kNoLights, di::Why::kNoDevice, di::Why::kNoPipe, di::Why::kNoTlas, di::Why::kNoGrid, di::Why::kNoImages, di::Why::kNoViews, di::Why::kNoBits};
    for (di::Why w : all) CHECK("every reason has words", di::why_text(w) != nullptr && *di::why_text(w) != 0);
    CHECK("none has no reason", di::why_text(di::Why::kNone) == nullptr);
    std::puts("ok");
    return 0;
}
