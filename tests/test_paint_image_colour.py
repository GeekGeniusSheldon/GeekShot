"""Check the painter's texture tint at SDR and HDR paper white, without Vulkan or the game.

python -I -B tests/test_paint_image_colour.py [--cxx g++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
VK = Path(__file__).resolve().parents[1] / "gpu/vk"

FIXTURE = r"""
struct Texture { Format format; };
bool srgb_target;
static_assert((kAlphaMask >> kAlphaShift) == 255);

static bool check(bool hdr, bool srgb, float white) {
    Texture image{Format::kRgba8}, mask{Format::kAlpha8};
    List list;
    list.reset(100, 100);
    auto quad = [&](Texture* tex, Col tint) {
        list.PushTexture(tex);
        list.PrimReserve(3, 3);
        const auto first = list._VtxCurrentIdx;
        for (uint32_t i = 0; i < 3; ++i) {
            list.PrimWriteVtx({}, {}, tint);
            list.PrimWriteIdx(first + i);
        }
        list.PopTexture();
    };
    const Col neutral = rgba(255, 255, 255);
    const Col faded = rgba(255, 255, 255, 96);
    const Col near_white = rgba(254, 255, 255, 192);
    const Col tinted = rgba(242, 227, 198, 128);
    quad(nullptr, neutral);
    quad(&image, neutral);
    quad(&image, faded); // shares the command with the first image
    quad(&image, near_white);
    quad(&mask, neutral);
    quad(&image, tinted);
    quad(nullptr, faded);

    srgb_target = srgb;
    Colours colours;
    colours.hdr = hdr;
    colours.white = white;
    std::vector<Vertex> vertices(list.VtxBuffer.Size);
    void* mapped = vertices.data();
    /* STAGE */

    auto hdr_factor = [&](Col tint) {
        const Col converted = hdr10_of(tint, white);
        const unsigned paper = hdr10_of(neutral, white) & 255;
        auto channel = [&](unsigned shift) { return (((converted >> shift & 255) * 255 + paper / 2) / paper) << shift; };
        return (tint & kAlphaMask) | channel(0) | channel(8) | channel(16);
    };
    const Col expected[] = {
        hdr ? hdr10_of(neutral, white) : neutral, neutral, faded,
        hdr ? hdr_factor(near_white) : srgb ? linear_of(near_white) : near_white,
        hdr ? hdr10_of(neutral, white) : neutral,
        hdr ? hdr_factor(tinted) : srgb ? linear_of(tinted) : tinted,
        hdr ? hdr10_of(faded, white) : faded,
    };
    if (hdr && ((expected[3] & 255) < 250 || expected[5] == tinted || (expected[5] & ~kAlphaMask) == ~kAlphaMask))
        return false;
    for (size_t i = 0; i < vertices.size(); ++i) {
        if (vertices[i].col != expected[i / 3]) {
            std::fprintf(stderr, "%s, paper white %.0f: vertex %zu got %08x, expected %08x\n",
                         hdr ? "HDR" : srgb ? "SDR sRGB" : "SDR UNORM", white, i, vertices[i].col, expected[i / 3]);
            return false;
        }
    }
    return true;
}

int main() {
    return check(false, false, 200) && check(false, true, 200)
        && check(true, false, 80) && check(true, false, 200) && check(true, false, 400) ? 0 : 1;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    args = p.parse_args()
    h = (VK / "vk_paint.h").read_text(encoding="utf-8")
    src = (VK / "vk_paint.cpp").read_text(encoding="utf-8")
    types = between(h, "struct Vec2 {", "\nclass Font;")
    methods = "\n".join(block(src, "void List::" + name + "(") for name in (
        "reset", "header", "PushTexture", "PopTexture", "PrimReserve",
    ))
    list_head = between(h, "class List {", "\n    // ---- shapes:")
    draw = block(src, "bool draw(VkCommandBuffer cmd, const List& list")
    stage = between(draw, "    Vertex* vout = ", "    memcpy(").replace("r.map", "mapped")
    colours = between(src, "Col linear_of(", "\n    /// paint_gradient.frag") + "\n};"
    srgb = block(src, "float srgb_to_linear(")
    same = block(src, "bool same(")
    source = "\n".join([
        "#include <algorithm>\n#include <cmath>\n#include <cstdint>\n#include <cstdio>\n#include <vector>",
        "namespace colour_vision {\n"
        "bool enabled(int) { return false; }\n"
        "std::array<float, 3> correct_srgb(std::array<float, 3> c, int) { return c; }\n}\n",
        srgb, types, list_head,
        "private:\n    Vec4 full_;\n    std::vector<Vec4> clips_;\n"
        "    std::vector<Texture*> texs_;\n    int gradient_;\n    void header();\n};",
        same, methods, "extern bool srgb_target;", colours, FIXTURE.replace("/* STAGE */", stage),
    ])
    with tempfile.TemporaryDirectory(prefix="paint-image-colour-") as temp:
        cpp, exe = Path(temp) / "fixture.cpp", Path(temp) / "fixture.exe"
        cpp.write_text("#include <array>\n" + source, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
    print("Painter image colours pass: SDR UNORM, SDR sRGB and HDR (80, 200, 400 nits)")


if __name__ == "__main__":
    main()
