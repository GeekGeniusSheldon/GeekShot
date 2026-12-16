"""The GPU's memory allowed on unified memory (gpu/vk/unified_budget.h, macOS): compile and run its rule with made-up heaps
and RAM sizes and run 22's numbers (tests/unified_budget_test.cpp). No game or GPU is needed.

python -I -B tests/test_unified_budget.py [--cxx c++]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="unified-budget-") as tmp:
        exe = Path(tmp) / "unified-budget"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests/unified_budget_test.cpp"), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
