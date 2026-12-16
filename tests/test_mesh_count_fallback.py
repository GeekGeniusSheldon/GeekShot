"""Mesh count draws on the compute fallback (MultiDrawMeshTasksIndirectCount on a GPU without mesh shaders; reports/2026-11-14-mesh-gap.md
3.1). They were left out ("issue 640"): no dispatch takes a count. No game or GPU required.

Runs tests/mesh_count_fallback_test.cpp: the count draws' shader making the dispatch records, fallback_record_count's header steps
and the mesh epilogue's allocation, modelled on the CPU over every count to past maxDrawCount: each record draws what it draws
alone, in order, while the shared records area holds them, and the census counts exactly what does not fit.

    python -I -B tests/test_mesh_count_fallback.py [--cxx c++]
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
    with tempfile.TemporaryDirectory(prefix="mesh-count-fallback-") as tmp:
        exe = Path(tmp) / "mesh-count-fallback"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "mesh_count_fallback_test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("mesh count draws on the fallback ok")


if __name__ == "__main__":
    main()
