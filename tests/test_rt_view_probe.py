"""The ray tracing's view is the scene's camera, not a probe's drawn before it (gpu/vk/vk_rt_mask.cpp mask_note_draw).

rt::view() is the frame's camera every ray-traced part reads (its matrices, depth, size and View::cut_epoch, the count of
cuts that drops their histories). mask_note_draw takes it from the first draw of a frame into a scene-format colour and depth
target whose camera block names that target's size, and a later, larger target takes it over. In Market_Child the game
draws a 128 x 128 environment probe at the player before the scene on most frames, with a camera of its own 3.8 m from the
scene's. It passed every check, so each such frame took the probe's camera first: the view's eye, matrices and size were the
probe's until the scene's draw, the cut count went up and back down, and a "vk: rt: a cut ... the camera jumped" line was
logged each frame, 40 in the Market's first second, the log's cap (a player's RX 9070 XT log and this PC's alike). The
scene part (vk_rt_scene.cpp) had already left that probe out: nothing under 320 x 180 is a scene.

This compiles the real mask_note_draw, inverse, View, DrawTargets and State's camera fields cut from the source, with
stand-ins for the game's memory, the frame counter and the log, and plays frames:
  - the scene alone, then the probe before the scene for six frames: the view stays the scene's (eye, size) after every draw,
    the cut count does not move, no cut is logged;
  - the scene's camera jumping 10 m: one cut, counted at once and logged once, for that frame;
  - a 640 x 360 target with another camera drawn before the scene (larger than the floor): the frame still ends on no cut,
    and none is logged (a cut is logged by the camera the frame ends with);
  - a scene of 427 x 240 (1280 x 720 at a third: the lowest dynamic resolution) is still the view;
and checks that the scene part keeps the same floor. Broken copies (no floor, a floor that refuses a third of 720p) must fail.

    python -I -B tests/test_rt_view_probe.py [--cxx CXX]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block, between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
MASK, HEADER, SCENE = VK / "vk_rt_mask.cpp", VK / "vk_rt.h", VK / "vk_rt_scene.cpp"

FIXTURE = r'''
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using VkFormat = int;
using VkImageView = void*;
constexpr VkFormat VK_FORMAT_UNDEFINED = 0, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
#define VK_NULL_HANDLE nullptr

namespace mkwvk {
struct Texture { int id; };
struct Program { uint64_t key = 0; };
struct DrawArgs {};
struct nvn_p_bind_buf { uint64_t addr = 0, size = 0; };
struct NvnState { nvn_p_bind_buf ubo[6][18]; };

static uint64_t g_frame = 0;
static std::map<uint64_t, std::vector<float>> g_blocks;   // (the game's camera blocks, by address)
static std::vector<std::string> g_log;
uint64_t texture_frame_no() { return g_frame; }
uint64_t texture_destroy_generation() { return 0; }
bool ub_read(uint64_t addr, void* dst, uint64_t n) {
    auto it = g_blocks.find(addr);
    if (it == g_blocks.end() || it->second.size() * 4 < n) return false;
    std::memcpy(dst, it->second.data(), n);
    return true;
}
void logf(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_log.push_back(line);
}

namespace rt {
inline bool log_on() { return false; }
uint64_t history_epoch() { return 0; }
inline bool scene_color(VkFormat f) { return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32; }
/*FLOOR*/
/*VIEW*/;
/*TARGETS*/;
namespace {
/*STATE*/
    // (the pass's fields are not the view's)
};
State& st() {
    static State s;
    return s;
}
/*INVERSE*/
}  // namespace
const View& view() { return st().view; }
/*NOTE*/
}  // namespace rt
}  // namespace mkwvk

using namespace mkwvk;
using namespace mkwvk::rt;

static int failed = 0;
#define CHECK(c, ...) do { if (!(c)) { failed++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// A camera block as the game's (vk_temporal.cpp's rule): the view 3 x 4 at 0, the view-projection at 0x30, the projection at
// 0x70 (its w row 0 0 -1 0 at 0xa0), the target's size at 0x120. The camera looks down -z from `eye`
static uint64_t camera(uint64_t addr, uint32_t w, uint32_t h, float ex, float ey, float ez) {
    std::vector<float> c(0x230 / 4, 0.0f);
    const float V[16] = {1, 0, 0, -ex, 0, 1, 0, -ey, 0, 0, 1, -ez, 0, 0, 0, 1};
    const float n = 0.1f, f = 1000.0f, t = 1.0f / std::tan(0.5f), a = (float)w / (float)h;
    const float P[16] = {t / a, 0, 0, 0, 0, t, 0, 0, 0, 0, (f + n) / (n - f), 2 * f * n / (n - f), 0, 0, -1, 0};
    for (int i = 0; i < 12; i++) c[i] = V[i];
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++) {
            float s = 0;
            for (int i = 0; i < 4; i++) s += P[r * 4 + i] * V[i * 4 + col];
            c[0x30 / 4 + r * 4 + col] = s;
        }
    for (int i = 0; i < 16; i++) c[0x70 / 4 + i] = P[i];
    c[0x120 / 4] = (float)w, c[0x124 / 4] = (float)h;
    g_blocks[addr] = c;
    return addr;
}

static Texture colour{1}, depth{2};
static void draw(uint64_t key, uint32_t w, uint32_t h, uint64_t block) {
    NvnState s{};
    s.ubo[0][0].addr = block, s.ubo[0][0].size = 0x230;
    Program p;
    p.key = key;
    DrawArgs d;
    DrawTargets at{};
    at.n = 1, at.color[0] = &colour, at.color_format[0] = VK_FORMAT_B10G11R11_UFLOAT_PACK32, at.depth = &depth;
    at.width = w, at.height = h;
    mask_note_draw(s, p, d, at);
}
static bool eye_is(const float* e, float x, float y, float z) {
    return std::fabs(e[0] - x) < 0.01f && std::fabs(e[1] - y) < 0.01f && std::fabs(e[2] - z) < 0.01f;
}
static int cuts_logged() {
    int n = 0;
    for (const std::string& l : g_log) n += l.find("vk: rt: a cut") != std::string::npos;
    return n;
}

int main() {
    const float EX = -1.74f, EY = 103.81f, EZ = 67.79f;     // (the Market's scene camera)
    const float PX = -1.74f, PY = 103.48f, PZ = 64.00f;     // (its probe's, at the player)
    const uint64_t scene = camera(0x1000, 1280, 720, EX, EY, EZ), probe = camera(0x2000, 128, 128, PX, PY, PZ);
    for (g_frame = 1; g_frame <= 3; g_frame++) draw(0xa, 1280, 720, scene);
    const uint64_t epoch = view().cut_epoch;
    const int before = cuts_logged();
    CHECK(view().valid && view().width == 1280 && eye_is(view().eye, EX, EY, EZ), "the scene's view is not taken");
    for (g_frame = 4; g_frame <= 9; g_frame++) {
        draw(0xb, 128, 128, probe);   // (the probe first, as in the Market)
        CHECK(view().width == 1280 && eye_is(view().eye, EX, EY, EZ),
              "frame %llu: after the 128 x 128 probe's draw the view is %ux%u at %.2f %.2f %.2f, not the scene's",
              (unsigned long long)g_frame, view().width, view().height, view().eye[0], view().eye[1], view().eye[2]);
        CHECK(view().cut_epoch == epoch, "frame %llu: the probe's draw moved the cut count %llu -> %llu",
              (unsigned long long)g_frame, (unsigned long long)epoch, (unsigned long long)view().cut_epoch);
        draw(0xa, 1280, 720, scene);
        CHECK(view().width == 1280 && view().frame == g_frame && view().cut_epoch == epoch,
              "frame %llu: the scene's draw did not leave its own view and no cut", (unsigned long long)g_frame);
    }
    g_frame = 10;
    draw(0xa, 1280, 720, scene);
    CHECK(cuts_logged() == before, "the probe's frames logged %d cuts (none were)", cuts_logged() - before);
    const size_t mark = g_log.size();

    // (a real jump: 10 m in a frame. One cut, counted at once, logged once for frame 11 by the next frame's start)
    const uint64_t far = camera(0x3000, 1280, 720, EX + 10.0f, EY, EZ);
    g_frame = 11;
    draw(0xa, 1280, 720, far);
    CHECK(view().cut_epoch == epoch + 1, "a 10 m jump was not a cut at once (count %llu, was %llu)",
          (unsigned long long)view().cut_epoch, (unsigned long long)epoch);
    for (g_frame = 12; g_frame <= 13; g_frame++) draw(0xa, 1280, 720, far);
    CHECK(view().cut_epoch == epoch + 1, "the cut count moved again after the jump");
    {
        int n = 0, at11 = 0;
        for (size_t i = mark; i < g_log.size(); i++)
            if (g_log[i].find("vk: rt: a cut") != std::string::npos) n++, at11 += g_log[i].find("(frame 11)") != std::string::npos;
        CHECK(n == 1 && at11 == 1, "the jump was logged %d times (%d for frame 11), not once for frame 11", n, at11);
    }

    // (a larger second camera, 640 x 360, over the floor, before the scene: the frame still ends on the scene's, no cut)
    const uint64_t half = camera(0x4000, 640, 360, EX + 10.0f, EY + 5.0f, EZ);
    const uint64_t e2 = view().cut_epoch;
    const int logged = cuts_logged();
    for (g_frame = 14; g_frame <= 17; g_frame++) {
        draw(0xc, 640, 360, half);
        draw(0xa, 1280, 720, far);
        CHECK(view().cut_epoch == e2 && view().width == 1280, "frame %llu: a 640 x 360 camera before the scene left a cut",
              (unsigned long long)g_frame);
    }
    g_frame = 18;
    draw(0xa, 1280, 720, far);
    CHECK(cuts_logged() == logged, "a 640 x 360 camera drawn before the scene logged %d cuts (the frames ended on none)",
          cuts_logged() - logged);

    // (the lowest dynamic resolution: 1280 x 720 at a third is still a scene)
    const uint64_t low = camera(0x5000, 427, 240, EX + 10.0f, EY, EZ);
    for (g_frame = 19; g_frame <= 20; g_frame++) draw(0xa, 427, 240, low);
    CHECK(view().width == 427 && view().frame == 20, "a 427 x 240 scene (720p at a third) is not the view");

    if (!failed) printf("ok\n");
    return failed ? 1 : 0;
}
'''


def default_cxx():
    return os.environ.get("CXX") or ("clang++" if shutil.which("clang++") and not shutil.which("g++") else "g++")


def fixture(mask, header):
    floor = re.search(r"^constexpr uint64_t kSceneMinArea = [^;]+;", header, re.M)
    state = between(mask, "struct State {", "    // (the pass)", where=MASK)
    return (FIXTURE.replace("/*FLOOR*/", floor.group(0) if floor else "")
            .replace("/*VIEW*/", block(header, "struct View {", where=HEADER))
            .replace("/*TARGETS*/", block(header, "struct DrawTargets {", where=HEADER))
            .replace("/*STATE*/", state)
            .replace("/*INVERSE*/", block(mask, "bool inverse(const float* m, double* inv) {", where=MASK))
            .replace("/*NOTE*/", block(mask, "void mask_note_draw(const NvnState& s, const Program& p,", where=MASK)))


def compiled_problems(cxx, mask, header):
    with tempfile.TemporaryDirectory(prefix="rt-view-probe-") as tmp:
        cpp, exe = Path(tmp) / "view.cpp", Path(tmp) / "view.exe"
        cpp.write_text(fixture(mask, header), encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                            "-Wno-unused-parameter", str(cpp), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            return ["mask_note_draw did not compile:\n" + r.stdout + r.stderr]
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        if r.returncode or r.stdout.strip() != "ok":
            return [x for x in r.stdout.strip().splitlines() if x] or ["the cases did not run: %d %s" % (r.returncode, r.stderr)]
    return []


def source_problems(scene):
    if not re.search(r"area < kSceneMinArea\b", scene):
        return ["the scene part does not keep the same floor (vk_rt_scene.cpp: area < kSceneMinArea)"]
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cxx", default=default_cxx())
    a = ap.parse_args()
    mask, header, scene = (f.read_text(encoding="utf-8") for f in (MASK, HEADER, SCENE))
    failed = source_problems(scene) + compiled_problems(a.cxx, mask, header)
    broken = {
        "no floor": (mask.replace("(uint64_t)at.width * at.height < kSceneMinArea", "false"), header),
        "a floor over a third of 720p": (mask, header.replace("kSceneMinArea = 320 * 180;", "kSceneMinArea = 640 * 360;")),
    }
    if not failed:
        for what, (m, h) in broken.items():
            if (m, h) == (mask, header):
                failed.append("the broken copy '%s' could not be made (the source changed?)" % what)
            elif not compiled_problems(a.cxx, m, h):
                failed.append("the broken copy '%s' passed" % what)
    if failed:
        print("FAIL: test_rt_view_probe\n  " + "\n  ".join(failed))
        return 1
    print("PASS: the ray tracing's view stays the scene's when a probe or a second camera draws first; one cut logged per jump")
    return 0


if __name__ == "__main__":
    sys.exit(main())
