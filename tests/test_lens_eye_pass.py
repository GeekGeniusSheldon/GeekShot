"""The Lens of Truth eye pass (gpu/vk/eden/shader_recompiler/ir_opt/lens_eye_pass.h) on synthetic IR: the eye's edge takes the
picture's shape over 1.4 from the camera bank's projection and the program's other 16:9s that shape, the game's constants at 16:9 and with no sane projection, the eye 1.4
half heights wide at every shape, its ring's hole narrowed with it, its glow's x held at 16:9's side; the shapes it must not take are left as they are (tests/lens_eye_ir.cpp). And the wiring: every
graphics fragment translation runs it.

python -I -B tests/test_lens_eye_pass.py [--cxx clang++]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
import check_libs  # noqa: E402
import fixture_build  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--lib", "{lib:recompiler_ir}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
ENV_ON_H = str(VK / "compat" / "longshot_env.h")


def build_and_run(cxx, lib=None):
    flags = ["-std=c++20", "-include", ENV_ON_H, "-O1", "-D_CRT_SECURE_NO_WARNINGS", "-DMKWVK_INCLUDES=2"]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    flags += ["-I" + str(p) for p in (VK / "compat", ROOT / "gpu" / "compat", VK / "eden", ROOT / "gpu" / "third_party" / "suyu")]
    with tempfile.TemporaryDirectory(prefix="lens-eye-") as temp:
        folder = Path(temp)
        exe = folder / "fixture.exe"
        lib = check_libs.inputs("recompiler_ir", cxx, given=lib)
        fixture_build.build_fixture(cxx, flags, [ROOT / "tests" / "lens_eye_ir.cpp"], exe, libs=lib)
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        print(run.stdout, end="")
        print(run.stderr, end="")
        if run.returncode != 0 or "PASS" not in run.stdout:
            raise SystemExit("FAIL: the Lens of Truth eye pass on synthetic IR")


def wiring():
    shader = (VK / "vk_shader.cpp").read_text(encoding="utf-8")
    translate = re.search(r"std::unique_ptr<Translation> translate\(.*?\n}\n", shader, re.S)
    if not translate or "LensEyePass(t->program)" not in translate.group(0):
        raise SystemExit("FAIL: translate does not run the Lens of Truth eye pass")
    if "graphics && t->program.stage == Shader::Stage::Fragment" not in translate.group(0):
        raise SystemExit("FAIL: the eye pass not limited to graphics fragment programs")
    if not re.search(r"if \(fs && fs->lens_eye\) \{[^}]*LensEyeVertexPass\(vs->program, &swirl\)", shader):
        raise SystemExit("FAIL: the eye's vertex program not given its ring with the eye")
    print("wiring: every graphics fragment translation runs the eye pass, and the eye's vertex program its ring")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--lib", help="librecompiler_ir.a (tests/check_libs.py; built here when not given)")
    a = p.parse_args()
    wiring()
    build_and_run(a.cxx, a.lib)
    print("PASS: the Lens of Truth eye pass")


if __name__ == "__main__":
    main()
