"""What a fragment program emits, read from its SPIR-V (gpu/vk/rt_emit_spirv.h on rt_roles_spirv.h, rt_emit_eval.h): gpu/vk/tests/rt_emit_spirv_test.cpp makes modules of
the lighting loop's shape here (nothing of the game's) and checks that the colour with the lights off comes back as the tree it was made with (emission by a constant and a mask
texture, a gated one, a colour table), that what is not emission is told apart (the fog, the sun's rim, the hemisphere, a reflection), that an unlit program is found, and that every
near miss is refused with its reason. No game, GPU or Vulkan.

python -I -B tests/test_rt_emit_spirv.py [--cxx g++]
"""
import argparse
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
        exe = Path(tmp) / "rt_emit_spirv_test.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", "-I" + str(VK), str(VK / "tests" / "rt_emit_spirv_test.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "rt_emit_spirv_test.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "all checks passed" in r.stdout, "rt_emit_spirv_test.cpp failed:\n" + r.stderr + r.stdout)
    print("PASS rt emit spirv: " + r.stdout.strip())


if __name__ == "__main__":
    main()
