"""Quad draws (gpu/vk/vk_draw.cpp, gpu/vk/quad_draws.h, gpu/vk/shaders/quad_draws.comp; IndirectQuads). No game or GPU required.

Quads have no Vulkan topology: draw() makes a direct quad draw's triangles in the stream, {v0, v1, v2, v0, v2, v3} a quad, and
rewrites an indirect one's records on the GPU into indexed triangle-list records over a pattern (not indexed) or over triangles made
from its indices (indexed), drawn with one vkCmdDrawIndexedIndirect, with or without a count, on every driver. Where the device has
no VK_EXT_provoking_vertex the first vertex of a triangle provokes, not the last; on Apple each triangle is then rotated
({v2, v0, v1, v3, v0, v2}) so the same corners provoke as on the other devices. tests/quad_draws_test.cpp runs quad_draws.h and the
shader's own code (quad_draws_record.glsl) on the CPU: the same triangles, winding and provoking corners; each indirect record
drawing what the direct path draws. Then the shader's SPIR-V header is checked as made from
quad_draws.comp as it is now (when glslangValidator is here).

python -I -B tests/test_quad_draws.py [--cxx c++]
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def spirv_words(text):
    return re.findall(r"0x[0-9a-f]{8}", text)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="quad-draws-") as tmp:
        glslang = shutil.which("glslangValidator")
        if glslang:
            out = Path(tmp) / "quad_draws_comp_spv.h"
            subprocess.run([glslang, "-V", "--target-env", "vulkan1.3", "--vn", "QUAD_DRAWS_COMP_SPV", "-o", str(out),
                            str(VK / "shaders" / "quad_draws.comp")], check=True, capture_output=True)
            if spirv_words(out.read_text()) != spirv_words((VK / "shaders" / out.name).read_text()):
                raise SystemExit("shaders/%s is not made from quad_draws.comp as it is now (glslangValidator -V --target-env "
                                 "vulkan1.3 --vn QUAD_DRAWS_COMP_SPV -o %s quad_draws.comp)" % (out.name, out.name))
        else:
            print("glslangValidator not found: the SPIR-V header not checked")
        exe = Path(tmp) / "quad-draws"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "quad_draws_test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("quad draws ok")


if __name__ == "__main__":
    main()
