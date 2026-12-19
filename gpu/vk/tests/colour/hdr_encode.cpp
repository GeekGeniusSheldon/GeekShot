// The HDR10 pass (shaders/hdr_encode.comp): its headers made from it as it is, PQ and the highlight expansion, and the HDR
// contrast row's grade() and shoulder() as C++ in doubles: 100% changes nothing, the light rises from black and lands on the
// peak, eased, Native graded under its peak. And the HDR paths around it (Native told by the presented format, DLSS and
// FSR 4 made for HDR colour while the game presents PQ), read from their functions.
#include "check.h"
#include "mod_toml.h"
#include "source_text.h"
#include "gpu/vk/fsr4_models.h"
#include <algorithm>
#include <cmath>
bool fsr4_test_protect(void*, bool, uintptr_t*) { return false; }   // (fsr4_models.cpp's, for its SHA-256 alone)
namespace glsl {
static struct { double exposure = 1, contrast = 1; } pc;
using std::abs;
using std::max;
using std::min;
using std::pow;
#define float double
#include "cut/hdr_grade.inc"
#undef float
}
static double pq(double nits) {
    const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    const double l = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), m1);
    return std::pow((c1 + c2 * l) / (1 + c3 * l), m2);
}
static double pq_decode(double e) {
    const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    const double p = std::pow(std::clamp(e, 0.0, 1.0), 1 / m2);
    return 10000.0 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1 / m1);
}
static double nits(double y, double white, double peak, double knee = 0.6) {
    const double over = std::clamp((y - knee) / (1 - knee), 0.0, 1.0);
    return y * white * (1 + (peak / white - 1) * over * over);
}

TEST_CASE("PQ and the highlight expansion") {
    CHECK(std::fabs(pq(100) - 0.5081) < 0.001);
    CHECK(std::fabs(pq(1000) - 0.7518) < 0.001);
    CHECK(pq(0) < 1e-6);
    CHECK(std::fabs(nits(1.0, 200, 1000) - 1000) < 1e-6);
    CHECK(std::fabs(nits(0.5, 200, 1000) - 100) < 1e-6);
    CHECK(nits(0, 200, 1000) == 0);
    for (int a = 0; a < 100; a++) CHECK(nits(a / 100.0, 200, 1000) <= nits((a + 1) / 100.0, 200, 1000));
}

TEST_CASE("the contrast row's grading") {
    using glsl::grade, glsl::shoulder, glsl::pc;
    const std::string decl = mod_setting(read_repo_file("game/mods/hdr/mod.toml"), "hdr_contrast");
    CHECK(toml_line(decl, "type") == "\"slider\"");
    CHECK(toml_line(decl, "min") == "50");
    CHECK(toml_line(decl, "max") == "200");
    CHECK(toml_line(decl, "step") == "5");
    CHECK(toml_line(decl, "default") == "100");
    CHECK(toml_line(decl, "unit") == "\"%\"");
    const auto curve = [&](const std::vector<double>& ys, double top) {
        std::vector<double> out;
        for (double y : ys) out.push_back(shoulder(grade(y), grade(top), top));
        return out;
    };
    for (auto [white, peak] : {std::pair{200.0, 1000.0}, {230, 800}, {80, 400}, {400, 400}, {80, 4000}, {400, 4000}}) {
        const double top = peak / white;
        std::vector<double> expanded, native;
        for (int i = 0; i <= 2000; i++) expanded.push_back(nits(i / 2000.0, white, peak) / white), native.push_back(pq_decode(i / 2000.0) / white);
        for (int percent = 50; percent <= 200; percent += 5) {
            CAPTURE(white);
            CAPTURE(peak);
            CAPTURE(percent);
            pc.contrast = percent / 100.0;
            const std::vector<double> out = curve(expanded, top), game = curve(native, top);
            bool same = true, rises = out[0] == 0.0, game_rises = game[0] == 0.0, under = true;
            int flat = 0;
            for (size_t i = 0; i < out.size(); i++) {
                same &= std::fabs(out[i] - expanded[i]) <= 1e-9 * std::max(1.0, expanded[i]);
                same &= std::fabs(game[i] - native[i]) <= 1e-9 * std::max(1.0, native[i]);
                if (i) rises &= out[i] >= out[i - 1] - 1e-12, game_rises &= game[i] > game[i - 1];
                flat += out[i] >= 0.999 * top;
                under &= native[i] > top || game[i] <= top * (1 + 1e-12);
            }
            if (percent == 100) CHECK(same);
            CHECK(rises);
            CHECK(std::fabs(out.back() - top) <= 1e-9 * top);
            CHECK(*std::max_element(out.begin(), out.end()) <= top * (1 + 1e-12));
            CHECK(flat <= 0.03 * out.size());   // (eased into the peak, not cut flat)
            const double m = grade(top);
            CHECK(shoulder(m * 1.5, m, top) > shoulder(m, m, top));
            CHECK(shoulder(m, m, top) >= top * (1 - 1e-9));
            CHECK(game_rises);
            CHECK(std::fabs(shoulder(grade(top), grade(top), top) - top) <= 1e-9 * top);
            CHECK(under);
        }
        // (continuous with 100%: at 95% and 105% the paper white and 0.9 of the peak move by less than a fifth)
        const auto at = [&](double percent) {
            pc.contrast = percent / 100;
            return std::vector<double>{shoulder(grade(1.0), grade(top), top), shoulder(grade(0.9 * top), grade(top), top)};
        };
        const std::vector<double> base = at(100);
        for (double p : {95.0, 105.0})
            for (int i = 0; i < 2; i++) CHECK(std::fabs(at(p)[i] / base[i] - 1) < 0.2);
    }
}
