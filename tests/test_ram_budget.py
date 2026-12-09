"""The RAM's room for the three choices that buy speed with memory (gpu/vk/ram_budget.h: programs before the title, the shader
modules kept, the pipeline cache's file read, each taken while it fits in the RAM less what the game and the system hold):
the plan built as C++ and run (tests/test_ram_budget.cpp). No game, GPU or Vulkan.

python -I -B tests/test_ram_budget.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test_ram_budget.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O1", str(ROOT / "tests" / "test_ram_budget.cpp"),
                            "-o", str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        need(not r.returncode, "test_ram_budget.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        need(not r.returncode and "ok" in r.stdout.split(), "test_ram_budget.cpp failed:\n" + r.stderr + r.stdout)
    print("ok: test_ram_budget")


if __name__ == "__main__":
    main()
