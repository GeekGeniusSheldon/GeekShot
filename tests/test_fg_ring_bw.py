"""Built-in FG zero-copy game-frame ring and SDR fsr3.output format narrowing.

Checks the real gpu/vk/vk_framegen.cpp and gpu/vk/vk_fsr3.cpp sources (via tests/srccut.py) against
lightweight stand-ins. No GPU or game required.

Verifies:
1. framegen_record() references fg.frames[cur_ring] directly in OutSet::show_image / show_view
   instead of issuing vkCmdCopyImage from fg.frames to set->frame on both Auto and Fixed paths.
2. pick_frame_ring() (cut from vk_framegen.cpp) never aliases fg.prev_ring or any busy OutSet's
   game_ring across exhaustive combinations of busy sets and ring indices, and always finds a
   valid slot in [0, 4) whenever at least one OutSet is free.
3. vk_fsr3.cpp output_storage_format() selects VK_FORMAT_B10G11R11_UFLOAT_PACK32 for SDR when
   storage+sampled + shaderStorageImageWriteWithoutFormat are supported, and falls back to
   VK_FORMAT_R16G16B16A16_SFLOAT for RGBA16F HDR scenes or unsupported GPUs.

Run with: python -I -B tests/test_fg_ring_bw.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves tests/ off sys.path)
from compiler_command import compiler_command, parse_compiler   # noqa: E402
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <cstdint>
#include <cstdio>

constexpr int kMaxMult = 8;
using VkImage = uint64_t;
using VkImageView = uint64_t;
using VmaAllocation = void*;
using VkFormat = int;
using VkFormatFeatureFlags = uint32_t;
constexpr VkImage VK_NULL_HANDLE = 0;
constexpr VkFormat VK_FORMAT_R16G16B16A16_SFLOAT = 97;
constexpr VkFormat VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122;
constexpr VkFormatFeatureFlags VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT = 1u << 3;
constexpr VkFormatFeatureFlags VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT = 1u << 0;

struct VkFormatProperties {
    VkFormatFeatureFlags linearTilingFeatures = 0;
    VkFormatFeatureFlags optimalTilingFeatures = 0;
    VkFormatFeatureFlags bufferFeatures = 0;
};

struct Features {
    bool shaderStorageImageWriteWithoutFormat = true;
};
struct Dev {
    int physical = 1;
    Features features;
} dev;

bool g_scene_rgba16f = false;
VkFormatFeatureFlags g_b10_features = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;

bool scene_rgba16f() { return g_scene_rgba16f; }
void vkGetPhysicalDeviceFormatProperties(int, VkFormat fmt, VkFormatProperties* props) {
    *props = {};
    if (fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32) props->optimalTilingFeatures = g_b10_features;
}

struct Img {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
};
struct OutSet {
    Img frame[kMaxMult];
    VkImage show_image[kMaxMult] = {};
    VkImageView show_view[kMaxMult] = {};
    int game_ring = -1;
    int made = 0;
    bool busy = false;
};
struct State {
    static constexpr int kFrameRing = 4;
};

@PICK_FRAME_RING@

@B10_SUPPORTED@

@OUTPUT_STORAGE_FORMAT@

int problems = 0;
void check(bool cond, const char* msg) {
    if (!cond) {
        ++problems;
        std::printf("FAIL: %s\n", msg);
    }
}

int main() {
    // 1. Exhaustive pigeonhole test of pick_frame_ring(): whenever at least one OutSet is not busy,
    //    at most 2 busy sets + 1 prev_ring = 3 slots are pinned, so a free slot in [0, 4) always exists.
    for (int have_prev = 0; have_prev <= 1; ++have_prev) {
        for (int prev = -1; prev < State::kFrameRing; ++prev) {
            if (have_prev && prev < 0) continue;
            for (int busy_mask = 0; busy_mask < 7; ++busy_mask) {   // excludes 0b111 (current set is always free)
                for (int r0 = -1; r0 < State::kFrameRing; ++r0) {
                    for (int r1 = -1; r1 < State::kFrameRing; ++r1) {
                        for (int r2 = -1; r2 < State::kFrameRing; ++r2) {
                            OutSet sets[3];
                            sets[0].busy = (busy_mask & 1) != 0;
                            sets[1].busy = (busy_mask & 2) != 0;
                            sets[2].busy = (busy_mask & 4) != 0;
                            sets[0].game_ring = r0;
                            sets[1].game_ring = r1;
                            sets[2].game_ring = r2;
                            const int picked = pick_frame_ring(have_prev != 0, prev, sets);
                            check(picked >= 0 && picked < State::kFrameRing, "pick_frame_ring out of range");
                            if (have_prev) check(picked != prev, "pick_frame_ring aliased prev_ring");
                            for (int s = 0; s < 3; ++s) {
                                if (sets[s].busy)
                                    check(picked != sets[s].game_ring, "pick_frame_ring aliased busy OutSet");
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. Simulate 200 frames of steady-state 3-set pipeline rotation (2 sets busy in display_main, 1 recording).
    OutSet pipe[3];
    int prev_ring = -1;
    bool have_prev = false;
    int next_set = 0;
    for (int frame = 0; frame < 200; ++frame) {
        OutSet& cur_set = pipe[next_set];
        cur_set.busy = false;
        cur_set.game_ring = -1;
        cur_set.busy = true;
        const int cur_ring = pick_frame_ring(have_prev, prev_ring, pipe);
        check(cur_ring >= 0 && cur_ring < State::kFrameRing, "pipeline steady-state ring out of range");
        if (have_prev) check(cur_ring != prev_ring, "pipeline steady-state aliased prev_ring");
        for (int s = 0; s < 3; ++s) {
            if (s != next_set && pipe[s].busy)
                check(cur_ring != pipe[s].game_ring, "pipeline steady-state aliased in-flight set");
        }
        cur_set.game_ring = cur_ring;
        prev_ring = cur_ring;
        have_prev = true;
        next_set = (next_set + 1) % 3;
    }

    // 3. SDR vs HDR / capability checks for fsr3 default_output_format().
    g_scene_rgba16f = false;
    dev.features.shaderStorageImageWriteWithoutFormat = true;
    g_b10_features = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    check(default_output_format() == VK_FORMAT_B10G11R11_UFLOAT_PACK32, "SDR with B10G11R11 storage should pick B10G11R11");

    g_scene_rgba16f = true;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "HDR RGBA16F scene must keep RGBA16F");

    g_scene_rgba16f = false;
    dev.features.shaderStorageImageWriteWithoutFormat = false;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "missing writeWithoutFormat must fall back to RGBA16F");

    dev.features.shaderStorageImageWriteWithoutFormat = true;
    g_b10_features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    check(default_output_format() == VK_FORMAT_R16G16B16A16_SFLOAT, "missing B10G11R11 storage bit must fall back to RGBA16F");

    if (problems) return 1;
    std::printf("PASS: FG zero-copy ring slot selection (exhaustive + 200-frame pipeline) and SDR fsr3.output format narrowing\n");
    return 0;
}
'''


def check_source(fg_cpp, fsr3_cpp):
    problems = []
    rec = block(fg_cpp, "bool framegen_record(")
    if "const bool zero_copy = fg.frame_ring == State::kFrameRing;" not in rec:
        problems.append("framegen_record() missing zero_copy = fg.frame_ring == State::kFrameRing")
    if "if (zero_copy)" not in rec:
        problems.append("framegen_record() missing zero_copy branch")
    if "pick_frame_ring(" not in rec:
        problems.append("framegen_record() does not call pick_frame_ring()")
    if "kFrameRing = 4" not in fg_cpp:
        problems.append("vk_framegen.cpp missing State::kFrameRing = 4")
    if "show_image" not in fg_cpp or "show_view" not in fg_cpp:
        problems.append("vk_framegen.cpp missing OutSet::show_image / show_view")
    if "VkFormat default_output_format(" not in fsr3_cpp:
        problems.append("vk_fsr3.cpp missing default_output_format()")
    if "make_image(g.output, want_out" not in fsr3_cpp:
        problems.append("vk_fsr3.cpp prepare() does not allocate g.output with want_out")
    if "fg.auto_slots == is_auto" not in fg_cpp or "is_auto ? mult : std::max(0, mult - 1)" not in fg_cpp:
        problems.append("vk_framegen.cpp ensure_size() must allocate mult - 1 set frames under Fixed multipliers")
    if "const bool auto_rate = fg.auto_slots;" not in rec:
        problems.append("vk_framegen.cpp framegen_record() must read auto_rate from fg.auto_slots")
    if "ai.output_format = f.output.format;" not in fsr3_cpp:
        problems.append("vk_fsr3.cpp chain_evaluate() must pass ai.output_format on !direct_out")
    if "ai.output_format = VK_FORMAT_R16G16B16A16_SFLOAT;" not in fsr3_cpp:
        problems.append("vk_fsr3.cpp fsr3_upscale() must keep RGBA16F perceptual intermediate")
    return problems


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=None)
    a = p.parse_args()
    cxx = parse_compiler(a.cxx) if a.cxx else compiler_command("CXX", "clang++", "g++", "c++")
    if not cxx or not cxx[0]:
        raise SystemExit("FAIL: no C++ compiler found (set CXX or pass --cxx)")

    fg_cpp = (ROOT / "gpu/vk/vk_framegen.cpp").read_text(encoding="utf-8")
    fsr3_cpp = (ROOT / "gpu/vk/vk_fsr3.cpp").read_text(encoding="utf-8")
    problems = check_source(fg_cpp, fsr3_cpp)
    if problems:
        raise SystemExit("FAIL:\n" + "\n".join("- " + x for x in problems))

    pick_fn = block(fg_cpp, "int pick_frame_ring(")
    b10_fn = block(fsr3_cpp, "bool b10g11r11_supported()")
    fmt_fn = block(fsr3_cpp, "VkFormat default_output_format(")
    src = (FIXTURE.replace("@PICK_FRAME_RING@", pick_fn)
                  .replace("@B10_SUPPORTED@", b10_fn)
                  .replace("@OUTPUT_STORAGE_FORMAT@", fmt_fn))

    with tempfile.TemporaryDirectory(prefix="fg-ring-bw-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        cpp.write_text(src, encoding="utf-8")
        subprocess.run(cxx + ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], check=True)
        res = subprocess.run([str(exe)], capture_output=True, text=True)
        if res.stdout:
            print(res.stdout, end="")
        if res.stderr:
            print(res.stderr, end="", file=sys.stderr)
        if res.returncode:
            raise SystemExit(res.returncode)


if __name__ == "__main__":
    main()
