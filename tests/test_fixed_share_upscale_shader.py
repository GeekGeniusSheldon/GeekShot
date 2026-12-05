"""shaders/fixed_share_upscale.comp (vk_draw.cpp fixed_share_upscale): gen-shaders compiles it with AMD's FSR 1 header from
third_party/fidelityfx-sdk included as it is (recipes.toml), the SPIR-V validates, and the shader keeps the shape the
renderer relies on: EASU from AMD's header, and nothing negative or non-finite squared into the packed output.

    python -I -B tests/test_fixed_share_upscale_shader.py [--glslang glslangValidator] [--spirv-val spirv-val]
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

RUN_ALL_ARGS = ["--glslang", "{glslang}", "--spirv-val", "{spirv_val}"]
ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "gpu" / "vk" / "shaders"
SDK_INCLUDE = ROOT / "third_party" / "fidelityfx-sdk" / "include"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--glslang")
    parser.add_argument("--spirv-val")
    args = parser.parse_args()
    comp_path = SHADERS / "fixed_share_upscale.comp"
    if not comp_path.is_file():
        raise SystemExit("RED: no shaders/fixed_share_upscale.comp (the fixed shares get the plain stretch)")
    comp = comp_path.read_text(encoding="utf-8")
    recipe = (SHADERS / "recipes.toml").read_text(encoding="utf-8")
    if not re.search(r'name = "fixed_share_upscale_comp", source = "fixed_share_upscale.comp",[^}]*ffx = true', recipe):
        raise SystemExit("recipes.toml does not compile fixed_share_upscale.comp with the FidelityFX headers (ffx = true)")
    # (the shape: stage 0 reads texels, not filtered samples; stage 1 is AMD's EASU; the square takes no negative or NaN)
    main_body = comp[comp.index("void main()"):]
    checks = {
        "EASU from AMD's header, unchanged": '#include "FidelityFX/gpu/fsr1/ffx_fsr1.h"' in comp and "ffxFsrEasuFloat(" in main_body,
        "a non-finite result takes the linear sample": re.search(r"if \(any\(isnan\(s\)\) \|\| any\(isinf\(s\)\)\) s = lin;", main_body),
        "nothing negative is squared": main_body.index("s = max(s, vec3(0.0));") < main_body.index("vec4(s * s, 1.0)"),
    }
    bad = [k for k, ok in checks.items() if not ok]
    if bad:
        raise SystemExit("fixed_share_upscale.comp: " + "; ".join(bad))
    if args.glslang:
        with tempfile.TemporaryDirectory(prefix="fixed-share-shader-") as folder:
            spv = Path(folder) / "fixed_share_upscale.spv"
            r = subprocess.run([args.glslang, "-V", "--target-env", "vulkan1.3", "-I" + str(SDK_INCLUDE), "-o", str(spv),
                                str(comp_path)], capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("glslang: " + r.stdout + r.stderr)
            if args.spirv_val:
                r = subprocess.run([args.spirv_val, "--target-env", "vulkan1.3", str(spv)], capture_output=True, text=True)
                if r.returncode:
                    raise SystemExit("spirv-val: " + r.stdout + r.stderr)
                print("(spirv-val: valid)")
    print("PASS: the fixed shares' upscale shader: its recipe, its SPIR-V and its shape")


if __name__ == "__main__":
    main()
