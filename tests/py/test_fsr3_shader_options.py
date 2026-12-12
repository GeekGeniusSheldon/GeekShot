# The FSR 3.1 options recipes.toml compiles the passes with are names an #if of the SDK files reads: a misspelt one
# is dropped without a word (frame interpolation once got the upscaler's LOW_RESOLUTION spelling and smeared).
from tests.py.support import ROOT
import re
import tomllib
import unittest

FSR3 = tomllib.loads((ROOT / "gpu/vk/shaders/recipes.toml").read_text(encoding="utf-8"))["fsr3"]
GPU = ROOT / "third_party/fidelityfx-sdk/include/FidelityFX/gpu"
CONDITION = re.compile(r"^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b(.*)$", re.M)
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.M)

def asked(*files):
    return {n for p in files for m in CONDITION.finditer(p.read_text(encoding="utf-8").replace("\\\n", " "))
            for n in re.findall(r"[A-Za-z_]\w*", m.group(1))}

def compiled_files(passes):
    roots = [GPU] + sorted(d for d in GPU.iterdir() if d.is_dir())
    todo, seen = sorted(passes.glob("*.glsl")), set()
    while todo:
        path = todo.pop()
        if path in seen:
            continue
        seen.add(path)
        for name in INCLUDE.findall(path.read_text(encoding="utf-8")):
            if not name.endswith("_hlsl.h"):
                todo += [f for f in ((b / name).resolve() for b in [path.parent] + roots) if f.is_file()][:1]
    return sorted(seen)

def names(options):
    return [o.split("=", 1)[0] for o in options]

class OptionNameTests(unittest.TestCase):
    def test_every_option_is_one_the_sdk_reads(self):
        families = [(k, f["options"] + [d for v in f["variants"] for d in v.get("defines", [])], ROOT / f["passes"])
                    for k, f in FSR3.items() if k != "patches"]
        families.append(("upscaler", ["FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=0"], ROOT / FSR3["upscaler"]["passes"]))
        for family, options, passes in families:
            read = asked(*compiled_files(passes))
            self.assertTrue(read, family)
            for name in names(options):
                with self.subTest(family=family, option=name):
                    self.assertIn(name, read, "a -D no #if of the family's SDK files reads")

    def test_every_interpolation_option_is_set(self):
        read = {n for n in asked(*compiled_files(ROOT / FSR3["interpolation"]["passes"]))
                if n.startswith("FFX_FRAMEINTERPOLATION_OPTION_")}
        self.assertTrue(read)
        self.assertEqual(sorted(read - set(names(FSR3["interpolation"]["options"]))), [])

    def test_interpolation_motion_is_render_size(self):
        header = GPU / "frameinterpolation/ffx_frameinterpolation_reconstruct_dilated_velocity_and_previous_depth.h"
        self.assertIn("FFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS", asked(header))
        self.assertIn("FFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS=1", FSR3["interpolation"]["options"])
