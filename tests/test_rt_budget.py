"""The ray tracing scene's default bottom-level budget (gpu/vk/rt_budget.h: an eighth of the video memory, 768 to 4096 MB, 768 for a
card of 8 GB or less): the function built as C++ and run (tests/test_rt_budget.cpp), and that vk_rt_scene.cpp takes its default
from it, still reads RX_VK_RT_BLAS_MB, and logs the budget. No game, GPU or Vulkan.

python -I -B tests/test_rt_budget.py [--cxx g++]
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
        exe = Path(tmp) / "test_rt_budget.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_budget.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_budget.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_budget.cpp failed:\n" + r.stderr + r.stdout)

    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need('#include "rt_budget.h"' in scene, "vk_rt_scene.cpp includes rt_budget.h")
    need('env_int("RX_VK_RT_BLAS_MB", static_cast<int>(rt::default_blas_mb(vram_mb)))' in scene,
         "the budget's default is rt::default_blas_mb, and RX_VK_RT_BLAS_MB still wins")
    need("vram_mb = device_vram_bytes() >> 20" in scene, "the card's video memory is device_vram_bytes()")
    need("vk: rt scene: bottom levels kept under" in scene, "the budget is logged")
    need('"RX_VK_RT_BLAS_MB", 768' not in scene, "no fixed default left")
    print("ok: test_rt_budget")


if __name__ == "__main__":
    main()
