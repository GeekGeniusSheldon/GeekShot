"""The host shaders (gpu/vk/host_shaders/*.comp) compile with the pinned glslang, twice to the same bytes.

Nothing compiled is checked in: scripts/shaders.py host makes gpu/vk/host_shaders/*_comp_spv.h at every build (dev, CI,
the release), each opening with its <name>.notice. This compiles each one into a scratch folder, so a source that no
longer compiles, or compiles differently from one run to the next, is caught here.

python -I -B tests/test_host_shaders.py [--glslang glslangValidator]
"""
import argparse
import subprocess
import sys
from pathlib import Path

RUN_ALL_ARGS = ["--glslang", "{glslang}"]
# (glslang: a Linux runner package. The headers it checks are SPIR-V, the same on every platform)
RUN_ALL_SKIP = {"windows": "needs glslang: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--glslang")
    a = p.parse_args()
    cmd = [sys.executable, "-I", "-B", str(ROOT / "scripts/shaders.py"), "host", "--check"]
    if a.glslang:
        cmd += ["--glslang", a.glslang]
    subprocess.run(cmd, check=True)


if __name__ == "__main__":
    main()
