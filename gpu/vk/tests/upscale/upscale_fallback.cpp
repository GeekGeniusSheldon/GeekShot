// The generic upscale fallback without Vulkan (vk_draw.cpp upscale_stub, cut): fixed shares, the typed RGB9E5 fallback, the
// blit, movies, RGBA16F scenes; Skip Upscaler Wait noting the gameplay upscale's program whichever path draws it here (a
// stand-in, the typed fallback, a fixed share's own upscale, the blit; never another program's pass or a movie's), and
// finish_upscale_picture's takers by the input/output format pair. Each case is its own process (the stubs' globals; the
// asserts end it).
#undef NDEBUG
#include "self_run.h"
#include "std_all.h"
#include <cassert>
using VkCommandBuffer = uintptr_t;
using VkImage = uintptr_t;
using VkImageView = uintptr_t;
constexpr VkImageView VK_NULL_HANDLE = 0;
using VkPhysicalDevice = uintptr_t;
using VkFormat = uint32_t;
using VkFormatFeatureFlags = uint32_t;
using VkImageAspectFlags = uint32_t;
using VkImageType = uint32_t;
using VkImageViewType = uint32_t;
constexpr uint32_t VK_IMAGE_VIEW_TYPE_2D = 1;
using VkSampleCountFlagBits = uint32_t;
using VkImageLayout = uint32_t;
using VkFilter = uint32_t;
constexpr uint32_t VK_FORMAT_UNDEFINED = 0, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122,
                   VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 = 123, VK_FORMAT_R8G8B8A8_UNORM = 37,
                   VK_FORMAT_R16G16B16A16_SFLOAT = 97;
constexpr uint32_t VK_IMAGE_TYPE_2D = 1, VK_IMAGE_ASPECT_COLOR_BIT = 1, VK_SAMPLE_COUNT_1_BIT = 1,
                   VK_IMAGE_LAYOUT_GENERAL = 1, VK_FILTER_LINEAR = 1;
constexpr uint32_t VK_FORMAT_FEATURE_BLIT_SRC_BIT = 1, VK_FORMAT_FEATURE_BLIT_DST_BIT = 2,
                   VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT = 4,
                   VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT = 8, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT = 16;
struct VkFormatProperties {
    VkFormatFeatureFlags optimalTilingFeatures{};
};
struct Subresource {
    uint32_t aspectMask{}, mipLevel{}, baseArrayLayer{}, layerCount{};
};
struct Offset {
    int32_t x{}, y{}, z{};
};
struct VkImageBlit {
    Subresource srcSubresource;
    Offset srcOffsets[2];
    Subresource dstSubresource;
    Offset dstOffsets[2];
};
constexpr int NVN_FORMAT_RGB9E5F = 64, NVN_FORMAT_R11G11B10F = 63;
constexpr unsigned NVN_TEXTURE_SWIZZLE_R = 2, NVN_TEXTURE_SWIZZLE_G = 3, NVN_TEXTURE_SWIZZLE_B = 4;
struct Desc {
    int target = 2, format = 64;
    unsigned width = 64, height = 32, depth = 1;
    unsigned swizzle_r = 2, swizzle_g = 3, swizzle_b = 4;
};
struct nvn_tex {
    Desc d;
    uint64_t gpu = 10, serial = 99;
};
struct nvn_view {};
struct NvnState {
    uint64_t tex[6][128]{}, img[6][32]{};
    struct { uint64_t serial = 7; struct { uint64_t data = 9; } sd[6]; } prog;   // (the bound program: rx_nvn.h nvn_prog's two fields read)
    bool has_prog = true;
};
struct Texture {
    VkImage image = (VkImage)11;
    VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    unsigned width = 64, height = 32, depth = 1, layers = 1, levels = 1, skip = 0;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    bool bc = false;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};
Texture src, dst;
nvn_tex source, destination;
bool override_view = false, movie = false, pipeline_ok = true;
bool psycho = false;
bool missing_storage = false, missing_sample = false, missing_linear = false;
bool missing_input_view = false, missing_output_view = false;
unsigned blits = 0, typed_calls = 0, views = 0, movie_calls = 0, writes = 0, gameplay_logs = 0, gameplay_warnings = 0;
unsigned full_size_logs = 0;
struct {
    VkPhysicalDevice physical{};
    bool hdr = false;
    bool vrs = false;
    bool vrs_attach = false;
} dev;
struct {
    int hdr = 0;
} opts;
void cs_slot_counts(const NvnState &, uint32_t *t, uint32_t *i) { *t = *i = 1; }
bool texture_of(int h, nvn_tex *t, nvn_view *v, bool *hv) {
    assert(h == 1 || h == 2);
    *t = h == 1 ? source : destination;
    *v = {};
    *hv = override_view;
    return true;
}
Texture *texture_get(const nvn_tex *t, bool) { return t->gpu == 10 ? &src : &dst; }
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat format, VkFormatProperties *p) {
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    if (missing_storage && (format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || format == VK_FORMAT_R16G16B16A16_SFLOAT))
        p->optimalTilingFeatures &= ~VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    if (missing_sample && format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32)
        p->optimalTilingFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (missing_linear && format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32)
        p->optimalTilingFeatures &= ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
}
void end_pass(VkCommandBuffer) {}
static unsigned vrs_dispatches = 0;
static VkImageView vrs_dispatched_view = VK_NULL_HANDLE;
static VkFormat vrs_dispatched_format = VK_FORMAT_UNDEFINED;
struct FocalSnapshot {};
static void vrs_dispatch_adaptive(VkCommandBuffer, const Texture *, VkImageView v = VK_NULL_HANDLE,
                                  VkFormat fmt = VK_FORMAT_UNDEFINED, const FocalSnapshot & = {}) {
    vrs_dispatches++;
    vrs_dispatched_view = v;
    vrs_dispatched_format = fmt;
}
static void vrs_debug_overlay(VkCommandBuffer, Texture *, const Texture *) {}
bool temporal_draws = false, spatial_draws = false;
unsigned temporal_upscale_calls = 0;
bool temporal_wanted() { return temporal_draws; }
bool temporal_spatial() { return spatial_draws; }
bool temporal_fg_inputs() { return false; }
int temporal_mode() { return 0; }
bool scene_rgba16f() { return psycho; }
namespace fsr3_inputs {
bool wanted() { return false; }   // (FSR 3.1, off here too)
bool colour_pair(VkFormat, VkFormat) { return false; }
}
static bool fsr3_upscale(VkCommandBuffer, uint64_t, bool, Texture *, VkImageView, Texture *, VkImageView, uint32_t) {
    return false;
}
static bool temporal_upscale(VkCommandBuffer, uint64_t, bool, Texture *, VkImageView, Texture *, VkImageView, uint32_t) {
    temporal_upscale_calls++;
    return temporal_draws || spatial_draws;
}
bool world_depth = false;
unsigned world_depth_calls = 0;
bool world_depth_known = false;   // (known as it was given: vk_temporal.cpp temporal_world_depth takes an output of the input's
                                  // size only from a gameplay network, known)
bool world_depth_wanted() { return world_depth; }
void temporal_world_depth(VkCommandBuffer, bool known, const Texture *in, const Texture *out, uint32_t out_level) {
    assert(in == &src && out == &dst && out_level == 0);
    world_depth_known = known;
    world_depth_calls++;
}
bool row_on = true;
unsigned notes = 0;
uint64_t noted_serial = 0, noted_code = 0;
bool skip_tail_on() { return row_on; }
void skip_tail_note_upscale(uint64_t serial, uint64_t code) { notes++, noted_serial = serial, noted_code = code; }
thread_local Texture *stub_picture = nullptr;   // (vk_draw.cpp: the output upscale_stub notes for frame generation's HUD mark)
thread_local Texture *stub_input = nullptr;     // (and its input, for the Sharpness row's depth)
thread_local VkImageView stub_input_view = VK_NULL_HANDLE;
thread_local VkFormat stub_input_format = VK_FORMAT_UNDEFINED;
static bool sharpen_depth_wanted() { return false; }   // (vk_sharpen.h)
static bool scene_takers_no_engine() { return false; }   // (vk_draw.cpp: the picture noted for them, gpu/vk/tests/world/)
bool rgba_colour_pair = false;
VkFormat pair_in = VK_FORMAT_UNDEFINED, pair_out = VK_FORMAT_UNDEFINED;
unsigned pair_calls = 0;
static bool temporal_colour_pair(VkFormat in, VkFormat out) {
    pair_calls++, pair_in = in, pair_out = out;
    if (in == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && out == VK_FORMAT_B10G11R11_UFLOAT_PACK32) return true;
    return in == VK_FORMAT_R16G16B16A16_SFLOAT && out == VK_FORMAT_R16G16B16A16_SFLOAT && psycho && rgba_colour_pair;
}
static bool temporal_sharpen_pair(VkFormat in, VkFormat out) {
    return temporal_colour_pair(in, out) ||
           (in == VK_FORMAT_R16G16B16A16_SFLOAT && out == VK_FORMAT_R16G16B16A16_SFLOAT && psycho);
}
static void temporal_note_picture(const Texture *, uint32_t) {}
struct Bound { void reset() {} };
static Bound &bound() { static Bound b; return b; }
constexpr int MKWVK_FX_AFTER_UPSCALE = 1;
bool world_layer_on = false, sharpen_now = false, fx_on = false;
unsigned world_layer_calls = 0, sharpen_calls = 0, fx_calls = 0, reshade_calls = 0, hud_calls = 0;
static bool world_layer_any() { return world_layer_on; }
static bool world_layer_run(VkCommandBuffer, Texture *) { world_layer_calls++; return true; }
static bool sharpen_on() { return sharpen_now; }
static bool temporal_mako_drew(const Texture *) { return false; }
static bool sharpen_run(VkCommandBuffer, Texture *, const Texture *) { sharpen_calls++; return true; }
static bool fx_any() { return fx_on; }
static bool fx_run(VkCommandBuffer, int, Texture *, VkFormat) { fx_calls++; return true; }
namespace reshade {
std::atomic<bool> enabled{false};
static bool record(VkCommandBuffer, Texture *, uint32_t, bool) { reshade_calls++; return true; }
}
static void framegen_hud_before(VkCommandBuffer, Texture *, uint32_t) { hud_calls++; }
struct StubProg { bool failed = true; };
uint64_t dispatch_key = 0, st_dispatches = 0;
static uint64_t compute_code_key(const NvnState &) { return dispatch_key; }
void full_barrier(VkCommandBuffer) {}
bool dump_on() { return false; }
void logf(const char *format, ...) {
    if (std::strstr(format, "gameplay RGB9E5 upscale uses the typed fallback"))
        gameplay_logs++;
    if (std::strstr(format, "gameplay RGB9E5 upscale unavailable"))
        gameplay_warnings++;
    if (std::strstr(format, "full-size network 9dc98871eb7fc101 is drawn by the typed fallback"))
        full_size_logs++;
}
void texture_written(Texture *t) {
    assert(t == &dst);
    writes++;
}
void dump_image(VkCommandBuffer, Texture *, unsigned, unsigned, const char *) {}
bool movie_upscale(VkCommandBuffer, uint64_t, uint64_t, Texture *) {
    movie_calls++;
    return movie;
}
static bool framegen_on() { return false; }
static bool temporal_note_scene_upscale(bool, const Texture *, const Texture *, uint32_t) { std::abort(); }
unsigned vrs_notes = 0;
bool vrs_noted_known = false;
const Texture *vrs_noted_in = nullptr, *vrs_noted_out = nullptr;
uint32_t vrs_noted_level = 99;
static void vrs_note_upscale_pair(bool known, const Texture *in, const Texture *out, uint32_t level, bool *stamped = nullptr) {
    vrs_notes++, vrs_noted_known = known, vrs_noted_in = in, vrs_noted_out = out, vrs_noted_level = level;
    if (stamped) *stamped = known;
}
enum class ViewUse { Sample, Storage };
VkImageView texture_view(Texture *t, const nvn_tex *, const nvn_view *v, VkImageViewType type,
                         ViewUse use, VkFormat *f, VkFormat forced = VK_FORMAT_UNDEFINED) {
    assert(!v && type == VK_IMAGE_VIEW_TYPE_2D);
    views++;
    if (t == &src) {
        assert(use == ViewUse::Sample && forced == (psycho ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_UNDEFINED));
        *f = psycho ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
        return missing_input_view ? 0 : (VkImageView)101;
    }
    assert(t == &dst && use == ViewUse::Storage && forced == (psycho ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B10G11R11_UFLOAT_PACK32));
    *f = psycho ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    return missing_output_view ? 0 : (VkImageView)102;
}
static bool typed_upscale(VkCommandBuffer, VkImageView input, VkImageView output, Texture *t,
                          uint32_t level, uint64_t, const char *, bool temporal) {
    assert(input == (VkImageView)101 && output == (VkImageView)102 && t == &dst && level == 0 &&
           temporal == psycho);
    typed_calls++;
    return pipeline_ok;
}
unsigned aa_calls = 0;
bool aa_ok = true;
static bool fixed_share_upscale(VkCommandBuffer, VkImageView input, VkImageView output, const Texture *in, Texture *out) {
    assert(input == (VkImageView)101 && output == (VkImageView)102 && in == &src && out == &dst && !psycho);
    aa_calls++;
    return aa_ok;
}
void vkCmdBlitImage(VkCommandBuffer, VkImage a, VkImageLayout al, VkImage b, VkImageLayout bl,
                    uint32_t n, const VkImageBlit *r, VkFilter filter) {
    assert(a == src.image && b == dst.image && al == VK_IMAGE_LAYOUT_GENERAL &&
           bl == VK_IMAGE_LAYOUT_GENERAL && n == 1 && filter == VK_FILTER_LINEAR);
    assert(r->srcSubresource.mipLevel == 0 && r->srcSubresource.baseArrayLayer == 0 &&
           r->dstSubresource.mipLevel == 0 && r->dstSubresource.baseArrayLayer == 0);
    assert(r->srcOffsets[1].x == (int32_t)src.width && r->srcOffsets[1].y == (int32_t)src.height &&
           r->dstOffsets[1].x == (int32_t)dst.width && r->dstOffsets[1].y == (int32_t)dst.height);
    blits++;
}
namespace upscale_route { enum class Route { Network, StandIn, Blit, Engine, Stretch }; }
namespace upscaler_rows { enum { GAME = 0, FSR3 = 1 }; }
static void route_publish(upscale_route::Route, bool, const Texture *, const Texture *, uint32_t, int = 0, bool = false) {}
bool gameplay_network(uint64_t key);
#include "cut/upfb_rejected.inc"
#include "cut/upfb_stub.inc"
static void dispatch_stub_branch(VkCommandBuffer cmd, const NvnState &s, const StubProg *cp, bool slow_network) {
    const bool stub = !cp || cp->failed || slow_network;   // (vk_draw.cpp: the admission between left out)
    const FocalSnapshot focal_state{};
#include "cut/upfb_stub_key.inc"
#include "cut/upfb_stub_if.inc"
}
static void finish_stub_only(VkCommandBuffer cmd) {
#include "cut/upfb_stub_finish.inc"
}
static int run_case(const std::string &mode) {
    uint64_t key = 0x0775215f8da720e6ull;
    destination.gpu = 20;
    destination.d.format = 63;
    destination.d.width = 128;
    destination.d.height = 64;
    dst.width = 128;
    dst.height = 64;
    dst.image = (VkImage)22;
    if (mode == "r11" || mode == "fd-r11")
        source.d.format = 63;
    if (mode == "movie") {
        dst.format = VK_FORMAT_R8G8B8A8_UNORM;
        movie = true;
    }
    if (mode == "view" || mode == "fd-view")
        override_view = true;
    // (9dc-same-world-depth: the full-size pass at 100% Render resolution, not translated here, with the mods' World roots)
    if (mode == "world-depth" || mode == "9dc-same-world-depth")
        world_depth = true;
    if (mode == "skip")
        src.skip = 1;
    if (mode == "mip")
        src.levels = 2;
    if (mode == "swizzle")
        source.d.swizzle_r = 4;
    if (mode.compare(0, 2, "fd") == 0)
        key = 0xfd029a317a9a4b94ull;
    if (mode.compare(0, 3, "9dc") == 0)
        key = 0x9dc98871eb7fc101ull;
    if (mode.find("same") != std::string::npos) {
        destination.d.width = dst.width = 64;
        destination.d.height = dst.height = 32;
    }
    if (mode == "same-fd")
        key = 0xfd029a317a9a4b94ull;
    if (mode == "9dc-same-r11")
        source.d.format = 63;
    if (mode == "9dc-smaller") {
        destination.d.width = dst.width = 32;
        destination.d.height = dst.height = 16;
    }
    if (mode == "pipeline-failure" || mode == "fd-pipeline-failure")
        pipeline_ok = false;
    if (mode == "pipeline-failure" || mode == "aa-failure")
        aa_ok = false;
    if (mode == "other")   // (a program that is no fixed share's network nor a gameplay one: the plain stretch)
        key = 0x0123456789abcdefull;
    // (each fixed share's key: 67%, 58%, 50%, 42%, and 33% as the default; and 50%/42% with the last bit off: the plain stretch)
    if (mode == "k67")
        key = 0x6676619641320ba7ull;
    if (mode == "k58")
        key = 0xf10782f9e58b6a7cull;
    if (mode == "k50")
        key = 0x72ba090c70fe2614ull;
    if (mode == "k42") {
        key = 0x19346f9c9299279eull;
        // 42% (800x450 -> 1920x1080, 2.4x) exceeds FSR 1 EASU's 2x limit: EASU declines and hands off to typed_upscale.
        source.d.width = src.width = 800;
        source.d.height = src.height = 450;
        destination.d.width = dst.width = 1920;
        destination.d.height = dst.height = 1080;
        aa_ok = false;
    }
    if (mode == "near50")
        key = 0x72ba090c70fe2615ull;
    if (mode == "near42")
        key = 0x19346f9c9299279full;
    if (mode == "no-storage" || mode == "fd-no-storage" || mode == "9dc-same-no-storage")
        missing_storage = true;
    if (mode == "no-e5-sample" || mode == "fd-no-e5-sample")
        missing_sample = true;
    if (mode == "no-e5-linear" || mode == "fd-no-e5-linear")
        missing_linear = true;
    if (mode == "null-input-view" || mode == "fd-null-input-view")
        missing_input_view = true;
    if (mode == "null-output-view" || mode == "fd-null-output-view")
        missing_output_view = true;
    NvnState state;
    state.tex[5][0] = 1;
    state.img[5][0] = 2;
    // (Skip Upscaler Wait's row off, or no program bound: nothing to note, whichever path draws the upscale)
    if (mode.find("row-off") != std::string::npos)
        row_on = false;
    if (mode.find("no-prog") != std::string::npos)
        state.has_prog = false;
    if (mode.rfind("stand-in", 0) == 0) {
        temporal_draws = true;
        row_on = mode != "stand-in-row-off";
        state.has_prog = mode != "stand-in-no-prog";
        assert(upscale_stub((VkCommandBuffer)5, state, key));
        assert(blits == 0 && typed_calls == 0 && movie_calls == 0);
        const unsigned want = mode == "stand-in" ? 1u : 0u;
        if (notes != want) {
            printf("RED: %s: the gameplay upscale drawn in place of its network is %snoted for Skip Upscaler Wait\n", mode.c_str(),
                   notes ? "" : "not ");
            return 9;
        }
        assert(!want || (noted_serial == 7 && noted_code == 9));
        printf("PASS: %s\n", mode.c_str());
        return 0;
    }
    if (mode.rfind("finish-", 0) == 0) {
        world_layer_on = sharpen_now = fx_on = true;
        reshade::enabled.store(true, std::memory_order_relaxed);
        if (mode == "finish-mixed-format") {
            src.format = VK_FORMAT_R8G8B8A8_UNORM;
            dst.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
            stub_input = &src;
            stub_picture = &dst;
            finish_stub_only((VkCommandBuffer)5);
            if (pair_in != VK_FORMAT_R8G8B8A8_UNORM || pair_out != VK_FORMAT_B10G11R11_UFLOAT_PACK32) {
                printf("RED: %s: temporal_colour_pair saw (%u, %u), want (%u, %u)\n", mode.c_str(), pair_in, pair_out,
                       VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B10G11R11_UFLOAT_PACK32);
                return 10;
            }
            if (world_layer_calls || sharpen_calls || fx_calls || reshade_calls || hud_calls) {
                printf("RED: %s: mixed-format pair ran takers (wl=%u sh=%u fx=%u rs=%u hud=%u)\n", mode.c_str(),
                       world_layer_calls, sharpen_calls, fx_calls, reshade_calls, hud_calls);
                return 11;
            }
            printf("PASS: %s\n", mode.c_str());
            return 0;
        }
        StubProg prog;
        if (mode == "finish-rgba16f-game" || mode == "finish-rgba16f-engine") {
            psycho = true;
            rgba_colour_pair = mode == "finish-rgba16f-engine";
            dispatch_key = 0xfd029a317a9a4b94ull;
            src.format = dst.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        } else if (mode == "finish-movie") {
            src.format = dst.format = VK_FORMAT_R8G8B8A8_UNORM;
            movie = true;
            dispatch_key = 0x0123456789abcdefull;
        } else if (mode == "finish-spatial-rejected-rgb9e5") {
            spatial_draws = true;
            dispatch_key = 0x6676619641320ba7ull;
        } else {
            dispatch_key = 0x0775215f8da720e6ull;
        }
        dev.vrs = true;
        dispatch_stub_branch((VkCommandBuffer)5, state, &prog, false);
        assert(st_dispatches == 1);
        if (mode == "finish-spatial-rejected-rgb9e5") {
            assert(temporal_upscale_calls == 1 && typed_calls == 0 && blits == 0);
        }
        const bool want_vrs_known = mode != "finish-movie";
        if (vrs_notes != 1 || vrs_noted_known != want_vrs_known || vrs_noted_in != &src || vrs_noted_out != &dst ||
            vrs_noted_level != 0 || vrs_dispatches != (want_vrs_known ? 1u : 0u)) {
            printf("RED: %s: vrs_note_upscale_pair (calls=%u known=%d in=%p out=%p level=%u disp=%u), want known=%d\n",
                   mode.c_str(), vrs_notes, (int)vrs_noted_known, (const void *)vrs_noted_in, (const void *)vrs_noted_out,
                   vrs_noted_level, vrs_dispatches, (int)want_vrs_known);
            return 13;
        }
        if (want_vrs_known) {
            const VkFormat want_vrs_fmt = (mode == "finish-b10g11r11" || mode == "finish-spatial-rejected-rgb9e5")
                                              ? VK_FORMAT_E5B9G9R9_UFLOAT_PACK32
                                              : VK_FORMAT_R16G16B16A16_SFLOAT;
            if (!vrs_dispatched_view || vrs_dispatched_format != want_vrs_fmt) {
                printf("RED: %s: vrs_dispatch_adaptive view=%p fmt=%u, want non-null fmt=%u\n",
                       mode.c_str(), (const void *)vrs_dispatched_view, (unsigned)vrs_dispatched_format, (unsigned)want_vrs_fmt);
                return 14;
            }
        }
        const unsigned want_takes = mode == "finish-movie" ? 0u : 1u;
        const unsigned want_full = (mode == "finish-b10g11r11" || mode == "finish-rgba16f-engine" ||
                                    mode == "finish-spatial-rejected-rgb9e5") ? 1u : 0u;
        if (world_layer_calls != want_takes || sharpen_calls != want_takes ||
            fx_calls != want_full || reshade_calls != want_full || hud_calls != want_full) {
            printf("RED: %s: finish_upscale_picture takers (wl=%u sh=%u fx=%u rs=%u hud=%u), want takes=%u full=%u\n",
                   mode.c_str(), world_layer_calls, sharpen_calls, fx_calls, reshade_calls, hud_calls, want_takes, want_full);
            return 12;
        }
        printf("PASS: %s\n", mode.c_str());
        return 0;
    }
    if (mode.find("psycho") == 0) {
        psycho=true;key=0xfd029a317a9a4b94ull;
        src.format=dst.format=VK_FORMAT_R16G16B16A16_SFLOAT;
        if(mode=="psycho-mixed")src.format=VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        if(mode=="psycho-view")override_view=true;
        if(mode=="psycho-mip")src.levels=2;
        if(mode=="psycho-swizzle")source.d.swizzle_r=4;
        if(mode=="psycho-no-storage")missing_storage=true;
        if(mode=="psycho-pipeline-failure")pipeline_ok=false;
        if(mode=="psycho-null-input")missing_input_view=true;
        if(mode=="psycho-null-output")missing_output_view=true;
        const bool success=mode=="psycho";
        assert(upscale_stub((VkCommandBuffer)5,state,key)==success);
        assert(blits==0 && writes==(success?1u:0u));
        assert(typed_calls==((success || mode=="psycho-pipeline-failure")?1u:0u));
        if (notes != (success ? 1u : 0u)) {   // (the RGBA16F fallback's upscale is the gameplay upscale too)
            printf("RED: %s: the gameplay upscale drawn by the RGBA16F fallback is %snoted for Skip Upscaler Wait\n",
                   mode.c_str(), notes ? "" : "not ");
            return 13;
        }
        printf("PASS: %s\n",mode.c_str());return 0;
    }
    if (mode == "same" || mode == "9dc-smaller") {   // (no upscale: left to the caller, nothing written)
        assert(!upscale_stub((VkCommandBuffer)5, state, key));
        assert(writes == 0 && blits == 0 && typed_calls == 0 && full_size_logs == 0);
        printf("PASS: %s\n", mode.c_str());
        return 0;
    }
    if (!upscale_stub((VkCommandBuffer)5, state, key)) {
        printf("RED: %s: upscale_stub turned the pass away, its output never written\n", mode.c_str());
        return 8;
    }
    const bool full_size = mode == "9dc" || mode == "9dc-same" || mode == "9dc-same-world-depth" ||
                           mode == "9dc-row-off" || mode == "9dc-no-prog";
    assert(full_size_logs == (full_size ? 1u : 0u));
    assert(world_depth_calls == (world_depth ? 1u : 0u));
    // (the World roots' depth of a gameplay network's pass is known: at 100% Render resolution its output is the input's size,
    // which temporal_world_depth turns away from any other network)
    if (world_depth && world_depth_known != gameplay_network(key)) {
        printf("RED: %s: the World roots' depth test was given known=%d for network %016llx\n", mode.c_str(),
               (int)world_depth_known, (unsigned long long)key);
        return 13;
    }
    const bool fixed_share_path = mode == "captured" || mode == "world-depth" || mode == "k67" || mode == "k58" ||
                                  mode == "k50" || mode == "k42" || mode == "aa-failure" || mode == "pipeline-failure";
    if (aa_calls != (fixed_share_path ? 1u : 0u)) {
        printf("RED: %s: fixed_share_upscale called %u times\n", mode.c_str(), aa_calls);
        return 9;
    }
    if (mode == "captured" || mode == "world-depth" || mode == "k67" || mode == "k58" || mode == "k50") {
        assert(typed_calls == 0 && views == 2 && blits == 0 && writes == 1 && gameplay_logs == 0 && gameplay_warnings == 0);
    } else if (mode == "k42" || mode == "aa-failure" || mode == "other" || mode == "near50" || mode == "near42" ||
               mode == "fd" || full_size || mode == "same-fd") {
        if (typed_calls != 1 || views != 2 || blits != 0) {
            puts("RED: RGB9E5 input still used physical-format blit");
            return 7;
        }
        assert(writes == 1);
        assert(gameplay_logs == (mode == "fd" || mode == "same-fd" ? 1u : 0u) && gameplay_warnings == 0);
    } else if (mode == "movie") {
        assert(movie_calls == 1 && typed_calls == 0 && blits == 0 && writes == 1);
    } else if (mode == "pipeline-failure" || mode == "fd-pipeline-failure") {
        assert(typed_calls == 1 && views == 2 && blits == 1 && writes == 1);
    } else if (missing_input_view || missing_output_view) {
        assert(typed_calls == 0 && views == 2 && blits == 1 && writes == 1);
    } else {
        assert(typed_calls == 0 && views == 0 && blits == 1 && writes == 1);
    }
    if (mode == "fd-view" || mode == "fd-pipeline-failure" || mode == "fd-no-storage" ||
        mode == "fd-no-e5-sample" || mode == "fd-no-e5-linear" ||
        mode == "fd-null-input-view" || mode == "fd-null-output-view" || mode == "9dc-same-no-storage")
        assert(gameplay_warnings == 1 && gameplay_logs == 0);
    if (mode == "fd-r11" || full_size || mode == "9dc-same-r11")
        assert(gameplay_warnings == 0 && gameplay_logs == 0);
    // (HOS_FRAME_SKIP_TAIL: the gameplay upscale is noted for the frame limiter's part whichever path draws it here, as the
    // stand-in above is: the typed fallback (the full-size pass at 100% Render resolution on a GPU without f16 shaders, a GTX
    // 10), a fixed share's own upscale, or the blit where those cannot. A gameplay network's key or a fixed share's; not
    // another program's pass, nor a movie's upscale, nor with the row off or no program bound)
    // (the keys as vk_draw.cpp names them, both functions cut from it: a share's key added there is covered here too)
    const unsigned want = (gameplay_network(key) || fixed_share_network(key)) && mode != "movie" && row_on && state.has_prog ? 1u : 0u;
    if (notes != want) {
        printf("RED: %s: the gameplay upscale drawn here is %snoted for Skip Upscaler Wait\n", mode.c_str(), notes ? "" : "not ");
        return 13;
    }
    assert(!want || (noted_serial == 7 && noted_code == 9));
    printf("PASS: %s\n", mode.c_str());
    return 0;
}

TEST_CASE("each upscale case") {
    for (const char *c : {"captured", "world-depth", "k67", "k58", "k50", "k42", "near50", "near42", "aa-failure", "other", "r11", "movie", "view",
                          "skip", "mip", "swizzle", "fd", "fd-r11", "fd-view", "fd-pipeline-failure", "fd-no-storage",
                          "fd-no-e5-sample", "fd-no-e5-linear", "fd-null-input-view", "fd-null-output-view", "9dc", "9dc-same",
                          "9dc-same-world-depth",
                          "9dc-same-r11", "9dc-same-no-storage", "9dc-smaller", "9dc-row-off", "9dc-no-prog", "same-fd", "same", "pipeline-failure", "no-storage",
                          "no-e5-sample", "no-e5-linear", "null-input-view", "null-output-view", "psycho", "psycho-mixed",
                          "psycho-view", "psycho-mip", "psycho-swizzle", "psycho-no-storage", "psycho-pipeline-failure",
                          "psycho-null-input", "psycho-null-output", "stand-in", "stand-in-row-off", "stand-in-no-prog",
                          "finish-b10g11r11", "finish-spatial-rejected-rgb9e5", "finish-rgba16f-game", "finish-rgba16f-engine", "finish-movie", "finish-mixed-format"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}
LS_SELF_MAIN(run_case)
