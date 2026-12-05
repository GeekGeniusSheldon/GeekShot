"""The lantern lights (gpu/vk/rt_emitters_policy.h, rt_lights_policy.h, vk_rt_emitters.cpp): the rules built as C++ and run on invented draws (tests/test_rt_emitters.cpp: which draws are
bulbs and why not, the light's colour, radius and range, the list, a particle's light, the cap, an area change; tests/test_rt_lights.cpp: the window and the sphere's attenuation), and,
read from the sources, that the hooks are where the scene part calls them, that the numbers the docs state are the constants, and that nothing is tuned by a switch. No game, GPU or Vulkan.

python -I -B tests/test_rt_emitters.py [--cxx g++]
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


def run_cpp(cxx, name, tmp):
    exe = Path(tmp) / (name + ".exe")
    r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / (name + ".cpp")), "-o", str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    need(not r.returncode, name + ".cpp did not build:\n" + r.stdout)
    r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    need(not r.returncode and "ok" in r.stdout.split(), name + ".cpp failed:\n" + r.stderr + r.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run_cpp(args.cxx, "test_rt_emitters", tmp)
        run_cpp(args.cxx, "test_rt_lights", tmp)
        run_cpp(args.cxx, "test_rt_lamp_match", tmp)

    policy = (VK / "rt_emitters_policy.h").read_text(encoding="utf-8")
    emitters = (VK / "vk_rt_emitters.cpp").read_text(encoding="utf-8")
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    emit = (VK / "vk_rt_emit.cpp").read_text(encoding="utf-8")

    # 1. the numbers: constants, none tuned by a switch
    for decl in ("kBulbRadius = 0.15f", "kCutoff = 0.02f", "kRangeMax = 30.0f", "kGain = 0.328f", "kMinColour = 0.05f", "kCap = 1024", "kAnchorFrames = 45", "kBulbTrisMax = 512",
                 "kBulbRadiusMax = 0.5f", "kJump = 30.0f", "kGap = 120", "kCell = 0.05f"):
        need(decl in policy, "rt_emitters_policy.h: " + decl + " is not the constant the docs state")
    for source in (policy, emitters, emit):
        need("getenv" not in source, "a bulb's number is tuned by a switch")

    # 2. the hooks: a draw into the scene's colour, the scene's camera, each behind the row's bit
    need("if (scene && emitters::wanted()) emitters::draw(s, p, d);" in scene, "scene_note_draw does not hand the scene's colour draws to emitters::draw")
    need("if (emitters::wanted()) emitters::camera(S.cam.eye, frame);" in scene, "scene_tlas does not tell emitters::camera the camera")
    need("(s.rt_lantern_lights ? kLanterns : 0)" in scene and "return (m & kGI) ? m : m & ~kLanterns;" in scene, "the row is not folded into live_mode, behind global illumination")
    need("enum : int { kAO = 1, kShadow = 2, kGI = 4, kLamps = 16, kLanterns = 32 };" in (VK / "vk_rt.h").read_text(encoding="utf-8"), "vk_rt.h has no kLanterns = 32")

    # 2b. a bulb with a game lamp is left out: the table is read from the lit draws (the same buffer the lamp shadows read), the filter is in the once-a-frame update
    need("kLampTableBytes = 98368" in emitters and "kTableBytes = 98368" in (VK / "vk_rt_lamps.cpp").read_text(encoding="utf-8"), "the game's light table's size is not the lamp shadows'")
    need("rt_lamp_match::without_lamped(now_lights, S.lamps, frame)" in emitters and "S.lamps.clear();" in emitters, "the lights with a game lamp are not left out of the book, or an area change keeps the lamps")
    need("kReach = 0.6f" in (VK / "rt_lamp_match.h").read_text(encoding="utf-8"), "rt_lamp_match.h: kReach is not the constant the docs state")

    # 3. a bulb is blended into the scene, not read through a texture, and its object block is the matrix alone
    need("if (!(s.color.blend_en & 1)) return;" in emitters and "emit::bounds_of(s, d, false)" in emitters, "the bulb is not a blended draw placed without the block's origin")
    need("program_cache_stage_code(p, at, code)" in emit and "pg.e.verdict == re::Verdict::kUnlit && pg.e.dep == re::Dep::kSolid" in emit, "unlit_of does not read the program's SPIR-V for an unlit solid colour")

    # 4. the setting: the row of the graphics mod is the key the renderer reads
    toml = (ROOT / "game" / "mods" / "graphics" / "mod.toml").read_text(encoding="utf-8")
    block = toml[toml.index('id = "rt_lantern_lights"'):]
    block = block[:block.index("[[settings]]") if "[[settings]]" in block else len(block)]
    for line in ('type = "toggle"', 'label = "Ray-traced lantern lights"', 'store = "options"', "presetExempt = true", 'abi = ["renderer"]', "order = 25"):
        need(line in block, "mod.toml: the lantern row lacks " + line)
    need("restart" not in block and "default" not in block, "mod.toml: the lantern row has a restart or a default (off, applies at once)")
    abi = (ROOT / "game" / "settings_abi.h").read_text(encoding="utf-8")
    need(re.search(r"int32_t rt_lantern_lights;", abi) is not None and 'X(rt_lantern_lights, "rt_lantern_lights")' in abi, "game/settings_abi.h was not regenerated with the row")
    print("PASS rt emitters: the bulb's rules and numbers, the list, the window, the hooks, the row")


if __name__ == "__main__":
    main()
