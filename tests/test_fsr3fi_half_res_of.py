"""FSR 3.1 Optical Flow half-resolution mode (gpu/vk/vk_fsr3fi.cpp): policy, allocations, resize cleanup, and shader constants.

python -I -B tests/test_fsr3fi_half_res_of.py --headers <Vulkan-Headers> [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]
ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>

using VmaAllocation = void*;
constexpr uint32_t kFsr3fiMaxMade = 7;
constexpr uint32_t kMaxMade = kFsr3fiMaxMade;
constexpr uint32_t kOfLevels = 7;
constexpr uint32_t kOfBlockSize = 8;
constexpr uint32_t kPyramidMips = 13;
constexpr uint32_t kScdHistogramWidth = 256 * (3 * 3);
constexpr uint32_t kCountersBytes = 16;
constexpr VkImageSubresourceRange ALL_LEVELS{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};

enum PassId { P_COUNT = 1 };
static int PASSES[P_COUNT] = {};
struct Pipeline { VkPipeline pipeline = VK_NULL_HANDLE; };
struct {
    VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)1;
    VkPhysicalDeviceProperties props{};
} dev;

static int checks = 0, failures = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

static void logf(const char*, ...) {}
static bool capable() { return true; }
static void make_uniform_layout() {}
static bool make_sampler() { return true; }
static bool create_buffer(VkDeviceSize, VkBufferUsageFlags, bool, VkBuffer& b, VmaAllocation&, void*) {
    b = (VkBuffer)(uintptr_t)0x5000;
    return true;
}
static bool make_pipeline(Pipeline& p, int) { p.pipeline = (VkPipeline)(uintptr_t)0x6000; return true; }
static void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* p) {
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}

@STRUCTS@

static State g;
static uint64_t next_img_id = 0x1000;
static int live_images = 0;

static void drop_image(Image& t) {
    if (t.image) live_images--;
    t = {};
}
static bool make_image(Image& t, VkFormat fmt, uint32_t w, uint32_t h, uint32_t levels = 1) {
    drop_image(t);
    t.image = (VkImage)(uintptr_t)(next_img_id++);
    t.view = (VkImageView)(uintptr_t)(next_img_id++);
    t.width = w, t.height = h, t.level_count = levels, t.format = fmt;
    t.levels.resize(levels, t.view);
    live_images++;
    return true;
}

@FUNCTIONS@

int main() {
    // 1. Policy matrix: >= 1080p on iGPU, >= 1440p on dGPU, never < 16 px.
    CHECK(!optical_flow_half_res(1280, 720, true));
    CHECK(!optical_flow_half_res(1280, 800, true));
    CHECK(optical_flow_half_res(1920, 1080, true));
    CHECK(optical_flow_half_res(2880, 1800, true));
    CHECK(!optical_flow_half_res(1920, 1080, false));
    CHECK(optical_flow_half_res(2560, 1440, false));
    CHECK(optical_flow_half_res(3840, 2160, false));
    CHECK(!optical_flow_half_res(15, 200000, true));

    // 2. iGPU at 1280x720 -> full-res (7 levels, 160x90 blocks), then resize to 1920x1080 -> half-res (6 levels, 120x68 blocks).
    dev.props.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    CHECK(prepare(1280, 720, 854, 480, VK_FORMAT_R8G8B8A8_UNORM, 1));
    CHECK(!g.of_half_res && g.of_width == 1280 && g.of_height == 720 && g.of_levels == 7);
    CHECK(g.flow_width[0] == 160 && g.flow_height[0] == 90);
    CHECK(g.of_flow[0][6].image != VK_NULL_HANDLE && g.of_flow[1][6].image != VK_NULL_HANDLE);

    CHECK(prepare(1920, 1080, 1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 1));
    CHECK(g.of_half_res && g.of_width == 960 && g.of_height == 540 && g.of_levels == 6);
    CHECK(g.flow_width[0] == 120 && g.flow_height[0] == 68);
    CHECK(g.of_vector.width == 120 && g.of_vector.height == 68);
    CHECK(g.of_confidence.width == 120 && g.of_confidence.height == 68);
    CHECK(g.of_luma[0].width == 1920 && g.of_luma[0].height == 1080 && g.of_luma[0].level_count == 7);
    CHECK(g.of_flow[0][6].image == VK_NULL_HANDLE && g.of_flow[1][6].image == VK_NULL_HANDLE);

    // 3. iGPU at 2880x1800 -> half-res (1440x900 -> 180x113 blocks).
    CHECK(prepare(2880, 1800, 1920, 1200, VK_FORMAT_R8G8B8A8_UNORM, 1));
    CHECK(g.of_half_res && g.of_width == 1440 && g.of_height == 900 && g.of_levels == 6);
    CHECK(g.flow_width[0] == 180 && g.flow_height[0] == 113);

    // 4. dGPU at 1920x1080 -> full-res (7 levels, 240x135 blocks).
    g.width = 0;  // force display_same=false
    dev.props.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    CHECK(prepare(1920, 1080, 1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 1));
    CHECK(!g.of_half_res && g.of_width == 1920 && g.of_height == 1080 && g.of_levels == 7);
    CHECK(g.flow_width[0] == 240 && g.flow_height[0] == 135);

    for (Image* t : all_images()) drop_image(*t);
    CHECK(live_images == 0);
    std::printf("fsr3fi half-res OF: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''


def vulkan_headers():
    if os.environ.get("LONGSHOT_VULKAN_HEADERS"):
        return os.environ["LONGSHOT_VULKAN_HEADERS"]
    headers = os.environ.get("LONGSHOT_HEADERS")
    found = sorted(Path(headers).glob("vulkanheaders/*/include/vulkan/vulkan.h")) if headers else []
    return str(found[-1].parents[1]) if found else None


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--headers", help="Vulkan-Headers include directory")
    a = p.parse_args()
    headers = a.headers or vulkan_headers()
    if not headers:
        raise SystemExit("no Vulkan headers: pass --headers or set LONGSHOT_VULKAN_HEADERS")
    inc = Path(headers) / "include" if (Path(headers) / "include").is_dir() else Path(headers)

    fi = (ROOT / "gpu/vk/vk_fsr3fi.cpp").read_text(encoding="utf-8")
    structs = "\n".join([block(fi, "struct Image {") + ";", block(fi, "struct State {") + ";"])
    fns = "\n".join(block(fi, m) for m in (
        "bool optical_flow_half_res(",
        "std::vector<Image*> display_images()",
        "std::vector<Image*> render_images()",
        "std::vector<Image*> all_images()",
        "bool ensure_made(",
        "bool prepare(",
    ))
    code = HARNESS.replace("@STRUCTS@", structs).replace("@FUNCTIONS@", fns)
    with tempfile.TemporaryDirectory(prefix="fsr3fi-half-of-") as tmp:
        cpp = Path(tmp) / "test.cpp"
        exe = Path(tmp) / ("test.exe" if os.name == "nt" else "test")
        cpp.write_text(code, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                        "-Wno-missing-field-initializers", "-Wno-unused-function",
                        "-I" + str(inc), str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    gen = block(fi, "uint32_t generate(")
    for needle in (
        "k.optical_flow_scale[0] = 1.0f / (float)g.of_width, k.optical_flow_scale[1] = 1.0f / (float)g.of_height;",
        "k.optical_flow_half_res_mode = g.of_half_res ? 1 : 0;",
        "level.input_luma_resolution[0] = (int32_t)g.of_width",
        "level.pyramid_level_count = g.of_levels;",
        "const uint32_t mip_shift = g.of_half_res ? 1u : 0u;",
        "for (int32_t l = (int32_t)g.of_levels - 1; l >= 0; l--)",
        "level(g.of_luma[p], (uint32_t)l + mip_shift)",
    ):
        if needle not in gen:
            raise SystemExit(f"vk_fsr3fi.cpp generate() missing: {needle}")

    recipes = (ROOT / "gpu/vk/shaders/recipes.toml").read_text(encoding="utf-8")
    if 'file = "ffx_frameinterpolation_callbacks_glsl.h"' not in recipes or "ceil((1.0 / cbFI.opticalFlowScale)" not in recipes:
        raise SystemExit("recipes.toml missing GetOpticalFlowSize() partial-block ceil patch")

    import math, struct
    def f32(x): return struct.unpack("f", struct.pack("f", x))[0]
    for of_w, of_h in ((960, 540), (1920, 1080), (1440, 900), (1280, 720)):
        got_w = int(math.ceil(f32(f32(1.0 / f32(1.0 / of_w)) / 8.0) - 1e-4))
        got_h = int(math.ceil(f32(f32(1.0 / f32(1.0 / of_h)) / 8.0) - 1e-4))
        assert (got_w, got_h) == ((of_w + 7) // 8, (of_h + 7) // 8), f"mismatch for {of_w}x{of_h}: {(got_w, got_h)}"

    print("PASS: FSR 3.1 half-resolution optical flow mode verified")


if __name__ == "__main__":
    main()
