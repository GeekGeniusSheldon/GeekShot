"""The Sharpness row (gpu/vk/shaders/sharpen.comp, gpu/vk/vk_sharpen.cpp): AMD's RCAS over the 3D scene, before the HUD.
The shader's own functions, compiled as C++: the picture unchanged at 0, never outside 0..1, and unlike the window pass it
replaces, it changes a thin line and a texture's detail (that one held every pixel to its neighbours' lightest and darkest, so
those came out as they went in). In HDR, under the paper white as in SDR, and no light brighter than the brightest beside it.
The packed picture's step: what did not change stays, cut off or rounded by the driver. The sky is where the depth holds its
far end, of the game's own camera (a far plane at 1000 m, not endless), and gets none; what is far and an outline against
something far less. And the wiring: the dispatch path sharpens the upscaled picture before the mods'
effects and frame generation's HUD-less copy, and the window pass, which has the HUD in it, no longer does.

python -I -B tests/test_sharpen.py [--cxx g++] [--glslang glslangValidator]
"""
import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402
from test_fg_scale_sharpen import SHIM   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

MORE = r'''
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
using std::abs;
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static vec3 sqrt(vec3 a) { return {std::sqrt(a.r), std::sqrt(a.g), std::sqrt(a.b)}; }
static vec3 log2(vec3 a) { return {std::log2(a.r), std::log2(a.g), std::log2(a.b)}; }
static vec3 exp2(vec3 a) { return {std::exp2(a.r), std::exp2(a.g), std::exp2(a.b)}; }
static vec3 floor(vec3 a) { return {std::floor(a.r), std::floor(a.g), std::floor(a.b)}; }
static float smoothstep(float a, float b, float v) { const float t = clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); }
'''

FIXTURE = r'''
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
static unsigned seed = 12345;
static float rnd() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; }
static vec3 rnd3() { return {rnd(), rnd(), rnd()}; }
static float ch(vec3 v, int i) { return i == 0 ? v.r : i == 1 ? v.g : v.b; }
int main() {
    for (int i = 0; i < 200000; i++) {
        const vec3 c = rnd3(), n = rnd3(), s = rnd3(), w = rnd3(), e = rnd3();
        for (float a : {0.0f, 0.1f, 0.5f, 1.0f}) {
            const vec3 o = rcas(c, n, s, w, e, a);
            for (int k = 0; k < 3; k++) {
                CHECK(std::isfinite(ch(o, k)) && ch(o, k) >= 0.0f && ch(o, k) <= 1.0f + 1e-4f);   // (never past the peak)
                if (a == 0.0f) CHECK(ch(o, k) == ch(c, k));
            }
        }
    }
    for (float v : {0.0f, 0.25f, 0.5f, 1.0f}) {   // flat light stays
        const vec3 f(v), o = rcas(f, f, f, f, f, 1.0f);
        CHECK(std::fabs(o.r - v) < 1e-4f);
    }
    // a thin line lighter and one darker than its sides: more so, and more with the setting
    float light = 0.65f, dark = 0.40f;
    for (float a : {0.25f, 0.5f, 1.0f}) {
        const float l = rcas(vec3(0.65f), vec3(0.65f), vec3(0.65f), vec3(0.40f), vec3(0.40f), a).r;
        const float d = rcas(vec3(0.40f), vec3(0.40f), vec3(0.40f), vec3(0.65f), vec3(0.65f), a).r;
        CHECK(l > light && d < dark);
        light = l, dark = d;
    }
    CHECK(light > 0.70f && dark < 0.35f);
    // one lone pixel is taken for noise: less than AMD's lobe without the limiter gives it
    CHECK(rcas(vec3(0.60f), vec3(0.5f), vec3(0.5f), vec3(0.5f), vec3(0.5f), 1.0f).r < 0.75f);
    // HDR: a neighbourhood under the paper white by the same range as SDR; past it, no brighter than its brightest
    CHECK(range_of(vec3(0.2f), vec3(0.4f), vec3(0.9f), vec3(0.1f), vec3(1.0f)) == 1.0f);
    for (int i = 0; i < 100000; i++) {
        const float peak = 1.0f + 9.0f * rnd();
        const vec3 c = peak * rnd3(), n = peak * rnd3(), s = peak * rnd3(), w = peak * rnd3(), e = peak * rnd3();
        const float range = range_of(c, n, s, w, e);
        const vec3 r = rcas(sqrt(c / range), sqrt(n / range), sqrt(s / range), sqrt(w / range), sqrt(e / range), 1.0f);
        for (int k = 0; k < 3; k++) CHECK(std::isfinite(ch(r, k)) && ch(r, k) * ch(r, k) * range <= range * 1.0002f);
    }
    // the packed picture's step: a value it holds, gone through the square root and back, is put on itself again, so a driver
    // that cuts the rest off keeps it too (without it about a quarter of them came out a step darker)
    int moved = 0;
    for (int ex = -9; ex <= 3; ex++)
        for (int m = 0; m < 64; m++) {
            const float v = std::ldexp(1.0f + m / 64.0f, ex), b = std::ldexp(1.0f + (m / 2) / 32.0f, ex);
            const vec3 q = sqrt(vec3(v, v, b)), back = q * q, put = packed_step(back);
            CHECK(put.r == v && put.g == v && put.b == b);
            moved += back.r < v;
        }
    CHECK(moved > 50);   // (the trouble is there to be caught)
    CHECK(packed_step(vec3(0.0f)).r == 0.0f);
    // by depth: the game's camera (near 0.1, far 1000.5: d = a + b / v), whose far end is the sky; far ground is not
    const float b = -0.1f * 1000.5f / (1000.5f - 0.1f), a = -b / 0.1f;   // (d 0 at the near plane, 1 at the far one)
    const auto distance = [&](float d) { return b / (d - a); };
    CHECK(std::fabs(distance(1.0f) - 1000.5f) < 1.0f);
    CHECK(is_sky(distance(1.0f), distance(1.0f)) == 1.0f && is_sky(900.0f, distance(1.0f)) == 0.0f && is_sky(1e9f, 1e9f) == 1.0f);
    CHECK(depth_share(1000.5f, 1000.5f, 1.0f) == 0.0f);      // all sky
    CHECK(depth_share(4.9f, 5.1f, 0.0f) == 1.0f);            // close by
    CHECK(std::fabs(depth_share(495.0f, 505.0f, 0.0f) - kFarShare) < 1e-5f);
    CHECK(depth_share(5.0f, 60.0f, 0.0f) == kOutlineShare);  // an outline against far ground
    const float edge0 = depth_share(5.0f, 1000.5f, 0.2f), edge4 = depth_share(5.0f, 1000.5f, 0.8f);
    CHECK(edge0 > edge4 && edge4 > 0.0f && edge0 < kOutlineShare);   // against the sky: less by its share, no step to none
    float last = 2.0f;
    for (float v = 1.0f; v < 400.0f; v += 1.0f) {   // (no step: it fades)
        const float d = depth_share(v, v, 0.0f);
        CHECK(d <= last + 1e-6f && d >= kFarShare - 1e-6f && (last > 1.5f || last - d < 0.02f));
        last = d;
    }
    std::printf("PASS: rcas() stays inside 0..1, sharpens thin lines, and takes less by the depth\n");
}
'''


# make_format over stand-ins: which of the two pipelines a device gets, for (the feature, the format, its shader made)
DEVICES = r'''
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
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
@FUNCTIONS@
int main(int, char** v) {   // feature, format, packed builds, rgba builds -> packed sharpened, rgba sharpened
    dev.features.shaderStorageImageExtendedFormats = v[1][0] == '1', stores = v[1][1] == '1';
    builds[0] = v[1][2] == '1', builds[1] = v[1][3] == '1';
    State s;
    for (int again = 0; again < 2; again++) {
        CHECK(make_format(s, false) == (v[2][0] == '1'));
        CHECK(make_format(s, true) == (v[2][1] == '1'));
    }
    CHECK(tries[0] == (v[1][0] == '1' && v[1][1] == '1') && tries[1] == 1);   // (never on a device that lacks it, and once)
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--glslang", default="glslangValidator")
    a = p.parse_args()
    comp = VK / "shaders" / "sharpen.comp"
    text = comp.read_text(encoding="utf-8")
    consts = "".join("static " + m + "\n" for m in re.findall(r"^const float [^;]*;", text, re.M))
    fns = "".join("static " + block(text, f) + "\n" for f in ("vec3 rcas(", "float is_sky(", "float depth_share(", "float top_of(", "float range_of(", "vec3 packed_step("))
    with tempfile.TemporaryDirectory(prefix="sharpen-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture"
        # (GLSL's names near and far are macros in some Windows headers; none is included here)
        cpp.write_text(SHIM + MORE + consts + fns + FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-unused-function",
                        "-Wno-unused-const-variable", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        vk = (VK / "vk_sharpen.cpp").read_text(encoding="utf-8")
        cut = "\n".join("static " + block(vk, f) for f in ("bool packed_stores(", "bool make_format("))
        cpp, exe = Path(tmp) / "devices.cpp", Path(tmp) / "devices"
        cpp.write_text(DEVICES.replace("@FUNCTIONS@", cut), encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", str(cpp), "-o", str(exe)], check=True)
        for device, sharpened in (("1111", "11"), ("0111", "01"), ("1011", "01"), ("1101", "01"), ("1110", "10")):
            subprocess.run([str(exe), device, sharpened], check=True)
        glslang = shutil.which(a.glslang)
        for d in ([], ["-DSHARPEN_RGBA16F"]) if glslang else ():
            r = subprocess.run([glslang, "-V", "--target-env", "vulkan1.2", *d, "-o", str(Path(tmp) / "s.spv"), str(comp)],
                               capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("sharpen.comp does not compile: " + r.stdout + r.stderr)

    source = comp.read_text(encoding="utf-8")
    if "return abs(signed_light(at));" not in source or "mix(o, -o, lessThan(signed_light(g), vec3(0.0)))" not in source:
        raise SystemExit("light below zero (the game's own network, in RGBA16F) is cut to black, or loses its sign")

    fin = block((VK / "vk_draw.cpp").read_text(encoding="utf-8"), "static void finish_upscale_picture(")
    at = [fin.find(x) for x in ("world_layer_run(", "sharpen_run(", "fx_run(", "reshade::record(", "framegen_hud_before(")]
    if -1 in at or at != sorted(at):
        raise SystemExit("finish_upscale_picture does not sharpen after the world layer and before the effects, ReShade and the HUD copy")
    if "!sharpen_on()" not in block((VK / "vk_draw.cpp").read_text(encoding="utf-8"), "static Texture* upscale_picture("):
        raise SystemExit("upscale_picture finds no picture for the Sharpness row alone")
    if "sharpness" in block((VK / "vk_framegen.cpp").read_text(encoding="utf-8"), "VkImage framegen_scale("):
        raise SystemExit("the window pass reads the Sharpness row: the HUD would be sharpened, and the scene twice")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    if "temporal_note_picture(dst, 0)" not in block(draw, "bool upscale_stub("):
        raise SystemExit("upscale_stub notes no picture: no depth with the game's own upscaler where its networks are left out")
    note = block((VK / "vk_temporal.cpp").read_text(encoding="utf-8"), "void temporal_note_scene_draw(")
    if "Camera& k = sharpen_only ? s.world_cam : s.cam;" not in note or "if (sharpen_only) return;" not in note:
        raise SystemExit("a scene only the Sharpness row takes gives its camera to an upscaler, an effect or ReShade")
    if "in->width != sc.width || in->height != sc.height" not in (VK / "vk_sharpen.cpp").read_text(encoding="utf-8"):
        raise SystemExit("the scene's depth is used for a picture upscaled from another")
    print("PASS: the 3D scene is sharpened before the HUD, and only there")


if __name__ == "__main__":
    main()
