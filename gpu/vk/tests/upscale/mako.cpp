// The Upscaler's MAKO Scaler (gpu/vk/shaders/mako_scale.comp, from third_party/mako/spatial_scaling.comp) run as C++:
// upstream's result for 0..1, flat stays flat, same size unsharpened is the pixel, HDR bounded and scale-true.
// SPV: the shader compiles in both formats. (The dispatch is rgba16f_scene_off's.)
#include "check.h"
#include "source_text.h"
#include <cstdio>
#ifndef SPV
#include "glsl_vec3.h"
struct vec2 { float x, y; };
static vec3 operator*(vec3 a, float b) { return a * vec3(b); }
static vec3 operator+(vec3 a, float b) { return a + vec3(b); }
static vec3 operator-(vec3 a, float b) { return a - vec3(b); }
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static vec3 mix(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
static float smoothstep(float a, float b, float v) { const float t = clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); }
#include "cut/mako_fns.inc"
#define Color float
#define Color3 vec3
#define Color4 vec3
static vec3 upstream(vec3 reconstructed, vec3 center00, vec3 center10, vec3 center01, vec3 center11, vec2 fraction, float sharpness) {
#include "cut/mako_upstream.inc"
  return clamp(sharpened, vec3(0.0f), vec3(1.0f));
}
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
static unsigned seed = 12345;
static float rnd() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; }
static vec3 rnd3() { return {rnd(), rnd(), rnd()}; }
static float ch(vec3 v, int i) { return i == 0 ? v.r : i == 1 ? v.g : v.b; }

TEST_CASE("the reconstruction's weights are upstream's, word for word") {
  const auto ours = read_repo_file("gpu/vk/shaders/mako_scale.comp"), up = read_repo_file("third_party/mako/spatial_scaling.comp");
  CHECK(src_block(ours, "vec4 sharpenedCubicWeights(") == src_block(up, "vec4 sharpenedCubicWeights("));
}

TEST_CASE("the MAKO Scaler's maths") {   // (EXPECT: millions of samples; the first failure ends the run with its line)
  for (int i = 0; i < 200000; i++) {   // the game's 0 to 1: upstream's (its UNORM output holds 0 to 1)
    const vec3 r = {rnd() * 1.4f - 0.2f, rnd() * 1.4f - 0.2f, rnd() * 1.4f - 0.2f};
    const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3();
    const float fx = rnd(), fy = rnd(), sharp = rnd();
    const vec3 o = mako_resolve(r, a, b, c, d, fx, fy, sharp), u = upstream(r, a, b, c, d, vec2{fx, fy}, sharp);
    for (int k = 0; k < 3; k++) EXPECT(std::fabs(ch(o, k) - ch(u, k)) < 1e-5f);
  }
  for (float v : {0.0f, 0.3f, 1.0f, 7.5f}) {   // flat light stays
    const vec3 f(v), o = mako_resolve(f, f, f, f, f, 0.4f, 0.7f, 1.0f);
    CHECK(std::fabs(o.r - v) < 1e-5f * (1 + v));
  }
  for (int i = 0; i < 10000; i++) {   // the same size, no sharpening: the pixel
    const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3(), o = mako_resolve(a, a, b, c, d, 0.0f, 0.0f, 0.0f);
    for (int k = 0; k < 3; k++) EXPECT(std::fabs(ch(o, k) - ch(a, k)) < 1e-5f);
  }
  for (int i = 0; i < 200000; i++) {   // HDR: finite, >= 0, never past the brightest of the four (or 1 under it)
    const float peak = 1.0f + 9.0f * rnd();
    const vec3 r = peak * rnd3(), a = peak * rnd3(), b = peak * rnd3(), c = peak * rnd3(), d = peak * rnd3();
    const vec3 o = mako_resolve(r, a, b, c, d, rnd(), rnd(), 1.0f), hi = max(max(max(a, b), max(c, d)), vec3(1.0f));
    for (int k = 0; k < 3; k++) EXPECT(std::isfinite(ch(o, k)) && ch(o, k) >= 0.0f && ch(o, k) <= ch(hi, k) * 1.00001f);
  }
  for (int i = 0; i < 100000; i++) {   // past the paper white, the same picture brighter is scaled the same
    const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3(), r = rnd3(), hi = max(max(a, b), max(c, d));
    const float k = 1.0f / top_of(hi), fx = rnd(), fy = rnd(), sharp = rnd();
    const vec3 x = mako_resolve(k * r, k * a, k * b, k * c, k * d, fx, fy, sharp);
    const vec3 y = mako_resolve(8.0f * k * r, 8.0f * k * a, 8.0f * k * b, 8.0f * k * c, 8.0f * k * d, fx, fy, sharp);
    for (int j = 0; j < 3; j++)   // (a channel under the clamp in both)
      if (ch(x, j) < ch(k * hi, j) * 0.999f && ch(y, j) < 8.0f * ch(k * hi, j) * 0.999f) EXPECT(std::fabs(ch(y, j) - 8.0f * ch(x, j)) < 1e-3f);
  }
}
#else
TEST_CASE("mako_scale.comp compiles, as it is and with MAKO_RGBA16F") {
  TempDir dir;
  for (const char* d : {"", "-DMAKO_RGBA16F "}) {
    CAPTURE(d);
    CHECK(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 " + d + "-o \"" + (dir / "s.spv") + "\" \"" +
                      repo_path("gpu/vk/shaders/mako_scale.comp") + "\"") == 0);
  }
}
#endif
