"""FSR 3.1 dynamic-render-size reuse without reallocating internal images or resetting history (gpu/vk/vk_fsr3.cpp).

Checks the real State, all_images(), prepare(), prepare_sizes(), release(), and upscale() cut directly from
gpu/vk/vk_fsr3.cpp against lightweight Vulkan spies:
1. Initial prepare_sizes(1280, 720, 1920, 1080) allocates internal render-sized images once at max_render_size
   (1920x1080) and returns 2.
2. Subsequent DRS steps (1280x720 -> 1440x810 -> 1920x1080 -> 1114x626) with unchanged upscale size return 1
   from prepare_sizes(), perform 0 image allocations and 0 drops, keep g.first_evaluation == false and
   g.lut_uploaded == true, and pass render_size / previous_render_size / max_render_size / incremented
   frame_index to cbFSR3Upscaler without resetting history or re-uploading the Lanczos LUT.
3. Changing upscale size (1920x1080 -> 2560x1440) or exceeding max_render_size rebuilds all images, resets
   history, and returns 2.
4. Partial allocation failure and release() clean up all images and zero cached dimensions (max_render_size too).
5. A fixed render scale (opts.resolution != 0) allocates at the render size alone (1280x720) and reuses only that exact
   size; switching Auto -> fixed reclaims the larger images at once, and fixed -> Auto grows them once.

    python -I -B tests/test_fsr3_drs_resize.py --cxx <compiler> --headers <Vulkan-Headers/include>
"""
RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from compiler_command import parse_compiler  # noqa: E402
from srccut import block  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]

PREFIX = r'''
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>

using VmaAllocation = void*;

static int checks = 0, failures = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        std::fprintf(stderr, "FAIL fsr3_drs_resize line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

namespace mkwvk {
struct Options { int resolution = 0; };   // (vk_menu.h: 0 is Render resolution = Auto, else a fixed share of the output)
static Options opts;
static bool render_resolution_auto() { return opts.resolution == 0; }

namespace fsr3 {

struct Camera {
    float device_to_view_depth[4]{1.0f, 0.0f, 0.0f, 0.0f};
    float tan_half_fov_x = 0.5f;
};

struct Inputs {
    VkImageView color = VK_NULL_HANDLE;
    VkImageView depth = VK_NULL_HANDLE;
    VkImageView motion = VK_NULL_HANDLE;
    VkImageView reactive = VK_NULL_HANDLE;
    VkImageView output = VK_NULL_HANDLE;
    uint32_t render_width = 0, render_height = 0;
    uint32_t upscale_width = 0, upscale_height = 0;
    float jitter[2]{0.0f, 0.0f};
    float motion_scale[2]{1.0f, 1.0f};
    uint32_t jitter_phases = 8;
    float frame_time_ms = 16.667f;
    bool reset = false;
    bool use_prepared_sizes = false;
    VkFormat output_format = VK_FORMAT_UNDEFINED;
    Camera camera{};
};

static bool supported() { return true; }
static VkFormat default_output_format() { return VK_FORMAT_B10G11R11_UFLOAT_PACK32; }
static void logf(const char*, ...) {}
static void temporal_later(std::function<void()>) {}

struct UniformBinding {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct UniformUpload {
    UniformBinding binding;
    VmaAllocation memory = nullptr;
    uint8_t* mapped = nullptr;
};

static uint8_t g_uniform_mem[4096];
static UniformUpload uniform_upload(VkDeviceSize sz) {
    UniformUpload u{};
    u.binding.buffer = (VkBuffer)(uintptr_t)0x9000;
    u.binding.offset = 0;
    u.binding.size = sz;
    u.mapped = g_uniform_mem;
    return u;
}
static void flush_mapped_range(VmaAllocation, VkDeviceSize, VkDeviceSize) {}

namespace {
enum PassId : size_t {
    P_PREPARE_INPUTS,
    P_LUMA_PYRAMID,
    P_LUMA_PYRAMID_NOWAVE,
    P_SHADING_CHANGE_PYRAMID,
    P_SHADING_CHANGE_PYRAMID_NOWAVE,
    P_SHADING_CHANGE,
    P_PREPARE_REACTIVITY,
    P_LUMA_INSTABILITY,
    P_ACCUMULATE,
    kPassCount
};
static int PASSES[kPassCount]{};
constexpr uint32_t kSpdStoredMips = 6;
constexpr VkImageSubresourceRange ALL_LEVELS{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
'''

SPIES = r'''
static State g;
static uint64_t next_img_id = 0x1000;
struct AllocEvent { Image* slot; uint32_t w, h, levels; VkFormat fmt; };
static std::vector<AllocEvent> allocs;
static std::vector<Image*> drops;
static std::vector<VkImage> barrier_images;
static int clear_calls = 0;
static int lut_copies = 0;
static int dispatch_passes = 0;
static int fail_alloc_at = -1;
static int alloc_counter = 0;

static void reset_spies() {
    allocs.clear();
    drops.clear();
    barrier_images.clear();
    clear_calls = 0;
    lut_copies = 0;
    dispatch_passes = 0;
    fail_alloc_at = -1;
    alloc_counter = 0;
}

static void make_uniform_layout() {
    g.slot_fsr = 256;
    g.slot_spd = 256;
    g.frame_stride = 1024;
}
static bool make_samplers() { return true; }
static bool make_pipeline(Pipeline& p, int) { p.pipeline = (VkPipeline)(uintptr_t)0x6000; return true; }
static void free_dead() {}

static void drop_image(Image& t) {
    if (t.image) drops.push_back(&t);
    t = Image{};
}

static bool make_image(Image& t, VkFormat fmt, uint32_t w, uint32_t h, uint32_t levels = 1) {
    drop_image(t);
    if (fail_alloc_at >= 0 && alloc_counter++ == fail_alloc_at) return false;
    t.image = (VkImage)(uintptr_t)(next_img_id += 0x10);
    t.view = (VkImageView)(uintptr_t)(next_img_id + 1);
    t.width = std::max(1u, w), t.height = std::max(1u, h), t.level_count = std::max(1u, levels), t.format = fmt;
    t.levels.clear();
    if (t.level_count > 1) {
        for (uint32_t l = 0; l < t.level_count; l++)
            t.levels.push_back((VkImageView)(uintptr_t)(next_img_id + 2 + l));
    }
    allocs.push_back({&t, t.width, t.height, t.level_count, fmt});
    return true;
}

static void memory_barrier(VkCommandBuffer, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2) {}
static void record_pass(VkCommandBuffer, size_t, const Resource*, size_t, uint32_t, uint32_t) { dispatch_passes++; }
static void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* di) {
    for (uint32_t i = 0; i < di->imageMemoryBarrierCount; i++)
        barrier_images.push_back(di->pImageMemoryBarriers[i].image);
}
static void vkCmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue*, uint32_t,
                                 const VkImageSubresourceRange*) {
    clear_calls++;
}
static void vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t, const VkBufferImageCopy*) {
    lut_copies++;
}
'''

MAIN = r'''
}   // namespace fsr3
}   // namespace mkwvk

using namespace mkwvk::fsr3;
using mkwvk::opts;

static Inputs make_inputs(uint32_t rw, uint32_t rh, uint32_t uw, uint32_t uh, bool reset = false) {
    Inputs in{};
    in.color = (VkImageView)(uintptr_t)0xA001;
    in.depth = (VkImageView)(uintptr_t)0xA002;
    in.motion = (VkImageView)(uintptr_t)0xA003;
    in.render_width = rw, in.render_height = rh;
    in.upscale_width = uw, in.upscale_height = uh;
    in.reset = reset;
    return in;
}

int main() {
    const VkCommandBuffer cmd = (VkCommandBuffer)(uintptr_t)1;

    // 1. Initial prepare at 1280x720 -> 1920x1080 allocates once at max_render_size = 1920x1080 and returns 2.
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);
    CHECK(allocs.size() == 22);
    CHECK(g.accumulation[0].width == 1920 && g.accumulation[0].height == 1080);
    CHECK(g.dilated_motion_vectors.width == 1920 && g.dilated_motion_vectors.height == 1080);
    CHECK(g.shading_change.width == 960 && g.shading_change.height == 540);
    CHECK(g.output.width == 1920 && g.output.height == 1080);

    // First upscale records initial layout transitions + LUT upload and sets frame_index = 0.
    reset_spies();
    CHECK(upscale(cmd, make_inputs(1280, 720, 1920, 1080)));
    CHECK(allocs.size() == 0 && drops.size() == 0);
    CHECK(barrier_images.size() == 22);
    CHECK(lut_copies == 1);
    CHECK(dispatch_passes == 7);
    CHECK(clear_calls > 22);
    CHECK(!g.first_evaluation && g.lut_uploaded);
    {
        Constants k{};
        std::memcpy(&k, g_uniform_mem, sizeof k);
        CHECK(k.render_size[0] == 1280 && k.render_size[1] == 720);
        CHECK(k.previous_render_size[0] == 1280 && k.previous_render_size[1] == 720);
        CHECK(k.max_render_size[0] == 1920 && k.max_render_size[1] == 1080);
        CHECK(k.frame_index == 0.0f);
    }
    const VkImage keep_accum0 = g.accumulation[0].image;
    const VkImage keep_out = g.output.image;
    const uint32_t parity_after_f0 = g.parity;

    // 2. DRS step UP 1280x720 -> 1440x810 within 1920x1080: NO reallocation, NO history reset, prepare_sizes == 1.
    reset_spies();
    CHECK(prepare_sizes(1440, 810, 1920, 1080) == 1);
    CHECK(allocs.size() == 0 && drops.size() == 0);
    CHECK(!g.first_evaluation && g.lut_uploaded && g.parity == parity_after_f0);
    CHECK(g.accumulation[0].image == keep_accum0 && g.output.image == keep_out);
    CHECK(upscale(cmd, make_inputs(1440, 810, 1920, 1080)));
    CHECK(allocs.size() == 0 && drops.size() == 0);
    CHECK(barrier_images.size() == 0 && lut_copies == 0);
    CHECK(dispatch_passes == 7 && clear_calls == 4);
    {
        Constants k{};
        std::memcpy(&k, g_uniform_mem, sizeof k);
        CHECK(k.render_size[0] == 1440 && k.render_size[1] == 810);
        CHECK(k.previous_render_size[0] == 1280 && k.previous_render_size[1] == 720);
        CHECK(k.max_render_size[0] == 1920 && k.max_render_size[1] == 1080);
        CHECK(k.frame_index == 1.0f);
    }

    // 3. DRS step UP to 100% (1920x1080) and step DOWN to 58% (1114x626): still 0 allocs, 0 drops, history intact.
    reset_spies();
    CHECK(prepare_sizes(1920, 1080, 1920, 1080) == 1);
    CHECK(upscale(cmd, make_inputs(1920, 1080, 1920, 1080)));
    CHECK(prepare_sizes(1114, 626, 1920, 1080) == 1);
    CHECK(upscale(cmd, make_inputs(1114, 626, 1920, 1080)));
    CHECK(allocs.size() == 0 && drops.size() == 0);
    CHECK(barrier_images.size() == 0 && lut_copies == 0);
    {
        Constants k{};
        std::memcpy(&k, g_uniform_mem, sizeof k);
        CHECK(k.render_size[0] == 1114 && k.render_size[1] == 626);
        CHECK(k.previous_render_size[0] == 1920 && k.previous_render_size[1] == 1080);
        CHECK(k.max_render_size[0] == 1920 && k.max_render_size[1] == 1080);
        CHECK(k.frame_index == 3.0f);
    }

    // 4. Upscale size change (1920x1080 -> 2560x1440) MUST rebuild all 22 images and reset history.
    reset_spies();
    CHECK(prepare_sizes(1715, 965, 2560, 1440) == 2);
    CHECK(allocs.size() == 22 && drops.size() == 22);
    CHECK(g.first_evaluation && !g.lut_uploaded && g.parity == 0);
    CHECK(g.accumulation[0].width == 2560 && g.accumulation[0].height == 1440);
    CHECK(g.output.width == 2560 && g.output.height == 1440);

    // 5. Supersampling edge case (render_size > upscale_size) rebuilds with max_render_size >= render_size.
    reset_spies();
    CHECK(prepare_sizes(2560, 1440, 1920, 1080) == 2);
    CHECK(allocs.size() == 22);
    CHECK(g.accumulation[0].width == 2560 && g.accumulation[0].height == 1440);
    CHECK(g.output.width == 1920 && g.output.height == 1080);

    // 6. Partial allocation failure cleans up all images and returns 0.
    reset_spies();
    fail_alloc_at = 5;
    CHECK(prepare_sizes(1920, 1080, 3840, 2160) == 0);
    CHECK(g.render_width == 0 && g.render_height == 0 && g.upscale_width == 0 && g.upscale_height == 0);
    CHECK(g.max_render_width == 0 && g.max_render_height == 0);
    for (const Image* t : all_images()) CHECK(t->image == VK_NULL_HANDLE);

    // 7. release() lets every image go and zeroes the cached sizes (render, max render and upscale).
    release();
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);
    CHECK(max_render_width() == 1920 && max_render_height() == 1080);
    reset_spies();
    release();
    CHECK(drops.size() == 22);
    CHECK(g.render_width == 0 && g.render_height == 0 && g.upscale_width == 0 && g.upscale_height == 0);
    CHECK(g.max_render_width == 0 && g.max_render_height == 0);
    CHECK(max_render_width() == 0 && max_render_height() == 0);
    for (const Image* t : all_images()) CHECK(t->image == VK_NULL_HANDLE);

    // 8. A fixed render scale (Render resolution is not Auto) makes the images at the render size alone: 1280x720, not the
    // output size, and a size change makes them again.
    opts.resolution = 1;
    CHECK(!dynamic_render_size());
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);
    CHECK(allocs.size() == 22);
    CHECK(g.max_render_width == 1280 && g.max_render_height == 720);
    CHECK(g.accumulation[0].width == 1280 && g.accumulation[0].height == 720);
    CHECK(g.dilated_motion_vectors.width == 1280 && g.dilated_motion_vectors.height == 720);
    CHECK(g.shading_change.width == 640 && g.shading_change.height == 360);
    CHECK(g.spd_mips.level_count == 6);
    CHECK(g.internal_upscaled[0].width == 1920 && g.internal_upscaled[0].height == 1080);
    CHECK(g.output.width == 1920 && g.output.height == 1080);
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 1);
    CHECK(allocs.size() == 0 && drops.size() == 0);
    CHECK(upscale(cmd, make_inputs(1280, 720, 1920, 1080)));
    {
        Constants k{};
        std::memcpy(&k, g_uniform_mem, sizeof k);
        CHECK(k.render_size[0] == 1280 && k.render_size[1] == 720);
        CHECK(k.max_render_size[0] == 1280 && k.max_render_size[1] == 720);
    }
    reset_spies();
    CHECK(prepare_sizes(1440, 810, 1920, 1080) == 2);   // (a fixed row picked another scale: not a dynamic step)
    CHECK(allocs.size() == 22 && drops.size() == 22);
    CHECK(g.max_render_width == 1440 && g.max_render_height == 810);

    // 9. Auto -> fixed gives back the larger images straight away, and fixed -> Auto makes them as large as a step can reach.
    release();
    opts.resolution = 0;
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);
    CHECK(g.max_render_width == 1920 && g.max_render_height == 1080);
    CHECK(g.accumulation[0].width == 1920 && g.accumulation[0].height == 1080);
    opts.resolution = 1;
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);   // (the same render size, but the images are Auto-sized: made again)
    CHECK(allocs.size() == 22 && drops.size() == 22);
    CHECK(g.max_render_width == 1280 && g.max_render_height == 720);
    CHECK(g.accumulation[0].width == 1280 && g.accumulation[0].height == 720);
    CHECK(g.output.width == 1920 && g.output.height == 1080);
    opts.resolution = 0;
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);   // (grow immediately on entering Auto)
    CHECK(allocs.size() == 22 && drops.size() == 22);
    CHECK(g.max_render_width == 1920 && g.max_render_height == 1080);
    reset_spies();
    CHECK(prepare_sizes(1440, 810, 1920, 1080) == 1);
    CHECK(prepare_sizes(1114, 626, 1920, 1080) == 1);
    CHECK(prepare_sizes(1920, 1080, 1920, 1080) == 1);
    CHECK(allocs.size() == 0 && drops.size() == 0);

    // A menu change between chain preparation and evaluation applies on the next preparation, not mid-frame.
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 1);
    opts.resolution = 1;
    reset_spies();
    Inputs prepared = make_inputs(1280, 720, 1920, 1080);
    prepared.use_prepared_sizes = true;
    CHECK(upscale(cmd, prepared));
    CHECK(allocs.empty() && drops.empty());
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);

    // 10. Non-direct RGBA16F chain_evaluate after prepare_sizes (req_out_fmt=UNDEFINED) must not thrash across frames.
    release();
    opts.resolution = 0;
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 2);
    CHECK(g.output.format == VK_FORMAT_B10G11R11_UFLOAT_PACK32);
    Inputs nondirect_hdr = make_inputs(1280, 720, 1920, 1080);
    nondirect_hdr.use_prepared_sizes = true;
    nondirect_hdr.output_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    reset_spies();
    CHECK(upscale(cmd, nondirect_hdr));
    CHECK(g.output.format == VK_FORMAT_R16G16B16A16_SFLOAT && allocs.size() == 22 && drops.size() == 22);
    // Subsequent frames: prepare_sizes() preserves g.output.format (RGBA16F), and upscale() does 0 reallocations.
    reset_spies();
    CHECK(prepare_sizes(1280, 720, 1920, 1080) == 1);
    CHECK(upscale(cmd, nondirect_hdr));
    CHECK(allocs.empty() && drops.empty() && !g.first_evaluation && g.output.format == VK_FORMAT_R16G16B16A16_SFLOAT);

    // Small images have only legal mip levels and still supply every pyramid binding.
    release();
    reset_spies();
    CHECK(prepare_sizes(2, 2, 2, 2) == 2);
    CHECK(g.spd_mips.level_count == 1);
    CHECK(upscale(cmd, make_inputs(2, 2, 2, 2)));

    std::printf("fsr3 drs max_render_size: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--headers", required=True)
    args = parser.parse_args()

    src = (ROOT / "gpu/vk/vk_fsr3.cpp").read_text(encoding="utf-8")
    parts = [
        block(src, "struct Pipeline {") + ";",
        block(src, "struct Image {") + ";",
        block(src, "struct Constants {") + ";",
        block(src, "struct SpdConstants {") + ";",
        block(src, "struct Resource {") + ";",
        block(src, "struct State {") + ";",
        SPIES,
        block(src, "std::vector<Image*> all_images()"),
        block(src, "bool dynamic_render_size()"),
        block(src, "bool reusable("),
        block(src, "bool prepare("),
        "}   // namespace",
        block(src, "int prepare_sizes("),
        block(src, "uint32_t max_render_width()"),
        block(src, "uint32_t max_render_height()"),
        block(src, "void release() {"),
        block(src, "bool upscale("),
    ]
    code = PREFIX + "\n".join(parts) + MAIN
    with tempfile.TemporaryDirectory(prefix="fsr3-drs-resize-") as tmp:
        cpp = Path(tmp) / "fsr3_drs_resize.cpp"
        exe = Path(tmp) / ("fsr3_drs_resize.exe" if os.name == "nt" else "fsr3_drs_resize")
        cpp.write_text(code, encoding="utf-8")
        cxx = parse_compiler(args.cxx) or [args.cxx]
        subprocess.run([*cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                        "-Wno-missing-field-initializers",
                        "-I" + args.headers, str(cpp), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        if r.returncode != 0:
            raise SystemExit(r.returncode)


if __name__ == "__main__":
    main()
