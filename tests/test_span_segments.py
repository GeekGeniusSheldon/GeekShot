"""Compile and run the segment planner's checks (gpu/vk/span_segments.h; no game or GPU required): where a guest span larger
than one device allocation is cut, against brute force at caps of 48 KiB, 64 KiB, 96 KiB and 1 MiB with 16 KiB granularity
(segments at most the cap, disjoint, adjacent and covering the domain, cuts multiples of g, the least cost, then the fewest
segments, then the lowest cuts, over the same range of segment counts as the planner's derived bound, and against a DP over
every count; previous cuts kept when nothing outweighs a move; the exact feasible windows); the 48 GiB example, the 32 GiB
index extent that three segments keep whole, and the 512 GiB guest window at the real cap of 41,747,087,360 bytes, and
domains at the top of the u64 range; the explicit refusals, the 4096-segment limit among them; piece mapping; seams of
12-byte texel elements. The header must stay free of Vulkan.

    python -I -B tests/test_span_segments.py [--cxx clang++] [--sanitize]
    # On macOS only, also --arch arm64 and/or --arch x86_64 (the latter runs through arch -x86_64).
"""
import argparse
import platform
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def check_source():
    header = (ROOT / "gpu/vk/span_segments.h").read_text(encoding="utf-8")
    for include in re.findall(r"^\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", header, re.M):
        if "vulkan" in include.lower() or "vk_" in include:
            raise SystemExit("span_segments.h includes " + include + ": it stays free of Vulkan")
    for needle in ("namespace mkwvk::span_segments", "enum class ConsumerClass", "struct Demand", "inline Plan plan(",
                   "inline Status pieces(", "inline Status texel_pieces(", "inline Status windows("):
        if needle not in header:
            raise SystemExit("span_segments.h no longer has: " + needle)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cxx", default="clang++")
    ap.add_argument("--arch", choices=("arm64", "x86_64"), action="append")
    ap.add_argument("--sanitize", action="store_true", help="also build with AddressSanitizer and UndefinedBehaviorSanitizer")
    args = ap.parse_args()
    if args.arch and sys.platform != "darwin":
        ap.error("--arch is a macOS-only cross-check")
    check_source()
    arches = args.arch or [None]
    with tempfile.TemporaryDirectory(prefix="span-segments-") as tmp:
        for arch in arches:
            exe = Path(tmp) / ("span-segments-" + (arch or platform.machine()))
            command = [args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests/span_segments_test.cpp"),
                       "-o", str(exe)]
            if args.sanitize:
                command[3:3] = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
            if sys.platform == "darwin":
                command += ["-mmacosx-version-min=14.4"]
                if arch:
                    command += ["-arch", arch]
            print("COMPILE:", " ".join(command), flush=True)
            subprocess.run(command, check=True, timeout=300)
            run = (["arch", "-" + arch] if arch else []) + [str(exe)]
            print("RUN:", " ".join(run), flush=True)
            subprocess.run(run, check=True, timeout=600)


if __name__ == "__main__":
    main()
