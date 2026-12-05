"""The Upscaler's MAKO Scaler (gpu/vk/shaders/mako_scale.comp, adapted from third_party/mako/spatial_scaling.comp). The
shader's own functions, compiled as C++: for the game's 0 to 1 picture they give upstream's result; a flat colour stays flat;
at the same size with no sharpening the pixel comes out as it went in; no light goes past the brightest of the four nearest
texels (or 1 under it) or below zero, in HDR too, and past the paper white the picture is sharpened as it is under it. And the
shader compiles in both of its formats. The dispatch (the pipeline, the Sharpness row pushed to it, the picture not sharpened
twice, the linear stretch when it cannot be made) is tests/test_rgba16f_scene_off.py's.

python -I -B tests/test_mako.py [--cxx g++] [--glslang glslangValidator]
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
SHADER = ROOT / "gpu" / "vk" / "shaders" / "mako_scale.comp"
UPSTREAM = ROOT / "third_party" / "mako" / "spatial_scaling.comp"

MORE = r'''
struct vec4 { float x, y, z, w; vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
struct vec2 { float x, y; };
static vec3 operator*(vec3 a, float b) { return a * vec3(b); }
static vec3 operator+(vec3 a, float b) { return a + vec3(b); }
static vec3 operator-(vec3 a, float b) { return a - vec3(b); }
static float dot(vec3 a, vec3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static vec3 mix(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
static float smoothstep(float a, float b, float v) { const float t = clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); }
using std::abs;
'''

FIXTURE = r'''
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
static unsigned seed = 12345;
static float rnd() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; }
static vec3 rnd3() { return {rnd(), rnd(), rnd()}; }
static float ch(vec3 v, int i) { return i == 0 ? v.r : i == 1 ? v.g : v.b; }
int main() {
    for (int i = 0; i < 200000; i++) {
        const vec3 r = {rnd() * 1.4f - 0.2f, rnd() * 1.4f - 0.2f, rnd() * 1.4f - 0.2f};
        const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3();
        const float fx = rnd(), fy = rnd(), sharp = rnd();
        // the game's 0 to 1: upstream's result (its UNORM output holds 0 to 1)
        const vec3 o = mako_resolve(r, a, b, c, d, fx, fy, sharp), u = upstream(r, a, b, c, d, vec2{fx, fy}, sharp);
        for (int k = 0; k < 3; k++) CHECK(std::fabs(ch(o, k) - ch(u, k)) < 1e-5f);
    }
    for (float v : {0.0f, 0.3f, 1.0f, 7.5f}) {   // flat light stays
        const vec3 f(v), o = mako_resolve(f, f, f, f, f, 0.4f, 0.7f, 1.0f);
        CHECK(std::fabs(o.r - v) < 1e-5f * (1 + v));
    }
    // the same size (no fraction, the reconstruction the pixel itself), no sharpening: the pixel
    for (int i = 0; i < 10000; i++) {
        const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3(), o = mako_resolve(a, a, b, c, d, 0.0f, 0.0f, 0.0f);
        for (int k = 0; k < 3; k++) CHECK(std::fabs(ch(o, k) - ch(a, k)) < 1e-5f);
    }
    // HDR: finite, never below zero, never past the brightest of the four (or 1 under it)
    for (int i = 0; i < 200000; i++) {
        const float peak = 1.0f + 9.0f * rnd();
        const vec3 r = peak * rnd3(), a = peak * rnd3(), b = peak * rnd3(), c = peak * rnd3(), d = peak * rnd3();
        const vec3 o = mako_resolve(r, a, b, c, d, rnd(), rnd(), 1.0f);
        const vec3 hi = max(max(max(a, b), max(c, d)), vec3(1.0f));
        for (int k = 0; k < 3; k++) CHECK(std::isfinite(ch(o, k)) && ch(o, k) >= 0.0f && ch(o, k) <= ch(hi, k) * 1.00001f);
    }
    // past the paper white, the same picture brighter is scaled the same
    for (int i = 0; i < 100000; i++) {
        const vec3 a = rnd3(), b = rnd3(), c = rnd3(), d = rnd3(), r = rnd3();
        const vec3 hi = max(max(a, b), max(c, d));
        const float k = 1.0f / top_of(hi), fx = rnd(), fy = rnd(), sharp = rnd();   // (the brightest of them at 1)
        const vec3 x = mako_resolve(k * r, k * a, k * b, k * c, k * d, fx, fy, sharp);
        const vec3 y = mako_resolve(8.0f * k * r, 8.0f * k * a, 8.0f * k * b, 8.0f * k * c, 8.0f * k * d, fx, fy, sharp);
        // (the clamp at 1 or the brightest channel differs between the two: a channel under it in both)
        for (int j = 0; j < 3; j++)
            if (ch(x, j) < ch(k * hi, j) * 0.999f && ch(y, j) < 8.0f * ch(k * hi, j) * 0.999f)
                CHECK(std::fabs(ch(y, j) - 8.0f * ch(x, j)) < 1e-3f);
    }
    std::printf("PASS: MAKO Scaler's maths: upstream's for 0..1, bounded and scale-true in HDR\n");
}
'''


def upstream_resolve(text):
    """Upstream main()'s clamp, anti-ringing and sharpening, as a C++ function: its colour type names and swizzles taken out"""
    body = text[text.index("    Color4 bilinear = mix("):text.index("    imageStore(")]
    body = body.replace("reconstructed.rgb", "reconstructed").replace(".rgb", "")
    body = re.sub(r"\bColor[34]\b", "vec3", body)
    body = re.sub(r"\bColor\(", "float(", body)
    body = re.sub(r"\bColor\b", "float", body).replace("parameters.tuning.x", "sharpness")
    body = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", body)
    return ("static vec3 upstream(vec3 reconstructed, vec3 center00, vec3 center10, vec3 center01, vec3 center11, vec2 fraction,\n"
            "                     float sharpness) {\n" + body +
            "    return clamp(sharpened, vec3(0.0f), vec3(1.0f));\n}\n")


def cxx_of(function):
    return re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", function)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--glslang", default="glslangValidator")
    a = p.parse_args()
    text, up = SHADER.read_text(encoding="utf-8"), UPSTREAM.read_text(encoding="utf-8")
    # the reconstruction's weights are upstream's, word for word
    if block(text, "vec4 sharpenedCubicWeights(") != block(up, "vec4 sharpenedCubicWeights("):
        raise SystemExit("mako_scale.comp's cubic weights are not upstream's")
    fns = "".join("static " + cxx_of(block(text, f)) + "\n" for f in ("float luma(", "float top_of(", "vec3 mako_resolve("))
    fns += upstream_resolve(up)
    with tempfile.TemporaryDirectory(prefix="mako-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture"
        cpp.write_text(SHIM + MORE + fns + FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
        glslang = shutil.which(a.glslang)
        for d in ([], ["-DMAKO_RGBA16F"]) if glslang else ():
            r = subprocess.run([glslang, "-V", "--target-env", "vulkan1.3", *d, "-o", str(Path(tmp) / "s.spv"), str(SHADER)],
                               capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("mako_scale.comp does not compile: " + r.stdout + r.stderr)


if __name__ == "__main__":
    main()
