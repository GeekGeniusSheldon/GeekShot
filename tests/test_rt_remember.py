"""The ray tracing scene's rule for a kept model the game no longer draws (gpu/vk/rt_remember.h: in the camera's view and not
drawn for 30 frames): the functions built as C++ and run (tests/test_rt_remember.cpp), and that
vk_rt_scene.cpp lets a kept model go by them and counts it. No game, GPU or Vulkan.

python -I -B tests/test_rt_remember.py [--cxx g++]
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
        exe = Path(tmp) / "test_rt_remember.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_rt_remember.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_rt_remember.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_rt_remember.cpp failed:\n" + r.stderr + r.stdout)

    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need('#include "rt_remember.h"' in scene, "vk_rt_scene.cpp includes rt_remember.h")
    need("if (!gone && S.cam.valid && frame - r.seen > rt::kUnseen)" in scene,
         "a kept model is judged only with a camera, and only once it went undrawn for more than the frames")
    need("gone = rt::in_view(S.cam.vp, at);" in scene, "and goes only where its place is in the camera's view")
    need("S.st_remembered_unseen++" in scene and "let go: in the view and not drawn" in scene, "the status line counts the models let go")
    print("ok: test_rt_remember")


if __name__ == "__main__":
    main()
