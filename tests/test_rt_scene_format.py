"""Ray tracing with the RGBA16F scene of Native HDR (gpu/vk/rt_scene_format.h, docs/dev/reference/ray-tracing.md's "HDR"):
the scene's format chosen as the header says (tests/test_rt_scene_format.cpp, built and run), and in the sources:

- no ray tracing part asks for B10G11R11 itself: each takes the scene's colour through rt::scene_color / rt::scene_format,
  so none of them skips the RGBA16F scene (they all did, and ray tracing did nothing under Native HDR);
- no RT shader binds a storage image as r11f_g11f_b10f by hand: the scene's goes through shaders/rt_scene_format.glsl;
- each recipe of a shader that includes it has its twin with SCENE_RGBA16F and the same other defines, and the renderer
  includes each such header (a build for each format, picked by the target's own);
- a pass that writes the scene keeps its alpha (RGBA16F has one) and writes nothing below zero (B10G11R11 holds none).

No game, GPU or Vulkan.

python -I -B tests/test_rt_scene_format.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
import tomllib
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
SHADERS = VK / "shaders"


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def run_cpp(cxx):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test_rt_scene_format.exe"
        r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_scene_format.cpp"),
                            "-o", str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_scene_format.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_scene_format.cpp failed:\n" + r.stderr + r.stdout)


def check_parts():
    parts = sorted(VK.glob("vk_rt*.cpp"))
    need(parts, "the ray tracing parts are found")
    for p in parts:
        text = p.read_text(encoding="utf-8")
        need("VK_FORMAT_B10G11R11_UFLOAT_PACK32" not in text,
             f"{p.name} asks for B10G11R11 itself: it skips Native HDR's RGBA16F scene (rt::scene_color, rt::scene_format)")
    header = (VK / "vk_rt.h").read_text(encoding="utf-8")
    need('#include "rt_scene_format.h"' in header and "SceneFormat scene_format(VkFormat format);" in header,
         "vk_rt.h declares rt::scene_format over rt_scene_format.h")
    need("kFormatB10G11R11 == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && kFormatRGBA16F == VK_FORMAT_R16G16B16A16_SFLOAT" in header,
         "vk_rt.h checks the header's format numbers against Vulkan's")
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need("return scene_format_of((uint32_t)format, scene_rgba16f());" in scene,
         "rt::scene_format asks the host whether the scene buffer is RGBA16F (settings/options.h scene_rgba16f)")
    # (the scene's draws, the frame's view and each part's lit target: all of them through scene_color)
    for name, hint in (("vk_rt_scene.cpp", "scene_color(at.color_format[0])"), ("vk_rt_mask.cpp", "scene_color(at.color_format[0])"),
                       ("vk_rt_gi.cpp", "scene_color(at.color_format[0])"), ("vk_rt_refl.cpp", "scene_color(at.color_format[0])"),
                       ("vk_rt_lamps.cpp", "scene_color(at.color_format[0])")):
        need(hint in (VK / name).read_text(encoding="utf-8"), f"{name} takes the scene's colour by {hint}")


def check_shaders():
    include = '#include "rt_scene_format.glsl"'
    users = set()
    for p in sorted(list(SHADERS.glob("rt_*.comp")) + list(SHADERS.glob("rt_*.frag"))):
        text = p.read_text(encoding="utf-8")
        need("r11f_g11f_b10f" not in text, f"{p.name} binds an image as r11f_g11f_b10f: the scene's goes through rt_scene_format.glsl")
        if include in text:
            users.add(p.name)
            need("RT_SCENE_FORMAT" in text, f"{p.name} includes rt_scene_format.glsl and uses its format")
    need(users >= {"rt_gi_apply.comp", "rt_lamps.comp", "rt_refl_debug.comp", "rt_scene_debug.comp"},
         "every pass that writes the scene's colour takes its format from rt_scene_format.glsl: " + ", ".join(sorted(users)))
    glsl = (SHADERS / "rt_scene_format.glsl").read_text(encoding="utf-8")
    need(re.search(r"#ifdef SCENE_RGBA16F\s*\n#define RT_SCENE_FORMAT rgba16f\s*\n#else\s*\n#define RT_SCENE_FORMAT r11f_g11f_b10f", glsl),
         "rt_scene_format.glsl: rgba16f with SCENE_RGBA16F, r11f_g11f_b10f without")

    recipes = tomllib.loads((SHADERS / "recipes.toml").read_text(encoding="utf-8"))["builtin"]
    by_key = {}
    for r in recipes:
        by_key[(r["source"], frozenset(r.get("defines", [])))] = r["name"]
    renderer = "\n".join(p.read_text(encoding="utf-8") for p in sorted(VK.glob("vk_rt*.cpp")))
    twins = 0
    for r in recipes:
        defines = frozenset(r.get("defines", []))
        if r["source"] not in users or "SCENE_RGBA16F" in defines:
            continue
        twin = by_key.get((r["source"], defines | {"SCENE_RGBA16F"}))
        need(twin, f"{r['name']} has a twin with SCENE_RGBA16F (the RGBA16F scene's build)")
        need(twin == r["name"].removesuffix("_comp") + "_rgba_comp", f"{twin}: named {r['name']}'s with _rgba")
        for name in (r["name"], twin):
            need(f'#include "shaders/{name}_spv.h"' in renderer, f"the renderer includes shaders/{name}_spv.h")
            need(name.upper() + "_SPV" in renderer, f"the renderer uses {name.upper()}_SPV")
        twins += 1
    need(twins >= 10, f"a twin for each build that writes the scene ({twins})")

    # (the scene written: its alpha kept, nothing below zero)
    gi = (SHADERS / "rt_gi_apply.comp").read_text(encoding="utf-8")
    need("was.a));" in gi and "max(lit + " in gi, "rt_gi_apply.comp's composite keeps the alpha and writes nothing below zero")
    lamps = (SHADERS / "rt_lamps.comp").read_text(encoding="utf-8")
    need("vec4(seen - min(taken, 0.9 * seen), was.a)" in lamps, "rt_lamps.comp's APPLY keeps the alpha")
    refl = (SHADERS / "rt_refl_debug.comp").read_text(encoding="utf-8")
    need(refl.count("was.a)") == 2, "rt_refl_debug.comp keeps the alpha")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    run_cpp(args.cxx)
    check_parts()
    check_shaders()
    print("ok: test_rt_scene_format")


if __name__ == "__main__":
    main()
