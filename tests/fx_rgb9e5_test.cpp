// The screen effects before the upscale on the input the game keeps as RGB9E5 bits. tests/test_fx_rgb9e5.py cuts the real
// functions out of the sources into fx_rgb9e5_cut.inc (C++) and fx_rgb9e5_glsl.inc (GLSL), and compiles this over them:
// - vk_effects.cpp's not_drawable (and packed_e5) over stand-ins of Texture and the effects' State: the input read as RGB9E5
//   from a MUTABLE_FORMAT B10G11R11 image is drawn on; the same without MUTABLE_FORMAT, with its channels moved, on a GPU
//   whose RGB9E5 store could not be made, or read in another format is not;
// - vk_texture.cpp's texture_sampled_moves_rgb (and sampled_swizzle, texture_view's own): the view's red, green and blue as
//   texture_view samples them, the texture's swizzle, a view's own and RX_VK_9E5_SWAP's ("swap" as the first argument);
// - fx_load.comp's to_linear, fx_store.comp's from_linear, round_half_up and pack_rgb9e5 (HAVE_PACK), their GLSL text over
//   a few GLSL stand-ins: the whole copy in and out (decoded, squared into the effects' full-float image, an effect that
//   passes it through, square root, packed) gives back every canonical code it is given, the darkest too; the packing
//   is the Vulkan specification's shared exponent conversion, at a tie and on each side of one.
// CUT_OLD: not_drawable as main had it (no State, no swizzle), so the check runs, and fails for its reason, on main.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <utility>

#include "fx_rgb9e5_nvn.inc"   // (NVN's formats and swizzles, gpu/render/nvn_api.h's numbers as plain constants)

namespace glsl {
typedef unsigned uint;
struct bvec3 {
    bool r, g, b;
};
struct vec3 {
    float r, g, b;
    vec3() : r(0), g(0), b(0) {}
    explicit vec3(float v) : r(v), g(v), b(v) {}
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
    vec3& operator*=(const vec3& o) { return r *= o.r, g *= o.g, b *= o.b, *this; }
};
struct uvec3 {
    uint r, g, b;
    uvec3(uint x, uint y, uint z) : r(x), g(y), b(z) {}
};
inline float floor(float x) { return std::floor(x); }
inline float ldexp(float x, int n) { return std::ldexp(x, n); }
inline float max(float a, float b) { return a > b ? a : b; }
inline int max(int a, int b) { return a > b ? a : b; }
inline uint min(uint a, uint b) { return a < b ? a : b; }
inline vec3 min(const vec3& a, const vec3& b) {
    return vec3(a.r < b.r ? a.r : b.r, a.g < b.g ? a.g : b.g, a.b < b.b ? a.b : b.b);
}
inline vec3 max(const vec3& a, const vec3& b) {
    return vec3(a.r > b.r ? a.r : b.r, a.g > b.g ? a.g : b.g, a.b > b.b ? a.b : b.b);
}
inline vec3 clamp(const vec3& x, const vec3& lo, const vec3& hi) { return min(max(x, lo), hi); }
inline vec3 sqrt(const vec3& v) { return vec3(std::sqrt(v.r), std::sqrt(v.g), std::sqrt(v.b)); }
inline bvec3 isnan(const vec3& v) { return {std::isnan(v.r), std::isnan(v.g), std::isnan(v.b)}; }
inline vec3 mix(const vec3& a, const vec3& b, const bvec3& t) { return vec3(t.r ? b.r : a.r, t.g ? b.g : a.g, t.b ? b.b : a.b); }
inline uint floatBitsToUint(float f) {
    uint u;
    std::memcpy(&u, &f, 4);
    return u;
}
const bool kSquare = true, kRoot = true;   // (the specialization constants as the effects before the upscale set them)
#ifdef HAVE_PACK
#include "fx_rgb9e5_glsl.inc"
#endif
}  // namespace glsl

// (vk_effects.cpp's and vk_texture.cpp's types and Vulkan's numbers, as far as the cut functions read them)
typedef int VkFormat;
enum : int {
    VK_FORMAT_UNDEFINED = 0,
    VK_FORMAT_R16G16B16A16_SFLOAT = 97,
    VK_FORMAT_R32_UINT = 98,
    VK_FORMAT_R32G32B32A32_SFLOAT = 109,
    VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122,
    VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 = 123,
    VK_IMAGE_TYPE_2D = 1,
    VK_SAMPLE_COUNT_1_BIT = 1,
    VK_IMAGE_USAGE_SAMPLED_BIT = 4,
    VK_IMAGE_USAGE_STORAGE_BIT = 8,
    VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT = 8,
};
struct Texture {
    void* image = nullptr;
    int type = VK_IMAGE_TYPE_2D;
    unsigned levels = 1, layers = 1;
    int samples = VK_SAMPLE_COUNT_1_BIT;
    VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    unsigned usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    unsigned create_flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    bool bc5 = false;
};
struct State {
    int e5 = 1;
    const char* e5_why = nullptr;
    VkFormat before = VK_FORMAT_R32G32B32A32_SFLOAT;   // (the images before the upscale: full floats here)
};
struct nvn_texdesc {
    unsigned swizzle_r = NVN_TEXTURE_SWIZZLE_R, swizzle_g = NVN_TEXTURE_SWIZZLE_G, swizzle_b = NVN_TEXTURE_SWIZZLE_B,
             swizzle_a = NVN_TEXTURE_SWIZZLE_A;
};
struct nvn_tex {
    nvn_texdesc d;
    int nf = NVN_FORMAT_RGB9E5F;   // (the view's NVN format, as view_nvn_format answers for it here)
};
struct nvn_view {
    unsigned set_swizzle = 0;
    unsigned char swz[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
};
int view_nvn_format(const nvn_tex* t, const nvn_view*) { return t->nf; }
bool is_bc5(const Texture& t) { return t.bc5; }
struct {
    bool maintenance5 = false;
} dev;
bool swap_switch = false;   // (RX_VK_9E5_SWAP for this process: the first argument "swap")
bool env_on(const char* name) { return !std::strcmp(name, "RX_VK_9E5_SWAP") && swap_switch; }
#include "fx_rgb9e5_cut.inc"

namespace {

int failures = 0;

/// not_drawable as the source has it now (State, swizzled) or had it (CUT_OLD)
const char* why_not(const State& s, const Texture& t, VkFormat view, bool swizzled) {
#ifdef CUT_OLD
    (void)s, (void)swizzled;
    return not_drawable(&t, view);
#else
    return not_drawable(s, &t, view, swizzled);
#endif
}

void drawn(bool want, const char* what, const State& s, const Texture& t, VkFormat view, bool swizzled = false) {
    const char* why = why_not(s, t, view, swizzled);
    if ((why == nullptr) != want && failures++ < 20) std::printf("FAIL: %s: %s\n", what, why ? why : "drawn");
}

#ifdef HAVE_MOVES
void moves(bool want, const char* what, const Texture& tex, const nvn_tex& t, const nvn_view* v) {
    if (texture_sampled_moves_rgb(&tex, &t, v) != want && failures++ < 20)
        std::printf("FAIL: %s: said %s\n", what, want ? "it keeps them" : "it moves them");
}
#endif

#ifdef HAVE_PACK
void fail(const char* what, uint32_t a, uint32_t b, double x, double y, double z) {
    if (failures++ < 20) std::printf("FAIL: %s: %08x, wanted %08x (from %.9g %.9g %.9g)\n", what, a, b, x, y, z);
}

/// The specification's decode: each channel's 9 bits times 2^(exponent - 15 - 9)
void decode(uint32_t v, double out[3]) {
    const int e = (int)(v >> 27);
    for (int i = 0; i < 3; i++) out[i] = (double)((v >> (9 * i)) & 511u) * std::ldexp(1.0, e - 24);
}

/// The specification's shared exponent conversion, apart from the shader's: exact in doubles, floor(log2) by frexp
uint32_t reference(double r, double g, double b) {
    const double kMax = 511.0 / 512.0 * 65536.0;
    double c[3] = {r, g, b};
    double m = 0;
    for (double& x : c) x = x < 0 ? 0 : x > kMax ? kMax : x, m = x > m ? x : m;
    int fl = -200;
    if (m > 0) std::frexp(m, &fl), fl -= 1;   // (m = f * 2^fl with f in [1, 2))
    int e = (fl < -16 ? -16 : fl) + 16;
    if (std::floor(m / std::ldexp(1.0, e - 24) + 0.5) == 512.0) e++;
    uint32_t out = (uint32_t)e << 27;
    for (int i = 0; i < 3; i++) out |= (uint32_t)std::floor(c[i] / std::ldexp(1.0, e - 24) + 0.5) << (9 * i);
    return out;
}

uint32_t pack(float r, float g, float b) { return glsl::pack_rgb9e5(glsl::vec3(r, g, b)); }

/// The whole copy of one pixel: the RGB9E5 view's decode (exact in floats), fx_load's to_linear into the effects' image
/// (full floats: State::before), an effect that returns what it samples, fx_store's from_linear, the packing
uint32_t round_trip(uint32_t code) {
    double d[3];
    decode(code, d);
    glsl::vec3 c = glsl::to_linear(glsl::vec3((float)d[0], (float)d[1], (float)d[2]));
    c = glsl::from_linear(c);
    return glsl::pack_rgb9e5(c);
}

/// The same with the effects' image in half floats (what the images before the upscale were): a value squared below half
/// floats' smallest is 0
uint32_t round_trip_half(uint32_t code) {
    double d[3];
    decode(code, d);
    glsl::vec3 c = glsl::to_linear(glsl::vec3((float)d[0], (float)d[1], (float)d[2]));
    const auto half = [](float x) { return x < std::ldexp(1.0f, -25) ? 0.0f : x; };   // (under half of 2^-24: 0)
    c = glsl::vec3(half(c.r), half(c.g), half(c.b));
    return glsl::pack_rgb9e5(glsl::from_linear(c));
}
#endif

}  // namespace

int main(int argc, char** argv) {
    swap_switch = argc > 1 && !std::strcmp(argv[1], "swap");
    // 0. Which inputs the effects take (not_drawable, cut from vk_effects.cpp)
    if (!swap_switch) {
        int image = 0;
        State s;
        Texture t;
        t.image = &image;
        drawn(true, "the upscale's input read as RGB9E5 from its B10G11R11 image is drawn on", s, t,
              VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
        drawn(true, "an input read in its own format is drawn on", s, t, VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        drawn(true, "a picture with no view of the upscale's is drawn on", s, t, VK_FORMAT_UNDEFINED);
        Texture fixed = t;
        fixed.create_flags = 0;
        drawn(false, "an image that cannot be viewed in another format is not written as RGB9E5", s, fixed,
              VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
        drawn(false, "an RGB9E5 view that moves the colour channels is not undone, so not drawn on", s, t,
              VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, true);
        State none;
        none.e5 = -1, none.e5_why = "no RGB9E5 store here";
        drawn(false, "a GPU whose RGB9E5 store could not be made does not take the packed input", none, t,
              VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
        drawn(true, "a GPU whose RGB9E5 store could not be made still takes a picture in its own format", none, t,
              VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        State half;
        half.before = VK_FORMAT_R16G16B16A16_SFLOAT;
        drawn(false, "with half-float images before the upscale the RGB9E5 input is not drawn on (its darkest values would be lost)",
              half, t, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
        drawn(true, "with half-float images before the upscale a picture in its own format still is", half, t,
              VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        drawn(false, "an input read in another format than RGB9E5 is still refused", s, t, VK_FORMAT_R32_UINT);
        Texture rgba = t;
        rgba.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        drawn(false, "RGB9E5 bits are read from a B10G11R11 image only", s, rgba, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
        drawn(true, "the RGBA16F scene read as itself is drawn on", s, rgba, VK_FORMAT_R16G16B16A16_SFLOAT);
        Texture plain = t;
        plain.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        drawn(false, "an image that cannot be stored into is not drawn on", s, plain, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
    }
#ifdef HAVE_MOVES
    // 1. Whether texture_view's sampled view moves red, green or blue (texture_sampled_moves_rgb, cut from vk_texture.cpp)
    {
        Texture tex;
        nvn_tex t;
        nvn_view v;
        if (!swap_switch) {
            moves(false, "the scene's RGB9E5 texture with its own channels", tex, t, nullptr);
            v.set_swizzle = 1;
            moves(false, "a view that sets the same swizzle", tex, t, &v);
            nvn_view bgr;
            bgr.set_swizzle = 1, bgr.swz[0] = NVN_TEXTURE_SWIZZLE_B, bgr.swz[2] = NVN_TEXTURE_SWIZZLE_R;
            moves(true, "a view of its own that swaps red and blue", tex, t, &bgr);
            nvn_view unset = bgr;
            unset.set_swizzle = 0;
            moves(false, "a view's swizzle it does not set", tex, t, &unset);
            nvn_tex swapped = t;
            swapped.d.swizzle_r = NVN_TEXTURE_SWIZZLE_B, swapped.d.swizzle_b = NVN_TEXTURE_SWIZZLE_R;
            moves(true, "the texture's own swizzle swapping red and blue", tex, swapped, nullptr);
            nvn_tex alpha = t;
            alpha.d.swizzle_a = NVN_TEXTURE_SWIZZLE_ONE;
            moves(false, "a swizzle of alpha alone", tex, alpha, nullptr);
        } else {
            moves(true, "RX_VK_9E5_SWAP: texture_view swaps red and blue of an RGB9E5 view", tex, t, nullptr);
            nvn_tex r11 = t;
            r11.nf = NVN_FORMAT_R11G11B10F;
            moves(false, "RX_VK_9E5_SWAP: a view of another format is left as it is", tex, r11, nullptr);
        }
    }
#endif
    if (swap_switch) {
        if (failures) return std::printf("FAIL: %d checks\n", failures), 1;
        std::printf("PASS: RX_VK_9E5_SWAP's swap is seen\n");
        return 0;
    }
#ifndef HAVE_PACK
    std::printf("FAIL: fx_store.comp has no pack_rgb9e5: the effects cannot write the input back as RGB9E5\n");
    return 1;
#else
    // 2. The whole copy in and out gives back what it was given: the darkest codes (2^-13 among them, 0 when squared into
    // half floats), and codes of every exponent; a canonical code is one whose largest channel is 256 or more, or of
    // exponent 0 (the others are the same values written otherwise, which the packing writes canonically)
    std::mt19937 rng(9);
    const uint32_t dark = 256u | 3u << 27;   // (red 2^-13: 256 x 2^(3 - 24))
    if (round_trip(dark) != dark) fail("the copy keeps a red of 2^-13", round_trip(dark), dark, 0x1p-13, 0, 0);
    if (round_trip_half(dark) == dark)
        fail("the half-float copy loses a red of 2^-13 (what full floats are for)", round_trip_half(dark), 0, 0x1p-13, 0, 0);
    int kept = 0;
    for (uint32_t e = 0; e < 32; e++)
        for (int k = 0; k < 4000; k++) {
            uint32_t ch[3];
            for (uint32_t& x : ch) x = rng() % 512;
            if (k < 3) ch[k] = 511;
            if (k == 3) ch[0] = 256, ch[1] = ch[2] = 0;
            if (k == 4) ch[0] = ch[1] = ch[2] = 0;
            if (k == 5) ch[0] = 256, ch[1] = 1, ch[2] = 0;   // (the darkest channel beside the largest)
            const uint32_t m = ch[0] > ch[1] ? (ch[0] > ch[2] ? ch[0] : ch[2]) : (ch[1] > ch[2] ? ch[1] : ch[2]);
            if (e && m < 256) continue;
            const uint32_t code = ch[0] | ch[1] << 9 | ch[2] << 18 | e << 27;
            double d[3];
            decode(code, d);
            if (pack((float)d[0], (float)d[1], (float)d[2]) != code)
                fail("a code decoded and packed again", pack((float)d[0], (float)d[1], (float)d[2]), code, d[0], d[1], d[2]);
            if (round_trip(code) != code) fail("a code through the whole copy", round_trip(code), code, d[0], d[1], d[2]);
            kept++;
        }
    // 3. Values of every size against the specification's conversion, each decoded back within half a step; and at each
    // rounding tie, on it and a float to either side
    std::uniform_real_distribution<double> ex(-30.0, 17.0);
    int values = 0;
    const auto check = [&](float r, float g, float b) {
        const uint32_t got = pack(r, g, b), want = reference(r, g, b);
        if (got != want) fail("the specification's conversion", got, want, r, g, b);
        double d[3];
        decode(got, d);
        const double half = std::ldexp(1.0, (int)(got >> 27) - 25);
        const float c[3] = {r, g, b};
        for (int i = 0; i < 3; i++) {
            const double in = c[i] > 65408.0f ? 65408.0 : c[i];
            if (std::fabs(d[i] - in) > half * 1.000001) fail("decoded back within half a step", got, want, r, g, b);
        }
        values++;
    };
    for (int k = 0; k < 200000; k++) {
        float c[3];
        for (float& x : c) x = (rng() % 16 == 0) ? 0.0f : (float)(std::exp2(ex(rng)) * (1.0 + (rng() % 1000) / 1000.0));
        check(c[0], c[1], c[2]);
    }
    check(0.0f, 0.0f, 0.0f);
    check(1e-45f, 0.0f, 3e-39f);
    check(65000.0f, 1e9f, 1.0f);
    check(65408.0f, 0.5f, 255.0f);
    check(std::nextafter(256.0f, 0.0f), 1.0f, 0.0f);   // (just under a power of 2)
    check(511.75f / 512.0f, 0.0f, 0.0f);                // (rounds up a step: exponent + 1)
    for (int e = 0; e < 32; e++)                        // (each exponent's ties: (n + 1/2) steps, and a float to each side)
        for (uint32_t n : {0u, 1u, 255u, 300u, 510u}) {
            const float tie = std::ldexp((float)n + 0.5f, e - 24);
            for (float x : {std::nextafter(tie, 0.0f), tie, std::nextafter(tie, 1e30f)}) {
                check(x, 0.0f, 0.0f);
                check(std::ldexp(400.0f, e - 24), x, 0.0f);   // (beside a larger channel: the exponent is the larger's)
            }
        }
    const uint32_t top = 511u | 511u << 9 | 511u << 18 | 31u << 27;
    if (pack(1e9f, 1e9f, 1e9f) != top) fail("past the largest value: the largest code", pack(1e9f, 1e9f, 1e9f), top, 1e9, 1e9, 1e9);
    if (failures) {
        std::printf("FAIL: %d checks\n", failures);
        return 1;
    }
    std::printf("PASS: the RGB9E5 input drawn on, its swizzle as texture_view's; %d canonical codes (sampled across the 32 "
                "exponents) and the darkest kept through the whole copy; %d values as the specification converts them\n",
                kept, values);
    return 0;
#endif
}
