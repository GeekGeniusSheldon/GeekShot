// The frame's view, and ray-traced ambient occlusion and sun shadows over the game's light mask (vk_rt.h).
//
// The view (rt::view()): the scene's camera, depth target and sun, taken from the first draw of a frame into the scene's
// colour and depth targets (the depth pre-pass), so every part has this frame's before the mask is made (mask_note_draw).
//
// The pass (mask_after_draw): The game's forward lighting reads its shadows and ambient occlusion from one RGBA8 mask at the
// scene's size, which the full-screen draw d8180bd8c6ecc77b completes (blend MIN, write mask r g a):
//   r  the game's SSAO (compute, half size)                    the ambient light
//   g  the three cascades' shadow, the characters' maps in it  the sun
//   b  the characters' contact shadow (1e26755d, 3427a1db)     the sun, and part of the ambient
//   a  the static world's shadow map (12288 square), 0..25 m   the sun, and the ambient (the baked SH term)
// (The sun is multiplied by g, b and a.) Right after that draw, three compute shaders rewrite the mask:
//   shaders/rt_ao_trace.comp     a frame's rays: AO as cosine-weighted rays around a normal taken from the depth, the sun's
//                                shadow as rays inside the sun's disc, against the scene's top level (rt::scene_tlas, ray
//                                queries; an AO ray it lets through is also marched against the depth buffer, for what
//                                only the screen shows). A frame with no top level runs no pass: the game's own mask stays.
//                                The AO traces one texel of each 2 x 2 block a frame, in turn
//   shaders/rt_ao_temporal.comp  joined with the frames before through the frame before's view-projection, the history
//                                dropped where the depth then is another surface's
//   shaders/rt_ao_apply.comp     smoothed along the surface (a-trous), written into the mask's channels (channels_default)
// The AO is traced before the combine, into the game's SSAO image, whose compute programs are then left out (found by what they
// do: compute, before the frame's combine, writing an R8 storage image half the scene's size; rt_ao_ssao.comp), so the
// combine's upsample and blend take it as theirs. The first frame of a place runs the game's SSAO: it is left out from the
// frame after the AO first filled its image. The sun part runs after the combine. The AO's quality step is the setting
// rt_ambient_occlusion (4 Ultra the rays as set below at the scene's size; 3 High half the rays; 2 Medium the rays at half the
// scene's size each way; 1 Low half the rays at half size; 0 Off: the game's own SSAO, not left out). The sun gate is a safety
// net for a broken top level: the traced shadow is written only while it keeps a sane share of the sunlight the game's own
// mask shows (a stray caster between the ground and the sun, or a top level that lacks the world, takes it back to the game's).
//
// Switches (RX_VK_RT itself: vk_rt.h; bit 1 AO, bit 2 sun shadows):
//   RX_VK_RT_MESH, RX_VK_RT_NATIVE_MESH   whether the mesh-shader foliage is in the top level (read in foliage_traced), which
//                                decides whether the traced shadow takes the cascades' channel too
//   RX_VK_RT_DEBUG=<name>        a picture in the mask's r g b instead (a frame dump writes it: "rt-mask after"):
//                                worldpos, normal, ao, shadow, depth, mask_r, mask_g, mask_b, mask_a, count, ao_raw,
//                                shadow_raw, sun_cmp (the game's sun g x a, the traced, depth / 200 m: one frame's
//                                comparison), sun_cmp2 (the characters' b, the sun's cosine on the normal, depth / 20 m)
//   RX_VK_RT_LOG=1               extra status lines: the sun gate's share every 120 frames, the view every 600
// Free when RX_VK_RT is unset: the hooks are not called (rt::on()).
#include "vk_builtin_spv.h"
#include "vk_rt.h"
#include "vk_rt_di.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <vector>

#include "vk_dump.h"
#include "settings/settings.h"   // (settings_now().rt_ambient_occlusion: the AO's quality step)
#include "setting_text.h"   // (setting_word)
#include "vk_gprof.h"
#include "vk_shader.h"
#include "vk_texture.h"

#include "shaders/rt_ao_apply_comp_spv.h"
#include "shaders/rt_ao_ssao_comp_spv.h"
#include "shaders/rt_ao_temporal_comp_spv.h"
#include "shaders/rt_ao_trace_rq_comp_spv.h"
#include "shaders/rt_ao_trace_rq_plain_comp_spv.h"
#include "vk_rt_hit.h"   // (the cut-outs' bits, where the device has no micromaps)
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt {
namespace {

constexpr uint32_t kBlendMin = 4;                       // (NVN's blend equation MIN, as the mask's draws have it)

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
};

struct Pipe {
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    bool tried = false;
};

// The pass's numbers. The AO: rays a texel a frame at Ultra, how far a ray looks (m), the occlusion's scale and power, the exponent
// of a hit's distance falloff ((1 - d / radius)^x), the depth march's steps and thickness (m) after a ray the top level let
// through, how far (m) that march goes and what a hit of it weighs (1 would make the grass twice as dark as the game's SSAO), the
// view depth (m) past which there is no AO (it fades from half), and deep occlusion deepened, o + k o^2 (creases and corners as
// dark as the game's SSAO)
constexpr float kAoRays = 2, kAoRadius = 0.8f, kAoStrength = 1, kAoPower = 1, kAoFalloff = 0.5f, kAoSteps = 8, kAoThickness = 0.5f,
                kAoMarchRadius = 0.4f, kAoMarchWeight = 0.3f, kAoFar = 120, kAoContact = 1.5f;
// The sun: its angular radius in degrees (the penumbra's width; the real sun's is 0.27), rays a texel a frame, how far a ray looks
// (m), the ray's start off the surface (times the AO's, more at a grazing sun: the offset grows with the view depth, and larger
// ones lost the plants' own shadows)
constexpr float kSunSoft = 0.5f, kShadowRays = 1, kShadowDist = 300, kShadowBias = 1, kShadowSlope = 1;
// A traced ray's start off the surface (m per m of view depth, and a flat lift in m over a layer that lies on the surface), a
// back face met nearer the start than kBack (m) is not a hit (the surface the ray started under), and where along the sun's ray
// the query of the cards and the foliage starts (m, plus kLeafMinFar per m of view depth: a leaf's own card at the ray's start)
constexpr float kBias = 0.0015f, kLift = 0.01f, kBack = 0.25f, kLeafMin = 0.02f, kLeafMinFar = 0;
// The history: frames joined at most, the depth's relative tolerance, and the a-trous steps
constexpr float kHistory = 12, kHistoryTol = 0.03f;
constexpr int kFilter = 2;
// (vk_rt.h's instance masks, for rays that honour opacity micromaps. The AO: the solid world, the characters, the
// alpha-tested cards and the mesh-shader foliage (both cut by their alpha in the structure), 0x17. The sun: those and
// what only the cascades drew, the casters outside the view, 0x1f. kLate (sheets over the paths, a frame late) is in neither.
// kCaster: the world's geometry outside the camera's view, what stands behind or over the camera between a point and the sun:
// the sun's alone, 0x9f)
constexpr int kAoMask = kOpaque | kCutout | kSkinned,   // (not kFoliage: its grass reads darker than the game's SSAO)
              // (0xdf, all of them but kLate. Measured in Hyrule Field by leaving classes out: the gorge's exit needs kCaster, the
              // walls outside the view (98 % of the game's sunlight kept with it, 142-149 % without); inside the tunnel next to
              // it kCaster and kCascade each take light the game shows (41-43 % with either, 72 % with neither), and no mask
              // serves both places: the tunnel is left to the sun gate, which keeps the game's own shadow there)
              kShadowMask = kOpaque | kCutout | kSkinned | kCascade | kFoliage | kBlocker | kCaster;
// The sun gate: the traced shadow is written unless it keeps under kGateLo of the game's sunlight, back over kGateHi; and off
// over kGateTopOff (the top level lacks the world), on again under kGateTopOn. Real canopy the game's cascades leave out reads
// 50 % and is kept (the Lost Woods). kGateFar (m): its reading takes texels nearer than this, where the game's cascades begin to
// fade; past it the rays' shadows are theirs to add (at Lake Hylia the far shore's cliffs, which the game leaves lit, read as 21 %
// of the sunlight lost)
constexpr float kGateLo = 0.25f, kGateHi = 0.4f, kGateTopOn = 1.15f, kGateTopOff = 1.25f, kGateFar = 80;

int debug_of(const char* name) {   // (shaders/rt_ao_common.glsl kDebug*)
    static const char* const names[] = {"", "worldpos", "normal", "ao", "shadow", "depth", "mask_r", "mask_g", "mask_b", "mask_a",
                                        "count", "ao_raw", "shadow_raw", "sun_cmp", "sun_cmp2"};
    for (int i = 1; i < (int)(sizeof names / sizeof names[0]); i++)
        if (!strcmp(name, names[i])) return i;
    return 0;
}
/// RX_VK_RT_DEBUG's picture (0: none)
int debug_mode() {
    static const int d = debug_of(debug_view());
    return d;
}

struct State {
    std::mutex mu;
    View view;
    bool have_last = false;
    float last_vp[16]{};      // (the frame before's view-projection, as drawn)
    float last_eye[3]{};      // (and its eye: a jump is a cut, View::cut_epoch)
    uint64_t cut_base = 0;    // (View::cut_epoch as the frames before this one left it)
    int cut_why = 0;          // (the last judgment's reasons: 1 frames missed, 2 the camera jumped, 4 the rows; logged at the next frame)
    float cut_moved = 0;      // (and how far the eye moved, how many frames since the one before)
    uint64_t cut_ago = 0;
    int cuts_told = 0;
    uint64_t mode_now = 0, mode_was = 0;   // (rt::mode_epoch() at this frame's start and the one before's)
    float last_jitter[2]{};
    uint64_t last_frame = 0;
    uint64_t depth_gen = 0;   // (texture_destroy_generation when the depth was taken)
    bool told = false;
    // (the pass)
    Pipe trace_rq, temporal, apply, ssao_write;
    VkSampler point = VK_NULL_HANDLE;
    // (a pass's own images and history: [0] the pass after the combine, [1] the AO's before it, into the game's SSAO image)
    struct Part {
        Image cur, nrm, hist[2], tmp[2];
        int hist_at = 0;              // (the history the last pass wrote)
        uint64_t pass_frame = 0;      // (the frame it ran in; 0: never)
        int bits = -1;                // (what the last pass wrote: kAO | kShadow)
        int quality = -1;             // (the AO's quality step it ran at, and its size: ao_quality_of)
        uint32_t width = 0;
        uint64_t cut_seen = 0;        // (View::cut_epoch as its last pass took it)
        uint64_t passes = 0;          // (its own passes: the AO's quarter pattern steps once for each of its frames, whatever the other part does)
    } parts[2];
    uint64_t passes = 0;
    uint64_t combine = 0;         // (the program that completed the mask last: logged when it changes)
    bool combine_static = true;   // (and whether it writes a, the static world's shadow map: Hyrule Field's writes r and g alone)
    // (the game's SSAO: the image its last dispatch of the frame wrote, which the combine reads; when the AO last filled it;
    // the programs found, logged once each)
    Texture* ssao = nullptr;
    uint32_t ssao_level = 0, ssao_layer = 0;
    uint64_t ssao_seen = 0, ssao_written = 0, ssao_left_out = 0, combine_frame = 0;
    VkImage ssao_written_image = VK_NULL_HANDLE;
    VkImageView ssao_view = VK_NULL_HANDLE;
    VkImage ssao_view_image = VK_NULL_HANDLE;
    uint32_t ssao_view_level = 0, ssao_view_layer = 0;
    uint64_t ssao_view_gen = 0;
    std::vector<uint64_t> ssao_programs;
    struct Upload {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        void* map = nullptr;
        uint64_t frame = 0;       // (the frame it was last written in: written again only once the GPU is done with it)
    } uploads[16];                // (the parameters: a ring, one in use stays so for the frames in flight)
    int upload_at = 0;
    // (the sun gate: the frame's sunlight with the game's own shadow and with the traced one, summed by rt_ao_apply.comp into
    // a buffer the CPU reads a frame later; what share the traced one keeps, smoothed; how much of it is let in)
    // (sums_dev in device memory takes the shader's atomics and is copied into sums, in cached host memory, once a frame:
    // the atomics went into host memory over the bus before, 3 from every 8 x 8 group: 3.9-15.7 ms of the filter's span at
    // 4K DLAA on an RTX 5090, 0.3 ms with the sun's channel off, and the 28.5 / 45 ms frames of the A/B)
    Upload sums, sums_dev;
    bool sums_written = false;    // (sums zeroed once on the CPU before its first read)
    float sun_kept = 1.0f, sun_gate = 1.0f;
    bool sun_on = true;
    int sun_past = 0;             // (frames in a row the reading asked for the other side)
    float sun_eye[3]{}, sun_dir[3]{};   // (the frame before's eye and view axis: a cut is not read)
    int sun_told = -1;
    uint64_t sun_told_frame = 0;
    Upload no_materials;          // (4096 records of 1: bound while the scene part has no materials yet)
    VkImageView depth_view = VK_NULL_HANDLE, mask_view = VK_NULL_HANDLE;
    VkImage depth_image = VK_NULL_HANDLE, mask_image = VK_NULL_HANDLE;
    uint32_t mask_level = 0, mask_layer = 0;
    uint64_t views_gen = 0;
    struct Dead { uint64_t frame; std::function<void()> free; };
    std::vector<Dead> dead;       // (what work in flight may still use: freed a few frames on)
    const char* reason = nullptr;
};
State& st() {
    static State& s = *new State;
    return s;
}

/// A 4 x 4 inverse in doubles (row major either way), as vk_dlss.cpp's fg_inverse: the view-projection's far plane is 1e5 away
/// and its near 0.1, which floats do not invert to a pixel
bool inverse(const float* m, double* inv) {
    double a[16];
    for (int i = 0; i < 16; i++) a[i] = m[i];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (!(det > 1e-30 || det < -1e-30) || !std::isfinite(det)) return false;
    for (int i = 0; i < 16; i++) inv[i] /= det;
    return true;
}

/// Whether the mesh-shader foliage is in the scene's top level: with the mesh_program_path setting at compute (its fallback
/// draws), or natively by the scene part's capture-only fallback runs (RX_VK_RT_NATIVE_MESH, on by default); RX_VK_RT_MESH=0
/// takes neither (the scene part's own switches, read the same way). Where the capture does not work after all, the sun gate
/// keeps the game's shadow
bool foliage_traced() {
    static const bool on = [] {
        const auto flag = [](const char* n) { const char* e = getenv(n); return !e || atoi(e) != 0; };
        const char* e = setting_word(settings_start().mesh_program_path, {nullptr, "native", "compute"});   // (the mesh_program_path setting)
        const bool compute = e && !strcmp(e, "compute");
        return flag("RX_VK_RT_MESH") && (compute || flag("RX_VK_RT_NATIVE_MESH"));
    }();
    return on;
}
/// What goes into the mask's channels (kChan* of shaders/rt_ao_common.glsl).
/// r: the AO takes the SSAO's place outright.
/// a: the sun's shadow traced against the top level takes the place of the static world's shadow map: the same shadows
/// (the two pictures agree to the texel on walls and roofs), without the map's blur or its 25 m range.
/// g and b, the cascades and the characters' own maps, stay the game's unless the foliage is in the top level too (the grass,
/// the leaves and the alpha-tested cards, cut by their alpha): then the rays have the cascades' casters and every sun shadow in
/// the picture is the rays'. The sun is g times b times a, so the traced shadow goes into a alone, once, and g and b are one
/// (Link's and the others' shadows are the rays' too: they are skinned in the top level): nothing is shadowed twice and a
/// penumbra is not squared. All three under the sun gate
/// An area whose combine does not write a (Hyrule Field and the castle's drawbridge: no static shadow map, the combine writes
/// r and g alone) does not light by a either: a traced shadow put there was lost, and with g made one the sun lit what the
/// game's cascades shade (castle-gate's floor under the gatehouse). There the traced shadow goes into g, a stays the game's;
/// with the foliage not in the top level, g takes the darker of the game's and the traced (the cascades' casters the rays lack)
void channels_default(int bits, int chan[4], bool static_channel) {
    const bool all = bits & kShadow && foliage_traced();
    chan[0] = bits & kAO ? 1 : 0;
    if (static_channel || !(bits & kShadow)) {
        chan[1] = all ? 7 : 0;
        chan[2] = all ? 7 : 0;
        chan[3] = bits & kShadow ? 3 : 0;
    } else {
        chan[1] = all ? 3 : 4;
        chan[2] = all ? 7 : 0;
        chan[3] = 0;
    }
}

// ---- the pass's images, views and pipelines -------------------------------------------------------------------------------
void later(std::function<void()> f) { st().dead.push_back({texture_frame_no(), std::move(f)}); }
void free_dead() {
    State& s = st();
    const uint64_t now = texture_frame_no();
    for (size_t i = 0; i < s.dead.size();) {
        if (retired_done(s.dead[i].frame, now)) {
            s.dead[i].free();
            s.dead[i] = std::move(s.dead.back());
            s.dead.pop_back();
        } else {
            i++;
        }
    }
}

/// An image of ours at the scene's size, made again when that changes and cleared when made (a history's count of 0)
bool make_image(VkCommandBuffer cmd, Image& im, VkFormat format, uint32_t w, uint32_t h, bool* fresh, bool keep = false) {
    if (im.image && im.format == format && im.width == w && im.height == h) return true;
    // (keep: a history, whose old picture is scaled into the new image when Dynamic resolution moved the size: not fresh then)
    const Image prev = keep && im.format == format ? im : Image{};
    if (im.image) {
        const Image old = im;
        later([old] {
            vkDestroyImageView(dev.device, old.view, nullptr);
            destroy_image(old.image, old.memory);
        });
        im = {};
    }
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {w, h, 1}, ic.mipLevels = 1, ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!create_image(ic, im.image, im.memory)) return im = {}, false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = im.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &im.view) != VK_SUCCESS) {
        destroy_image(im.image, im.memory);
        return im = {}, false;
    }
    im.format = format, im.width = w, im.height = h;
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};   // (UNDEFINED -> GENERAL, once)
    b.srcStageMask = VK_PIPELINE_STAGE_2_NONE, b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image, b.subresourceRange = vc.subresourceRange;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &di);
    const VkClearColorValue zero{};
    vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &vc.subresourceRange);
    if (prev.image && prev.width && prev.height) {
        rt_resample(cmd, prev.image, prev.width, prev.height, im.image, w, h, VK_FILTER_LINEAR);
        if (log_on()) logf("vk: rt mask: a history image scaled from %ux%u to %ux%u", prev.width, prev.height, w, h);
        return true;
    }
    *fresh = true;
    return true;
}

/// One compute pipeline with push descriptors, tried once
bool make_pipe(Pipe& p, const uint32_t* code, size_t size, const VkDescriptorType* types, uint32_t n, uint32_t push, const char* what) {
    if (p.pipe) return true;
    if (p.tried) return false;
    p.tried = true;
    VkDescriptorSetLayoutBinding b[8]{};
    for (uint32_t i = 0; i < n; i++) b[i] = {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = n, li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &p.set) != VK_SUCCESS) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &p.set;
    if (push) pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &p.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = size, mi.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = p.layout;
    const VkResult r = shared_compute_pipeline(&ci, &p.pipe);
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (r != VK_SUCCESS) {
        logf("vk: rt mask: the %s pipeline was not made (%d)", what, (int)r);
        return p.pipe = VK_NULL_HANDLE, false;
    }
    return true;
}

constexpr VkDescriptorType kU = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                           kI = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kA = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

bool make_pipes() {
    State& k = st();
    const VkDescriptorType ssao_types[3] = {kU, kS, kI};
    const VkDescriptorType temporal[5] = {kU, kS, kS, kS, kI}, apply[7] = {kU, kS, kS, kI, kI, kS, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    if (!make_pipe(k.temporal, BUILTIN_SPV_ARGS(RT_AO_TEMPORAL_COMP_SPV), temporal, 5, 0, "history") ||
        !make_pipe(k.apply, BUILTIN_SPV_ARGS(RT_AO_APPLY_COMP_SPV), apply, 7, 8, "filter") ||
        !make_pipe(k.ssao_write, BUILTIN_SPV_ARGS(RT_AO_SSAO_COMP_SPV), ssao_types, 3, 0, "SSAO write"))
        return false;
    if (!k.point) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev.device, &si, nullptr, &k.point) != VK_SUCCESS) return k.point = VK_NULL_HANDLE, false;
    }
    return true;
}
/// The ray query build of the trace: only where the scene part enabled ray queries on the device (scene_supported). The one
/// that declares opacity micromaps where the scene cuts cards with them (scene_cuts: the device has VK_EXT_opacity_micromap),
/// the plain one otherwise: a module with that capability is invalid on a device without the extension
bool make_rq_pipe() {
    const VkDescriptorType types[8] = {kU, kS, kI, kI, kA, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    if (scene_alpha()) {   // (no micromaps and RX_VK_RT_ALPHA: the cut-outs' bits are tested in the rays, with the table and the bits as two more buffers)
        size_t words = 0;
        const uint32_t* code = hit::ao_shader(&words);
        return make_pipe(st().trace_rq, code, words * 4, types, 8, 0, "ray query, cut-outs by their bits");
    }
    if (scene_cuts())
        return make_pipe(st().trace_rq, BUILTIN_SPV_ARGS(RT_AO_TRACE_RQ_COMP_SPV), types, 6, 0, "ray query");
    return make_pipe(st().trace_rq, BUILTIN_SPV_ARGS(RT_AO_TRACE_RQ_PLAIN_COMP_SPV), types, 6, 0,
                     "ray query, no micromaps");
}

/// The scene depth's view for sampling and the mask's for storing, kept while they are the same images and no texture went
bool make_views(Texture* depth, Texture* mask, uint32_t level, uint32_t layer) {
    State& k = st();
    const uint64_t gen = texture_destroy_generation();
    if (k.views_gen != gen || k.depth_image != depth->image || k.mask_image != mask->image || k.mask_level != level ||
        k.mask_layer != layer) {
        const VkImageView d = k.depth_view, m = k.mask_view;
        if (d || m)
            later([d, m] {
                if (d) vkDestroyImageView(dev.device, d, nullptr);
                if (m) vkDestroyImageView(dev.device, m, nullptr);
            });
        k.depth_view = k.mask_view = VK_NULL_HANDLE;
        k.depth_image = k.mask_image = VK_NULL_HANDLE;
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image = depth->image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = depth->format;
        vc.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(dev.device, &vc, nullptr, &k.depth_view) != VK_SUCCESS) return k.depth_view = VK_NULL_HANDLE, false;
        vc.image = mask->image, vc.format = VK_FORMAT_R8G8B8A8_UNORM;
        vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1};
        if (vkCreateImageView(dev.device, &vc, nullptr, &k.mask_view) != VK_SUCCESS) {
            vkDestroyImageView(dev.device, k.depth_view, nullptr);
            return k.depth_view = k.mask_view = VK_NULL_HANDLE, false;
        }
        k.depth_image = depth->image, k.mask_image = mask->image, k.mask_level = level, k.mask_layer = layer, k.views_gen = gen;
    }
    return true;
}

/// The game's SSAO image's view for storing (R8), kept while it is the same image and no texture went
bool make_ssao_view() {
    State& k = st();
    const uint64_t gen = texture_destroy_generation();
    Texture* t = k.ssao;
    if (!t || !t->image) return false;
    if (k.ssao_view && k.ssao_view_gen == gen && k.ssao_view_image == t->image && k.ssao_view_level == k.ssao_level &&
        k.ssao_view_layer == k.ssao_layer)
        return true;
    if (const VkImageView old = k.ssao_view) later([old] { vkDestroyImageView(dev.device, old, nullptr); });
    k.ssao_view = VK_NULL_HANDLE, k.ssao_view_image = VK_NULL_HANDLE;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t->image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = VK_FORMAT_R8_UNORM;
    vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, k.ssao_level, 1, k.ssao_layer, 1};
    if (vkCreateImageView(dev.device, &vc, nullptr, &k.ssao_view) != VK_SUCCESS) return k.ssao_view = VK_NULL_HANDLE, false;
    k.ssao_view_image = t->image, k.ssao_view_level = k.ssao_level, k.ssao_view_layer = k.ssao_layer, k.ssao_view_gen = gen;
    return true;
}

/// shaders/rt_ao_common.glsl's RtMaskParams (std140: every member a multiple of 16 bytes)
struct Params {
    float inv_view_proj[16], view_proj[16], prev_view_proj[16];
    float eye[4], sun[4], depth_ab[4];
    int32_t size_frame[4];
    float ao[4], ao2[4], shadow[4], shadow2[4], temporal[4];
    int32_t mode[4], chan[4];
    float extra[4], extra2[4], extra3[4];
};
static_assert(sizeof(Params) == 416, "RtMaskParams");

void not_now(const char* why) {   // (why, when it changes)
    State& k = st();
    if (why != k.reason) logf("vk: rt mask: the game's own mask stays (%s)", why), k.reason = why;
}

struct Bind {
    VkWriteDescriptorSet w[8]{};
    VkDescriptorImageInfo image[8]{};
    VkDescriptorBufferInfo buffer{};
    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    uint32_t n = 0;
    VkWriteDescriptorSet& next(VkDescriptorType type) {
        VkWriteDescriptorSet& x = w[n];
        x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, x.dstBinding = n, x.descriptorCount = 1, x.descriptorType = type;
        return n++, x;
    }
    void params(VkBuffer b) { buffer = {b, 0, sizeof(Params)}, next(kU).pBufferInfo = &buffer; }
    void sampled(VkImageView v) { image[n] = {st().point, v, VK_IMAGE_LAYOUT_GENERAL}, w[n].pImageInfo = &image[n], next(kS); }
    void stored(VkImageView v) { image[n] = {VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL}, w[n].pImageInfo = &image[n], next(kI); }
    VkDescriptorBufferInfo records{};
    void stored_buffer(VkBuffer b, VkDeviceSize bytes) {
        records = {b, 0, bytes}, next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &records;
    }
    VkDescriptorBufferInfo alpha_table{}, alpha_bits{};   // (rt::hit's: the instances' table and the cut-outs' bits)
    void alpha(VkBuffer table, VkBuffer bits) {
        alpha_table = {table, 0, VK_WHOLE_SIZE}, alpha_bits = {bits, 0, VK_WHOLE_SIZE};
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &alpha_table;
        next(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &alpha_bits;
    }
    void scene(VkAccelerationStructureKHR a) {
        tlas = a, as.accelerationStructureCount = 1, as.pAccelerationStructures = &tlas;
        next(kA).pNext = &as;
    }
};

/// The pass, after the combine's draw (its render pass still open): the mask's AO and sun shadow from this frame's rays.
/// The AO's quality step (the Ray-traced ambient occlusion row, the setting rt_ambient_occlusion, read every frame): 0 Off (the
/// game's own SSAO), 1 Low, 2 Medium, 3 High, 4 Ultra. With RX_VK_RT turning the AO on and the row at Off: Ultra
int ao_quality_of() {
    static const bool env_bits = getenv("RX_VK_RT") != nullptr;
    const int step = settings_now().rt_ambient_occlusion;
    return step > 0 ? std::clamp(step, 1, 4) : env_bits ? 4 : 0;
}
const char* const kQualityName[5] = {"Off", "Low", "Medium", "High", "Ultra"};

/// early: the AO alone, before the combine's draw, into the game's SSAO image, with its own images
/// and history; the pass after the combine then leaves the mask's r to the game, which has the AO from that image
void run_pass(VkCommandBuffer cmd, const DrawTargets& at, bool sun, bool early) {
    State& k = st();
    State::Part& P = k.parts[early ? 1 : 0];
    const uint64_t now = texture_frame_no();
    if (P.pass_frame == now) return;   // (once a frame: the first combine is the scene's)
    const int debug = debug_mode();
    int bits = mode() & (sun && k.view.sun_known ? kAO | kShadow : kAO);
    const int quality = ao_quality_of();
    if (quality <= 0) bits &= ~kAO;   // (Off: the game's own SSAO, which then is not left out: mask_ssao_stand_in)
    // (the AO into the game's SSAO image: before the combine, where this frame's SSAO dispatches were seen; after it, the
    // AO is left out once it went there this frame. Not with a debug picture, which shows the pass's own values)
    const bool into = !debug;
    if (early) {
        bits = into && k.ssao && k.ssao_seen == now ? bits & kAO : 0;
        if (!bits) return;
    } else if (into && k.ssao_written == now) {
        bits &= ~kAO;
    }
    if (!bits && !debug) return;
    Texture* mask = at.color[0];
    if (!at.n || !mask || !mask->image || mask->format != VK_FORMAT_R8G8B8A8_UNORM || !(mask->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return not_now("the mask is not an RGBA8 image a compute pass can store into");
    const View& v = k.view;
    if (!v.valid || v.frame != now || !v.depth || !v.depth->image || k.depth_gen != texture_destroy_generation())
        return not_now("no view of this frame");
    const uint32_t level = at.color_level[0], layer = at.color_layer[0];
    const uint32_t w = std::max(1u, mask->width >> level), h = std::max(1u, mask->height >> level);
    if (w != v.width || h != v.height) return not_now("the mask is not the scene's size");
    // (the AO's quality steps: Ultra the rays as set at the scene's size; High half of them; Medium and Low as those at half
    // the scene's size each way, a quarter of the texels: the early pass alone, whose result goes into the game's SSAO image,
    // itself half the scene's size. After the combine, which writes the mask at its size, Medium has High's half rays too)
    const uint32_t scale = early && (bits & kAO) && quality <= 2 ? 2 : 1;
    const uint32_t pw = (w + scale - 1) / scale, ph = (h + scale - 1) / scale;
    const bool half_rays = (bits & kAO) && (quality == 1 || quality == 3 || (quality == 2 && scale == 1));
    const float ao_rays = half_rays ? std::max(1.0f, std::floor(kAoRays * 0.5f)) : kAoRays;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR) return not_now("no push descriptors");
    if (!make_pipes()) return not_now("its pipelines were not made");
    end_pass(cmd);   // (everything below is outside a render pass)
    if (!make_views(v.depth, mask, level, layer)) return not_now("no view of the depth or the mask");
    bool fresh = false;
    // (a moved size with a history to scale: the passes before this one ran, and the history is joined as before)
    const bool scaled = P.hist[0].image && P.hist[1].image && (P.hist[0].width != pw || P.hist[0].height != ph) && P.pass_frame;
    if (!make_image(cmd, P.cur, VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, &fresh) ||
        !make_image(cmd, P.nrm, VK_FORMAT_R16G16_SFLOAT, pw, ph, &fresh) ||
        !make_image(cmd, P.hist[0], VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, &fresh, true) ||
        !make_image(cmd, P.hist[1], VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, &fresh, true) ||
        !make_image(cmd, P.tmp[0], VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, &fresh) ||
        !make_image(cmd, P.tmp[1], VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, &fresh))
        return not_now("no memory for its images");
    // (cur, nrm and tmp are made again by this pass, whatever their size: only the history's loss is a fresh start)
    if (scaled) fresh = false;
    // (the top level, when the scene part has one this frame: its builds are recorded here, before the rays. None yet, or no
    // ray query pipeline: no pass, the game's own mask)
    VkAccelerationStructureKHR tlas = scene_supported() ? scene_tlas(cmd) : VK_NULL_HANDLE;
    if (!tlas) return not_now("no top level this frame");
    if (!make_rq_pipe()) return not_now("its ray query pipeline was not made");
    // (the instances' materials: scene's records, bound for the ray query build; before there are any, records of our own)
    VkDeviceSize materials_bytes = 0;
    VkBuffer materials = tlas ? scene_materials(&materials_bytes) : VK_NULL_HANDLE;
    if (tlas && (!materials || materials_bytes < 16)) {
        if (!k.no_materials.buffer && create_buffer_cached(4096 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, k.no_materials.buffer,
                                                           k.no_materials.memory, &k.no_materials.map)) {
            for (int i = 0; i < 4096 * 4; i++) ((float*)k.no_materials.map)[i] = 1.0f;
            flush_mapped(k.no_materials.memory, 4096 * 16);
        }
        materials = k.no_materials.buffer, materials_bytes = 4096 * 16;
        if (!materials) return not_now("no memory for its materials");
    }
    const bool same = pw == P.width || scaled;
    if (!same || bits != P.bits || ((bits & kAO) && quality != P.quality)) {
        char q_text[64] = "";
        if (bits & kAO) snprintf(q_text, sizeof q_text, " (AO %s: %g rays)", kQualityName[quality], ao_rays);
        logf("vk: rt mask: %ux%u, %s%straced against the scene's top level%s%s", pw, ph, bits & kAO ? "ambient occlusion " : "",
             bits & kShadow ? "sun shadows " : "", early ? ", before the combine into the game's SSAO image" : "", q_text);
        P.bits = bits;
    }
    P.quality = quality, P.width = pw;
    const bool history = !fresh && same && P.pass_frame && now - P.pass_frame <= 2 && P.cut_seen == v.cut_epoch;
    P.pass_frame = now, P.cut_seen = v.cut_epoch, P.passes++, k.passes++, k.reason = nullptr;

    // (the next slot the GPU is done with: a ring of 16 is 8 frames of two passes, and a GPU further behind than that would
    // read this frame's parameters in a frame before's pass. None free: this frame goes without)
    constexpr int ring = (int)(sizeof k.uploads / sizeof k.uploads[0]);
    int free_slot = -1;
    for (int i = 0; i < ring && free_slot < 0; i++)
        if (const int j = (k.upload_at + i) % ring; frame_finished(k.uploads[j].frame, now)) free_slot = j;
    if (free_slot < 0) return not_now("its parameters are all still in flight");
    State::Upload& up = k.uploads[free_slot];
    k.upload_at = (free_slot + 1) % ring;
    up.frame = now;
    if (!up.buffer && !create_buffer_cached(sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, up.buffer, up.memory, &up.map))
        return up = {}, not_now("no memory for its parameters");
    Params& q = *(Params*)up.map;
    std::memcpy(q.inv_view_proj, v.inv_view_proj, 64), std::memcpy(q.view_proj, v.view_proj, 64);
    std::memcpy(q.prev_view_proj, v.prev_view_proj, 64);
    for (int i = 0; i < 3; i++) q.eye[i] = v.eye[i], q.sun[i] = v.sun[i];
    q.eye[3] = kAoMarchRadius, q.sun[3] = v.sun_known ? 1.0f : 0.0f;
    q.depth_ab[0] = v.proj[10], q.depth_ab[1] = v.proj[11], q.depth_ab[2] = 1.0f / (float)pw, q.depth_ab[3] = 1.0f / (float)ph;
    // (a debug picture shows both, whatever the bits)
    const int flags = (debug ? kAO | kShadow : bits) | (history ? 4 : 0) | 8;   // (8: rt_ao_common.glsl kFlagTlas)
    q.size_frame[0] = (int32_t)pw, q.size_frame[1] = (int32_t)ph, q.size_frame[2] = (int32_t)(P.passes & 0xffff), q.size_frame[3] = flags;
    q.ao[0] = kAoRadius, q.ao[1] = kAoStrength, q.ao[2] = kAoPower, q.ao[3] = ao_rays;
    q.ao2[0] = kAoFalloff, q.ao2[1] = kBias, q.ao2[2] = kAoSteps, q.ao2[3] = kAoThickness;
    q.shadow[0] = kSunSoft * 0.01745329f, q.shadow[1] = kShadowDist, q.shadow[2] = kShadowRays, q.shadow[3] = kShadowBias;
    q.shadow2[0] = q.shadow2[1] = q.shadow2[2] = 0, q.shadow2[3] = kShadowSlope;
    q.temporal[0] = kHistory, q.temporal[1] = kHistoryTol, q.temporal[2] = 0, q.temporal[3] = 0;
    q.mode[0] = debug, q.mode[1] = 0, q.mode[2] = (kAoMask & 0xff) | ((kShadowMask & 0xff) << 8), q.mode[3] = 0;
    int chan[4];
    channels_default(bits, chan, k.combine_static);
    for (int i = 0; i < 4; i++) q.chan[i] = chan[i];
    q.extra2[0] = kLeafMin, q.extra2[1] = kLeafMinFar, q.extra2[2] = kGateFar, q.extra2[3] = 0;
    q.extra3[0] = q.extra3[1] = 0, q.extra3[2] = kAoContact, q.extra3[3] = (float)scale;
    q.extra[0] = kLift, q.extra[1] = kAoMarchWeight, q.extra[2] = kAoFar, q.extra[3] = kBack;
    flush_mapped(up.memory, sizeof(Params));

    // (the sun gate: a safety net. The frame's sunlight as the game's mask has it and as this pass would write it, summed by
    // rt_ao_apply.comp; far under the game's, something in the top level stands between the ground and the sun that is not
    // in the world (Lake Hylia once: 4 % kept), far over it the top level lacks the world: the game's own values stay then)
    if (!k.sums.buffer && !create_buffer_cached(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                k.sums.buffer, k.sums.memory, &k.sums.map))
        return k.sums = {}, not_now("no memory for its sums");
    if (!k.sums_written) {   // (read below before any copy has reached it: none counted, rather than what the memory held)
        std::memset(k.sums.map, 0, 16), flush_mapped(k.sums.memory, 16);
        k.sums_written = true;
    }
    if (!k.sums_dev.buffer && !create_buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                             false, k.sums_dev.buffer, k.sums_dev.memory, nullptr, false))
        return k.sums_dev = {}, not_now("no memory for its sums");
    if (bits & kShadow) {
        invalidate_mapped(k.sums.memory, 16);
        uint32_t sum[4];
        std::memcpy(sum, k.sums.map, sizeof sum);   // (the last frame's that finished: the GPU may be a frame behind)
        // (not on a frame where the camera cut, a teleport or a scene change: the sums are another view's)
        const float moved = std::abs(v.eye[0] - k.sun_eye[0]) + std::abs(v.eye[1] - k.sun_eye[1]) + std::abs(v.eye[2] - k.sun_eye[2]);
        const float turned = v.view_mat[8] * k.sun_dir[0] + v.view_mat[9] * k.sun_dir[1] + v.view_mat[10] * k.sun_dir[2];
        const bool cut = moved > 2.0f || turned < 0.9f;
        for (int i = 0; i < 3; i++) k.sun_eye[i] = v.eye[i], k.sun_dir[i] = v.view_mat[8 + i];
        if (cut) k.sun_past = 0;
        // (enough texels, and enough sunlight in the game's own picture for a share of it to mean something: over 5 % of
        // the picture lit. Inside Hyrule Field's tunnel the game lights 1.5 % of it, a rock face far outside the mouth, the
        // rays 0.6 %: "41 % kept" there was one hundredth of the picture, and no reason to take the traced shadow out)
        if (!cut && sum[2] > 1000 && (float)sum[0] > 0.05f * 255.0f * (float)sum[2]) {
            const float kept = std::min((float)sum[1] / (float)sum[0], 1.5f);
            k.sun_kept += (kept - k.sun_kept) * 0.1f;
        } else if (!cut && sum[2] > 1000 && (float)sum[1] - (float)sum[0] > 0.05f * 255.0f * (float)sum[2]) {
            // (the game shows next to no sunlight and the rays would light over a twentieth of the picture more: inside the
            // Temple of Time the game's mask keeps the sun out wholly and the rays, with no roof over the hall in the top
            // level, lit 40 % of it and the floor burnt white. Read as far over the game's sunlight: the game's values stay)
            k.sun_kept += (1.5f - k.sun_kept) * 0.1f;
        } else if (!cut && sum[2] > 1000) {
            // (next to no sunlight in either, and they agree within a twentieth of the picture: nothing against the traced
            // shadow, so a gate that closed on the way in, the Temple of Time's hall before its vault was in the top level,
            // opens again; Hyrule Field's tunnel reads so too)
            k.sun_kept += (1.0f - k.sun_kept) * 0.1f;
        }
        // (two thresholds and a state between them, so the shadow cannot flip back and forth at one: off under the first, on
        // again only over the second; and the change itself is blended over ten frames, not a pop)
        const bool was = k.sun_on;
        // (and the other side: well over the game's sunlight kept, the rays leave lit what the game shadows, casters they do
        // not have. Off over kGateTopOff, on again under kGateTopOn)
        // (and only after eight frames in a row past a threshold: a frame's spike does not flip it)
        const bool want = k.sun_kept < kGateLo || k.sun_kept > kGateTopOff ? false
                          : k.sun_kept > kGateHi && k.sun_kept < kGateTopOn ? true : k.sun_on;
        k.sun_past = want != k.sun_on ? k.sun_past + 1 : 0;
        if (k.sun_past >= 8) k.sun_on = want, k.sun_past = 0;
        k.sun_gate = std::clamp(k.sun_gate + (k.sun_on ? 0.1f : -0.1f), 0.0f, 1.0f);
        // (logged with the place: when it changes side, and every 120 frames with RX_VK_RT_LOG)
        const bool low = log_on() && now - k.sun_told_frame >= 120;
        if (was != k.sun_on || k.sun_told < 0 || low) {
            logf("vk: rt mask: the traced sun keeps %.0f %% of the game's sunlight here (eye %.1f %.1f %.1f, looking %.2f %.2f %.2f): %s "
                 "(this frame: %u texels, the game's sun %.1f %% of them, the traced %.1f %%%s; towards the sun %.3f %.3f %.3f)",
                 k.sun_kept * 100.0f, v.eye[0], v.eye[1], v.eye[2], -v.view_mat[8], -v.view_mat[9], -v.view_mat[10],
                 k.sun_on ? "written" : "not written, the game's own shadow stays", sum[2],
                 sum[2] ? sum[0] / 2.55f / (float)sum[2] : 0.0f, sum[2] ? sum[1] / 2.55f / (float)sum[2] : 0.0f, cut ? ", a cut" : "", v.sun[0], v.sun[1], v.sun[2]);
            k.sun_told = k.sun_on ? 2 : 0, k.sun_told_frame = now;
        }
        vkCmdFillBuffer(cmd, k.sums_dev.buffer, 0, 16, 0);
    }
    q.mode[3] = (int)(k.sun_gate * 256.0f + 0.5f);
    flush_mapped(up.memory, sizeof(Params));
    const uint32_t gx = (pw + 7) / 8, gy = (ph + 7) / 8;
    const int nxt = P.hist_at ^ 1;
    full_barrier(cmd, "rt mask");   // (after the combine's write of the mask, the pre-pass's of the depth, the top level's builds)
    if (dump_on() && !early) dump_image(cmd, mask, level, layer, "rt-mask before");
    {   // (this frame's rays)
        GprofSpan span(cmd, "rt mask: rays");   // (RX_VK_PASS_TIMING: each of the three stages its own span)
        const Pipe& p = k.trace_rq;
        Bind b;
        b.params(up.buffer), b.sampled(k.depth_view), b.stored(P.cur.view), b.stored(P.nrm.view);
        b.scene(tlas), b.stored_buffer(materials, materials_bytes);
        if (scene_alpha()) b.alpha(hit::table(), hit::bits());
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, b.n, b.w);
        rt_mark(cmd, "rt mask: rays");   // (RX_VK_CHECKPOINTS: each stage named in a lost device's report)
        vkCmdDispatch(cmd, gx, gy, 1);
    }
    full_barrier(cmd, "rt mask");
    {   // (joined with the frames before)
        GprofSpan span(cmd, "rt mask: history");
        Bind b;
        b.params(up.buffer), b.sampled(k.depth_view), b.sampled(P.cur.view), b.sampled(P.hist[P.hist_at].view);
        b.stored(P.hist[nxt].view);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.temporal.pipe);
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.temporal.layout, 0, b.n, b.w);
        rt_mark(cmd, "rt mask: history");
        vkCmdDispatch(cmd, gx, gy, 1);
    }
    P.hist_at = nxt;
    {   // (smoothed, step by step; the last step writes the mask)
        GprofSpan span(cmd, "rt mask: filter and write");
        const int steps = kFilter;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.apply.pipe);
        for (int i = 0; i < std::max(steps, 1); i++) {
            full_barrier(cmd, "rt mask");
            Bind b;
            b.params(up.buffer), b.sampled(i == 0 ? P.hist[nxt].view : P.tmp[(i - 1) & 1].view), b.sampled(P.nrm.view);
            b.stored(P.tmp[i & 1].view), b.stored(k.mask_view), b.sampled(P.cur.view);
            b.stored_buffer(k.sums_dev.buffer, 16);
            const int32_t pc[2] = {steps ? 1 << i : 0, i == std::max(steps, 1) - 1 && !early ? 1 : 0};
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.apply.layout, 0, b.n, b.w);
            vkCmdPushConstants(cmd, k.apply.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
            rt_mark(cmd, "rt mask: filter and write");
            vkCmdDispatch(cmd, gx, gy, 1);
        }
    }
    if (early) {   // (the filtered AO into the game's SSAO image, half the scene's size: rt_ao_ssao.comp)
        GprofSpan span(cmd, "rt mask: into the SSAO image");
        full_barrier(cmd, "rt mask");
        const uint32_t sw = std::max(1u, k.ssao->width >> k.ssao_level), sh = std::max(1u, k.ssao->height >> k.ssao_level);
        if (make_ssao_view()) {
            Bind b;
            b.params(up.buffer), b.sampled(P.tmp[(std::max(kFilter, 1) - 1) & 1].view), b.stored(k.ssao_view);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.ssao_write.pipe);
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, k.ssao_write.layout, 0, b.n, b.w);
            rt_mark(cmd, "rt mask: into the SSAO image");
            vkCmdDispatch(cmd, (sw + 7) / 8, (sh + 7) / 8, 1);
            texture_written(k.ssao, "rt mask: the AO into the game's SSAO image");
            k.ssao_written = now, k.ssao_written_image = k.ssao->image;
        } else {
            not_now("no view of the game's SSAO image");
        }
    }
    // (what bind_descriptors remembers pushing is not what is bound now: the next dispatch pushes all again)
    descriptors_disturbed();
    full_barrier(cmd, "rt mask");   // (before the lighting draws sample the mask)
    if (bits & kShadow) {   // (the sun gate's sums to where the CPU reads them, a frame later: k.sums_dev)
        const VkBufferCopy region{0, 0, 16};
        vkCmdCopyBuffer(cmd, k.sums_dev.buffer, k.sums.buffer, 1, &region);
        // (its own barrier: full_barrier leaves one out with nothing drawn since the last. The next frame's fill of sums_dev
        // waits for this copy's read, and the CPU's read of sums for its write)
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    }
    if (dump_on() && !early) dump_image(cmd, mask, level, layer, "rt-mask after");
}

} // namespace

const View& view() { return st().view; }

/// The scene's camera, from a draw into the scene's colour and depth targets (vk_temporal.cpp's temporal_note_scene_draw, its
/// checks): the vertex stage's uniform buffer 3 (NVN's binding 0) holds the view at 0 (3 x 4), the view-projection at 0x30,
/// the projection at 0x70 (its w row 0 0 -1 0), the target's size at 0x120. The largest such target of a frame is the scene;
/// the depth pre-pass draws into it first (colour bound, not written), so the view is this frame's before the mask is made
void mask_note_draw(const NvnState& s, const Program& p, const DrawArgs&, const DrawTargets& at) {
    // (the scene's colour: B10G11R11, or Native HDR's RGBA16F, rt_scene_format.h. And no target under kSceneMinArea: the
    // Market's 128 x 128 probe at the player, drawn first, was the view until the scene's draw, and its camera a cut each frame)
    if (!at.n || !at.color[0] || !at.depth || !scene_color(at.color_format[0]) || at.width < 64 ||
        (uint64_t)at.width * at.height < kSceneMinArea)
        return;
    State& k = st();
    const uint64_t now = texture_frame_no();
    if (k.view.valid && k.view.frame == now && (uint64_t)at.width * at.height <= (uint64_t)k.view.width * k.view.height) return;
    const nvn_p_bind_buf& cam = s.ubo[0][0];
    if (!cam.addr || cam.size < 0x230) return;
    float c[0x130 / 4];
    // (ub_read, not memory_read_as_submitted: guest memory with the stream's uniform updates over it, what the draw itself
    // reads. Without them the block was the frame before's while the camera moved: scene's debug picture had 13 % of its
    // primary rays stop short of the raster surface with this view, 0.9 % with a camera read so (docs/dev/reference/ray-tracing.md))
    if (!ub_read(cam.addr, c, sizeof c)) return;
    if (c[0x120 / 4] != (float)at.width || c[0x124 / 4] != (float)at.height || c[0xa0 / 4] != 0.0f || c[0xa4 / 4] != 0.0f ||
        c[0xa8 / 4] != -1.0f || c[0xac / 4] != 0.0f)
        return;
    const float* vp = c + 0x30 / 4;
    const float* proj = c + 0x70 / 4;
    double ivp[16], ip[16], cam_to_world[16];
    if (!inverse(vp, ivp) || !inverse(proj, ip)) return;
    // (the view: inverse(projection) * view-projection, which the block's first 3 x 4 also holds; its inverse's last column
    // is the eye)
    float view_m[16];
    for (int r = 0; r < 4; r++)
        for (int col = 0; col < 4; col++) {
            double sum = 0;
            for (int i = 0; i < 4; i++) sum += ip[r * 4 + i] * (double)vp[i * 4 + col];
            view_m[r * 4 + col] = (float)sum;
        }
    if (!inverse(view_m, cam_to_world)) return;
    // (the sun: the block holds the cascades' matrices from 0x3040, view space to a cascade's texture, orthographic (w row
    // 0 0 0 1). Their depth row grows away from the light, so towards the sun is minus that row, turned back to the world by
    // the view's rotation. Kokiri Forest: (-0.2836, 0.7745, 0.5654), the same as minus the light's direction the mask's
    // combine reads from its fragment buffer 4 at 0x170 (mask_note_draw below takes that one when the combine is drawn))
    float sun[3]{};
    bool sun_known = false;
    if (cam.size >= 0x3080) {
        float m[16];
        if (ub_read(cam.addr + 0x3040, m, sizeof m) && m[12] == 0.0f && m[13] == 0.0f && m[14] == 0.0f &&
            m[15] == 1.0f) {
            const double len = std::sqrt((double)m[8] * m[8] + (double)m[9] * m[9] + (double)m[10] * m[10]);
            if (len > 1e-9 && std::isfinite(len)) {
                for (int i = 0; i < 3; i++)   // (view to world: the rotation's transpose)
                    sun[i] = (float)(-(view_m[0 * 4 + i] * m[8] + view_m[1 * 4 + i] * m[9] + view_m[2 * 4 + i] * m[10]) / len);
                const double l2 = std::sqrt((double)sun[0] * sun[0] + (double)sun[1] * sun[1] + (double)sun[2] * sun[2]);
                if (l2 > 0.5 && l2 < 2.0) {
                    for (float& x : sun) x = (float)(x / l2);
                    sun_known = true;
                }
            }
        }
    }
    std::lock_guard lk(k.mu);
    View& v = k.view;
    // (a new frame: the one before's view-projection is the last one kept, when it was the frame before's or near it)
    if (v.valid && v.frame != now) {
        std::memcpy(k.last_vp, v.view_proj, sizeof k.last_vp);
        k.last_jitter[0] = v.jitter[0], k.last_jitter[1] = v.jitter[1];
        k.last_frame = v.frame, k.have_last = true;
        // (the frame before's final camera, and the cuts counted up to it: the cut of this frame is judged on the camera this
        // frame ends with, as another scene-sized target may draw first with a camera of its own)
        for (int i = 0; i < 3; i++) k.last_eye[i] = v.eye[i];
        // (that frame's cut, said once by the camera it ended with: the judgment below is made again by each camera it took)
        if (v.cut_epoch != k.cut_base && k.cuts_told++ < 40)
            logf("vk: rt: a cut (frame %llu): %s%s%s, the eye moved %.2f m since the frame before (%llu frames ago)",
                 (unsigned long long)v.frame, k.cut_why & 1 ? "frames missed " : "", k.cut_why & 2 ? "the camera jumped " : "",
                 k.cut_why & 4 ? "the rows, the scene's format or the area changed" : "", k.cut_moved,
                 (unsigned long long)k.cut_ago);
        k.cut_base = v.cut_epoch;
        k.mode_was = k.mode_now, k.mode_now = history_epoch();   // (the rows, the scene's format, an area loaded again)
    }
    std::memcpy(v.view_proj, vp, sizeof v.view_proj);
    std::memcpy(v.proj, proj, sizeof v.proj);
    std::memcpy(v.view_mat, view_m, sizeof v.view_mat);
    for (int i = 0; i < 16; i++) v.inv_view_proj[i] = (float)ivp[i];
    // (the offset sead's projection gave the frustum, in its third column: vk_temporal.cpp's Camera::jitter)
    v.jitter[0] = -proj[2], v.jitter[1] = -proj[6];
    const bool near_frame = k.have_last && now - k.last_frame <= 2;
    std::memcpy(v.prev_view_proj, near_frame ? k.last_vp : v.view_proj, sizeof v.prev_view_proj);
    v.prev_jitter[0] = near_frame ? k.last_jitter[0] : v.jitter[0], v.prev_jitter[1] = near_frame ? k.last_jitter[1] : v.jitter[1];
    for (int i = 0; i < 3; i++) v.eye[i] = (float)cam_to_world[i * 4 + 3];
    {   // (OpenGL's projection: P[2][2] = -(f + n) / (f - n), P[2][3] = -2fn / (f - n))
        const float n = proj[11] / (proj[10] - 1.0f);
        v.near_z = std::isfinite(n) && n > 0.0f ? n : 0.0f;
    }
    if (sun_known) std::memcpy(v.sun, sun, sizeof v.sun), v.sun_known = true;   // (else the last one known stays)
    {   // (a cut when the camera jumped, frames were missed, or the rows changed: judged again by every camera this frame takes, the
        // last one, the largest target's, standing)
        const float moved = std::abs(v.eye[0] - k.last_eye[0]) + std::abs(v.eye[1] - k.last_eye[1]) + std::abs(v.eye[2] - k.last_eye[2]);
        const bool rows = k.mode_now != k.mode_was;
        const bool cut = !near_frame || moved > 3.0f || rows;
        v.cut_epoch = k.cut_base + (cut ? 1 : 0);
        // (logged when the next frame starts, by the camera this one ends with: a second camera drawn before the scene's
        // judges a cut that the scene's camera then takes back)
        k.cut_why = (near_frame ? 0 : 1) | (moved > 3.0f ? 2 : 0) | (rows ? 4 : 0), k.cut_moved = moved, k.cut_ago = now - k.last_frame;
    }
    v.depth = at.depth, v.width = at.width, v.height = at.height, v.frame = now, v.valid = true;
    k.depth_gen = texture_destroy_generation();
    if (!k.told || (log_on() && now % 600 == 0)) {
        k.told = true;
        logf("vk: rt: the scene's view %ux%u, eye %.2f %.2f %.2f, near %.3f, jitter %+.5f %+.5f, sun %.4f %.4f %.4f%s (program "
             "%016llx)", v.width, v.height, v.eye[0], v.eye[1], v.eye[2], v.near_z, v.jitter[0], v.jitter[1], v.sun[0], v.sun[1],
             v.sun[2], v.sun_known ? "" : " (not known)", (unsigned long long)p.key);
    }
}

/// The draw that completes the light mask. Kokiri Forest's is d8180bd8c6ecc77b; Hyrule Field's and the interiors' are other
/// programs (another set of shadow maps, the same output), so it is known by what it does, not by its key: a draw into an
/// RGBA8 target of the scene's size that writes r (the SSAO: nothing else writes it) with the mask's MIN blend
void mask_after_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs&, const DrawTargets& at) {
    if (at.n < 1 || at.color_format[0] != VK_FORMAT_R8G8B8A8_UNORM || !(s.chmask.mask & 1) || s.blend[0].eq_rgb != kBlendMin) return;
    State& k = st();
    if (!k.view.valid || at.width != k.view.width || at.height != k.view.height) return;
    if (p.key != k.combine) {
        logf("vk: rt mask: the mask's combine is program %016llx (write mask %#x, %ux%u)", (unsigned long long)p.key,
             s.chmask.mask & 0xf, at.width, at.height);
        k.combine = p.key;
    }
    // (the sun's shadow only where the game's mask has one: the combine writes g, the cascades. Inside the Deku Tree it
    // writes r alone: no sun there, and the scene block's cascade matrices are the last area's)
    k.view.sun_shadows = (s.chmask.mask & 2) != 0;
    k.combine_static = (s.chmask.mask & 8) != 0;
    run_pass(cmd, at, k.view.sun_shadows, false);
}
/// The same draw, before it is recorded: the AO into the game's SSAO image, which the combine is about to sample
/// (only where this frame's SSAO was seen, mask_ssao_stand_in)
void mask_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program&, const DrawArgs&, const DrawTargets& at) {
    if (at.n < 1 || at.color_format[0] != VK_FORMAT_R8G8B8A8_UNORM || !(s.chmask.mask & 1) || s.blend[0].eq_rgb != kBlendMin) return;
    State& k = st();
    if (!k.view.valid || at.width != k.view.width || at.height != k.view.height) return;
    k.combine_frame = texture_frame_no();
    if (!k.ssao || k.ssao_seen != k.combine_frame) return;
    run_pass(cmd, at, false, true);
}
/// The game's SSAO, by what it does: a compute dispatch before this frame's combine that writes one R8 storage image
/// half the scene's size each way. The game's: a generate and four blurs, ping-ponging two
/// images (171c34b219c9c1a5, de8569e5db7cab73, bf75a6300919b337 in Kokiri); the last one's image is what the combine
/// samples. Each is noted (its image the SSAO's); left out (true) from the frame after the AO first went into that image,
/// so a place's first frame still has the game's SSAO, and a frame where the AO did not run has the last one it wrote
bool mask_ssao_stand_in(uint64_t key, Texture* out, uint32_t level, uint32_t layer) {
    if (!(mode() & kAO) || !out || !out->image || out->format != VK_FORMAT_R8_UNORM || !(out->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return false;
    State& k = st();
    if (debug_mode()) return false;   // (a debug picture shows the pass's own values)
    const uint64_t now = texture_frame_no();
    if (!k.view.valid || k.combine_frame == now) return false;   // (after this frame's combine: not the SSAO it samples)
    const uint32_t w = std::max(1u, out->width >> level), h = std::max(1u, out->height >> level);
    const uint32_t hw = (k.view.width + 1) / 2, hh = (k.view.height + 1) / 2;
    if (w + 1 < hw || w > hw + 1 || h + 1 < hh || h > hh + 1) return false;
    k.ssao = out, k.ssao_level = level, k.ssao_layer = layer, k.ssao_seen = now;
    if (std::find(k.ssao_programs.begin(), k.ssao_programs.end(), key) == k.ssao_programs.end() && k.ssao_programs.size() < 64) {
        k.ssao_programs.push_back(key);
        logf("vk: rt mask: the game's SSAO: program %016llx writes the %ux%u R8 image (left out once the traced AO goes there)",
             (unsigned long long)key, w, h);
    }
    const bool out_now = k.ssao_written && now - k.ssao_written <= 2;
    if (out_now && ++k.ssao_left_out % 3000 == 1)
        logf("vk: rt mask: the game's SSAO dispatches left out: %llu so far", (unsigned long long)k.ssao_left_out);
    return out_now;
}
void mask_present() {
    free_dead();
    di::present();   // (the lantern lights' status line: vk_rt_di.cpp)
}

} // namespace mkwvk::rt
