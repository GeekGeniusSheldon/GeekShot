// The colour vision correction: the Insert menu palette's CPU copy (gpu/vk/colour_vision.h) by reference colours,
// luminance and gamut, and the Colour vision mod's effect (game/mods/colour-vision/effects/correct.glsl): the .glsl.spv
// the build compiles into gen/shaders is made from it as it is (glslang's -g source).
#include "check.h"
#include "gpu/vk/colour_vision.h"
#include "std_all.h"
#include <filesystem>
using mkwvk::colour_vision::correct_srgb;
using Pixel = std::array<float, 3>;
static float luminance(Pixel rgb) {
    for (auto& c : rgb) c = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
}

TEST_CASE("colour vision identities, reference colours, luminance and gamut") {
    const Pixel input{0.76f, 0.39f, 0.57f};
    // Independent reference: apply the full simulation error row to linear Rec.709 and redistribute
    // the lost signal along the respective luminance-neutral opponent axis, at strength 0.75.
    const Pixel expected[] = {{0.745760f, 0.355311f, 0.780403f},
                              {0.748959f, 0.363379f, 0.740211f},
                              {0.809244f, 0.352167f, 0.570000f}};
    for (int mode : {-1, 0, 4, 999}) CHECK(correct_srgb(input, mode) == input);
    for (int mode = 1; mode <= 3; ++mode) {
        CAPTURE(mode);
        const auto output = correct_srgb(input, mode);
        for (int channel = 0; channel < 3; ++channel)
            CHECK(std::abs(output[channel] - expected[mode - 1][channel]) < 2e-6f);
        for (float gray : {0.0f, 0.04f, 0.5f, 1.0f})
            for (float c : correct_srgb({gray, gray, gray}, mode)) CHECK(std::abs(c - gray) < 2e-6f);
        for (int r = 0; r <= 4; ++r)
            for (int g = 0; g <= 4; ++g)
                for (int b = 0; b <= 4; ++b) {
                    const Pixel sample{r / 4.0f, g / 4.0f, b / 4.0f};
                    const auto corrected = correct_srgb(sample, mode);
                    for (float c : corrected) CHECK((c >= 0.0f && c <= 1.0f));
                    CHECK(std::abs(luminance(sample) - luminance(corrected)) < 2e-6f);
                }
    }
}
