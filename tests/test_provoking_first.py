"""Draws that depend on the provoking vertex, on a device without provokingVertexLast (gpu/vk/provoking.h;
reports/2026-11-14-provoking-first.md). No game or GPU required.

NVN, as OpenGL, takes a primitive's flat-interpolated values (and a layer or viewport a vertex stage writes) from its last vertex.
LS asks Vulkan for the same with VK_EXT_provoking_vertex; MoltenVK lacks provokingVertexLast (it needs the private Metal API), so
there every primitive takes them from its first vertex. On such a device draw() counts the draws whose pipeline depends on it, by
topology and kind, and the adjacency draws of any program, for the frame statistics (draw_provoking_report).

Runs tests/provoking_first_test.cpp: provoking.h's classes, needs, generic masks, lists and rotation on the CPU.

python -I -B tests/test_provoking_first.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def run_fixture(cxx, headers, source, out):
    exe = out / Path(source).stem
    cpp = ROOT / "tests" / source
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(VK), "-I", str(headers), str(cpp), "-o", str(exe)]
    if subprocess.run(cmd).returncode != 0:
        raise SystemExit("%s did not build" % source)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0 or "ALL PASS" not in r.stdout:
        raise SystemExit("%s failed" % source)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run_fixture(args.cxx, args.headers, "provoking_first_test.cpp", Path(tmp))
    print("provoking first ok")


if __name__ == "__main__":
    main()
