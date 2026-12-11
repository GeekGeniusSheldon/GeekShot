"""The see-through effects the game lays on a surface win the depth test at every camera jitter step (gpu/vk/jitter_tie_bias.h,
vk_draw.cpp tie_bias_wanted and dynamic_state).

The light wall in the Master Sword cutscene stands on the platform's rim with no depth bias of its own: blended over what is
there, testing the scene's depth LESS_OR_EQUAL, not writing it. Without the temporal upscalers' camera jitter, which of the
two equal depths wins never changes. With it the winner flips every frame and the wall's foot goes dark in flashes, with
every temporal upscaler and never with Upscaler Off. Its LESS_OR_EQUAL is the game asking to win such a tie: while the
scene's camera carries a jitter it gets the game's own decal bias (constant -5, slope -0.5). A draw with a bias of its own
(the game's or a mod's), one that writes depth, does not read what is under it, tests anything else or draws on another
depth, and every draw while no jitter is on, keeps what the game set. RX_VK_JITTER_TIE_BIAS=0 turns it off.

Three parts:
- the rule (C++, tests/test_jitter_tie_bias.cpp): every condition, the switch's included, and the published key;
- the replay's own code for a draw, cut out of the source and run with stand-ins for the game's state, the scene camera
  and the Vulkan calls, the switch on and off in their own processes: the scene draw publishing its camera's answer
  (vk_temporal.cpp temporal_note_tie_scene: only for a projection offset that is one of the host's jitter phases, on level
  0 layer 0), tie_bias_wanted and tie_reads_destination, and dynamic_state's lines (the decision, its fast path, the
  game's bias, the tie bias, the bias commands, what it remembers) over consecutive draws and frames: the bias the command
  buffer gets, also when the next draw's packed state is the same; with the switch off, none (main's commands);
- the decision over each condition (compare op, depth write and test, the game's offset, a mod's override, the blend's
  channels, level and layer, FSR 3.1's own camera), the switch on and off; and the glue: the three scene draw places publish.
No game or GPU required.

python -I -B tests/test_jitter_tie_bias.py [--cxx g++] [--headers <Vulkan headers>]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]   # (draw_key.h includes Vulkan's)

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def cut(text, start, end, after=0):
    """text from the line that starts with start up to and including the first line after it that starts with end"""
    i = text.index(start, after)
    lines = text[i:].split("\n")
    for n, line in enumerate(lines[1:], 1):
        if line.startswith(end):
            return "\n".join(lines[:n + 1]) + "\n"
    raise SystemExit("no line starting %r after %r" % (end, start))


def check_glue(draw):
    state = block(draw, "void dynamic_state(VkCommandBuffer cmd")
    decide = "const bool tie = tie_bias_wanted(s, at, p, hooks, pipeline_hooks);"
    if decide not in state or not state.index(decide) < state.index("if (!dump_on() && !(pipeline_hooks"):
        raise SystemExit("dynamic_state must decide the tie bias before its fast path")
    # (each scene draw publishes its camera's answer after taking it, at each of the scene draw's three places; a draw reads
    # it in one load, no lock)
    for call in ("temporal_note_tie_scene(at.depth, at.depth_level, at.depth_layer, tie_wide());",
                 "fsr3_inputs::note_tie_scene(at.depth, at.depth_level, at.depth_layer, tie_wide());"):
        if draw.count(call) != 3:
            raise SystemExit("the scene draws do not all publish the tie key (%r: %d of 3)" % (call, draw.count(call)))
    for path, name in ((VK / "vk_temporal.cpp", "bool temporal_scene_depth_jittered("),
                       (VK / "vk_fsr3_inputs.cpp", "bool scene_depth_jittered(")):
        if "lock" in block(path.read_text(encoding="utf-8"), name):
            raise SystemExit("%s: %s takes a lock" % (path.name, name))
    switches = (VK / "switches.def").read_text(encoding="utf-8")
    if "SW(RX_VK_JITTER_TIE_BIAS, kill, bool," not in switches:
        raise SystemExit("switches.def has no row for RX_VK_JITTER_TIE_BIAS")


def fixture(draw):
    """The replay's own code for one draw: the scene camera's published answer (vk_temporal.cpp temporal_note_tie_scene and
    temporal_scene_depth_jittered, vk_fsr3_inputs.cpp's pair), the decision (tie_switch_on, tie_bias_wanted,
    tie_reads_destination) and dynamic_state's own lines for the bias (the decision, its fast path, the game's bias, the tie
    bias, the bias commands, what it remembers), with stand-ins for the game's state, the camera and the Vulkan calls"""
    state = block(draw, "void dynamic_state(VkCommandBuffer cmd")
    macro = next(line for line in draw.splitlines() if line.startswith("#define DYN_CHANGED"))
    dynfast = cut(draw, "constexpr int kDynF", "};")
    decide = next(line for line in state.splitlines() if line.startswith("    const bool tie = tie_bias_wanted(")) + "\n"
    fast = cut(state, "    if (!dump_on() && !(pipeline_hooks", "    }")
    game = cut(state, "    d.bias[0] = s.poly_offset[1]", "    d.bias_en = s.poly.offset_en != 0;")
    tie = cut(state, "        if (tie) {", "        }")
    commands = cut(state, "    if (DYN_CHANGED(bias)) vkCmdSetDepthBias(", "    if (DYN_CHANGED(bias_en))")
    remember = cut(state, "    cb.dyn = d;", "    ps.wm_or |= cb.dyn_fast.wm0")
    if "cb.dyn_fast.tie" not in remember:
        raise SystemExit("dynamic_state does not remember the tie decision for its fast path")
    temporal = (VK / "vk_temporal.cpp").read_text(encoding="utf-8")
    fsr3 = (VK / "vk_fsr3_inputs.cpp").read_text(encoding="utf-8")
    camera = (block(temporal, "void temporal_note_tie_scene(") + "\n" + block(temporal, "bool temporal_scene_depth_jittered("))
    camera3 = block(fsr3, "void note_tie_scene(") + "\n" + block(fsr3, "bool scene_depth_jittered(")
    return r"""#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include "draw_key.h"
#include "compat/longshot_env.h"
#include "jitter_tie_bias.h"
typedef struct MkwVkJitter { uint32_t width, height, phases; } MkwVkJitter;
namespace mkwvk {
enum { FC_DYN_FAST, FC_DYN_FULL, FC_DYN_CALLS };
#define FINE_N(c, n) ((void)0)
#define FINE_X(c, n) ((void)0)
struct Texture { uint32_t id = 7; };
uint64_t frame_no = 100;
uint64_t texture_frame_no() { return frame_no; }
struct Camera {
    bool valid = false; const Texture* depth = nullptr; uint64_t frame = 0; float jitter[2] = {0, 0}; float projection[16]{};
};
MkwVkJitter engine{};   // (what the chain hands out: 0 with Upscaler Off)
// (the chain's scene camera, as temporal_note_scene_draw left it)
struct State { std::mutex mu; Camera cam; uint64_t cam_takes = 0, tie_seen = 0; std::atomic<uint64_t> jittered_scene{0}; } chain;
State& st() { return chain; }
MkwVkJitter temporal_jitter_sample() { return engine; }
""" + camera + r"""
namespace fsr3_inputs {   // (FSR 3.1's own inputs: no camera here)
struct State { std::mutex mu; Camera cam; uint64_t cam_takes = 0, tie_seen = 0; std::atomic<uint64_t> jittered_scene{0}; } own;
State& st() { return own; }
MkwVkJitter jitter_sample() { return {}; }
""" + camera3 + r"""
}
struct nvn_blend_st { uint8_t src_rgb, dst_rgb, eq_rgb, src_a, dst_a, eq_a; };
struct NvnState {
    struct { uint32_t dt, dw, df; } ds{};
    struct { uint32_t offset_en; } poly{};
    struct { uint32_t blend_en; } color{};
    float poly_offset[3]{};
    nvn_blend_st blend[8]{};
};
struct Targets {
    int n = 1;
    VkFormat color_format[8] = {VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    Texture* depth = nullptr;
    VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
    uint32_t depth_level = 0, depth_layer = 0, width = 3840, height = 2160;
};
struct Program { uint64_t key = 0x123; };
uint32_t target_write_mask(const Program&, const NvnState&, int) { return 0xf; }
struct { bool no_depth = false; } switches;
decltype(switches)& sw() { return switches; }
bool depth_aspect(VkFormat) { return true; }
namespace program_hooks {
struct Targets { uint32_t colors = 0; bool depth = false; uint32_t width = 0, height = 0; };
struct Bias { float constant, clamp, slope; bool on; };
struct Table {
    bool pipelines_by_program = false;
    uint64_t generation = 0;
    bool bias(uint64_t, const Targets&, Bias&) const { return false; }
};
}
""" + block(draw, "bool tie_switch_on(") + "\n" + block(draw, "bool tie_reads_destination(") + "\n" + \
        block(draw, "bool tie_bias_wanted(") + r"""
struct DynState { float bias[3]; VkBool32 bias_en; int n; VkColorComponentFlags wm[8]; };
""" + dynfast + r"""
struct CmdBound { DynState dyn{}; bool dyn_valid = false; DynFast dyn_fast; } cb;
struct { uint32_t wm_or = 0, wm_n = 0; } ps;
bool dump_on() { return false; }
int bias_calls = 0;
float bias_set[3] = {0, 0, 0};
VkBool32 enable_set = 0;
void vkCmdSetDepthBias(int, float c, float k, float sl) { bias_calls++, bias_set[0] = c, bias_set[1] = k, bias_set[2] = sl; }
void vkCmdSetDepthBiasEnable(int, VkBool32 v) { enable_set = v; }
""" + macro + r"""
// (one draw: the same packed state each time, so only what the packed state does not hold can change the bias)
void draw(const NvnState& s, const Targets& at) {
    const int cmd = 1;
    const Program p;
    float df[kDynF] = {};
    uint32_t du[kDynU] = {};
    uint8_t db[160] = {};
    const int nb = 16;
    const program_hooks::Table* hooks = nullptr;
    const bool pipeline_hooks = false;
    const uint64_t hooks_gen = 0;
""" + decide + fast + r"""
    DynState d;
    std::memset(&d, 0, sizeof d);
""" + game + tie + commands + remember + r"""
}
}
using namespace mkwvk;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
Texture scene_depth{7}, other_depth{8};   // (each texture its own creation number, as Texture::id)
NvnState wall() {   // (the light wall's draw: alpha-blended, LESS_OR_EQUAL (NVN 4), depth test on, no write, no offset)
    NvnState s;
    s.ds.dt = 1, s.ds.dw = 0, s.ds.df = 4;
    s.color.blend_en = 1;
    s.blend[0] = {NVN_BLEND_FUNC_SRC_ALPHA, NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA, NVN_BLEND_EQUATION_ADD,
                  NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_EQUATION_ADD};
    return s;
}
// (a frame: the scene camera taken by a draw on scene_depth (level, layer), its view a perspective projection of the shape
// ratio with the offset P[0][2], P[1][2] it carries, as temporal_note_scene_draw leaves it; then that draw publishes by the
// replay's own code. wide: the host's wide ratio, 0 for 16:9 only)
float wide = 0.0f;
void frame(float p02, float p12, uint32_t level = 0, uint32_t layer = 0, float ratio = 16.0f / 9.0f) {
    frame_no++;
    chain.cam = {true, &scene_depth, frame_no, {-p02, -p12}, {}};
    float* p = chain.cam.projection;
    p[0] = 1.0f, p[5] = ratio, p[2] = p02, p[6] = p12, p[10] = -1.0f, p[11] = -0.2f, p[14] = -1.0f;
    chain.cam_takes++;
    temporal_note_tie_scene(&scene_depth, level, layer, wide);
}
float host_offset(int axis, unsigned f) {   // (the host's own jitter for phase f: dlss_jitter_clip's out)
    float px[2];
    dlss_jitter_pixels(f, (int)engine.phases, px);
    return 2.0f * px[axis] / (float)(axis ? engine.height : engine.width);
}
bool biased() { return enable_set == 1 && bias_set[0] == -5.0f && bias_set[1] == 0.0f && bias_set[2] == -0.5f; }
int main(int argc, char** argv) {
    const bool off = argc > 1 && !std::strcmp(argv[1], "off");
    engine = {1920, 1080, 8};   // (DLSS Quality at 4K: a 1920x1080 scene, 8 phases)
    Targets at;
    at.depth = &scene_depth;
    frame(host_offset(0, 3), host_offset(1, 3));
    draw(wall(), at);
    if (off) {   // (RX_VK_JITTER_TIE_BIAS=0: the light wall gets no bias command; main's behaviour)
        CHECK(!biased() && bias_set[0] == 0.0f && enable_set == 0);
        std::puts("the replay's bias with the switch off: none, ok");
        return 0;
    }
    CHECK(biased());                                // (the wall, the jitter on: the bias set)
    const int n = bias_calls;
    draw(wall(), at);
    CHECK(biased() && bias_calls == n);             // (the same draw again: the fast path keeps it)
    Targets other = at;
    other.depth = &other_depth;
    draw(wall(), other);
    CHECK(!biased());                               // (the same packed state on another depth: taken back)
    draw(wall(), at);
    CHECK(biased());
    frame(host_offset(0, 5) + 0.25f, host_offset(1, 5));
    draw(wall(), at);
    CHECK(!biased());                               // (a projection shifted on its own (a mod's lens) plus the jitter)
    frame(0.003f, -0.002f);
    draw(wall(), at);
    CHECK(!biased());                               // (an offset of the game's own, no phase of the host's jitter)
    frame(host_offset(0, 2), host_offset(1, 6));
    draw(wall(), at);
    CHECK(!biased());                               // (x of one phase, y of another: not the host's jitter)
    frame(host_offset(0, 6), host_offset(1, 6));
    draw(wall(), at);
    CHECK(biased());                                // (a later phase of the sequence)
    temporal_note_tie_scene(&scene_depth, 0, 1, wide);   // (a draw on layer 1 that did not take the camera: the key stays)
    draw(wall(), at);
    CHECK(biased());
    frame(host_offset(0, 6), host_offset(1, 6), 0, 1);
    draw(wall(), at);
    CHECK(!biased());                               // (the scene taken on layer 1 of that depth: none for the draw on layer 0)
    temporal_note_tie_scene(&scene_depth, 0, 0, wide);   // (a draw on layer 0 that did not take it: no key from it)
    draw(wall(), at);
    CHECK(!biased());
    frame(host_offset(0, 2), host_offset(1, 2), 0, 0, 21.0f / 9.0f);
    draw(wall(), at);
    CHECK(!biased());                               // (a 21:9 view the hook leaves alone at 16:9: not jittered)
    wide = 21.0f / 9.0f;
    frame(host_offset(0, 2), host_offset(1, 2), 0, 0, 21.0f / 9.0f);
    draw(wall(), at);
    CHECK(biased());                                // (the same view with the host's wide ratio 21:9: jittered)
    wide = 0.0f;
    frame(host_offset(0, 1), host_offset(1, 1));
    engine = {};
    frame(host_offset(0, 1), host_offset(1, 1));
    draw(wall(), at);
    CHECK(!biased());                               // (Upscaler Off: the chain hands out no jitter)
    engine = {1920, 1080, 8};
    frame(host_offset(0, 4), host_offset(1, 4));
    draw(wall(), at);
    CHECK(biased());
    frame_no++;                                     // (a new frame before its scene camera is taken: last frame's key)
    draw(wall(), at);
    CHECK(!biased());
    std::puts("the replay's bias over consecutive draws and frames: ok");
}
"""


def decision(draw):
    """tie_bias_wanted and tie_reads_destination as vk_draw.cpp has them, with draw_key.h's own NVN-to-Vulkan mapping and
    longshot_env.h's own switch words; the game's state, the hooks and the scene cameras' published answer as stand-ins"""
    reads = block(draw, "bool tie_reads_destination(")
    wanted = block(draw, "bool tie_bias_wanted(")
    return r'''#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "draw_key.h"
#include "compat/longshot_env.h"
#include "jitter_tie_bias.h"
namespace mkwvk {
struct Texture { uint32_t id = 7; };
struct nvn_blend_st { uint8_t src_rgb, dst_rgb, eq_rgb, src_a, dst_a, eq_a; };
struct NvnState {
    struct { uint32_t dt, dw, df; } ds{};
    struct { uint32_t offset_en; } poly{};
    struct { uint32_t blend_en; } color{};
    nvn_blend_st blend[8]{};
};
struct Targets {
    int n = 1;
    VkFormat color_format[8] = {VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    Texture* depth = nullptr;
    VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
    uint32_t depth_level = 0, depth_layer = 0, width = 3840, height = 2160;
};
struct Program { uint64_t key = 0x123; };
uint32_t write_mask = 0xf;
uint32_t target_write_mask(const Program&, const NvnState&, int) { return write_mask; }
struct { bool no_depth = false; } switches;
decltype(switches)& sw() { return switches; }
bool depth_aspect(VkFormat) { return true; }
bool chain_jittered = true, fsr3_jittered = false;
bool temporal_scene_depth_jittered(const Texture* d) { return d && chain_jittered; }
namespace fsr3_inputs { bool scene_depth_jittered(const Texture* d) { return d && fsr3_jittered; } }
namespace program_hooks {
struct Targets { uint32_t colors = 0; bool depth = false; uint32_t width = 0, height = 0; };
struct Bias { float constant, clamp, slope; bool on; };
struct Table { bool matches = false; bool bias(uint64_t, const Targets&, Bias& b) const { if (matches) b.on = true; return matches; } };
}
''' + block(draw, "bool tie_switch_on(") + "\n" + reads + "\n" + wanted + r'''
}
using namespace mkwvk;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
Texture scene_depth;
// (the light wall's draw: alpha-blended over what is there, LESS_OR_EQUAL (NVN 4), depth test on, no write, no offset)
NvnState wall() {
    NvnState s;
    s.ds.dt = 1, s.ds.dw = 0, s.ds.df = 4;
    s.color.blend_en = 1;
    s.blend[0] = {NVN_BLEND_FUNC_SRC_ALPHA, NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA, NVN_BLEND_EQUATION_ADD,
                  NVN_BLEND_FUNC_ONE, NVN_BLEND_FUNC_ZERO, NVN_BLEND_EQUATION_ADD};
    return s;
}
bool ask(const NvnState& s, Targets at = {}, const program_hooks::Table* hooks = nullptr) {
    if (!at.depth) at.depth = &scene_depth;
    return tie_bias_wanted(s, at, Program{}, hooks, hooks != nullptr);
}
int main(int argc, char** argv) {
    const bool off = argc > 1 && !std::strcmp(argv[1], "off");
    if (off) {   // (RX_VK_JITTER_TIE_BIAS=0: the light wall's own draw gets none)
        CHECK(!ask(wall()));
        std::puts("tie_bias_wanted with the switch off: ok");
        return 0;
    }
    CHECK(ask(wall()));
    chain_jittered = false;
    CHECK(!ask(wall()));                 // (no jittered scene camera: Upscaler Off, the game's own, MAKO, another view)
    fsr3_jittered = true;
    CHECK(ask(wall()));                  // (FSR 3.1 on its own: its camera's answer)
    fsr3_jittered = false, chain_jittered = true;
    NvnState s = wall();
    s.ds.df = 2;  CHECK(!ask(s));        // (LESS: ties left to the surface)
    s.ds.df = 7;  CHECK(!ask(s));        // (GREATER_OR_EQUAL)
    s = wall(); s.ds.dw = 1;  CHECK(!ask(s));          // (writes depth)
    s = wall(); s.ds.dt = 0;  CHECK(!ask(s));          // (no depth test)
    s = wall(); s.poly.offset_en = 1;  CHECK(!ask(s)); // (the game's own bias)
    program_hooks::Table hook; hook.matches = true;
    CHECK(!ask(wall(), {}, &hook));                    // (a mod's bias override)
    hook.matches = false;
    CHECK(ask(wall(), {}, &hook));                     // (hooks listed, none for it)
    s = wall(); s.color.blend_en = 0;  CHECK(!ask(s)); // (no blending)
    s = wall(); s.blend[0].src_rgb = NVN_BLEND_FUNC_ONE, s.blend[0].dst_rgb = NVN_BLEND_FUNC_ZERO;
    CHECK(!ask(s));                                    // (ONE, ZERO: the colour does not read what is under it)
    s.blend[0].eq_rgb = NVN_BLEND_EQUATION_MAX;  CHECK(ask(s));   // (MAX with ONE, ZERO reads it)
    s = wall(); s.blend[0].src_rgb = NVN_BLEND_FUNC_DST_COLOR, s.blend[0].dst_rgb = NVN_BLEND_FUNC_ZERO;
    CHECK(ask(s));                                     // (a multiply: DST_COLOR, ZERO)
    s = wall(); s.blend[0].src_rgb = NVN_BLEND_FUNC_ONE, s.blend[0].dst_rgb = NVN_BLEND_FUNC_ZERO;
    s.blend[0].src_a = NVN_BLEND_FUNC_SRC_ALPHA_SATURATE;
    CHECK(!ask(s));                                    // (SRC_ALPHA_SATURATE is 1 for the alpha)
    s.blend[0].dst_a = NVN_BLEND_FUNC_ONE;  CHECK(ask(s));        // (the alpha reads what is under it)
    write_mask = 0x7;  CHECK(!ask(s));                 // (but the alpha is not written)
    write_mask = 0xf;
    s = wall(); write_mask = 0;  CHECK(!ask(s));       // (nothing written)
    write_mask = 0xf;
    Targets at; at.depth = &scene_depth; at.depth_layer = 1;  CHECK(!ask(wall(), at));   // (another layer)
    at.depth_layer = 0, at.depth_level = 1;  CHECK(!ask(wall(), at));                  // (another level)
    at = {}; at.depth = nullptr; at.n = 1;
    switches.no_depth = true;  CHECK(!ask(wall()));   // (RX_VK_NO_DEPTH: no depth)
    std::puts("tie_bias_wanted over the light wall's draw and each condition: ok");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--headers", type=Path, help="the Vulkan headers, where the compiler does not find them itself")
    args = parser.parse_args()
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    check_glue(draw)
    with tempfile.TemporaryDirectory(prefix="jitter-tie-bias-") as tmp:
        exe = Path(tmp) / "jitter-tie-bias"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "test_jitter_tie_bias.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        env = {k: v for k, v in os.environ.items() if k != "RX_VK_JITTER_TIE_BIAS"}
        # (the replay's own code for the bias, the switch on (unset) and off, each in its own process: the switch is read once)
        src = Path(tmp) / "replay.cpp"
        src.write_text(fixture(draw), encoding="utf-8")
        exe2 = Path(tmp) / "replay"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable", "-Wno-unused-parameter",
                        "-I", str(VK), *(["-I", str(args.headers)] if args.headers else []), str(src), "-o", str(exe2)],
                       check=True)
        subprocess.run([str(exe2)], check=True, env=env)
        subprocess.run([str(exe2), "off"], check=True, env={**env, "RX_VK_JITTER_TIE_BIAS": "0"})
        # (the decision itself, the switch on (unset) and off, each in its own process: the switch is read once)
        src3 = Path(tmp) / "decision.cpp"
        src3.write_text(decision(draw), encoding="utf-8")
        exe3 = Path(tmp) / "decision"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-I", str(VK),
                        *(["-I", str(args.headers)] if args.headers else []), str(src3), "-o", str(exe3)], check=True)
        subprocess.run([str(exe3)], check=True, env=env)
        subprocess.run([str(exe3), "off"], check=True, env={**env, "RX_VK_JITTER_TIE_BIAS": "0"})
    print("jitter tie bias ok")


if __name__ == "__main__":
    main()
