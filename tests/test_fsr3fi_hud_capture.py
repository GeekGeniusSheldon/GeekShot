"""Exercise FSR 3.1 frame generation's gameplay HUD capture selector without Vulkan.

The picture is found while vk_framegen.cpp framegen_hud_wanted: FSR 3.1's interpolation asked, or NVIDIA DLSS Frame
Generation through NGX making the frames (its HUD-less colour, #1075).

Run python -I -B tests/test_fsr3fi_hud_capture.py --cxx clang++.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

PREFIX = r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using VkFormat = unsigned;
constexpr VkFormat VK_FORMAT_UNDEFINED = 0, SCENE = 1, MOVIE = 2, PSYCHO = 3;
constexpr unsigned VK_IMAGE_VIEW_TYPE_2D = 1;
enum class ViewUse { Sample, Storage };
struct Texture {
    uint32_t width, height;
    VkFormat format;
    bool astc = false, bc = false;
    Texture(uint32_t w, uint32_t h, VkFormat f) : width(w), height(h), format(f) {}
};
struct Descriptor { unsigned handle; VkFormat format; };
struct StageInfo {
    bool uses_cooperative_matrix;
    std::vector<Descriptor> texture_descriptors, image_descriptors;
};
struct Stage { StageInfo info; };
struct Program { uint64_t key; std::vector<Stage> stages; };
struct NvnState {};
namespace fsr3fi {
bool enabled = true;
bool frames_wanted() { return enabled; }
}
// (vk_framegen.cpp's: FSR 3.1's interpolation asked, or NVIDIA DLSS Frame Generation (NGX) making the frames, #1075)
bool dlss_takes = false;
bool framegen_hud_wanted() { return fsr3fi::frames_wanted() || dlss_takes; }
namespace reshade { std::atomic<bool> enabled{false}; }
// (the mods' screen effects and world layer: either wants the gameplay picture too, and the scene before it)
bool fx_on = false, world_on = false;
bool fx_any() { return fx_on; }
bool world_layer_any() { return world_on; }
bool sharpen_now = false;   // (the Sharpness row: vk_sharpen.h)
bool sharpen_on() { return sharpen_now; }
// (the scene's view format: its texture's NVN format, here the same as the image's)
struct nvn_tex { int format; };
struct nvn_view {};
constexpr int NVN_SCENE = 7;
// (and whether its sampled view moves the colour channels, which upscale_picture reports for the effects: vk_texture.cpp's,
// tests/test_fx_rgb9e5.py checks it; here the scene's texture with red and blue swapped or not)
bool swap_rb = false;
bool texture_sampled_moves_rgb(const Texture* tex, const nvn_tex* t, const nvn_view*) { return tex && t && swap_rb; }
bool texture_of(int id, nvn_tex* t, nvn_view*, bool* has_view) {
    *t = {id == 1 ? NVN_SCENE : 0};
    *has_view = false;
    return id == 1;
}
int view_nvn_format(const nvn_tex* t, const nvn_view* v) { return v ? -1 : t->format; }
VkFormat view_format_of(VkFormat image, bool, bool, int view_nvn, ViewUse, VkFormat) {
    return view_nvn == NVN_SCENE ? image : VK_FORMAT_UNDEFINED;
}

Texture in_tex{1920, 1080, SCENE}, out_tex{1920, 1080, SCENE};
uint32_t output_level = 0;

uint32_t handle_of(const NvnState&, const Stage&, const Descriptor& descriptor, int) { return descriptor.handle; }
VkFormat image_format(unsigned) { return SCENE; }
bool temporal_colour_pair(VkFormat in, VkFormat out) { return in == SCENE && out == SCENE; }
// (the RGBA16F scene with the game's own upscaler: the Sharpness row's alone)
bool temporal_sharpen_pair(VkFormat in, VkFormat out) { return temporal_colour_pair(in, out) || (in == PSYCHO && out == PSYCHO); }

void texture_view_of(uint32_t handle, unsigned, ViewUse use, VkFormat, Texture** texture, uint32_t* level = nullptr) {
    if (use == ViewUse::Sample && handle == 1) *texture = &in_tex;
    if (use == ViewUse::Storage && handle == 2) {
        *texture = &out_tex;
        *level = output_level;
    }
}
'''

CASES = r'''
void expect(const char* what, const Program& program, Texture* wanted, bool alone = false) {
    uint32_t level = 0;
    bool sharpen_only = false;
    if (upscale_picture(NvnState{}, program, &level, nullptr, nullptr, &sharpen_only) != wanted ||
        (wanted && (level != output_level || sharpen_only != alone))) {
        std::fprintf(stderr, "%s\n", what);
        std::exit(1);
    }
}

int main() {
    const Program full{0x9dc98871eb7fc101ull, {{StageInfo{true, {{1, SCENE}}, {{2, SCENE}}}}}};
    const Program inferred{0x123ull, {{StageInfo{true, {{1, SCENE}}, {{2, SCENE}}}}}};
    expect("The known 100% gameplay dispatch did not supply a pre-HUD picture", full, &out_tex);
    expect("An inferred equal-size dispatch supplied a pre-HUD picture", inferred, nullptr);
    out_tex.height = 1079;
    expect("Equal widths with different heights were treated as native resolution", full, nullptr);
    out_tex = {1919, 1080, SCENE};
    expect("A smaller output supplied a pre-HUD picture", full, nullptr);
    out_tex = {3840, 2160, SCENE};
    output_level = 1;
    expect("The selected output mip's equal dimensions were ignored", full, &out_tex);
    output_level = 0;
    in_tex = {1440, 810, SCENE};
    out_tex = {1920, 1080, SCENE};
    expect("A scaled gameplay dispatch lost its pre-HUD picture", inferred, &out_tex);
    out_tex.format = MOVIE;
    expect("A non-scene image supplied a pre-HUD picture", full, nullptr);
    out_tex.format = SCENE;
    fsr3fi::enabled = false;
    expect("HUD capture ran with FSR frame generation inactive", full, nullptr);
    dlss_takes = true;
    expect("DLSS FG (NGX) making the frames found no pre-HUD picture for its HUD-less colour (#1075)", full, &out_tex);
    dlss_takes = false;
    reshade::enabled = true;
    expect("ReShade could not find the gameplay picture without frame generation", full, &out_tex);
    reshade::enabled = false;
    fx_on = true;
    expect("A mod's screen effect could not find the gameplay picture", full, &out_tex);
    fx_on = false;
    sharpen_now = true;
    expect("The Sharpness row could not find the gameplay picture", full, &out_tex);
    in_tex.format = out_tex.format = PSYCHO;
    expect("Sharpness could not find the RGBA16F picture of the game's own upscaler, or not for itself alone", full, &out_tex, true);
    fsr3fi::enabled = fx_on = world_on = true;
    expect("A picture only Sharpness and the world layer take was given to others beside them", full, &out_tex, true);
    sharpen_now = world_on = false;
    expect("A picture only Sharpness and the world layer take was found for the effects or frame generation", full, nullptr);
    world_on = true;
    expect("The world layer could not find the RGBA16F picture of the game's own upscaler without Sharpness, or not as "
           "that picture", full, &out_tex, true);
    fsr3fi::enabled = fx_on = world_on = false;
    in_tex.format = out_tex.format = SCENE;
    world_on = true;
    expect("A mod's world layer could not find the gameplay picture", full, &out_tex);
    Texture* scene = nullptr;
    VkFormat scene_format = VK_FORMAT_UNDEFINED;
    uint32_t level = 0;
    bool sharpen_only = true;
    if (upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only) != &out_tex || sharpen_only || scene != &in_tex ||
        scene_format != SCENE) {
        std::fprintf(stderr, "The scene before the upscale, or its format, was not given\n");
        std::exit(1);
    }
    bool swizzled = true;
    if (upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only, &swizzled) != &out_tex || swizzled) {
        std::fprintf(stderr, "The scene's view with its own channels was said to move them\n");
        std::exit(1);
    }
    swap_rb = true;
    if (upscale_picture(NvnState{}, full, &level, &scene, &scene_format, &sharpen_only, &swizzled) != &out_tex || !swizzled) {
        std::fprintf(stderr, "The scene's view with red and blue swapped was not said to move its channels\n");
        std::exit(1);
    }
    swap_rb = world_on = false;
    std::puts("PASS: FSR 3.1 HUD capture selects the native gameplay picture and keeps its other guards");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    text = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    functions = [block(text, marker) for marker in ("bool gameplay_network(", "static Texture* upscale_picture(")]
    with tempfile.TemporaryDirectory(prefix="fsr3fi-hud-capture-") as tmp:
        src = Path(tmp) / "test.cpp"
        exe = Path(tmp) / "test.exe"
        src.write_text("\n".join([PREFIX, *functions, CASES]), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    sys.exit(main())
