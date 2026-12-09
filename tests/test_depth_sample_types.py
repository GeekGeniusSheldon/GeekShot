"""Validate real texture-pass depth sampling without game files or a GPU.

python tests/test_depth_sample_types.py --headers <SPIRV-Headers/include> --spirv-val spirv-val [--cxx clang++]
Builds the same Eden IR/SPIR-V and Sirit sources as the renderer, with its compatibility headers.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
import check_libs  # noqa: E402
import fixture_build  # noqa: E402

# (env_on, the switches' rule, before the code cut out of the sources: gpu/vk/compat/longshot_env.h)
ENV_ON_H = str(Path(__file__).resolve().parents[1] / "gpu" / "vk" / "compat" / "longshot_env.h")

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}",
                "--lib", "{lib:recompiler}"]
# (spirv-val: SPIRV-Tools comes with the Linux runner's packages, not on Windows)
RUN_ALL_SKIP = {"windows": "needs spirv-val: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='clang++')
    parser.add_argument('--headers', type=Path, required=True)
    parser.add_argument('--spirv-val', default='spirv-val')
    parser.add_argument('--lib', help='librecompiler.a (tests/check_libs.py; built here when not given)')
    args = parser.parse_args()
    vk = ROOT / 'gpu/vk'
    flags = ['-std=c++20', '-include', ENV_ON_H, '-O1', '-D_CRT_SECURE_NO_WARNINGS', '-DVK_NO_PROTOTYPES', '-DMKWVK_INCLUDES=2']
    for header in ('algorithm', 'cstdio', 'cstdlib', 'cstring', 'functional', 'string', 'vector'):
        flags += ['-include', header]
    flags += ['-I' + str(p) for p in (vk / 'compat', ROOT / 'gpu/compat', vk / 'eden',
              ROOT / 'gpu/third_party/suyu', vk / 'sirit/include', vk / 'sirit/src', args.headers)]
    work = ROOT / 'work'
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='depth-types-', dir=work) as temp:
        folder = Path(temp).resolve()
        exe = folder / 'fixture.exe'
        lib = check_libs.inputs('recompiler', args.cxx, args.headers, given=args.lib)
        fixture_build.build_fixture(args.cxx, flags, [ROOT / 'tests/depth_sample_types_ir.cpp'], exe, libs=lib)
        emitted = subprocess.run([str(exe), str(folder)], check=True, capture_output=True, text=True)
        print(emitted.stdout, end='')
        for shape in ('2d', 'array'):
            floating, integer = (folder / f'{shape}-{kind}.spv' for kind in ('float', 'integer'))
            for module in (floating, integer):
                subprocess.run([args.spirv_val, '--target-env', 'vulkan1.3', str(module)], check=True)
            assert floating.read_bytes() == integer.read_bytes(), f'{shape}: irrelevant integer answer changed depth SPIR-V'
        lines = emitted.stdout.splitlines()
        assert len(lines) == 4 and all(line.endswith('integer-queries=0') for line in lines), emitted.stdout
    print('PASS: 2D/2D-array depth sampling ignores integer-format answers; all four modules validate')


if __name__ == '__main__':
    main()
