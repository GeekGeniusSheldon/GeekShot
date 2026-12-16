"""The mesh fallback's records area grows on demand (gpu/vk/mesh_area.h; reports/2026-11-14-mesh-gap.md section 1.3: "corners past the
64 MB area are not drawn"). No game or GPU required.

Runs tests/mesh_area_test.cpp (the growth rule and the allowance).

    python -I -B tests/test_mesh_area.py [--cxx c++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cxx", default="c++")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="mesh-area-") as tmp:
        exe = Path(tmp) / "mesh-area"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "mesh_area_test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("the mesh fallback's records area grows on demand, within the allowance: ok")


if __name__ == "__main__":
    main()
