"""The ray tracing scene's refit of skinned bottom levels (gpu/vk/rt_refit.h): the rule built as C++ and run on invented cases
(tests/test_rt_refit.cpp), and, read from vk_rt_scene.cpp, that a skinned build asks for ALLOW_UPDATE on every build, takes its
update scratch from the size query, updates in place (its source is itself) only when rt::refit::may_update says so, keeps
what its full build was of, counts an update's scratch and not a build's, leaves the terrain patches and the other bottom
levels to full builds, and reads RX_VK_RT_REFIT. No game, GPU or Vulkan.

python -I -B tests/test_rt_refit.py [--cxx g++]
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
        exe = Path(tmp) / "test_rt_refit.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_refit.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_refit.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_refit.cpp failed:\n" + r.stderr + r.stdout)

    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need('#include "rt_refit.h"' in scene, "vk_rt_scene.cpp includes rt_refit.h")
    need('env_int("RX_VK_RT_REFIT", 1)' in scene, "RX_VK_RT_REFIT is not read, on by default")
    need(scene.count("VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR") == 1,
         "ALLOW_UPDATE is asked for on another kind of bottom level than the skinned")
    need(scene.count("VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR") == 1, "another kind of bottom level is updated")
    need("b.update_scratch = (sz.updateScratchSize" in scene, "the update's scratch is not the size query's")
    need("k.info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR, k.info.srcAccelerationStructure = b.as;" in scene,
         "the update is not in place")
    need("rt::refit::may_update(held, shape, memory_written_since(guest_of(g.ibuf), ibytes, b.full_gen)" in scene,
         "the update does not ask may_update with the index stream's writes since the full build")
    need("b.updatable = refit_on, b.full_shape = shape, b.full_at = frame, b.full_gen = memory_generation();" in scene,
         "a full build does not keep what it was of")
    need("scratch_used += update ? b.update_scratch : b.scratch" in scene, "the scratch taken is not the build's own")
    need("b.updatable = false;" in scene.split("void drop_blas(")[1][:1200], "a bottom level let go stays updatable")
    switches = (VK / "switches.def").read_text(encoding="utf-8")
    need("SW(RX_VK_RT_REFIT," in switches, "RX_VK_RT_REFIT is not in switches.def")
    print("ok: test_rt_refit")


if __name__ == "__main__":
    main()
