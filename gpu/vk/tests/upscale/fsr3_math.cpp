// AMD FSR 3.1's camera read from the scene's projection (gpu/vk/fsr3_math.h), and fsr3_prep.comp: dlss_prep.comp's push
// constants, its SPIR-V header made from it as it is now (when glslang is here).
#include "check.h"
#include "gpu/vk/dlss_math.h"
#include "gpu/vk/fsr3_math.h"

#include <cmath>
#include <regex>

namespace fm = mkwvk::fsr3_math;

static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol * std::max(1.0, std::fabs(b)); }

// a row-major perspective projection with NVN's -1..1 clip depth; ndc z = -p22 + p23 / v
static void perspective(float p[16], double fovy, double aspect, double n, double f, bool reversed) {
    for (int i = 0; i < 16; i++) p[i] = 0.0f;
    const double c = 1.0 / std::tan(fovy / 2), zn = reversed ? 1.0 : -1.0, zf = -zn;
    p[0] = (float)(c / aspect), p[5] = (float)c, p[14] = -1.0f;
    double p23, p22;
    if (std::isinf(f)) p22 = -zf, p23 = (zn + p22) * n;
    else p23 = (zn - zf) / (1.0 / n - 1.0 / f), p22 = p23 / n - zn;
    p[10] = (float)p22, p[11] = (float)p23;
}

static double stored(const float p[16], double v) { return ((-(double)p[10] + (double)p[11] / v) + 1.0) * 0.5; }
static const double fov = 2.0 * std::atan(0.41421356), aspect = 16.0 / 9.0;

TEST_CASE("a perspective projection is FSR's camera") {
    for (int reversed = 0; reversed < 2; reversed++)
        for (double far_plane : {20000.0, (double)INFINITY}) {
            CAPTURE(reversed);
            CAPTURE(far_plane);
            float p[16];
            perspective(p, fov, aspect, 1.0, far_plane, reversed != 0);
            fm::Camera c;
            REQUIRE(fm::camera_from_projection(p, c));
            CHECK(c.flip_depth == !reversed);
            CHECK(near(c.near_plane, 1.0, 1e-3));
            CHECK((std::isinf(far_plane) ? c.far_plane > 1e30f : near(c.far_plane, far_plane, 1e-2)));
            CHECK(near(c.fov_y, fov, 1e-5));
            CHECK(near(c.tan_half_fov_x, 0.41421356 * aspect, 1e-5));
            CHECK(near(c.device_to_view_depth[2], 0.41421356 * aspect, 1e-5));
            CHECK(near(c.device_to_view_depth[3], 0.41421356, 1e-5));
            for (double v : {1.0, 3.0, 50.0, 1000.0, 15000.0}) {
                if (v >= far_plane) continue;
                double d = stored(p, v);
                if (c.flip_depth) d = 1.0 - d;
                CHECK(near(fm::view_distance(c, (float)d), v, 2e-2));
            }
            CHECK(fm::view_distance(c, 0.0f) > 0.0f);
            CHECK(std::isfinite(fm::view_distance(c, 0.0f)));
            CHECK(near(fm::view_distance(c, 1.0f), 1.0, 1e-3));
        }
}

TEST_CASE("the projection's jitter, taken off, moves neither planes nor field of view") {
    float p[16], q[16];
    perspective(p, fov, aspect, 1.0, INFINITY, false);
    std::copy(p, p + 16, q);
    q[2] += 0.0004f, q[6] -= 0.0007f;
    const float clip[2] = {-q[2], -q[6]};
    mkwvk::dlss_math::unjitter(q, clip);
    fm::Camera a, b;
    REQUIRE((fm::camera_from_projection(p, a) && fm::camera_from_projection(q, b)));
    CHECK(near(a.near_plane, b.near_plane, 1e-6));
    CHECK(near(a.fov_y, b.fov_y, 1e-6));
    CHECK(std::fabs(q[2]) < 1e-9f);
    CHECK(std::fabs(q[6]) < 1e-9f);
    float px[2];
    mkwvk::dlss_math::jitter_to_pixels(clip, 1536, 864, px);
    CHECK(near(px[0], -0.0004 * 768, 1e-4));
    CHECK(near(px[1], -0.0007 * 432, 1e-4));
}

TEST_CASE("what is not a scene's projection") {
    float p[16], o[16];
    perspective(p, fov, aspect, 1.0, 20000.0, false);
    fm::Camera c;
    for (int k = 0; k < 3; k++) {
        CAPTURE(k);
        std::copy(p, p + 16, o);
        if (k == 0) o[14] = 0.0f, o[15] = 1.0f;   // orthographic
        if (k == 1) o[11] = 0.0f;                 // no depth range
        if (k == 2) o[5] = NAN;
        CHECK(!fm::camera_from_projection(o, c));
    }
}

static std::string squash(const std::string& t, const std::regex& re) {
    const std::string b = t.substr(t.find("uniform P {"), t.find("} pc;") - t.find("uniform P {"));
    return std::regex_replace(std::regex_replace(b, std::regex("//[^\n]*"), ""), re, " ");
}

TEST_CASE("fsr3_prep.comp: dlss_prep.comp's push constants, and its header made from it") {
    const std::regex ws("\\s+");
    CHECK(squash(read_repo_file("gpu/vk/shaders/fsr3_prep.comp"), ws) == squash(read_repo_file("gpu/vk/shaders/dlss_prep.comp"), ws));
    if (!*LS_GLSLANG) return;
    TempDir dir;
    const std::string out = dir / "fsr3_prep_comp_spv.h";
    REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 --vn FSR3_PREP_COMP_SPV -o \"" + out +
                        "\" \"" + repo_path("gpu/vk/shaders/fsr3_prep.comp") + "\" > \"" + dir / "log" + "\"") == 0);
    const std::regex w("0x[0-9a-f]{8}");
    auto words = [&](const std::string& t) {
        std::vector<std::string> v;
        for (auto it = std::sregex_iterator(t.begin(), t.end(), w); it != std::sregex_iterator(); ++it) v.push_back(it->str());
        return v;
    };
    CHECK(words(read_file(out)) == words(read_repo_file("gpu/vk/shaders/fsr3_prep_comp_spv.h")));
}
