"""The lantern lights in the picture (gpu/vk/rt_di_policy.h, vk_rt_di.cpp, shaders/rt_di.comp and rt_di_up.comp): the rules built as C++ and run (tests/test_rt_di.cpp: the bit needs
global illumination's, the term's strength pi, the pass's size, the rays' start and stop, the mask), and, read from the sources, that the shaders' arithmetic is the policy's, that the
three builds of the pass are made from gpu/vk/shaders/recipes.toml, and that the three hooks into global illumination and the present are there. No game, GPU or Vulkan.

python -I -B tests/test_rt_di.py [--cxx g++]
"""
import argparse
import tomllib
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
        exe = Path(tmp) / "test_rt_di.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_di.cpp"), "-o", str(exe)], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_di.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_di.cpp failed:\n" + r.stderr + r.stdout)

    di = (VK / "vk_rt_di.cpp").read_text(encoding="utf-8")
    comp = (VK / "shaders" / "rt_di.comp").read_text(encoding="utf-8")
    up = (VK / "shaders" / "rt_di_up.comp").read_text(encoding="utf-8")
    gi = (VK / "vk_rt_gi.cpp").read_text(encoding="utf-8")
    mask = (VK / "vk_rt_mask.cpp").read_text(encoding="utf-8")
    builtin = {b["name"]: b for b in tomllib.loads((ROOT / "gpu" / "vk" / "shaders" / "recipes.toml").read_text(encoding="utf-8"))["builtin"]}

    # 1. the shader has the policy's arithmetic: the push constants carry its numbers, the stop is stop_of, the gbuf has the sky as depth 1
    for name in ("kBias,", "kBiasView", "kBiasRay", "kBiasMax", "kEmitterMargin", "kStop", "kLength", "kInjectScale", "kDiv"):
        need("rt_di::" + name.rstrip(",") in di, "vk_rt_di.cpp does not hand the shader rt_di::" + name.rstrip(","))
    need("max(pc.stop.y, 1.0 / l.inv_radius + pc.stop.x)" in comp, "rt_di.comp: the stop is not rt_di_policy.h stop_of")
    need("min(pc.bias.x + pc.bias.y * distance(from, pc.eye.xyz) + pc.bias.z * len, pc.bias.w)" in comp and "min(len - stop_x, pc.stop.z)" in comp, "rt_di.comp: the ray's start and end are not the policy's")
    need("vec4(0.0, 0.0, 0.0, 1.0)" in comp and "if (nq.w >= 1.0) continue;" in up, "the sky is not depth 1 in the gbuf and skipped by the upsample")
    need("imageStore(term, t, vec4(total * pc.stop.w, 1.0));" in comp, "rt_di.comp: the term is not the sum times the scale")
    need("imageStore(added, f, vec4(gi + max(light, vec3(0.0)), 1.0));" in up, "rt_di_up.comp: the term is not added to GI's added image")
    need("(exp(-off * off) + 0.02)" in up, "rt_di_up.comp: the plane-aware weights are not rt_gi_upsample.comp's")

    # 2. the builds: plain, micromaps, the cut-outs' bits, and the upsample; each made by the shader script, each picked as the AO's
    for name, src, defines in (("rt_di_comp", "rt_di.comp", []), ("rt_di_omm_comp", "rt_di.comp", ["OMM"]), ("rt_di_alpha_comp", "rt_di.comp", ["ALPHA"]),
                               ("rt_di_up_comp", "rt_di_up.comp", [])):
        b = builtin.get(name, {})
        need((b.get("source"), b.get("target"), b.get("defines", [])) == (src, "vulkan1.3", defines), "gpu/vk/shaders/recipes.toml has no entry for " + name)
    need("scene_alpha()" in di and "scene_cuts()" in di and "RT_DI_ALPHA_COMP_SPV" in di and "RT_DI_OMM_COMP_SPV" in di and "RT_DI_COMP_SPV" in di, "vk_rt_di.cpp does not pick the build as the AO does")
    need("#include \"rt_alpha.glsl\"" in comp and "layout(binding = 5, std430) readonly buffer AlphaTable" in comp, "rt_di.comp: the ALPHA build's buffers")

    # 3. the hooks
    need("if ((t.add > 0.0f || di::wants_added()) && !k.added.image)" in gi, "GI does not make the added image for the lantern lights")
    need("di::inject(cmd, {&v, depth, k.added.image, k.added.view, fb.more[0] > 0.0f});" in gi, "GI does not hand the frame to di::inject after its upsample")
    need(gi.index("full_barrier(cmd);   // (before the lit draws sample it)") < gi.index("di::inject("), "di::inject is not after GI's upsample and its barrier")
    need("di::present();" in mask, "the present does not reach di::present")
    need("bool wanted() { return rt_di::active(mode()); }" in di, "di::wanted is not the bit with global illumination's")
    need("if (used) clear_term(cmd, st(), frame);" in di, "the added image is not given back when the row goes off")
    print("PASS rt di: the bit, the term's strength, the rays' rules, the shaders' arithmetic, the builds, the hooks")


if __name__ == "__main__":
    main()
