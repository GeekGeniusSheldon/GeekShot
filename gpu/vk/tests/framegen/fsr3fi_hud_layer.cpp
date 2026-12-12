// FSR 3.1 frame generation lays the HUD over its made frames by how see-through it is (#1565): fg_hud_layer.comp's hud_fit
// learns T from D1 - D0 = T * (S1 - S0), fg_hud_composite.comp's hud_over lays B + T * the made frame's own scene (no halo
// of the real frame's background); unknown T: the presented pixel. Both run as C++ over a HUD pixel through frames.
#include "check.h"
#include "glsl_vec3.h"
struct vec4 {
    float x = 0, y = 0, z = 0, a = 0;
    vec4() = default;
    explicit vec4(float v) : x(v), y(v), z(v), a(v) {}
    vec4(float p, float q, float r, float s) : x(p), y(q), z(r), a(s) {}
    vec4(vec3 v, float s) : x(v.r), y(v.g), z(v.b), a(s) {}
    bool operator==(const vec4&) const = default;
};
struct bvec3 { bool r, g, b; };
static vec3 operator+(vec3 v, float s) { return v + vec3(s); }
static vec3 operator+(vec4 l, vec3 v) { return vec3(l.x, l.y, l.z) + v; }   // (l.rgb + ..., the cut's .rgb taken out)
static bool operator==(vec3 a, vec3 b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static vec3 abs(vec3 v) { return {std::fabs(v.r), std::fabs(v.g), std::fabs(v.b)}; }
static vec3 clamp(vec3 v, float lo, float hi) { return {clamp(v.r, lo, hi), clamp(v.g, lo, hi), clamp(v.b, lo, hi)}; }
static bvec3 lessThanEqual(vec3 a, vec3 b) { return {a.r <= b.r, a.g <= b.g, a.b <= b.b}; }
static bvec3 greaterThan(vec3 a, vec3 b) { return {a.r > b.r, a.g > b.g, a.b > b.b}; }
static bool all(bvec3 v) { return v.r && v.g && v.b; }
static bool any(bvec3 v) { return v.r || v.g || v.b; }
using std::pow;
#include "cut/fgl_fit.inc"
#include "cut/fgl_over.inc"
static float packed(float v, int bits) {   // (as B10G11R11 keeps it: 6 mantissa bits for red and green, 5 for blue)
    if (v <= 0) return 0;
    int e;
    const float m = std::frexp(v, &e);
    return std::ldexp(std::round(m * (1 << (bits + 1))) / (1 << (bits + 1)), e);
}
static vec3 picture(vec3 v) { return {packed(v.r, 6), packed(v.g, 6), packed(v.b, 5)}; }
static float byte(float v) { return std::round(clamp(v, 0.0f, 1.0f) * 255.0f) / 255.0f; }
static vec3 frame(vec3 v) { const vec3 e = srgb(v); return {byte(e.r), byte(e.g), byte(e.b)}; }
static float far(vec3 a, vec3 b) { return std::fmax(std::fabs(a.r - b.r), std::fmax(std::fabs(a.g - b.g), std::fabs(a.b - b.b))); }
static vec3 scene_at(int i) {   // (the scene behind the pixel, a camera turning: another texel each frame)
    return {0.15f + 0.6f * (0.5f + 0.5f * std::sin(i * 1.3f)), 0.2f + 0.5f * (0.5f + 0.5f * std::sin(i * 0.7f + 1.0f)),
            0.3f + 0.4f * (0.5f + 0.5f * std::cos(i * 1.1f))};
}
struct Run {   // (a HUD pixel through frames: the picture before the HUD and as presented, B over S by T)
    vec4 fit, layer;
    bool have = false;
    vec3 s0, d0;
    void frame_(vec3 s, vec3 b, float t, bool hud = true) {
        const vec3 s1 = picture(s), d1 = hud ? picture(b + t * s) : s1;
        fit = hud_fit(s1, d1, s0, d0, have, have ? fit : vec4(0.0f), layer);
        s0 = s1, d0 = d1, have = true;
    }
    Run& frames(int from, int to, vec3 b, float t) { for (int i = from; i < to; i++) frame_(scene_at(i), b, t); return *this; }
};
static const vec3 glow(0.30f, 0.28f, 0.22f), m(0.05f, 0.65f, 0.12f);   // (m: the made frame's scene, neither real frame's)
static const float glow_t = 0.55f;
static bool near_t(const Run& r, float t) { return std::fabs(r.layer.a - t) < 0.03f; }

TEST_CASE("T and B learned; the HUD over the made frame's own scene") {
    Run r;
    r.frames(0, 6, glow, glow_t);
    CHECK(near_t(r, glow_t));
    CHECK(far(vec3(r.layer.x, r.layer.y, r.layer.z), glow) < 0.03f);
    const vec3 truth = frame(glow + glow_t * m), shown = frame(glow + glow_t * scene_at(5));
    CHECK(far(hud_over(frame(m), shown, r.layer, false), truth) <= 3.0f / 255);
    CHECK(far(shown, truth) > 40.0f / 255);   // (the old way's halo is there to see)
    for (int i = 0; i < 300; i++) r.frame_(scene_at(5), glow, glow_t);
    CHECK(near_t(r, glow_t));   // (the camera still: what was learned is kept)
    Run o, a;   // (an opaque icon, T 0; an additive glow, T 1)
    const vec3 icon(0.8f, 0.4f, 0.1f), add(0.1f, 0.1f, 0.15f);
    o.frames(0, 6, icon, 0);
    CHECK((o.layer.a >= 0 && o.layer.a < 0.02f));
    CHECK(far(hud_over(frame(m), frame(icon), o.layer, false), frame(icon)) <= 2.0f / 255);
    a.frames(0, 6, add, 1);
    CHECK(a.layer.a > 0.97f);
    CHECK(far(hud_over(frame(m), shown, a.layer, false), frame(add + m)) <= 3.0f / 255);
}

TEST_CASE("the picture's precision is no change; a real change is unknown at once") {
    Run p;
    int unknown = 0, restarts = 0;
    for (int i = 0; i < 400; i++) {
        const float before = p.fit.z;
        p.frame_(scene_at(i), glow, glow_t);
        unknown += i >= 3 && p.layer.a < 0;
        restarts += i >= 3 && p.fit.z < before;
    }
    CHECK(restarts == 0);
    CHECK(unknown <= 4);   // (a frame or two where the faint HUD rounds to the scene's own value)
    const vec3 red(0.9f, 0.1f, 0.1f), shown = frame(glow + glow_t * scene_at(5));
    p.frame_(scene_at(400), red, 0.2f);
    CHECK(p.layer.a < 0);
    CHECK(far(hud_over(frame(m), shown, p.layer, false), shown) == 0);
    p.frames(401, 406, red, 0.2f);
    CHECK(near_t(p, 0.2f));
}

TEST_CASE("unknown: a HUD that just appeared, the first frame, a scene never moving, a scene over 1") {
    Run n, first, still, bright;
    n.frame_(scene_at(0), glow, glow_t, false);
    n.frame_(scene_at(1), glow, glow_t);
    CHECK(n.layer.a < 0);
    first.frame_(scene_at(0), glow, glow_t);
    CHECK(first.layer.a < 0);
    for (int i = 0; i < 20; i++) still.frame_(scene_at(0), glow, glow_t);
    CHECK(still.layer.a < 0);
    for (int i = 0; i < 6; i++) bright.frame_(vec3(1.2f + 0.3f * (i % 2), 0.5f + 0.1f * i, 0.3f), glow, glow_t);
    CHECK(bright.layer.a < 0);   // (the frame clamps it at 1, the made frame too: the presented pixel)
}

TEST_CASE("no HUD, a slow pan, a fit that is not one, native HDR") {
    Run none;
    for (int i = 0; i < 4; i++) none.frame_(scene_at(i), glow, 0, false);
    CHECK((none.layer == vec4(0, 0, 0, 1) && none.fit == vec4(0.0f)));
    Run slow;   // (the scene moving by about the picture's rounding a frame, then a turn: no T from the rounding)
    int wrong = 0;
    for (int i = 0; i < 126; i++) {
        const float k = 0.0015f * i;
        slow.frame_(i < 120 ? vec3(0.30f + k, 0.32f + k * 0.5f, 0.35f - k * 0.3f) : scene_at(i - 120), glow, glow_t);
        wrong += slow.layer.a >= 0 && std::fabs(slow.layer.a - glow_t) > 0.04f;
    }
    CHECK(wrong == 0);
    CHECK(slow.layer.a >= 0);
    Run junk;   // (NaN, the image's memory never written: started again)
    junk.frame_(scene_at(0), glow, glow_t);
    junk.fit = vec4(std::nanf(""), std::nanf(""), 7.0f, 0.0f);
    junk.frames(1, 6, glow, glow_t);
    CHECK(near_t(junk, glow_t));
    CHECK(far(hud_over(vec3(0.6f, 0.4f, 0.2f), vec3(0, 0, 0), vec4(0.2f, 0.1f, 0.0f, 0.5f), true), vec3(0.5f, 0.3f, 0.1f)) < 1e-6f);
    for (float v : {0.0f, 0.002f, 0.04045f, 0.2f, 0.5f, 0.9f, 1.0f}) CHECK(std::fabs(srgb1(linear1(v)) - v) < 1e-5f);
}

TEST_CASE("both shaders compile, SDR's RGBA8 layer too" * doctest::skip(!*LS_GLSLANG)) {
    TempDir dir;
    for (const char* comp : {"fg_hud_layer.comp", "fg_hud_composite.comp"})
        for (const char* d : {"", "-DFG_HUD_LAYER_RGBA8"}) {
            CAPTURE(comp);
            CAPTURE(d);
            CHECK(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 " + d + " -o \"" + (dir / "o.spv") +
                              "\" \"" + repo_path(std::string("gpu/vk/shaders/") + comp) + "\" > \"" + (dir / "log") + "\"") == 0);
        }
}
