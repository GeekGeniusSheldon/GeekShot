// FSR 3.1 or the temporal upscaler draws the full-size gameplay pass at 100% Render resolution where it does not translate.
//
// vk_draw.cpp upscale_stub takes an output of the input's size from the gameplay networks (gameplay_network): at 100% Render
// resolution the full-size pass, 9dc98871eb7fc101, reads the 3D at the picture's own size. Where that network is left out (a
// GPU without f16 shaders: GTX 10, Polaris on RADV; or RX_VK_FORCE_UPSCALE_STUB=2), temporal_rejected_network offers the pass
// to FSR 3.1 and the temporal upscaler. It gave them known=false, and both turn away a network they do not know whose output
// is no larger than its input (vk_fsr3.cpp fsr3_upscale, vk_temporal.cpp temporal_upscale): at 100% the chosen upscaler never
// drew, the typed fallback (a stretch and FXAA) did. At 67% and below the output is larger and known=false passed.
//
// temporal_rejected_network is cut out of vk_draw.cpp with gameplay_network, over stand-ins for FSR 3.1 and the temporal
// upscaler that turn an unknown network away as theirs do. Each case gives a key, the sizes and which upscaler is wanted.
#include "std_all.h"
using VkCommandBuffer = uintptr_t;
using VkImageView = uintptr_t;
using VkFormat = uint32_t;
using VkImageViewType = uint32_t;
constexpr uint32_t VK_IMAGE_VIEW_TYPE_2D = 1;
constexpr VkFormat VK_FORMAT_UNDEFINED = 0, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 = 123,
                   VK_FORMAT_R16G16B16A16_SFLOAT = 97;
struct Texture { VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; uint32_t width = 0, height = 0; };
struct nvn_tex {};
struct nvn_view {};
enum class ViewUse { Sample, Storage };
static VkImageView texture_view(Texture* t, const nvn_tex*, const nvn_view*, VkImageViewType, ViewUse, VkFormat* f,
                                VkFormat forced = VK_FORMAT_UNDEFINED) {
    *f = forced ? forced : t->format;
    return 1;
}
static void end_pass(VkCommandBuffer) {}
static void full_barrier(VkCommandBuffer) {}
static void texture_written(Texture*) {}
static void logf(const char*, ...) {}
struct Bound { void reset() {} };
static Bound& bound() { static Bound b; return b; }
static bool temporal_colour_pair(VkFormat in, VkFormat out) {
    return in == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && out == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
}
namespace fsr3_inputs { static bool colour_pair(VkFormat in, VkFormat out) { return temporal_colour_pair(in, out); } }
namespace upscaler_rows { enum { GAME = 0, FSR3 = 3 }; }
static bool fsr3 = false, temporal = false;   // (which upscaler the Upscaler row wants)
static int drew = 0;
static int temporal_mode() { return temporal ? 1 : upscaler_rows::GAME; }
static bool temporal_wanted() { return temporal; }
static bool temporal_spatial() { return false; }
static bool temporal_fg_inputs() { return false; }
// (vk_fsr3.cpp fsr3_upscale and vk_temporal.cpp temporal_upscale: another network of the upscale's shape only when its
// picture is larger than its input)
static bool fsr3_upscale(VkCommandBuffer, uint64_t, bool known, Texture* in, VkImageView, Texture* out, VkImageView,
                         uint32_t level) {
    if (!fsr3 || (!known && (out->width >> level) <= in->width)) return false;
    return drew = 1, true;
}
static bool temporal_upscale(VkCommandBuffer, uint64_t, bool known, Texture* in, VkImageView, Texture* out, VkImageView,
                             uint32_t level) {
    if (!temporal || (!known && (out->width >> level) <= in->width)) return false;
    return drew = 2, true;
}
static VkImageView stub_input_view = 0;
static VkFormat stub_input_format = VK_FORMAT_UNDEFINED;
#include "cut/upsk_gameplay.inc"
#include "cut/upsk_rejected.inc"

namespace {
const uint64_t FULL = 0x9dc98871eb7fc101ull, SHARE = 0x6676619641320ba7ull, OTHER = 0x0123456789abcdefull;
// (key, input width, output width, the upscaler wanted, who draws: 0 none, 1 FSR 3.1, 2 the temporal upscaler)
struct Case { uint64_t key; uint32_t in_w, out_w; const char* upscaler; int want; };
const Case CASES[] = {
    {FULL, 2560, 2560, "fsr3", 1},       // (100% Render resolution, FSR 3.1)
    {FULL, 2560, 2560, "temporal", 2},   // (100%, a temporal upscaler's engine)
    {SHARE, 1712, 2560, "fsr3", 1},      // (67%: larger, as before)
    {SHARE, 1712, 2560, "temporal", 2},
    {OTHER, 2560, 2560, "fsr3", 0},      // (another network of that size: not the gameplay upscale)
    {OTHER, 2560, 2560, "temporal", 0},
    {FULL, 2560, 2560, "none", 0},
};
}  // namespace

int main() {
    for (const Case& c : CASES) {
        Texture src, dst;
        src.width = c.in_w, dst.width = c.out_w;
        src.height = src.width * 9 / 16, dst.height = dst.width * 9 / 16;
        fsr3 = std::string(c.upscaler) == "fsr3", temporal = std::string(c.upscaler) == "temporal";
        drew = 0;
        nvn_tex in, out;
        const bool done = temporal_rejected_network(0, c.key, &src, &in, &dst, &out);
        if (done != (c.want != 0) || drew != c.want) {
            std::fprintf(stderr, "FAIL: network %016llx, %ux%u -> %ux%u, %s wanted: drawn by %d (0 none: the typed fallback), want %d\n",
                         (unsigned long long)c.key, src.width, src.height, dst.width, dst.height, c.upscaler, drew, c.want);
            return 1;
        }
    }
    std::puts("PASS: the full-size pass at 100% is drawn by FSR 3.1 or the temporal upscaler; other networks of that size are not");
    return 0;
}
