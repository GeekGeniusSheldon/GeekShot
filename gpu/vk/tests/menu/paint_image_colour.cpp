// The painter's vertex tints (vk_paint.cpp draw's staging, cut) at SDR (UNORM and sRGB targets) and HDR paper white: images
// keep their own colour, HDR image tints become factors of paper white, the rest are converted.
#include "check.h"
#include "std_all.h"
#include <array>
namespace colour_vision {
bool enabled(int) { return false; }
std::array<float, 3> correct_srgb(std::array<float, 3> c, int) { return c; }
}
#include "cut/paint_srgb.inc"
#include "cut/paint_types.inc"
#include "cut/paint_list_head.inc"
private:
    Vec4 full_;
    std::vector<Vec4> clips_;
    std::vector<Texture*> texs_;
    int gradient_;
    void header();
};
#include "cut/paint_list.inc"
extern bool srgb_target;
#include "cut/paint_colours.inc"
};
struct Texture { Format format; };
bool srgb_target;
static_assert((kAlphaMask >> kAlphaShift) == 255);

static void check(bool hdr, bool srgb, float white, bool capture = false) {
    CAPTURE(hdr);
    CAPTURE(srgb);
    CAPTURE(white);
    Texture image{Format::kRgba8}, mask{Format::kAlpha8};
    List list;
    list.reset(100, 100);
    auto quad = [&](Texture* tex, Col tint) {
        list.PushTexture(tex);
        list.PrimReserve(3, 3);
        const auto first = list._VtxCurrentIdx;
        for (uint32_t i = 0; i < 3; ++i) list.PrimWriteVtx({}, {}, tint), list.PrimWriteIdx(first + i);
        list.PopTexture();
    };
    const Col neutral = rgba(255, 255, 255), faded = rgba(255, 255, 255, 96), near_white = rgba(254, 255, 255, 192),
              tinted = rgba(242, 227, 198, 128);
    quad(nullptr, neutral), quad(&image, neutral), quad(&image, faded), quad(&image, near_white), quad(&mask, neutral);
    quad(&image, tinted), quad(nullptr, faded);
    srgb_target = srgb || capture;
    Colours colours;
    colours.srgb = srgb;
    colours.hdr = hdr;
    colours.white = white;
    std::vector<Vertex> vertices(list.VtxBuffer.Size);
    void* mapped = vertices.data();
#include "cut/paint_stage.inc"
    auto hdr_factor = [&](Col tint) {
        const Col converted = hdr10_of(tint, white);
        const unsigned paper = hdr10_of(neutral, white) & 255;
        auto channel = [&](unsigned shift) { return (((converted >> shift & 255) * 255 + paper / 2) / paper) << shift; };
        return (tint & kAlphaMask) | channel(0) | channel(8) | channel(16);
    };
    const Col expected[] = {hdr ? hdr10_of(neutral, white) : neutral, neutral, faded,
                            hdr ? hdr_factor(near_white) : srgb ? linear_of(near_white) : near_white,
                            hdr ? hdr10_of(neutral, white) : neutral, hdr ? hdr_factor(tinted) : srgb ? linear_of(tinted) : tinted,
                            hdr ? hdr10_of(faded, white) : faded};
    if (hdr) CHECK(((expected[3] & 255) >= 250 && expected[5] != tinted && (expected[5] & ~kAlphaMask) != ~kAlphaMask));
    for (size_t i = 0; i < vertices.size(); ++i) CHECK_MESSAGE(vertices[i].col == expected[i / 3], "vertex ", i);
}

TEST_CASE("image tints at SDR and HDR paper white") {
    check(false, false, 200), check(false, true, 200);
    for (float white : {80.f, 200.f, 400.f}) check(true, false, white);
}

TEST_CASE("a UNORM screenshot keeps its sRGB colour bytes even in an sRGB-only window") {
    check(false, false, 200, true);
}
