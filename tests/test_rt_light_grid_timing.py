"""What a rebuild of the world light grid costs (gpu/vk/rt_light_grid.h): tests/test_rt_light_grid.cpp built and run with --timing, a thousand
lights of 3 to 30 m and a thousand lanterns of 3 to 6 m, each best of 5, both under 50 ms. Alone, as it measures time: beside other checks on a loaded
runner it took 55 ms. The grid's behaviour is tests/test_rt_light_grid.py's. No game, GPU or Vulkan.

python -I -B tests/test_rt_light_grid_timing.py [--cxx g++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
RUN_ALL_ALONE = True   # (it measures time or CPU, or races threads: beside other checks on a loaded runner it failed or timed out)

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "test_rt_light_grid_timing.exe"
        r = subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O2", str(ROOT / "tests" / "test_rt_light_grid.cpp"), "-o", str(exe)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode:
            raise SystemExit("FAIL: test_rt_light_grid.cpp did not build:\n" + r.stdout)
        r = subprocess.run([str(exe), "--timing"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if r.returncode or "ok" not in r.stdout.split():
            raise SystemExit("FAIL: test_rt_light_grid.cpp --timing failed:\n" + r.stderr + r.stdout)
    cost = [line for line in r.stdout.splitlines() if line.startswith("build ")]
    print("PASS rt light grid timing: " + ("; ".join(cost) if cost else "no cost line"))


if __name__ == "__main__":
    main()
