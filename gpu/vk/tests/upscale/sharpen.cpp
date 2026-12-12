// The Sharpness row (gpu/vk/shaders/sharpen.comp, vk_sharpen.cpp): AMD's RCAS over the 3D scene, before the HUD. The
// shader's functions as C++: 0 leaves the picture, never outside 0..1, thin lines sharpened, HDR under its brightest, the
// packed picture's step, less by the depth (the sky none). Which pipeline a device gets (a process each: read once).
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
#include "glsl_vec3.h"
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static vec3 sqrt(vec3 a) { return {std::sqrt(a.r), std::sqrt(a.g), std::sqrt(a.b)}; }
static vec3 log2(vec3 a) { return {std::log2(a.r), std::log2(a.g), std::log2(a.b)}; }
static vec3 exp2(vec3 a) { return {std::exp2(a.r), std::exp2(a.g), std::exp2(a.b)}; }
static vec3 floor(vec3 a) { return {std::floor(a.r), std::floor(a.g), std::floor(a.b)}; }
static float smoothstep(float a, float b, float v) { const float t = clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); }
#include "cut/sharpen_fns.inc"
static unsigned seed = 12345;
static float rnd() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; }
static vec3 rnd3() { return {rnd(), rnd(), rnd()}; }
static float ch(vec3 v, int i) { return i == 0 ? v.r : i == 1 ? v.g : v.b; }
TEST_CASE("rcas() stays inside 0..1, sharpens thin lines, and takes less by the depth") {
    for (int i = 0; i < 200000; i++) {
        const vec3 c = rnd3(), n = rnd3(), s = rnd3(), w = rnd3(), e = rnd3();
        for (float a : {0.0f, 0.1f, 0.5f, 1.0f}) {
            const vec3 o = rcas(c, n, s, w, e, a);
            for (int k = 0; k < 3; k++) {
                EXPECT(std::isfinite(ch(o, k)) && ch(o, k) >= 0.0f && ch(o, k) <= 1.0f + 1e-4f);   // (never past the peak)
                if (a == 0.0f) EXPECT(ch(o, k) == ch(c, k));
            }
        }
    }
    for (float v : {0.0f, 0.25f, 0.5f, 1.0f}) {   // flat light stays
        const vec3 f(v), o = rcas(f, f, f, f, f, 1.0f);
        EXPECT(std::fabs(o.r - v) < 1e-4f);
    }
    // a thin line lighter and one darker than its sides: more so, and more with the setting
    float light = 0.65f, dark = 0.40f;
    for (float a : {0.25f, 0.5f, 1.0f}) {
        const float l = rcas(vec3(0.65f), vec3(0.65f), vec3(0.65f), vec3(0.40f), vec3(0.40f), a).r;
        const float d = rcas(vec3(0.40f), vec3(0.40f), vec3(0.40f), vec3(0.65f), vec3(0.65f), a).r;
        EXPECT(l > light && d < dark);
        light = l, dark = d;
    }
    EXPECT(light > 0.70f && dark < 0.35f);
    // one lone pixel is taken for noise: less than AMD's lobe without the limiter gives it
    EXPECT(rcas(vec3(0.60f), vec3(0.5f), vec3(0.5f), vec3(0.5f), vec3(0.5f), 1.0f).r < 0.75f);
    // HDR: a neighbourhood under the paper white by the same range as SDR; past it, no brighter than its brightest
    EXPECT(range_of(vec3(0.2f), vec3(0.4f), vec3(0.9f), vec3(0.1f), vec3(1.0f)) == 1.0f);
    for (int i = 0; i < 100000; i++) {
        const float peak = 1.0f + 9.0f * rnd();
        const vec3 c = peak * rnd3(), n = peak * rnd3(), s = peak * rnd3(), w = peak * rnd3(), e = peak * rnd3();
        const float range = range_of(c, n, s, w, e);
        const vec3 r = rcas(sqrt(c / range), sqrt(n / range), sqrt(s / range), sqrt(w / range), sqrt(e / range), 1.0f);
        for (int k = 0; k < 3; k++) EXPECT(std::isfinite(ch(r, k)) && ch(r, k) * ch(r, k) * range <= range * 1.0002f);
    }
    // the packed picture's step: a value it holds, gone through the square root and back, is put on itself again, so a driver
    // that cuts the rest off keeps it too (without it about a quarter of them came out a step darker)
    int moved = 0;
    for (int ex = -9; ex <= 3; ex++)
        for (int m = 0; m < 64; m++) {
            const float v = std::ldexp(1.0f + m / 64.0f, ex), b = std::ldexp(1.0f + (m / 2) / 32.0f, ex);
            const vec3 q = sqrt(vec3(v, v, b)), back = q * q, put = packed_step(back);
            EXPECT(put.r == v && put.g == v && put.b == b);
            moved += back.r < v;
        }
    EXPECT(moved > 50);   // (the trouble is there to be caught)
    EXPECT(packed_step(vec3(0.0f)).r == 0.0f);
    // by depth: the game's camera (near 0.1, far 1000.5: d = a + b / v), whose far end is the sky; far ground is not
    const float b = -0.1f * 1000.5f / (1000.5f - 0.1f), a = -b / 0.1f;   // (d 0 at the near plane, 1 at the far one)
    const auto distance = [&](float d) { return b / (d - a); };
    EXPECT(std::fabs(distance(1.0f) - 1000.5f) < 1.0f);
    EXPECT(is_sky(distance(1.0f), distance(1.0f)) == 1.0f && is_sky(900.0f, distance(1.0f)) == 0.0f && is_sky(1e9f, 1e9f) == 1.0f);
    EXPECT(depth_share(1000.5f, 1000.5f, 1.0f) == 0.0f);      // all sky
    EXPECT(depth_share(4.9f, 5.1f, 0.0f) == 1.0f);            // close by
    EXPECT(std::fabs(depth_share(495.0f, 505.0f, 0.0f) - kFarShare) < 1e-5f);
    EXPECT(depth_share(5.0f, 60.0f, 0.0f) == kOutlineShare);  // an outline against far ground
    const float edge0 = depth_share(5.0f, 1000.5f, 0.2f), edge4 = depth_share(5.0f, 1000.5f, 0.8f);
    EXPECT(edge0 > edge4 && edge4 > 0.0f && edge0 < kOutlineShare);   // against the sky: less by its share, no step to none
    float last = 2.0f;
    for (float v = 1.0f; v < 400.0f; v += 1.0f) {   // (no step: it fades)
        const float d = depth_share(v, v, 0.0f);
        EXPECT(d <= last + 1e-6f && d >= kFarShare - 1e-6f && (last > 1.5f || last - d < 0.02f));
        last = d;
    }
}

using VkFormatFeatureFlags = uint32_t;
using VkPipeline = int*;
#define VK_NULL_HANDLE nullptr
#define VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT 2u
#define VK_FORMAT_B10G11R11_UFLOAT_PACK32 122
#define BUILTIN_SPV(x) x
enum { SHARPEN_COMP_SPV, SHARPEN_RGBA_COMP_SPV };
struct VkFormatProperties { VkFormatFeatureFlags optimalTilingFeatures; };
static struct { struct { bool shaderStorageImageExtendedFormats; } features; void* physical; } dev;
static bool stores, builds[2];
static int tries[2], pipe_made;
static void vkGetPhysicalDeviceFormatProperties(void*, int, VkFormatProperties* p) { p->optimalTilingFeatures = stores ? 2u : 1u; }
struct State { bool pipe_tried[2]{}; VkPipeline pipe[2]{}; };
static bool make(State&) { return true; }
static bool make_pipe(State&, int which, VkPipeline& pipe) {
    tries[which]++;
    pipe = builds[which] ? &pipe_made : nullptr;
    return pipe != nullptr;
}
#include "cut/sharpen_make.inc"
static int run_case(const char* arg) {   // "<feature format packed-builds rgba-builds> <packed sharpened, rgba sharpened>"
    const char* v[3] = {nullptr, arg, arg + 5};
    dev.features.shaderStorageImageExtendedFormats = v[1][0] == '1', stores = v[1][1] == '1';
    builds[0] = v[1][2] == '1', builds[1] = v[1][3] == '1';
    State s;
    for (int again = 0; again < 2; again++) {
        EXPECT(make_format(s, false) == (v[2][0] == '1'));
        EXPECT(make_format(s, true) == (v[2][1] == '1'));
    }
    EXPECT(tries[0] == (v[1][0] == '1' && v[1][1] == '1') && tries[1] == 1);   // (never on a device that lacks it, and once)
    return 0;
}

TEST_CASE("the packed pipeline only on a device that stores B10G11R11, each tried once") {
    for (const char* c : {"1111 11", "0111 01", "1011 01", "1101 01", "1110 10"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
TEST_CASE("the 3D scene is sharpened before the HUD, and only there") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string fin = src_block(draw, "static void finish_upscale_picture(");
    size_t last = 0;
    for (const char* step : {"world_layer_run(", "sharpen_run(", "fx_run(", "reshade::record(", "framegen_hud_before("}) {
        CAPTURE(step);
        const size_t at = src_at(fin, step);
        CHECK((at != std::string::npos && at >= last));
        last = at;
    }
    CHECK(src_has(src_block(draw, "static Texture* upscale_picture("), "!sharpen_on()"));
    CHECK(src_has(src_block(draw, "bool upscale_stub("), "temporal_note_picture(dst, 0)"));
    CHECK_FALSE(src_has(src_block(read_repo_file("gpu/vk/vk_framegen.cpp"), "VkImage framegen_scale("), "sharpness"));
    const std::string note = src_block(read_repo_file("gpu/vk/vk_temporal.cpp"), "void temporal_note_scene_draw(");
    CHECK(src_has(note, "Camera& k = sharpen_only ? s.world_cam : s.cam;"));
    CHECK(src_has(note, "if (sharpen_only) return;"));
}
LS_SELF_MAIN(run_case)
