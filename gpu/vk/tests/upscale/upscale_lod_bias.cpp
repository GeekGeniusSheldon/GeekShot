// The texture mip LOD bias for temporal upscalers (upscaler_rows.h upscale_lod_bias_for): log2(render / output) + offset
// (-1.0 by default, FSR 3.1 / FSR 4's rule) for DLSS, FSR and SGSR, full scale for the Native AA modes, XeSS's own rule.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/upscaler_rows.h"
#include <cmath>

namespace ur = mkwvk::upscaler_rows;
static float bias(int up, int share, float offset) { return ur::upscale_lod_bias_for(up, share, offset); }
static float expected(float r, float offset) { return std::fmin(0.0f, std::log2(r / 0.75f) + offset); }

TEST_CASE("DLSS, FSR 3.1, FSR 4 and SGSR: log2(render / output) + offset, never positive, monotonic") {
    for (int up : {ur::DLSS, ur::FSR3, ur::FSR4, ur::SGSR2}) {
        CAPTURE(up);
        for (int share : {3333, 5000, 5833, 6667, 7500, 9167, 10000}) {
            for (float offset : {-1.0f, -0.5f, 0.0f}) CHECK(bias(up, share, offset) == doctest::Approx(expected(share / 1e4f, offset)).epsilon(1e-3));
            CHECK(bias(up, share, 0.0f) <= 0.0f);
            CHECK(bias(up, share, -1.0f) < 0.0f);
        }
        CHECK(bias(up, 6667, -1.0f) == doctest::Approx(-1.1699f).epsilon(1e-3));
        CHECK(bias(up, 5000, -1.0f) == doctest::Approx(-1.5850f).epsilon(1e-3));
        CHECK(bias(up, 3333, -1.0f) == doctest::Approx(-2.1700f).epsilon(1e-3));
        CHECK(bias(up, 10000, -1.0f) == doctest::Approx(-0.5850f).epsilon(1e-3));
        // DRS Auto (share 0) and a negative share: 3/4
        CHECK(bias(up, 0, -1.0f) == doctest::Approx(-1.0f));
        CHECK(bias(up, 0, -0.5f) == doctest::Approx(-0.5f));
        CHECK(bias(up, 0, 0.0f) == 0.0f);
        CHECK(bias(up, -1, -1.0f) == doctest::Approx(-1.0f));
        const int shares[] = {3333, 5000, 6667, 7500, 10000};
        for (int i = 0; i + 1 < 5; i++) CHECK(bias(up, shares[i], -1.0f) < bias(up, shares[i + 1], -1.0f));
    }
}

TEST_CASE("Native AA at full scale; XeSS without the offset; Game and Off none") {
    for (int up : {ur::DLAA, ur::FSR4_AA})
        for (int share : {0, 6667}) {
            CHECK(bias(up, share, -1.0f) == doctest::Approx(expected(1.0f, -1.0f)));
            CHECK(bias(up, share, 0.0f) == 0.0f);
        }
    CHECK(bias(ur::XESS, 5000, -1.0f) == doctest::Approx(std::log2(5000.0f / 7500.0f)));
    CHECK(bias(ur::XESS, 0, -1.0f) == 0.0f);
    CHECK(bias(ur::XESS, 10000, -1.0f) == 0.0f);
    CHECK(bias(ur::XESS_AA, 0, -1.0f) == 0.0f);
    for (int up : {ur::GAME, ur::OFF})
        for (int share : {0, 5000, 6667}) CHECK(bias(up, share, -1.0f) == 0.0f);
}

TEST_CASE("the renderer's bias reads its switches and asks upscale_lod_bias_for") {
    src_has_all(repo_block("gpu/vk/vk_draw.cpp", "float upscale_lod_bias() {"),
                {"RX_VK_UPSCALE_LOD_BIAS", "RX_VK_DLSS_LOD_OFFSET",
                 "upscaler_rows::upscale_lod_bias_for(up, effective_resolution_scale(), offset)"});
}
