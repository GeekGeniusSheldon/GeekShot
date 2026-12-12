// The window pass (gpu/vk/shaders/fg_scale.comp): its filters (kernel() over its tap range) give every 8-bit pixel back at
// the window's own size, to 4K exactly and past it within a step, and keep detail finer than a smaller window from
// aliasing; and the shader itself, both builds (RGBA8, FG_SCALE_PQ's RGB10A2), run as C++ over every invocation of a
// dispatch: mode 3 stores each pixel's own value from one read, the filters its codes, every read in the crop.
// (EXPECT: these run over millions of pixels; a failure ends the run with the line, as the old check did)
#include "check.h"
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
#include "std_all.h"
#include "glsl_vec3.h"
static struct { int mode; } pc;
#include "cut/fg_scale_filters.inc"
static float shrink_alias(int S, int D) {
    const float r = (float)S / (float)D, s = std::clamp(r, 1.0f, kMaxStretch), nyq = 0.5f / r;
    std::vector<float> sig(S);
    float total = 0.0f;
    for (int k = 0; k < 24; k++) {
        const float f = nyq * 1.3f + (0.5f - nyq * 1.3f) * (float)k / 23.0f;
        for (int i = 0; i < S; i++) sig[i] = std::sin(6.2831853f * f * (float)i + 0.3f);
        float lo = 1e9f, hi = -1e9f;
        for (int g = D / 8; g < D - D / 8; g++) {   // (away from the clamped edges)
            const float p = ((float)g + 0.5f) * r - 0.5f;
            const int a = (int)std::floor(p - reach() * s) + 1, b = (int)std::floor(p + reach() * s);
            float sum = 0.0f, w = 0.0f;
            for (int x = a; x <= b; x++) {
                const float kw = kernel(((float)x - p) / s);
                sum += kw * sig[std::clamp(x, 0, S - 1)];
                w += kw;
            }
            lo = std::min(lo, sum / w), hi = std::max(hi, sum / w);
        }
        total += (hi - lo) / 2.0f;
    }
    return total / 24.0f;
}
// (the window at the picture's own size: one axis of filtered() as the shader computes it, uv from the pixel's middle,
// p = uv * size - 0.5, the taps of floor(p -+ reach) at stretch 1, uv moved up to `ulps` of its own steps either way (a
// GPU's division: Vulkan allows 2.5). Over every pixel of the axis: the most of sum |w| / sum w, and the least of the
// tap nearest p's |w| / sum w. The filter's two axes multiply, so a pixel of any picture moves by at most
// a_x a_y - k_x k_y of the full scale (its neighbours all the way off it, either way))
struct Spread { float a = 0.0f, k = 1e9f; };
static Spread spread(int D, int ulps) {
    Spread out;
    for (int g = 0; g < D; g++)
        for (int u = -ulps; u <= ulps; u++) {
            float uv = ((float)g + 0.5f) / (float)D;
            for (int i = 0; i < (u < 0 ? -u : u); i++) uv = std::nextafter(uv, u < 0 ? 0.0f : 2.0f);
            const float p = uv * (float)D - 0.5f, s = 1.0f;
            const int a = (int)std::floor(p - reach() * s) + 1, b = (int)std::floor(p + reach() * s);
            float sum = 0.0f, mag = 0.0f, mid = 0.0f;
            for (int x = a; x <= b; x++) {
                const float kw = kernel(((float)x - p) / s);
                sum += kw, mag += std::abs(kw);
                if (std::abs((float)x - p) < 0.5f) mid = std::abs(kw);
            }
            out.a = std::max(out.a, mag / sum), out.k = std::min(out.k, mid / sum);
        }
    return out;
}
static void filter_checks() {
    // (the window at the picture's own size: Catmull-Rom and Lanczos weigh 1 at the pixel itself and 0 at every other
    // pixel, so the pass's 16 taps gave each pixel back as it was, within their arithmetic. With uv up to 3 steps off, over
    // both axes, the worst picture moves a pixel by less than half an 8-bit step up to 4K: where the store rounds to the
    // nearest code (AMD's, NVIDIA's and Intel's GPUs), every 8-bit pixel comes out as it went in. Past 4K, up to the
    // largest output sizes the host accepts (hos_output_size_valid: 7680 x 2160's pixels, 5:4 to 48:9), by less than one
    // step. (Vulkan lets a store take either of the two nearest codes: there the filter itself could leave a pixel one
    // step off; values off the 8-bit codes (an sRGB view's, decoded; 10 bits) can cross a rounding point under the
    // filter's error; and past 4K so can 8-bit ones. The exact read, mode 3, by none: the pixel's own code)
    const int sizes1[][2] = {{1280, 720}, {1280, 800}, {1920, 1080}, {1920, 1200}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 2160}};
    const int largest[][2] = {{5120, 2880}, {7680, 2160}, {9400, 1763}, {4553, 3642}};
    float past4k = 0.0f;
    for (int mode : {1, 2}) {
        pc.mode = mode;
        for (const auto& z : sizes1) {
            const Spread x = spread(z[0], 3), y = spread(z[1], 3), x0 = spread(z[0], 0), y0 = spread(z[1], 0);
            const float moved = x.a * y.a - x.k * y.k, exact = x0.a * y0.a - x0.k * y0.k;
            if (!(moved * 255.0f < 0.5f) || !(exact * 1023.0f < 0.5f))
                std::fprintf(stderr, "mode %d at %dx%d: %.3f 8-bit steps (uv 3 steps off), %.3f 10-bit steps (exact uv)\n", mode, z[0],
                             z[1], moved * 255.0f, exact * 1023.0f);
            EXPECT(moved * 255.0f < 0.5f && exact * 1023.0f < 0.5f);
        }
        for (const auto& z : largest) {
            const Spread x = spread(z[0], 3), y = spread(z[1], 3);
            const float moved = x.a * y.a - x.k * y.k;
            past4k = std::max(past4k, moved * 255.0f);
            EXPECT(moved * 255.0f < 1.0f);
        }
    }
    std::printf("PASS: at the window's own size Catmull-Rom and Lanczos give every 8-bit pixel back as it was to 4K, and come "
                "within %.3f of a step of it past 4K\n", past4k);
    // (4K, 5K and 1440p pictures in 1440p and 1080p windows: 1.33 to 2.67 picture pixels a window pixel. At the picture's own
    // spacing these were 0.27 to 0.89 of the sine's swing; stretched, 0.02 to 0.27)
    const int sizes[][2] = {{3840, 2560}, {5120, 2560}, {2560, 1920}, {3840, 1920}, {5120, 1920}};
    for (int mode : {0, 1, 2}) {
        pc.mode = mode;
        for (const auto& z : sizes) {
            const float a = shrink_alias(z[0], z[1]);
            if (!(a < 0.3f)) std::fprintf(stderr, "mode %d, %d to %d: %.3f of the swing aliases\n", mode, z[0], z[1], a);
            EXPECT(a < 0.3f);
        }
    }
    std::printf("PASS: shrinking, each filter is stretched and keeps detail finer than the window from aliasing\n");
}

// (and the rest of what fg_scale.comp uses: vec2, ivec2 and vec4, the samplers and the image it binds, run over every
// invocation of a dispatch. Counted: what GLSL and Vulkan leave undefined (a clamp whose low bound is past its high one, a
// texelFetch of another level than the views' one or outside the picture), stores whose alpha is not 1, and the reads of
// the picture: texelFetch's, and the texels a sampled read weighs from 1/512 (a GPU's 8 bits of sub-texel precision), each
// checked inside the dispatch's crop. A division (vec2's) can be off by up to div_ulps of its steps, a GPU's (Vulkan
// allows 2.5))
#include <utility>
using std::abs;
using std::exp;
using std::sin;
struct Picture {
    int w = 0, h = 0;
    std::vector<vec3> px;
    float alpha = 0.25f;   // (the picture's alpha: not the store's)
    vec3 at(int x, int y) const { return px[(size_t)y * w + x]; }
};
static struct Reads {
    const Picture* pic = nullptr;
    int lo_x = 0, lo_y = 0, hi_x = -1, hi_y = -1;
    long outside = 0, fetches = 0, samples = 0, undefined = 0;
    void at(int x, int y) { outside += x < lo_x || y < lo_y || x > hi_x || y > hi_y; }
} reads;
struct ivec2;
struct vec2 {
    float x, y;
    vec2() : x(0), y(0) {}
    explicit vec2(float v) : x(v), y(v) {}
    vec2(float a, float b) : x(a), y(b) {}
    explicit vec2(ivec2 v);
};
struct ivec2 {
    int x, y;
    ivec2() : x(0), y(0) {}
    explicit ivec2(int v) : x(v), y(v) {}
    ivec2(int a, int b) : x(a), y(b) {}
    explicit ivec2(vec2 v) : x((int)v.x), y((int)v.y) {}
};
inline vec2::vec2(ivec2 v) : x((float)v.x), y((float)v.y) {}
struct bvec2 { bool x, y; };
struct vec4 {   // (.xyz and .w the same components as .rgb and .a)
    vec3 rgb;
    float a;
    vec3& xyz = rgb;
    float& w = a;
    vec4(vec3 c, float alpha) : rgb(c), a(alpha) {}
    vec4(float r, float g, float b, float alpha) : rgb(r, g, b), a(alpha) {}
    vec4(const vec4& o) : rgb(o.rgb), a(o.a) {}
    vec4& operator=(const vec4& o) { rgb = o.rgb, a = o.a; return *this; }
};
static int div_ulps = 0;
static uint32_t div_seed = 1;
static float gpu_div(float a, float b) {
    float q = a / b;
    if (div_ulps) {
        div_seed = div_seed * 1664525u + 1013904223u;
        const int u = (int)((div_seed >> 8) % (uint32_t)(2 * div_ulps + 1)) - div_ulps;
        for (int i = 0; i < (u < 0 ? -u : u); i++) q = std::nextafter(q, u < 0 ? -1e30f : 1e30f);
    }
    return q;
}
static vec2 operator+(vec2 a, vec2 b) { return {a.x + b.x, a.y + b.y}; }
static vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
static vec2 operator*(vec2 a, vec2 b) { return {a.x * b.x, a.y * b.y}; }
static vec2 operator/(vec2 a, vec2 b) { return {gpu_div(a.x, b.x), gpu_div(a.y, b.y)}; }
static vec2 operator+(vec2 a, float b) { return a + vec2(b); }
static vec2 operator-(vec2 a, float b) { return a - vec2(b); }
static vec2 operator*(vec2 a, float b) { return a * vec2(b); }
static vec2 operator*(float a, vec2 b) { return vec2(a) * b; }
static vec2 operator/(float a, vec2 b) { return vec2(a) / b; }
static bool operator==(vec2 a, vec2 b) { return a.x == b.x && a.y == b.y; }
static bool operator!=(vec2 a, vec2 b) { return !(a == b); }
static vec2 floor(vec2 v) { return {std::floor(v.x), std::floor(v.y)}; }
static vec2 clamp(vec2 v, vec2 lo, vec2 hi) {
    reads.undefined += lo.x > hi.x || lo.y > hi.y;
    return {clamp(v.x, lo.x, hi.x), clamp(v.y, lo.y, hi.y)};
}
static ivec2 operator+(ivec2 a, ivec2 b) { return {a.x + b.x, a.y + b.y}; }
static ivec2 operator-(ivec2 a, ivec2 b) { return {a.x - b.x, a.y - b.y}; }
static ivec2 operator+(ivec2 a, int b) { return {a.x + b, a.y + b}; }
static ivec2 operator-(ivec2 a, int b) { return {a.x - b, a.y - b}; }
static ivec2 clamp(ivec2 v, ivec2 lo, ivec2 hi) {
    reads.undefined += lo.x > hi.x || lo.y > hi.y;
    return {std::min(std::max(v.x, lo.x), hi.x), std::min(std::max(v.y, lo.y), hi.y)};
}
static bool operator==(ivec2 a, ivec2 b) { return a.x == b.x && a.y == b.y; }
static bool operator!=(ivec2 a, ivec2 b) { return !(a == b); }
static ivec2 min(ivec2 a, ivec2 b) { return {std::min(a.x, b.x), std::min(a.y, b.y)}; }
static ivec2 max(ivec2 a, ivec2 b) { return {std::max(a.x, b.x), std::max(a.y, b.y)}; }
static vec2 min(vec2 a, vec2 b) { return {std::min(a.x, b.x), std::min(a.y, b.y)}; }
static vec2 max(vec2 a, vec2 b) { return {std::max(a.x, b.x), std::max(a.y, b.y)}; }
static bvec2 greaterThanEqual(ivec2 a, ivec2 b) { return {a.x >= b.x, a.y >= b.y}; }
static bool any(bvec2 b) { return b.x || b.y; }
static vec3 operator+(vec3 a, float b) { return a + vec3(b); }
static vec3 operator*(vec3 a, float b) { return a * vec3(b); }
static vec3& operator+=(vec3& a, vec3 b) { return a = a + b; }
static vec3& operator-=(vec3& a, vec3 b) { return a = a - b; }
static vec3& operator*=(vec3& a, vec3 b) { return a = a * b; }
static vec3& operator*=(vec3& a, float b) { return a = a * b; }
static vec2& operator+=(vec2& a, vec2 b) { return a = a + b; }
static vec2& operator-=(vec2& a, vec2 b) { return a = a - b; }
static vec2& operator*=(vec2& a, vec2 b) { return a = a * b; }
static vec2& operator*=(vec2& a, float b) { return a = a * b; }
static ivec2& operator+=(ivec2& a, ivec2 b) { return a = a + b; }
static ivec2& operator-=(ivec2& a, ivec2 b) { return a = a - b; }
static ivec2& operator+=(ivec2& a, int b) { return a = a + b; }
static ivec2& operator-=(ivec2& a, int b) { return a = a - b; }
static float fract(float x) { return x - std::floor(x); }
static float smoothstep(float e0, float e1, float x) {
    const float t = clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
static vec3 mix(vec3 a, vec3 b, float t) { return a * (1.0f - t) + b * t; }
struct sampler2D { const Picture* p = nullptr; };
struct image2D {
    int w = 0, h = 0;
    std::vector<vec3> px;
    std::vector<int> stores;
    long alpha_off = 0;
};
static struct { ivec2 xy; } gl_GlobalInvocationID;
static ivec2 textureSize(const sampler2D& s, int lod) {
    reads.undefined += lod != 0;
    return ivec2(s.p->w, s.p->h);
}
static vec4 texelFetch(const sampler2D& s, ivec2 a, int lod) {
    if (s.p == reads.pic) reads.fetches++, reads.at(a.x, a.y);
    if (lod != 0 || a.x < 0 || a.y < 0 || a.x >= s.p->w || a.y >= s.p->h) {
        reads.undefined++;
        return vec4(vec3(0.0f), 0.0f);
    }
    return vec4(s.p->at(a.x, a.y), s.p->alpha);
}
// (the pass's samplers: linear, clamped to the edge, vk_framegen.cpp; the views have one level, so any lod reads it)
static vec4 textureLod(const sampler2D& s, vec2 uv, float) {
    const float fx = uv.x * (float)s.p->w - 0.5f, fy = uv.y * (float)s.p->h - 0.5f;
    const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    const float ax = fx - (float)x0, ay = fy - (float)y0;
    auto at = [&](int x, int y) { return s.p->at(std::min(std::max(x, 0), s.p->w - 1), std::min(std::max(y, 0), s.p->h - 1)); };
    if (s.p == reads.pic) {
        reads.samples++;
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++)
                if ((i ? ax : 1.0f - ax) * (j ? ay : 1.0f - ay) >= 1.0f / 512.0f)
                    reads.at(std::min(std::max(x0 + i, 0), s.p->w - 1), std::min(std::max(y0 + j, 0), s.p->h - 1));
    }
    return vec4((1.0f - ay) * ((1.0f - ax) * at(x0, y0) + ax * at(x0 + 1, y0)) +
                ay * ((1.0f - ax) * at(x0, y0 + 1) + ax * at(x0 + 1, y0 + 1)), s.p->alpha);
}
static ivec2 imageSize(const image2D& i) { return ivec2(i.w, i.h); }
static void imageStore(image2D& i, ivec2 g, vec4 v) {
    EXPECT(g.x >= 0 && g.y >= 0 && g.x < i.w && g.y < i.h);
    i.px[(size_t)g.y * i.w + g.x] = v.rgb;
    i.stores[(size_t)g.y * i.w + g.x]++;
    i.alpha_off += v.a != 1.0f;
}
static Picture random_picture(int w, int h, float steps, uint32_t seed) {
    Picture p;
    p.w = w, p.h = h;
    p.px.resize((size_t)w * h);
    auto code = [&] { seed = seed * 1664525u + 1013904223u; return (float)((seed >> 8) % ((uint32_t)steps + 1)) / steps; };
    for (vec3& v : p.px) {
        const float r = code(), g = code(), b = code();
        v = vec3(r, g, b);
    }
    return p;
}
#define VULKAN 100   // (glslang -V's, as the shader's own build)
namespace sdr {
#include "cut/fg_scale_shader.inc"
// (a dispatch as framegen_scale makes it, vk_framegen.cpp pass(): (w + 7) / 8 by (h + 7) / 8 groups of the shader's own
// local size, so invocations past the window's edge too; the push constants framegen_scale's bytes, its struct's layout,
// which the shader's must match; side 1's 1/8 picture a grey one, read only beside a menu)
static void dispatch(const Picture& pic, int mode, int side, const int* crop, int dw, int dh) {
    static Picture grey;
    grey.w = grey.h = 4, grey.px.assign(16, vec3(0.5f));
    src.p = &pic, small.p = &grey;
    dst.w = dw, dst.h = dh, dst.alpha_off = 0;
    dst.px.assign((size_t)dw * dh, vec3(-1.0f)), dst.stores.assign((size_t)dw * dh, 0);
    const float x0 = side ? 0.125f : 0.0f;
    const struct { int mode; float x0, x1; int side; int crop[4]; } host{mode, x0, 1.0f - x0, side, {crop[0], crop[1], crop[2], crop[3]}};
    static_assert(sizeof host == sizeof pc, "the shader's push constants are not framegen_scale's");
    std::memcpy(&pc, &host, sizeof host);
    reads = Reads{};
    reads.pic = &pic, reads.lo_x = crop[0], reads.lo_y = crop[1], reads.hi_x = crop[0] + crop[2] - 1, reads.hi_y = crop[1] + crop[3] - 1;
    for (int y = 0; y < (dh + 7) / 8 * kLocalY; y++)
        for (int x = 0; x < (dw + 7) / 8 * kLocalX; x++) {
            gl_GlobalInvocationID.xy = ivec2(x, y);
            shader_main();
        }
}
static long not_stored_once() {
    long n = 0;
    for (int s : dst.stores) n += s != 1;
    return n;
}
static void check(const char* build) {
    // (pictures of random codes of the build's destination, kSteps: the whole picture, cropped at an odd corner and size,
    // cropped past the picture's padding, and a small one)
    struct Case { int w, h, crop[4]; bool filters; };
    const Case cases[] = {{1280, 720, {0, 0, 1280, 720}, false}, {2560, 1440, {7, 3, 1281, 719}, true},
                          {2560, 1600, {0, 80, 2560, 1440}, false}, {2560, 1440, {1, 1, 2559, 1439}, false},
                          {64, 48, {5, 9, 37, 21}, true}};
    uint32_t seed = 7;
    for (const Case& c : cases) {
        const Picture pic = random_picture(c.w, c.h, kSteps, seed++);
        const int cw = c.crop[2], ch = c.crop[3];
        // (mode 3 at the window's own size: every window pixel stored once, opaque, its picture pixel's value exactly, one
        // read a pixel, none sampled, nothing undefined)
        dispatch(pic, 3, 0, c.crop, cw, ch);
        long wrong = 0;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                const vec3 got = dst.px[(size_t)y * cw + x], want = pic.at(c.crop[0] + x, c.crop[1] + y);
                wrong += !(got.r == want.r && got.g == want.g && got.b == want.b);
            }
        const bool ok = !wrong && !not_stored_once() && !dst.alpha_off && !reads.outside && reads.fetches == (long)cw * ch &&
                        !reads.samples && !reads.undefined;
        if (!ok)
            std::fprintf(stderr, "%s, mode 3, %dx%d crop %d,%d %dx%d: %ld pixels not the picture's, %ld not stored once, %ld "
                         "not opaque, %ld reads outside the crop, %ld reads, %ld sampled, %ld undefined\n", build, c.w, c.h,
                         c.crop[0], c.crop[1], cw, ch, wrong, not_stored_once(), dst.alpha_off, reads.outside, reads.fetches,
                         reads.samples, reads.undefined);
        EXPECT(ok);
        // (and in a window of any other size, larger or smaller either way: still each pixel stored once, opaque, every
        // read inside the crop, sampled or not, nothing undefined)
        if (c.filters)
            for (const auto& s : {std::pair{9, -5}, std::pair{-9, 5}, std::pair{9, 5}, std::pair{-9, -5}}) {
                dispatch(pic, 3, 0, c.crop, cw + s.first, ch + s.second);
                if (not_stored_once() || dst.alpha_off || reads.outside || reads.undefined)
                    std::fprintf(stderr, "%s, mode 3, crop %dx%d in %dx%d: %ld not stored once, %ld not opaque, %ld reads "
                                 "outside the crop, %ld undefined\n", build, cw, ch, cw + s.first, ch + s.second,
                                 not_stored_once(), dst.alpha_off, reads.outside, reads.undefined);
                EXPECT(!not_stored_once() && !dst.alpha_off && !reads.outside && !reads.undefined);
            }
        // (Catmull-Rom, Lanczos and the plain filter (Off's, beside menu sides) at the window's own size come to the same
        // codes, the value mode 3 stores, every read in the crop: 8-bit pictures with a GPU's division 3 steps off; 10-bit
        // ones with exact division)
        if (c.filters)
            for (int mode : {0, 1, 2}) {
                div_ulps = kSteps < 256.0f ? 3 : 0;
                dispatch(pic, mode, 0, c.crop, cw, ch);
                div_ulps = 0;
                long off = 0;
                for (int y = 0; y < ch; y++)
                    for (int x = 0; x < cw; x++) {
                        const vec3 got = dst.px[(size_t)y * cw + x], want = pic.at(c.crop[0] + x, c.crop[1] + y);
                        off += std::lround(got.r * kSteps) != std::lround(want.r * kSteps) ||
                               std::lround(got.g * kSteps) != std::lround(want.g * kSteps) ||
                               std::lround(got.b * kSteps) != std::lround(want.b * kSteps);
                    }
                if (off || not_stored_once() || dst.alpha_off || reads.outside || reads.undefined)
                    std::fprintf(stderr, "%s, mode %d, %dx%d crop %d,%d %dx%d: %ld pixels off the picture's codes, %ld not stored "
                                 "once, %ld not opaque, %ld reads outside the crop, %ld undefined\n", build, mode, c.w, c.h,
                                 c.crop[0], c.crop[1], cw, ch, off, not_stored_once(), dst.alpha_off, reads.outside,
                                 reads.undefined);
                EXPECT(!off && !not_stored_once() && !dst.alpha_off && !reads.outside && !reads.undefined);
            }
    }
    std::printf("PASS: fg_scale.comp run (%s): at the window's own size mode 3 stores each pixel's own value, read once and "
                "exactly, the filters come to its codes, and every read stays in the crop\n", build);
}
}
#define FG_SCALE_PQ
namespace pq {
#include "cut/fg_scale_shader.inc"
// (a dispatch as framegen_scale makes it, vk_framegen.cpp pass(): (w + 7) / 8 by (h + 7) / 8 groups of the shader's own
// local size, so invocations past the window's edge too; the push constants framegen_scale's bytes, its struct's layout,
// which the shader's must match; side 1's 1/8 picture a grey one, read only beside a menu)
static void dispatch(const Picture& pic, int mode, int side, const int* crop, int dw, int dh) {
    static Picture grey;
    grey.w = grey.h = 4, grey.px.assign(16, vec3(0.5f));
    src.p = &pic, small.p = &grey;
    dst.w = dw, dst.h = dh, dst.alpha_off = 0;
    dst.px.assign((size_t)dw * dh, vec3(-1.0f)), dst.stores.assign((size_t)dw * dh, 0);
    const float x0 = side ? 0.125f : 0.0f;
    const struct { int mode; float x0, x1; int side; int crop[4]; } host{mode, x0, 1.0f - x0, side, {crop[0], crop[1], crop[2], crop[3]}};
    static_assert(sizeof host == sizeof pc, "the shader's push constants are not framegen_scale's");
    std::memcpy(&pc, &host, sizeof host);
    reads = Reads{};
    reads.pic = &pic, reads.lo_x = crop[0], reads.lo_y = crop[1], reads.hi_x = crop[0] + crop[2] - 1, reads.hi_y = crop[1] + crop[3] - 1;
    for (int y = 0; y < (dh + 7) / 8 * kLocalY; y++)
        for (int x = 0; x < (dw + 7) / 8 * kLocalX; x++) {
            gl_GlobalInvocationID.xy = ivec2(x, y);
            shader_main();
        }
}
static long not_stored_once() {
    long n = 0;
    for (int s : dst.stores) n += s != 1;
    return n;
}
static void check(const char* build) {
    // (pictures of random codes of the build's destination, kSteps: the whole picture, cropped at an odd corner and size,
    // cropped past the picture's padding, and a small one)
    struct Case { int w, h, crop[4]; bool filters; };
    const Case cases[] = {{1280, 720, {0, 0, 1280, 720}, false}, {2560, 1440, {7, 3, 1281, 719}, true},
                          {2560, 1600, {0, 80, 2560, 1440}, false}, {2560, 1440, {1, 1, 2559, 1439}, false},
                          {64, 48, {5, 9, 37, 21}, true}};
    uint32_t seed = 7;
    for (const Case& c : cases) {
        const Picture pic = random_picture(c.w, c.h, kSteps, seed++);
        const int cw = c.crop[2], ch = c.crop[3];
        // (mode 3 at the window's own size: every window pixel stored once, opaque, its picture pixel's value exactly, one
        // read a pixel, none sampled, nothing undefined)
        dispatch(pic, 3, 0, c.crop, cw, ch);
        long wrong = 0;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                const vec3 got = dst.px[(size_t)y * cw + x], want = pic.at(c.crop[0] + x, c.crop[1] + y);
                wrong += !(got.r == want.r && got.g == want.g && got.b == want.b);
            }
        const bool ok = !wrong && !not_stored_once() && !dst.alpha_off && !reads.outside && reads.fetches == (long)cw * ch &&
                        !reads.samples && !reads.undefined;
        if (!ok)
            std::fprintf(stderr, "%s, mode 3, %dx%d crop %d,%d %dx%d: %ld pixels not the picture's, %ld not stored once, %ld "
                         "not opaque, %ld reads outside the crop, %ld reads, %ld sampled, %ld undefined\n", build, c.w, c.h,
                         c.crop[0], c.crop[1], cw, ch, wrong, not_stored_once(), dst.alpha_off, reads.outside, reads.fetches,
                         reads.samples, reads.undefined);
        EXPECT(ok);
        // (and in a window of any other size, larger or smaller either way: still each pixel stored once, opaque, every
        // read inside the crop, sampled or not, nothing undefined)
        if (c.filters)
            for (const auto& s : {std::pair{9, -5}, std::pair{-9, 5}, std::pair{9, 5}, std::pair{-9, -5}}) {
                dispatch(pic, 3, 0, c.crop, cw + s.first, ch + s.second);
                if (not_stored_once() || dst.alpha_off || reads.outside || reads.undefined)
                    std::fprintf(stderr, "%s, mode 3, crop %dx%d in %dx%d: %ld not stored once, %ld not opaque, %ld reads "
                                 "outside the crop, %ld undefined\n", build, cw, ch, cw + s.first, ch + s.second,
                                 not_stored_once(), dst.alpha_off, reads.outside, reads.undefined);
                EXPECT(!not_stored_once() && !dst.alpha_off && !reads.outside && !reads.undefined);
            }
        // (Catmull-Rom, Lanczos and the plain filter (Off's, beside menu sides) at the window's own size come to the same
        // codes, the value mode 3 stores, every read in the crop: 8-bit pictures with a GPU's division 3 steps off; 10-bit
        // ones with exact division)
        if (c.filters)
            for (int mode : {0, 1, 2}) {
                div_ulps = kSteps < 256.0f ? 3 : 0;
                dispatch(pic, mode, 0, c.crop, cw, ch);
                div_ulps = 0;
                long off = 0;
                for (int y = 0; y < ch; y++)
                    for (int x = 0; x < cw; x++) {
                        const vec3 got = dst.px[(size_t)y * cw + x], want = pic.at(c.crop[0] + x, c.crop[1] + y);
                        off += std::lround(got.r * kSteps) != std::lround(want.r * kSteps) ||
                               std::lround(got.g * kSteps) != std::lround(want.g * kSteps) ||
                               std::lround(got.b * kSteps) != std::lround(want.b * kSteps);
                    }
                if (off || not_stored_once() || dst.alpha_off || reads.outside || reads.undefined)
                    std::fprintf(stderr, "%s, mode %d, %dx%d crop %d,%d %dx%d: %ld pixels off the picture's codes, %ld not stored "
                                 "once, %ld not opaque, %ld reads outside the crop, %ld undefined\n", build, mode, c.w, c.h,
                                 c.crop[0], c.crop[1], cw, ch, off, not_stored_once(), dst.alpha_off, reads.outside,
                                 reads.undefined);
                EXPECT(!off && !not_stored_once() && !dst.alpha_off && !reads.outside && !reads.undefined);
            }
    }
    std::printf("PASS: fg_scale.comp run (%s): at the window's own size mode 3 stores each pixel's own value, read once and "
                "exactly, the filters come to its codes, and every read stays in the crop\n", build);
}
}
#undef FG_SCALE_PQ

TEST_CASE("the scaling filters at the window's own size and shrinking") { filter_checks(); }

TEST_CASE("fg_scale.comp run as C++, both builds") {
    sdr::check("RGBA8");
    pq::check("FG_SCALE_PQ, RGB10A2");
}
