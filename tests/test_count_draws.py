"""Count draws on a device without drawIndirectCount (gpu/vk/count_draws.h). No game or GPU required.

Runs tests/count_draws_test.cpp (the rewrite shader's record code and count_draws.h's plan on the CPU, over counts, strides,
offsets, alignments and dispatch limits), and, when glslangValidator is here, checks the SPIR-V header is made from
count_draws.comp as it is now.

python -I -B tests/test_count_draws.py [--cxx c++]
"""
import argparse
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def spirv_words(text):
    """The SPIR-V words of a glslang --vn header"""
    return re.findall(r"0x[0-9a-f]{8}", text)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="count-draws-") as tmp:
        glslang = shutil.which("glslangValidator")
        if glslang:
            out = Path(tmp) / "count_draws_comp_spv.h"
            subprocess.run([glslang, "-V", "--target-env", "vulkan1.3", "--vn", "COUNT_DRAWS_COMP_SPV", "-o", str(out),
                            str(VK / "shaders" / "count_draws.comp")], check=True, capture_output=True)
            if spirv_words(out.read_text()) != spirv_words((VK / "shaders" / out.name).read_text()):
                raise SystemExit("shaders/%s is not made from count_draws.comp as it is now (glslangValidator -V --target-env "
                                 "vulkan1.3 --vn COUNT_DRAWS_COMP_SPV -o %s count_draws.comp)" % (out.name, out.name))
        else:
            print("glslangValidator not found: the SPIR-V header not checked")
        exe = Path(tmp) / "count-draws"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "count_draws_test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
