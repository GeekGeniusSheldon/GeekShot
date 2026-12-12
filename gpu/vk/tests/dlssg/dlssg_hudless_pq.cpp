// DLSS Frame Generation's HUD-less colour in Native HDR (shaders/fg_hudless_pq.comp, vk_framegen.cpp hudless_pq, #1075):
// under the HUD the copy is encoded as the HDR10 output encodes a linear picture (hdr_encode.comp, vk_paint.cpp hdr10_of):
// Rec. 709 to Rec. 2020 (BT.2087), 1 at the paper white, then ST 2084's PQ over 10000 nits. pq1, rec2020 and pq_encode are
// compiled as C++ over a GLSL shim and checked against the standards in doubles; their constants and matrix are
// hdr_encode.comp's and hdr10_of's digit for digit, and BT.2087's to 4 digits; main writes the HUD's pixels alone.
#include "std_all.h"
#include <initializer_list>
#include <regex>
#include "check.h"
#include "source_text.h"
struct vec3 {
    float r, g, b;
    vec3() : r(0), g(0), b(0) {}
    explicit vec3(float v) : r(v), g(v), b(v) {}
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
};
static vec3 operator*(vec3 a, float s) { return {a.r * s, a.g * s, a.b * s}; }
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static vec3 max(vec3 a, vec3 b) { return {std::fmax(a.r, b.r), std::fmax(a.g, b.g), std::fmax(a.b, b.b)}; }
using std::pow;   // (GLSL's pow of floats; a double literal makes it the double one, as the shader's constants are)
#include "cut/hudless_pq_pq1.inc"
#include "cut/hudless_pq_rec2020.inc"
#include "cut/hudless_pq_encode.inc"
// (hdr_encode.comp's to2020 as rows, filled by to2020() before a case uses it)
static double M[3][3];
static void need(bool ok, const char* what, double a, double b) { CHECK_MESSAGE(ok, what, " (", a, " against ", b, ")"); }
// (ST 2084's encode in doubles, its constants as the standard writes them)
static double st2084(double nits) {
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32,
                 c3 = 2392.0 / 4096 * 32, y = std::pow(std::fmin(nits, 10000.0) / 10000.0, m1);
    return std::pow((c1 + c2 * y) / (1 + c3 * y), m2);
}
// (the HDR10 encode in doubles, with hdr_encode.comp's to2020 (M, written in by the check): PQ of max(0, white * M c))
static double hdr10(const double c[3], double white, int row) {
    return st2084(std::fmax(0.0, white * (M[row][0] * c[0] + M[row][1] * c[1] + M[row][2] * c[2])));
}
static std::vector<double> numbers(const std::string& text) {
    std::vector<double> v;
    const std::regex num(R"(-?[0-9]+\.[0-9]+)");
    for (std::sregex_iterator m(text.begin(), text.end(), num), end; m != end; ++m) v.push_back(std::stod(m->str()));
    return v;
}
// (hdr_encode.comp's PQ constants m1, m2, c1, c2, c3 and its to2020 as rows: GLSL's mat3 is by columns)
static std::vector<double> pq_constants;
static bool to2020() {
    const std::string text = read_repo_file("gpu/vk/shaders/hdr_encode.comp");
    pq_constants.clear();
    for (const char* k : {"m1", "m2", "c1", "c2", "c3"}) {
        std::smatch m;
        if (!std::regex_search(text, m, std::regex(std::string(R"(\b)") + k + R"( = ([0-9.]+))"))) return false;
        pq_constants.push_back(std::stod(m[1]));
    }
    std::smatch m;
    if (!std::regex_search(text, m, std::regex(R"(to2020 = mat3\(([^)]*)\))"))) return false;
    const auto cols = numbers(m[1]);
    if (cols.size() != 9) return false;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) M[i][j] = cols[3 * j + i];
    return true;
}
TEST_CASE("pq1 is ST 2084, rec2020 is hdr_encode.comp's to2020, pq_encode is the HDR10 encode") {
    REQUIRE_MESSAGE(to2020(), "hdr_encode.comp: its PQ constants or its to2020 not found");
    for (const double nits : {0.0, 0.5, 100.0, 203.0, 1000.0, 10000.0})
        need(std::fabs(pq1((float)(nits / 10000.0)) - st2084(nits)) < 2e-5, "pq1 is not ST 2084", pq1((float)(nits / 10000)), st2084(nits));
    need(std::fabs(pq1(0.01f) - 0.50808) < 1e-4, "PQ of 100 nits is not 0.508", pq1(0.01f), 0.50808);
    for (int i = 1; i < 1000; i++) need(pq1(i / 1000.0f) > pq1((i - 1) / 1000.0f), "pq1 does not increase", i, 0);
    need(pq1(2.0f) == pq1(1.0f) && pq1(-1.0f) == pq1(0.0f), "pq1 is not clamped to 0..10000 nits", pq1(2.0f), pq1(1.0f));
    // (rec2020: M's rows, white stays white)
    const vec3 unit[3] = {vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1)};
    for (int col = 0; col < 3; col++) {
        const vec3 m = rec2020(unit[col]);
        need(std::fabs(m.r - M[0][col]) < 1e-7 && std::fabs(m.g - M[1][col]) < 1e-7 && std::fabs(m.b - M[2][col]) < 1e-7,
             "rec2020 is not hdr_encode.comp's to2020", m.r, M[0][col]);
    }
    const vec3 w = rec2020(vec3(1.0f));
    need(std::fabs(w.r - 1) < 1e-6f && std::fabs(w.g - 1) < 1e-6f && std::fabs(w.b - 1) < 1e-6f, "rec2020 of white is not white", w.r, 1);
    // (pq_encode: the HDR10 encode, to a tenth of a code of 1023, on colours in and past the picture's range, below 0 too)
    const double colours[][3] = {{1, 1, 1}, {0.05, 0.9, 0.1}, {0.8, 0.02, 0.01}, {0.1, 0.2, 0.95}, {3.0, 2.5, 0.4},
                                 {0.001, 0.0005, 0.002}, {-0.02, 0.3, 0.6}, {-0.5, 0.0, 0.0}, {12.0, 9.0, 7.0}};
    for (const float white : {80.0f, 203.0f, 400.0f, 500.0f})
        for (const auto& c : colours) {
            const vec3 e = pq_encode(vec3((float)c[0], (float)c[1], (float)c[2]), white);
            const float got[3] = {e.r, e.g, e.b};
            for (int row = 0; row < 3; row++)
                need(std::fabs(got[row] - hdr10(c, white, row)) < 0.1 / 1023, "pq_encode is not the HDR10 encode",
                     got[row], hdr10(c, white, row));
        }
    for (const float white : {80.0f, 400.0f}) {
        const vec3 e = pq_encode(vec3(1.0f), white);
        need(std::fabs(e.g - st2084(white)) < 2e-5, "the paper white is not PQ(white / 10000)", e.g, st2084(white));
    }
}
