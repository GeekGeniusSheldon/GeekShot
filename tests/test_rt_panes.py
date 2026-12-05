"""The glowing surfaces and windows of the lantern lights (gpu/vk/rt_emitters_policy.h make_pane, rt_emit_islands.h, vk_rt_emit.cpp lit_of, vk_rt_emitters.cpp pane_draw): the rules built as C++ and
run on invented triangles (tests/test_rt_panes.cpp: islands and shapes, which shape is a pane, the light made, the panes a bulb covers, the record, the grid), and, read from the sources, that the
hook hands lit draws to the pane rule, that the light's arithmetic is the policy's in the shaders, that characters and blended draws are left out, and that nothing is tuned by a switch. No game,
GPU or Vulkan.

python -I -B tests/test_rt_panes.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test_rt_panes.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_panes.cpp"), "-o", str(exe)], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_panes.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_panes.cpp failed:\n" + r.stderr + r.stdout)

    policy = (VK / "rt_emitters_policy.h").read_text(encoding="utf-8")
    lights = (VK / "rt_lights_policy.h").read_text(encoding="utf-8")
    glsl = (VK / "shaders" / "rt_lights.glsl").read_text(encoding="utf-8")
    emitters = (VK / "vk_rt_emitters.cpp").read_text(encoding="utf-8")
    emit = (VK / "vk_rt_emit.cpp").read_text(encoding="utf-8")
    emit_h = (VK / "vk_rt_emit.h").read_text(encoding="utf-8")

    # 1. the numbers the docs state
    for decl in ("kPaneShare = 0.5f", "kPaneGain = 1.0f", "kPaneAreaMin = 0.04f", "kPaneAreaMax = 400.0f", "kPaneTrisMax = 1024", "kFlat = 0.6f", "kWindowFlatMin = 0.95f", "kWindowBoundMax = 16.0f",
                 "kPaneStop = 0.2f", "kInsideSlack = 0.3f", "kPaneMin = 0.02f", "kDrawTrisMax = 4096"):
        need(decl in policy, "rt_emitters_policy.h: " + decl + " is not the constant the docs state")
    need("getenv" not in policy and "getenv" not in (VK / "rt_emit_islands.h").read_text(encoding="utf-8"), "a pane's number is tuned by a switch")

    # 2. the shader's area light is the C++'s: the window, A |cos| / (pi d^2 + A), both sides, the sphere's own otherwise
    need("if (g.area > 0.0f) return window(g.inv_range, d) * std::fabs(cos_e) * g.area / (3.14159265f * d * d + g.area);" in lights, "rt_lights_policy.h: the area light's attenuation")
    need("if (l.area > 0.0) return win * abs(cos_e) * l.area / (3.14159265 * d * d + l.area);" in glsl, "rt_lights.glsl: the area light's attenuation is not the policy's")
    need("l.colour * rt_light_attenuation(l, d, -dot(l.normal, to_light))" in glsl and "const float cos_e = -(g.normal[0] * to_light[0]" in lights, "the cosine is not the one between the normal and the way from the light")
    need("l.area = uintBitsToFloat(rt_grid[w + 11u]);" in glsl and "float normal[3], area;" in lights, "the record's last words")

    # 3. the hook: a lit draw (it binds the game's light table) is looked at by the pane rule after the lamps are read; blended and skinned draws are left out; lit_of is asked
    at = emitters.index("void draw(const NvnState& s, const Program& p, const DrawArgs& d) {")
    need("read_lamps(L, s, frame);\n        pane_draw(L, s, p, d, frame);" in emitters[at:at + 600], "draw() does not hand a lit draw to pane_draw after reading the lamps")
    body = emitters[emitters.index("void pane_draw("):at]
    need("if (s.color.blend_en & 1) return;" in body, "pane_draw takes a blended draw")
    need("RGBA16UI" in body and "s.nvattr >= 7" in body, "pane_draw takes a skinned draw (a character's vertices are placed by its bones)")
    need("emit::lit_of(s, p, lit) != emit::LitAnswer::kYes" in body and "emit::geometry_key(s, d)" in body and "emit::triangles_of(s, d, true, rt_emitters::kDrawTrisMax, world)" in body,
         "pane_draw: the program, the key and the triangles (with the origin the lit programs add)")
    need("kIslandReadsAFrame = 1" in emitters and "S.island_reads >= kIslandReadsAFrame" in body, "the new draws' triangle reads are not bounded to one a frame")
    need("kIslandCacheMax = 4096" in emitters and "if (S.islands.size() >= kIslandCacheMax) S.islands.clear();" in body, "the shapes' cache is not bounded")
    need("make_pane(pd, v.valid ? v.eye : nullptr, p.key, e)" in body and "if (verdict == rt_emitters::kDim) S.stats.dropped += S.list.drop(e.key) ? 1 : 0;" in body, "a dim glow does not let its light go")
    need("rt_emitters::without_covered(now_lights)" in emitters, "grid_frame does not leave out the panes a bulb covers")
    need("getenv" not in emitters and "getenv" not in emit, "a pane's number is tuned by a switch")

    # 4. the program's read: lit programs are read one a frame, the kill words of the analysis decide solid and view, a white colour is no glow
    need("kReadsAFrame = 1" in emit and "if (S.read_now >= kReadsAFrame) return LitAnswer::kPending;" in emit, "lit programs are not read one a frame")
    need("pg.e.verdict == re::Verdict::kEmits" in emit and "gate_intensity = gate_intensity || (k.block == 5 && k.word == 106)" in emit and "k.word == re::kEmissionScaleWord" in emit,
         "lit_of: the emits verdict, the intensity and scale gates")
    need("if (!solid && !view) return LitAnswer::kNo;" in emit and "re::fold_bound(pg.e, words)" in emit, "lit_of: solid and view classes, the upper bound's fold")
    need("lit.rgb[0] == 1.0f && lit.rgb[1] == 1.0f && lit.rgb[2] == 1.0f" in body, "pane_draw takes the neutral white")
    need("struct Lit {" in emit_h and "LitAnswer lit_of(" in emit_h and "triangles_of(" in emit_h, "vk_rt_emit.h does not declare the lit program's answer")
    print("PASS rt panes: the islands and shapes, the pane's light and why not, a bulb's covered panes, the record and the grid, and the hook's rules")


if __name__ == "__main__":
    main()
