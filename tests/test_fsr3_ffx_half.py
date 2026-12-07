"""FSR 3.1 Upscaler FFX_HALF=1 (FP16) policy, shader variants, and SPIR-V capability checks.

python -I -B tests/test_fsr3_ffx_half.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]
ROOT = Path(__file__).resolve().parents[1]

OP_CAPABILITY = 17
CAP_FLOAT16 = 9
CAP_INT16 = 22

POLICY_HARNESS = r'''
#include <cstdio>
#include <cstdlib>
#include "device_policy.h"

static int checks = 0, failures = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

int main() {
    using namespace mkwvk;
    DeviceFacts rdna3_igpu{};
    rdna3_igpu.vendor_id = 0x1002;
    rdna3_igpu.device_id = 0x1114;  // Radeon 860M (RDNA 3.5)
    rdna3_igpu.device_type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    rdna3_igpu.device_name = "AMD Radeon(TM) 860M Graphics";
    CHECK(rdna3_igpu.rdna3());
    CHECK(fsr3_half_wanted(rdna3_igpu, true, true, true, true));
    CHECK(!fsr3_half_wanted(rdna3_igpu, false, true, true, true));
    CHECK(!fsr3_half_wanted(rdna3_igpu, true, false, true, true));
    CHECK(!fsr3_half_wanted(rdna3_igpu, true, true, false, true));
    CHECK(!fsr3_half_wanted(rdna3_igpu, true, true, true, false));

    DeviceFacts rdna4_dgpu{};
    rdna4_dgpu.vendor_id = 0x1002;
    rdna4_dgpu.device_id = 0x7550;  // RX 9070 XT (RDNA 4)
    rdna4_dgpu.device_type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    rdna4_dgpu.device_name = "AMD Radeon RX 9070 XT";
    CHECK(rdna4_dgpu.rdna4());
    CHECK(fsr3_half_wanted(rdna4_dgpu, true, true, true, true));
    CHECK(!fsr3_half_wanted(rdna4_dgpu, false, true, true, true));
    CHECK(!fsr3_half_wanted(rdna4_dgpu, true, false, true, true));
    CHECK(!fsr3_half_wanted(rdna4_dgpu, true, true, true, false));

    DeviceFacts rdna2{};
    rdna2.vendor_id = 0x1002;
    rdna2.device_id = 0x163F;  // Van Gogh (RDNA 2)
    rdna2.device_type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    rdna2.device_name = "AMD Custom GPU 0405";
    CHECK(!fsr3_half_wanted(rdna2, true, true, true, true));

    DeviceFacts nvidia{};
    nvidia.vendor_id = 0x10DE;
    nvidia.device_id = 0x2684;
    nvidia.device_type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    nvidia.device_name = "NVIDIA GeForce RTX 4090";
    CHECK(!fsr3_half_wanted(nvidia, true, true, true, true));

    DeviceFacts intel{};
    intel.vendor_id = 0x8086;
    intel.device_id = 0x64A0;
    intel.device_type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    intel.device_name = "Intel(R) Arc(TM) 140V GPU";
    CHECK(!fsr3_half_wanted(intel, true, true, true, true));

    std::printf("fsr3_half_wanted: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''


def vulkan_headers():
    if os.environ.get("LONGSHOT_VULKAN_HEADERS"):
        return os.environ["LONGSHOT_VULKAN_HEADERS"]
    headers = os.environ.get("LONGSHOT_HEADERS")
    found = sorted(Path(headers).glob("vulkanheaders/*/include/vulkan/vulkan.h")) if headers else []
    return str(found[-1].parents[1]) if found else None


def spv_capabilities(header_path: Path) -> set[int]:
    words = [int(m, 16) for m in re.findall(r"0x[0-9a-fA-F]+", header_path.read_text(encoding="utf-8"))]
    if len(words) < 5 or words[0] != 0x07230203:
        raise SystemExit(f"{header_path}: invalid SPIR-V header")
    caps: set[int] = set()
    i = 5
    while i < len(words):
        wc = words[i] >> 16
        op = words[i] & 0xFFFF
        if wc == 0:
            raise SystemExit(f"{header_path}: zero word count at {i}")
        if op == OP_CAPABILITY and wc >= 2:
            caps.add(words[i + 1])
        i += wc
    return caps


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--headers", help="Vulkan-Headers include directory")
    a = p.parse_args()
    headers = a.headers or vulkan_headers()
    if not headers:
        raise SystemExit("no Vulkan headers: pass --headers or set LONGSHOT_VULKAN_HEADERS")
    inc = Path(headers) / "include" if (Path(headers) / "include").is_dir() else Path(headers)

    # 1. Verify recipes.toml declares exactly the 3 real FFX_HALF=1 upscaler variants (and no no-op FP16 variants).
    recipes = tomllib.loads((ROOT / "gpu/vk/shaders/recipes.toml").read_text(encoding="utf-8"))["fsr3"]
    expected_upscaler = {"luma_pyramid_fp16", "shading_change_pyramid_fp16", "accumulate_fp16"}
    upscaler_fp16 = {
        v["name"]: set(v.get("defines", []))
        for v in recipes["upscaler"]["variants"]
        if "FFX_HALF=1" in v.get("defines", [])
    }
    if set(upscaler_fp16) != expected_upscaler:
        raise SystemExit(f"recipes.toml [fsr3.upscaler] FFX_HALF=1 variants={sorted(upscaler_fp16)}, expected={sorted(expected_upscaler)}")
    if "FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1" not in upscaler_fp16["accumulate_fp16"]:
        raise SystemExit("recipes.toml accumulate_fp16 missing FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1")
    for fam in ("interpolation", "optical_flow"):
        extra = [v["name"] for v in recipes[fam]["variants"] if "FFX_HALF=1" in v.get("defines", [])]
        if extra:
            raise SystemExit(f"recipes.toml [fsr3.{fam}] has no-op FFX_HALF=1 variants: {extra}")

    # 2. Compile and run device_policy.h fsr3_half_wanted() matrix.
    with tempfile.TemporaryDirectory(prefix="fsr3-ffx-half-") as tmp:
        cpp = Path(tmp) / "policy.cpp"
        exe = Path(tmp) / ("policy.exe" if os.name == "nt" else "policy")
        cpp.write_text(POLICY_HARNESS, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                        "-I" + str(ROOT / "gpu/vk"), "-I" + str(inc), str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    # 3. Verify wiring in vk_main.cpp and vk_fsr3.cpp.
    vk_main = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    if "dev.storage_16bit" not in vk_main or "f11.storageBuffer16BitAccess" not in vk_main:
        raise SystemExit("vk_main.cpp does not record dev.storage_16bit from f11 16-bit storage features")
    vk_fsr3 = (ROOT / "gpu/vk/vk_fsr3.cpp").read_text(encoding="utf-8")
    mp = block(vk_fsr3, "bool make_pipeline(")
    for needle in ("PASSES_FP16", "make_pipeline_one(", "fsr3_half_wanted(",
                   "shaderFloat16", "shaderInt16", "storage_16bit", "shaderSubgroupExtendedTypes"):
        if needle not in mp:
            raise SystemExit(f"vk_fsr3.cpp make_pipeline() missing {needle!r}")

    # 4. When generated shaders exist, verify all 3 FP16 SPIR-V modules actually declare OpCapability Float16.
    gen_dir = ROOT / "gpu/vk/shaders"
    if any(gen_dir.glob("*_spv.h")):
        for name, need_int16 in (
            ("fsr3_luma_pyramid_fp16_comp_spv.h", False),
            ("fsr3_shading_change_pyramid_fp16_comp_spv.h", False),
            ("fsr3_accumulate_fp16_comp_spv.h", True),
        ):
            hdr = gen_dir / name
            if not hdr.is_file():
                raise SystemExit(f"missing generated SPIR-V header: {hdr}")
            caps = spv_capabilities(hdr)
            if CAP_FLOAT16 not in caps:
                raise SystemExit(f"{name}: missing OpCapability Float16 (caps={sorted(caps)})")
            if need_int16 and CAP_INT16 not in caps:
                raise SystemExit(f"{name}: missing OpCapability Int16 (caps={sorted(caps)})")

    print("PASS: FSR 3.1 FFX_HALF=1 policy, recipes, SPIR-V capabilities, and FP32 fallback wiring verified")


if __name__ == "__main__":
    main()
