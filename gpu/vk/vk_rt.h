// Ray tracing over the game's own frame: ambient occlusion and sun shadows written into the screen-space light
// mask the game's forward lighting samples, global illumination and reflections. Four parts, one file each, behind this
// interface (docs/dev/reference/ray-tracing.md):
//   vk_rt_scene.cpp  the scene's geometry as acceleration structures (bottom levels from the game's vertex and index
//                    buffers, a top level a frame)
//   vk_rt_mask.cpp   the frame's view (camera, depth, sun), and the AO / sun shadow pass over the mask
//   vk_rt_gi.cpp     global illumination
//   vk_rt_refl.cpp   reflections
//   vk_rt_lamps.cpp  the lamps nearby's shadows, over the lit colour
// The game's frame (Kokiri Forest, v3.0.0-rc.3; docs/dev/reference/ray-tracing.md): a depth pre-pass into the scene's D32F; the game's
// SSAO as compute dispatches (171c34b219c9c1a5, then de8569e5db7cab73 / bf75a6300919b337 blurs) into R8 at half the scene's
// size; the sun's cascades (D16 1600 x 1600); an RGBA8 mask at the scene's size (R: AO, G: sun and character shadow, B: ~1)
// that 1e26755d8cb22dc8 / 99e9ef57bd48daa9 project the characters' shadows into, the trees' (the shadows mod's TREE_MASK), and
// d8180bd8c6ecc77b combines; then the forward lighting draws, which sample that mask.
// Off unless the Graphics tab's Ray tracing rows or RX_VK_RT turn a part on: nothing here may cost a draw anything then (mode() is one load).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "rt_scene_format.h"
#include "vk_draw.h"
#include "vk_internal.h"
#include "vk_state.h"

namespace mkwvk {

struct Texture;
struct Program;

namespace rt {

/// RX_VK_CHECKPOINTS: a marker before a ray tracing pass's GPU work, named in a lost device's report ("rt pass <name>",
/// vk_draw.cpp's checkpoint_kind 'R'; the marker's key is the name's index in a table, never the pointer). `name` is a
/// string literal: the table keeps it, and the report prints it after the frame that set it. Recorded through
/// vk_work.h, as the work after it: before the boundary of a call that records into cmd itself. Nothing is recorded
/// while the checkpoints are off (gpu/vk/tests/rt/rt_checkpoints.cpp: every dispatch and build here has a marker)
template <size_t N> inline void rt_mark(VkCommandBuffer cmd, const char (&name)[N]) {
    checkpoint_name_mark(cmd, name);
}

/// RX_VK_RT_LOG, read once: each part's extra status and probe lines (the sun gate's share, the light blocks, the alpha census, the
/// scene's candidate draws)
inline bool log_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_RT_LOG");
        return e && *e && *e != '0';
    }();
    return on;
}

/// The parts on, read once: RX_VK_RT=<bits> when set (1 ambient occlusion, 2 sun shadows, 4 global illumination, 8 reflections,
/// 16 lamp shadows, 32 lantern lights (which need 4); 15: the four first; 0: off), else the Graphics tab's Ray tracing rows (all off by default)
enum : int { kAO = 1, kShadow = 2, kGI = 4, kLamps = 16, kLanterns = 32 };   // (kRefl = 8 below; the lantern lights ride on global illumination's added term: vk_rt_di.cpp)
int mode();
/// The rows as the next frame takes them (at each present): mode() is the same for the whole of a frame
void latch_mode();
/// Whether a resource let go in frame `frame` may be destroyed at frame `now`: more than 8 presents on, and the GPU has finished
/// everything sent by the present after it was let go (the recordings that named it were all sent by then). Presents alone
/// were the rule once, and a GPU further behind than the wait allows would have lost a buffer in use
bool retired_done(uint64_t frame, uint64_t now);
/// Whether the GPU has finished everything recorded in frame `frame` (sent by the present after it), without retired_done's
/// 8 presents' wait: for a ring slot written by the CPU each frame, to be written again. 0: never used
bool frame_finished(uint64_t frame, uint64_t now);
/// Dynamic resolution moved the scene's size: a history image of ours, `src` (general layout, TRANSFER_SRC), scaled into `dst`
/// (general layout, TRANSFER_DST: a new image of the new size) by a blit of level 0, so the history survives the move. Barriers on
/// both sides (their own: full_barrier leaves out one that follows another). Colour images; NEAREST for what must not be mixed
/// (counts, a 32 bit float format)
void rt_resample(VkCommandBuffer cmd, VkImage src, uint32_t src_w, uint32_t src_h, VkImage dst, uint32_t dst_w, uint32_t dst_h, VkFilter filter);
/// How many times the rows changed (latch_mode)
uint64_t mode_epoch();
/// What every history of the passes is cut by besides the camera (vk_rt_mask.cpp View::cut_epoch): changes when the rows change,
/// when the scene's format does (Native HDR on or off) and when an area is loaded again (its static shadow map drawn anew, a
/// save's reload in the same place included)
uint64_t history_epoch();
inline bool on() { return mode() != 0; }
/// Which build of a pass takes the colour target `format` as the scene's (rt_scene_format.h): the game's B10G11R11, the
/// RGBA16F scene buffer of Native HDR (settings/options.h scene_rgba16f), or kSceneNone, not the scene's colour (vk_rt_scene.cpp)
SceneFormat scene_format(VkFormat format);
inline bool scene_color(VkFormat format) { return scene_format(format) != kSceneNone; }
static_assert(kFormatB10G11R11 == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && kFormatRGBA16F == VK_FORMAT_R16G16B16A16_SFLOAT);
/// RX_VK_RT_DEBUG=<name>: a part's own debug picture instead of its result (each part names its own: "ao", "shadow", "gi",
/// "normal", "tlas", ...); "" when unset
const char* debug_view();

/// A descriptor set layout needed only while the pipeline layouts that take it are made (a pipeline layout keeps what it needs
/// of it): destroyed when the maker returns, whichever way
struct TempSetLayout {
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    TempSetLayout() = default;
    TempSetLayout(const TempSetLayout&) = delete;
    TempSetLayout& operator=(const TempSetLayout&) = delete;
    ~TempSetLayout();   // (vk_rt_scene.cpp: a header calls no vkDestroy*, gpu/vk/tests/recorder/recorder_sync.cpp)
};
/// What a part's maker made before a later step failed, destroyed, each handle set back to none (vk_rt_scene.cpp)
void unmake(VkPipeline& p);
void unmake(VkPipelineLayout& l);
void unmake(VkSampler& s);
inline void unmake(VkBuffer& b, VmaAllocation& m) {
    if (b) destroy_buffer(b, m);
    b = VK_NULL_HANDLE, m = nullptr;
}

/// A draw's targets, as vk_draw.cpp's Targets has them (that struct is private to it)
struct DrawTargets {
    Texture* color[8]{};
    VkFormat color_format[8]{};
    uint32_t color_level[8]{}, color_layer[8]{};
    Texture* depth = nullptr;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    uint32_t depth_level = 0, depth_layer = 0;
    int n = 0;
    uint32_t width = 0, height = 0;
};

// ---- vk_rt_scene.cpp --------------------------------------------------------------------------------------------------
/// Every draw, before it is recorded (its pass may be open: record nothing here). The scene part takes the ones that are
/// the world's geometry (the depth pre-pass's, the skinned ones) and keeps what a bottom level needs
void scene_note_draw(const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// This frame's top level, built (or updated) on the first call of the frame. Call outside a render pass (end_pass first):
/// it records the builds into cmd. VK_NULL_HANDLE: none (no ray tracing on this device, nothing noted yet, a build failed)
VkAccelerationStructureKHR scene_tlas(VkCommandBuffer cmd);
/// Whether the device can trace at all (the extensions and features were there and enabled: vk_main.cpp)
bool scene_supported();
/// The bottom levels keep their triangles for a hit (VK_KHR_ray_tracing_position_fetch is on, they are built with
/// ALLOW_DATA_ACCESS): a shader with `#extension GL_EXT_ray_tracing_position_fetch : require` may call
/// rayQueryGetIntersectionTriangleVertexPositionsEXT(q, true, p) for the hit's three corners in object space; its geometric
/// normal in the world is normalize(cross(mat3(o2w) * (p[1] - p[0]), mat3(o2w) * (p[2] - p[0]))) with
/// o2w = rayQueryGetIntersectionObjectToWorldEXT(q, true), turned to face the ray. False: the shader must not declare it
/// The cut triangles are there (VK_EXT_opacity_micromap is on): a shader may, and for kCutout / kFoliage should, declare
/// `#extension GL_EXT_opacity_micromap : require` and pass gl_RayFlagsForceOpacityMicromap2StateEXT. False: it must not
/// Once a frame, at the game's present (vk_replay.cpp): the frame's notes end, what is unused is let go
void scene_present();
/// Once a frame at the present, when every row is off: after a while the scene's acceleration structures and their buffers are let go
void scene_idle();
// The scene part's
/// An instance's mask in the top level, for a ray's cull mask: the solid world (static models, the terrain); what the game
/// draws with an alpha test (leaves, grass cards, fences: in the structure as whole triangles); the skinned characters
/// (those with an alpha test are kCutout). 0xff takes everything; kOpaque | kSkinned the solid world in view
/// kFoliage: the task/mesh draws that are cards (grass, flowers, ferns, the trees' leaves); only there when the game runs its
/// mesh shaders through the compute fallback (RX_VK_MESH_SHADERS=compute). They are cut by the alpha of the game's textures in
/// the structure itself (opacity micromaps), as kCutout's models are, FOR A SHADER THAT DECLARES THE CAPABILITY:
/// `#extension GL_EXT_opacity_micromap : require` and `gl_RayFlagsForceOpacityMicromap2StateEXT` among the ray's flags
/// (measured on NVIDIA's driver: without them a card is taken whole)
/// What only the sun's cascades drew this frame, three kinds, each with a bit a ray can take alone:
/// kCaster (0x80): the world out of the camera's view, solid: a model the scene's pre-pass has drawn before, and the cascades'
///   solid mesh draws (trunks). For the sun's rays, for reflections and what else looks behind the camera
/// kCascade (0x08), always with kCaster (0x88): the cascades' foliage cards, cut like kFoliage and two-sided: leaves as the
///   sun sees them, whatever the camera shows. Another level of detail than kFoliage's of the same plants
/// kBlocker (0x40): a model only the cascades draw and the camera's pre-pass never has: the game's shadow-only blockers (a
///   sheet over Hyrule Field's forest tunnel), and a caster the camera has not seen yet. For the sun's rays alone
/// The task/mesh draws of the scene that are not cards but solid geometry (Kokiri: the tree house's trunk, a rock arch, vines)
/// are kOpaque
/// kLate: static geometry that writes the scene's depth only after the lighting began (sheets over the paths), a frame late
enum : uint32_t { kOpaque = 0x01, kCutout = 0x02, kSkinned = 0x04, kCascade = 0x08, kFoliage = 0x10, kLate = 0x20, kBlocker = 0x40, kCaster = 0x80 };
bool scene_position_fetch();
bool scene_cuts();
/// The cut classes are cut by baked bits the rays test (vk_rt_hit.h, unless RX_VK_RT_ALPHA=0, where scene_cuts() is false): a shader built with
/// -DALPHA (shaders/rt_alpha.glsl) may take them, with the table and the bits as two storage buffers, rt::hit::table() and rt::hit::bits()
bool scene_alpha();
/// The materials of the top level's instances: a storage buffer of 4096 vec4 records, an instance's custom index
/// (rayQueryGetIntersectionInstanceCustomIndexEXT) the index of its own. rgb: the mean of the material's albedo texture, linear
/// (0.5 grey while it is not known: record 0, and any geometry whose lit draw has not been seen yet); a: that texture's mean alpha,
/// a cutout's coverage (1 when not known). VK_NULL_HANDLE until the first top level was built; bytes: its size
VkBuffer scene_materials(VkDeviceSize* bytes = nullptr);
/// (scene_materials' second block, records 4096 to 8191: a material's emission, record 4096 + its slot. rgb: the light it gives
/// off, linear, to add as is to a hit's lit colour, in the albedo's scale (a white surface under light 1 is 1); a: 1 where the
/// material is known to glow, else 0 and rgb 0. bytes counts both blocks: 131072)
/// After a draw was recorded (its pass still open: end_pass(cmd) first), as mask_after_draw: the scene part's debug picture
/// (RX_VK_RT_DEBUG=tlas, tlasn, tlasd, tlasi: shaders/rt_scene_debug.comp), over the scene's colour once its opaque draws are in
void scene_after_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// Right after a mesh draw's compute fallback wrote its records (vk_draw.cpp fallback_record: outside any pass, after the
/// barrier that follows its stages, before the draw's pass begins again): the capture scene_note_draw asked for, from those
/// records. Before the draw, not after it: no pass of the game's is ended for it, and the barrier the records already had
/// serves it (the records are the thread's one buffer, reset by its next fallback draw behind a barrier of its own)
void scene_fallback_recorded(VkCommandBuffer cmd, const Program& p);
/// After a native mesh draw (vk_draw.cpp): whether the scene part wants its triangles this frame (its bottom level is due to be
/// built again). Then vk_draw.cpp runs the program's compute fallback for the capture alone, drawing nothing, between
/// scene_note_draw and scene_after_draw of that variant. Asked once a draw: the answer is cleared
bool scene_mesh_capture_wanted();
/// The capture of a mesh draw did not run (its fallback was not ready, or left out): what scene_note_draw noted of it is dropped
void scene_mesh_drop();
/// A draw whose vertex rule the scene part does not know (particles, instanced models of another family), by transform
/// feedback (VK_EXT_transform_feedback): after such a draw is recorded, scene_xfb_wanted(p) says once whether its positions are
/// wanted this frame. Then vk_draw.cpp binds a pipeline of the same state whose vertex module is scene_xfb_module(p) (the
/// program's own vertex stage with its position captured; null until read from the program cache), turns the rasterizer off,
/// calls scene_xfb_begin(cmd) (false: no room), records the same draw again and calls scene_xfb_end(cmd), which ends the
/// pass and turns the captured clip positions into the draw's triangles. scene_xfb_drop(): the capture did not run
bool scene_xfb_wanted(const Program& p);
/// (vk_progcache.cpp program_cache_save) A program just translated, its stages' SPIR-V still in memory: the scene part keeps
/// the vertex stage of the ones it may capture by transform feedback, so their capturing stage is made on their first draw
/// and not only once the program cache's file has them
void scene_program_translated(const Program& p, const std::vector<std::vector<uint32_t>>& spirv);
VkShaderModule scene_xfb_module(const Program& p);
bool scene_xfb_begin(VkCommandBuffer cmd);
void scene_xfb_end(VkCommandBuffer cmd);
void scene_xfb_drop();
/// (longshot, #1449) The temporal chain's motion capture (vk_temporal.h temporal_capture_take) takes the same capture into a
/// buffer of its own: whether the device's transform feedback was made (asked for with the ray tracing extensions), and its
/// begin and end around a draw recorded in an open pass, through the recorder as the draw itself. The pass stays open: the
/// positions are read at the upscale
bool xfb_available();
/// scene_xfb_module by a program's key and variant: a ray tracing lit variant (vk_rt_lit.cpp make: its variant number is the
/// plain program's XOR lit_mark) has the plain program's vertex stage, which the program cache keeps
/// extra 1: the module that also captures the stage's outputs at Locations 6, 8 and 10 (64 bytes a vertex: the motion
/// capture's flow-map water, vk_temporal.h CaptureFlow); extra 2: the one that also captures its output at Location 6 (32 bytes a
/// vertex: a fragment-stage scroll, CaptureScroll)
VkShaderModule scene_xfb_module_of(uint64_t key, uint64_t variant, int extra = 0);
void xfb_capture_begin(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size);
void xfb_capture_end(VkCommandBuffer cmd);
/// vk_main.cpp create_device, unless RX_VK_RT=0: the ray tracing extensions asked for when the device lists them all
/// (VK_KHR_acceleration_structure, VK_KHR_ray_query, VK_KHR_deferred_host_operations), their feature structures chained for the
/// query and the device, what is not used of them turned off after the query, and their functions loaded once the device is made
void scene_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
void scene_device_features(void**& tail);
void scene_device_features_checked();
void scene_device_made();
/// vk_memory.cpp: the usage added to the buffers guest memory is seen through (the imported pools and their VRAM mirrors), so
/// that bottom levels are built from the game's vertex and index buffers in place; 0 when the device does not trace
VkBufferUsageFlags scene_buffer_usage();

// ---- vk_rt_mask.cpp ---------------------------------------------------------------------------------------------------
/// The frame's view, for every part: taken from the scene's draws (vk_temporal.cpp's rule: the vertex stage's uniform
/// buffer 3 holds the view-projection at 0x30, row major, clip = M * position)
/// The least a scene is, in pixels: the game draws a 128 x 128 environment probe before the scene, some frames, with cameras
/// of its own (Market_Child: at the player, 3.8 m from the scene's camera), and a model's portrait or a reflection is smaller
/// than the scene too. Neither the view (mask_note_draw) nor the scene part takes a target under it. 1280 x 720 at a third,
/// the lowest dynamic resolution, is 427 x 240
constexpr uint64_t kSceneMinArea = 320 * 180;

struct View {
    bool valid = false;
    uint64_t frame = 0;                 // (texture_frame_no() when taken)
    float view_proj[16]{};              // (world to clip, this frame, as drawn)
    float inv_view_proj[16]{};          // (clip to world)
    float prev_view_proj[16]{};         // (the frame before's; this frame's when there was none)
    float eye[3]{};                     // (the camera's place in the world)
    float sun[3]{};                     // (towards the sun, world space, unit length)
    bool sun_known = false;
    Texture* depth = nullptr;           // (the scene's depth target)
    uint32_t width = 0, height = 0;     // (the scene's size)
    // the pieces the view-projection is made of, row major: world to view (the camera looks down -z,
    // y up), view to clip (OpenGL's: clip z from -w to w, the depth buffer holds z / w * 0.5 + 0.5), and the upscaler's
    // sub-pixel jitter in it (clip space: what the picture's centre is moved by, as vk_temporal.cpp's Camera::jitter; 0
    // without DLSS / FSR). view_proj and prev_view_proj are as drawn, jitter included: a depth texel of the frame goes back
    // to the world through inv_view_proj exactly, and a world point lands in the frame before's texels through prev_view_proj
    float view_mat[16]{};
    float proj[16]{};
    float jitter[2]{}, prev_jitter[2]{};
    float near_z = 0;                   // (the projection's near plane, 0 when it does not read as a plain perspective one)
    // (the game shadows the sun in this scene: its mask's combine wrote the cascades' shadow, as of the last frame's combine.
    // False inside (the Deku Tree): no sun there, and `sun` is still the last area's)
    bool sun_shadows = false;
    // Counts the cuts: a camera that moved more than a few metres between two frames (a teleport, a new area, a cut scene), a gap
    // of frames (a loading screen, the menu), or the Ray tracing rows changing. A part that keeps a history over frames
    // drops it when the number it saw is not this one (its samples are another place's or another time's)
    uint64_t cut_epoch = 0;
    // A screen texel (x right, y down, at its centre) and its depth: uv = (texel + 0.5) / size,
    // clip = (uv.x * 2 - 1, 1 - uv.y * 2, depth * 2 - 1, 1), world = inv_view_proj * clip, then / w (shaders: row_major)
};
const View& view();
void mask_note_draw(const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// After a draw was recorded (its pass still open: end_pass(cmd) before recording anything else). The mask part acts after
/// the draw that completes the light mask
void mask_after_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// After a dispatch was recorded (the game's SSAO is compute): nothing to do now, its call site in vk_draw.cpp can go
/// Before the light mask's combine is recorded: the traced AO into the game's SSAO image
void mask_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// a compute dispatch that writes one storage image (its texture, level, layer): true when it is the game's SSAO and is left
/// out, the traced AO standing in for it (vk_rt_mask.cpp)
bool mask_ssao_stand_in(uint64_t key, Texture* out, uint32_t level, uint32_t layer);
void mask_present();

// ---- vk_rt_gi.cpp -----------------------------------------------------------------------------------------------------
// The bounce light's way into the game's lighting programs (rt_gi_spirv.h, docs/dev/reference/ray-tracing.md):
/// A fragment stage's SPIR-V as read from the program cache, before its module is made (vk_progcache.cpp). With the GI bit
/// the term is added where the program has the hemisphere ambient; true: added, and the program takes set 1 (Program::rt_gi)
bool gi_patch_fragment(std::vector<uint32_t>& spirv);
/// Set 1 of a program whose fragment stage has the term (vk_draw.cpp ensure_layout): one combined image sampler
VkDescriptorSetLayout gi_set_layout();
/// Before a draw is recorded, with the recording (its pass may be open: the gi part ends it when it records something)
void gi_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// After a draw's own descriptors are bound, for a program with Program::rt_gi: its set 1. `blended`: the draw blends into its
/// target (the water's surface, a translucent): the light at its pixels is of the opaque surface behind it (the depth has no water),
/// so it gets the game's own ambient (the black and white texels), not that surface's scale and added light
void gi_bind_set(VkCommandBuffer cmd, const Program& p, const DrawTargets& at, bool blended);

// ---- vk_rt_lamps.cpp --------------------------------------------------------------------------------------------------
/// Before a draw is recorded (its pass may be open: ended here when something is recorded). Lamp shadows (kLamps): a lit draw's
/// light table is read once a frame, and before the fog's composite the lit colour has the light of the lamps whose rays are
/// stopped taken out. Without the bit each call is one load
void lamps_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);

// ---- vk_rt_lit.cpp ----------------------------------------------------------------------------------------------------
/// Whether a part's own sets are made, for the variants that bind them (vk_rt_lit.cpp): 0 not yet (made at the first draw after its
/// row is on), 1 made, 2 could not be made (no variant takes its patch: the program would name a set nothing binds)
int gi_state();
int refl_state();
/// The lit variants (the rows that change the game's own lighting programs, global illumination and reflections, change while
/// the game runs): a copy of a program with its fragment stage patched (gi_patch_fragment, refl_patch_fragment) as the rows are
/// now, made on a worker (behind the game's own builds) the first time a draw asks, kept for the session. null: no row wants one, the program takes no patch,
/// or it is not made yet (a later draw asks again). The caller draws with it only when its pipelines are made (its graphics
/// pipeline, and on the mesh fallback its compute pipelines), each on a worker behind the game's own builds: the program's own
/// is drawn with until then, so a row switched on shows no gap and no draw waits
/// `coated`: the draw takes a mod's coat (vk_coat.h coat::takes), whose patch is a bit of the variant beside the rows'.
/// `ask` false: only a variant drawn with before, none made
Program* lit_variant(const Program& plain, bool coated, bool ask = true);
/// What a draw tries, nth 0 to 2, the first whose pipelines are made: the variant wanted (asked for); while that one is being made, the
/// one with the coat last drawn with, whatever rows it has (a row switched changes the light, never takes the coat away: a row's set
/// is neutral while the row is off); else the rows' own (a coat coming takes no traced light away). null: none in that place
Program* lit_choice(const Program& plain, bool coated, bool rows, int nth);
/// A variant of plain drawn with (the render thread's). One with the coat comes in from its first draw, or goes on where the one before
/// it was
void lit_drawn(const Program& plain, Program& variant);
/// Once a present: the variants of the coat drawn with for the first time lately come in a step (Program::coat_fade)
void lit_present();
/// The variant numbers of a program's lit variants: the plain program's XOR this, bits as lit_variant() makes them
/// (0 to 7: XORed in, not OR'ed, as the mark's own bits lie where theirs go: two variants of one number would share their pipelines)
constexpr uint64_t lit_mark(int bits) { return 0x5254000000004c49ull ^ static_cast<uint64_t>(bits) << 48; }
static_assert([] {
    for (int a = 0; a < 8; a++)
        for (int b = 0; b < a; b++)
            if (lit_mark(a) == lit_mark(b)) return false;
    return true;
}(), "each kind of lit variant has a number of its own");

// ---- vk_rt_refl.cpp ---------------------------------------------------------------------------------------------------
// RX_VK_RT bit 8: ray-traced specular reflections. A ray is traced inside the game's lit programs,
// at their specular environment lookup (rt_refl_spirv.h, docs/dev/reference/ray-tracing.md), along the lookup's own reflection vector
enum : int { kRefl = 8 };
/// A fragment stage's SPIR-V as read from the program cache, after gi_patch_fragment and before its module is made
/// (vk_progcache.cpp). With the bit, the traced lookup is linked in where the program has the specular environment lookup;
/// returns the descriptor set the program then takes for it (Program::rt_refl: 2 after gi's term, else 1), 0: left alone
uint32_t refl_patch_fragment(std::vector<uint32_t>& spirv, bool after_gi);
/// That set of a program with the traced lookup (vk_draw.cpp ensure_layout)
VkDescriptorSetLayout refl_set_layout();
/// Before a draw is recorded, with the recording (its pass may be open: ended here when something is recorded)
void refl_before_draw(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const DrawTargets& at);
/// After a draw's own descriptors are bound, for a program with Program::rt_refl: its set
void refl_bind_set(VkCommandBuffer cmd, const Program& p, const DrawTargets& at);
/// After a dispatch was recorded: RX_VK_RT_DEBUG's reflection pictures go over the scene's colour
void refl_after_dispatch(VkCommandBuffer cmd, const NvnState& s, const Program& p);

} // namespace rt
} // namespace mkwvk
