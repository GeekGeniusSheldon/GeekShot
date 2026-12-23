// Textures (vk_texture.cpp): one VkImage per texture storage, with every level and layer, the way the GPU sees the
// game's memory. Draws sample views of it, passes render into views of one level and layer, copies and clears
// address it by level and layer. Replaces the first version's image per level and layer (vk_image.cpp), which could
// not sample arrays, cube maps, 3D textures or mip chains.
//
// After totk-pc-recomp's runtime/vk_texture.c (MIT): images keyed by storage address plus descriptor, uploads on first
// use and again when the CPU wrote the storage (page write generations, vk_memory.cpp), no re-upload once the GPU
// wrote the image (it is the content then), every image in GENERAL layout. ASTC, which desktop NVIDIA GPUs do not
// sample, is decoded on the GPU from its block-linear storage by Eden's decoder (host_shaders/astc_decoder.comp,
// with the Switch 2 GOB swizzle); other formats are unswizzled on the CPU straight into the staging memory.
#pragma once

#include <memory>
#include <string>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "vk_internal.h"

namespace mkwvk {
namespace texel_codec { struct Plan; }   // (texel_codec.h: which view a texel descriptor binds and how its shader reads it)

struct PackImage;   // (longshot: a texture pack's image, vk_texture.cpp; texture_pack.h)

struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;   // the image's own format (views may be others of its class)
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    uint64_t layout_cmd_rec = 0;   // (recording id when r.cmd first transitioned layout; guards r.upload ordering)
    VkImageLayout layout_before_cmd = VK_IMAGE_LAYOUT_GENERAL;
    VkImageUsageFlags usage = 0;
    VkImageCreateFlags create_flags = 0;   // (longshot: as its image was made, for the compaction's copy of it)
    uint32_t width = 1, height = 1, depth = 1, levels = 1, layers = 1;   // the image's (after skip)
    uint32_t skip = 0;        // top levels of the texture left out (huge textures: RX_VK_TEX_MAX_DIM, _MAX_MB)
    // (a huge array kept whole as a sparse resident image instead: each layer gets device memory when it is first
    // written, so only what the game streams in costs VRAM. MKW's terrain arrays, 8192 x 8192 x 68 BC6H: 5.8 GB
    // each, written by the GPU's copies into level 0, which a texture with its top level left out lost)
    bool sparse = false;
    std::vector<std::vector<uint8_t>> tiles;    // (per layer and level: which of its sparse blocks have memory)
    std::vector<uint8_t> tail_bound;            // (per layer, or [0] with SINGLE_MIPTAIL: its mip tail has memory)
    std::vector<VkDeviceMemory> sparse_chunks;  // (the device memory blocks are taken from, 64 MB at a time)
    VkDeviceSize chunk_used = 0;
    struct SparseFree { VkDeviceMemory memory; VkDeviceSize offset, size; };
    std::vector<SparseFree> sparse_free;        // (taken for binds that failed: given out again before the chunks)
    VkSparseImageMemoryRequirements sparse_req{};
    uint32_t sparse_type = 0;
    VkDeviceSize sparse_align = 0;
    uint64_t sparse_tl = 0;   // (the binds' timeline value its latest bind signals: its memory is not freed before it)
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool cube = false;        // CUBE_COMPATIBLE
    bool astc = false;        // ASTC blocks decoded into RGBA8 (block_w x block_h)
    bool bc = false;          // (and kept as BC3 or BC7: big ones, re-encoded on the GPU after decoding; vk_texture.cpp)
    bool bc_resized = false;  // (longshot-amd: its BC image is a resized copy, uneven block levels on AMD; vk_texture.cpp)
    int block_w = 1, block_h = 1, bpb = 0;   // the storage's blocks
    // the game's texture
    uint64_t gpu = 0, guest = 0, guest_size = 0;   // storage (GPU address, guest address, bytes)
    nvn_texdesc d{};
    nvn_texlayout L{};
    int nvn_format = 0;       // the format it was made for
    // contents
    bool uploaded = false;    // from guest memory, as of upload_gen
    uint64_t upload_gen = 0;
    uint64_t retry_frame = 0;   // (longshot) an image whose upload failed: tried again from this frame (vk_texture.cpp)
    std::vector<std::pair<uint64_t, uint64_t>> retry_dirty;   // (and, over one the GPU wrote, the ranges that upload had to take)
    uint64_t map_sig = 0;     // (a texture in a virtual pool: its pages' mapping when last uploaded)
    std::vector<uint64_t> page_map;   // (and each 64 KB page's guest address then: what a remap changed)
    struct Run { uint64_t off, guest, n; };   // (and its storage as runs of contiguous guest memory)
    std::vector<Run> runs;
    uint32_t runs_maps_gen = ~0u;             // (the GPU mappings' generation the runs were made at)
    bool gpu_written = false; // the GPU rendered, copied or stored into it: the image is the content
    bool only_cleared = false; // (longshot) all the GPU did was clear it: what the CPU writes after still counts (a font cache's glyphs)
    bool image_empty = false;  // (RX_VK_ASTC_BC1, RX_VK_ASTC_BC5) its image made again holds nothing: the next upload is whole
    uint64_t gpu_gen = 0;     // (the memory generation when the GPU last wrote it: CPU writes after it are taken)
    bool released = false;    // its texture was finalized after the GPU wrote it: CPU writes count again
    uint64_t release_gen = 0;
    uint64_t gpu_draw_value = 0;   // (last recording that wrote the image, for byte-exact storage invalidation)
    uint64_t gpu_wrote_seen = 0;   // (the newest finished GPU write into its storage it was uploaded after)
    uint64_t last_written = 0;     // (the frame the GPU last wrote it: a render target, each frame it is used)
    uint64_t first_written = 0;    // (the frame its GPU contents began: written in that frame alone, a table the game baked)
    uint64_t written_back_for = 0; // (the last_written its texels went into guest memory for: drawn_writeback.h)
    bool writeback_noted = false;  // (in the list of textures waiting for that)
    bool retiring = false;         // (evicted, its write-back's copies on the GPU: evict_retire.h; still found and used as any)
    uint64_t written_back_hash = 0; // (its memory's hash after that write-back: still its own texels there, or the CPU's since)
    uint64_t verify_hash = 0;      // (RX_VK_VERIFY_DIM: its guest memory's hash when last uploaded)
    uint64_t blocks_hash = 0;      // (longshot) decoded ASTC: its blocks' hash at its last whole upload, 0 when unknown (astc_reuse.h)
    bool freed_listed = false;     // (finalized by the game and listed by blocks_hash: its image may serve a new texture)
    bool reuse_retire = false;     // (its image served one: it goes at the next texture_frame unless used again first)
    PackImage* pack = nullptr;     // (longshot) a texture pack's image its sampled views use instead: texture_pack.h
    uint64_t pack_size = 0, pack_hash = 0;   // (and the size and full hash of the uploaded bytes that image replaces)
    uint32_t checked_epoch = 0;
    uint64_t last_frame = 0;  // the present it was last used in (the cache's age)
    std::atomic<uint8_t> sieve_visited{0}; // (longshot) SIEVE (NSDI 2024) revisited bit: atomic for parallel recording fast path
    uint64_t first_render_frame = 0;   // the present it was first rendered into in (0: never)
    uint64_t last_value = 0;  // the timeline value of the last submission that used it
    uint64_t bytes = 0;       // device memory it holds (the texels', or a sparse image's chunks)
    uint64_t pad = 0;         // (what the allocator gave it beyond that: padding and alignment; counted in the budget with bytes)
    uint32_t id = 0;          // (its creation number: diagnostics tell images at one address apart)
    uint64_t first_seen = 0;  // (the present it was made at)
    uint64_t owned_frame = 0; // (the present its storage was last noted as render targets' (gpu_owned))
    uint32_t key_layout = 0, key_cls = 0;   // (the key's storage layout and format class)
    bool vw_listed = false;   // (in the list of GPU-written textures of virtual pools: texture_flush_to_guest)
    uint64_t pool_key = 0;    // (a render target's image: its create info's key in the pool it goes to when the texture does)
    uint64_t live_key = 0;    // (RX_VK_DYNAMIC_TARGET_POOL_HOLD: counted alive under this key until it goes)
    std::unordered_map<uint64_t, VkImageView> views;
    uint64_t view_failed_frame = 0;   // (transient allocation failure: retry uncached views next frame, keep cached ones usable)
    struct BlockAttachment {
        VkImage image;
        VmaAllocation allocation;
        VkFormat format;
        uint32_t level;
    };
    std::vector<BlockAttachment> block_attachments;
};

/// Makes texels [x, x + w) x [y, y + h) of level `level`, layers [first, first + count), of a sparse texture resident
/// (device memory bound to the sparse blocks they fall in) before anything writes them; true when they are (always,
/// for a texture that is not sparse). Without a rectangle: all of those layers, every level.
bool texture_resident(Texture* tex, uint32_t level, uint32_t first, uint32_t count, uint32_t x, uint32_t y, uint32_t w,
                      uint32_t h);
bool texture_resident(Texture* tex, uint32_t first, uint32_t count);
void texture_resident_queue(Texture* tex, uint32_t level, uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void texture_resident_flush(Texture* tex);
/// What the replay's recording is: the main command buffer, and the one uploads and new images' layout changes go to
/// (submitted right before it, so nothing has to end a render pass for them)
void texture_begin_recording(VkCommandBuffer upload_cmd, uint64_t value);
/// true when anything was recorded into the upload command buffer since texture_begin_recording
bool texture_uploads_recorded();
/// (longshot) Before an upload command buffer ends mid-recording (replay_flush_upload): the texel route's pending BC3 group is
/// recorded into it, so none is left for a command buffer that is no longer recording
void texture_upload_chunk_ending();
/// The recording's upload command buffer, to record into (its first use orders it after the work before)
VkCommandBuffer upload_command_buffer();
/// Before a texture copy writes a texture kept as BC, or reads one whose blocks a raw copy or blit would not take as they are:
/// one kept as BC1 or BC5 is made BC3 (BC7 where that is on) and uploaded whole; any other is left as it is. false: it could
/// not be, and the copy is not to be made
bool texture_for_copy(Texture* tex);
/// A copy of an uncompressed region (decoded ASTC kept as RGBA8, or another colour texture) into a texture kept as BC3 (BC7):
/// through the encoder
bool texture_copy_into_bc(VkCommandBuffer cmd, Texture* src, uint32_t src_level, uint32_t src_layer, int sx, int sy,
                          Texture* dst, uint32_t dst_level, uint32_t dst_layer, int dx, int dy, uint32_t w, uint32_t h,
                          uint32_t layers);
/// A texture already found used again (its age, and its contents from guest memory when written since: texture_get's
/// second half)
Texture* texture_touch(Texture* tex, bool for_sampling);
/// texture_touch without the lock where it has nothing more to do (its contents up to date for this submission):
/// false when the full texture_touch is needed
bool texture_touch_quick(Texture* tex, bool for_sampling);
/// Changes with every submission (a texture touched in it is not checked again in it)
uint32_t texture_epoch();
/// Changes whenever a texture is destroyed (pointers to textures kept elsewhere go stale)
uint64_t texture_destroy_generation();
/// (longshot) Changes whenever a texture pack's override comes or goes, or its image becomes ready: the views texture_view_of
/// resolved go stale (vk_texture.cpp; texture_pack.h)
uint64_t texture_pack_generation();
/// (RX_VK_EXACT_STALE) Whether what was resolved to the texture of creation number `id` at generation `since`
/// still stands at generation `now` (texture_destroy_generation()): no generation between the two is that texture's going
/// or one that makes every resolved view stale. False for id 0 (nothing was resolved) and past what the log holds.
bool texture_still_resolved(uint32_t id, uint64_t since, uint64_t now);
/// (longshot) Whether t, listed at gpu, is still that texture with that image: not destroyed since (t is only compared until
/// it is found, so a freed one is never read). Replay thread
bool texture_alive(uint64_t gpu, const Texture* t, VkImage image);
// (longshot, RX_VK_FRAME_TRACE: time no other column has; totals in ns, the trace takes their differences)
int64_t texture_readback_wait_ns();   // (a read-back's submit and wait for the GPU: the write-backs before an eviction)
void texture_step_times(int64_t out[8]);
void texture_pool_counts(int64_t out[9]);   // (TEST, local: vk_texture.cpp)
int64_t texture_frame_ns();           // (texture_frame as a whole: each present's eviction, compaction and sweeps)
/// The texture an NVN texture's storage is (made and uploaded at first use, uploaded again when the CPU wrote its
/// storage since). null for formats and targets that have no image (buffers, unknown formats).
struct OutputTrialBacking {
    struct Image {
        VkImage image{};
        VmaAllocation allocation{};
        VkImageCreateInfo shape{};
        VkImageView view{};
        uint64_t serial{};
        uint64_t gpu{};
    };
    Image images[3]{};
    OutputTrialBacking() = default;
    OutputTrialBacking(const OutputTrialBacking&) = delete;
    OutputTrialBacking& operator=(const OutputTrialBacking&) = delete;
    ~OutputTrialBacking();
    bool matches(uint64_t serial, VkImage image) const;
};
std::unique_ptr<OutputTrialBacking> output_probe_backing(const nvn_tex* targets, bool fail_second,
                                                        unsigned& made, uint64_t& bytes);
void take_output_trial_image(const nvn_tex* t, const VkImageCreateInfo& shape, VkImage& image, VmaAllocation& allocation);
Texture* texture_get(const nvn_tex* t, bool for_sampling);
/// (longshot, RX_VK_TEX_AHEAD: texture_ahead.h) Textures made and uploaded before their first draw, while the frames are
/// light. The host's announcements: a texture the game made, and one it released (any thread)
void texture_ahead_made(const nvn_tex* t);
void texture_ahead_gone(const nvn_tex* t);
/// (longshot, RX_VK_TEX_STREAM_QUEUE) Priority-2 proactive notification when a texture is registered into the NVN pool
void texture_stream_registered(const nvn_tex* t);
/// (longshot, RX_VK_TEX_STREAM_QUEUE) Previous frame duration in ms so proactive P2 yields when frames are heavy
void texture_stream_frame_ms(double ms);
/// (longshot, RX_VK_TEX_STREAM_QUEUE) True if `gpu` was intentionally deferred to P1 DemandQueue by the most recent texture_get()
bool texture_was_deferred(uint64_t gpu);
/// Once a game frame, with the frame's draws: the next frame's allowance, and the list of textures drawn kept
void texture_ahead_frame(int64_t draws);
/// In a submission's recording (its uploads have their command buffer), before its commands: what the allowance lets through
void texture_ahead_run();
/// A view of it: the view's levels and layers (all when v is null), as view_type, in the view's format
/// (attachment: one level, one layer; storage: one level, every layer, in a storage-capable format)
enum class ViewUse { Sample, Attachment, Storage };
struct TextureAttachment {
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImage blocks = VK_NULL_HANDLE;   // A separate attachment holding the encoded blocks of a 3D BC mip
};
TextureAttachment texture_attachment(Texture* tex, const nvn_tex* t, const nvn_view* v);
void copy_block_attachment(VkCommandBuffer cmd, const Texture& tex, VkImage blocks, uint32_t level, uint32_t slice,
                           bool to_attachment);
VkImageView texture_view(Texture* tex, const nvn_tex* t, const nvn_view* v, VkImageViewType view_type, ViewUse use,
                         VkFormat* format_out = nullptr, VkFormat force_format = VK_FORMAT_UNDEFINED);
/// (longshot) Whether texture_view's sampled view of (t, v) over tex moves red, green or blue: the components it really
/// uses (the texture's or the view's swizzle, and the renderer's own changes, RX_VK_9E5_SWAP's too)
bool texture_sampled_moves_rgb(const Texture* tex, const nvn_tex* t, const nvn_view* v);
/// (longshot) A 2D view of level 0, layer 0, in `format` (another of the image's class: the image MUTABLE_FORMAT) for `usage`
/// alone, with identity components: cached with the texture and destroyed with it; a failed allocation is retried on a
/// later frame (vk_effects.cpp: the RGB9E5 input's sampled and R32UI storage views). VK_NULL_HANDLE when none is made
VkImageView texture_level0_view(Texture* tex, VkFormat format, VkImageUsageFlags usage);
/// (longshot) The format rules texture_get and texture_view follow (vk_texture.cpp), shared with the pipeline state list
VkFormat image_format_of(VkFormat vf, bool astc_decoded);
VkFormat view_format_of(VkFormat image, bool astc_decoded, bool bc, int view_nvn, ViewUse use, VkFormat force_format);
/// (longshot) A view's NVN format over a texture of NVN format tex_nvn: R11G11B10F over one of the game's R11G11B10F targets that
/// the host made RGBX16F (host/scene_format.h: the scene's light, when a mod's tone map asks for it) is the texture's own, the format it holds; any
/// other as it is
inline int scene_view_format(int tex_nvn, int view_nvn) {
    return view_nvn == NVN_FORMAT_R11G11B10F && tex_nvn == NVN_FORMAT_RGBX16F ? tex_nvn : view_nvn;
}
/// The format a draw renders in on this device, into a texture of NVN format tex_nvn through a view of NVN format view_nvn
VkFormat attachment_format(int tex_nvn, int view_nvn);
/// The view format an NVN texture and view sample / render in
int view_nvn_format(const nvn_tex* t, const nvn_view* v);
/// The level and layer a view starts at (the texture's levels)
unsigned view_level(const nvn_view* v);
/// The image level of a texture level (the levels a texture left out read as its first)
unsigned image_level(const Texture* tex, unsigned level);
unsigned view_layer(const nvn_view* v);
/// The GPU wrote it (in the submission being recorded)
void texture_written(Texture* tex, const char* why = "?");   // (why: who wrote it)
/// The GPU writes [gpu, gpu + size) in the submission being recorded (a storage buffer, a buffer copy): textures over
/// it are uploaded again from guest memory once that submission is done
void texture_gpu_wrote(uint64_t gpu, uint64_t size);
/// The program the replay draws or dispatches with next (RX_VK_WATCH_TEX / RX_VK_WATCH_DIM logs name it)
void texture_watch_prog(uint64_t prog);
/// A pass renders into it (first_render_frame)
void texture_rendered(Texture* tex);
/// The presents so far (the frame number textures are aged by)
uint64_t texture_frame_no();
/// A texel buffer view over guest memory (texture targets of NVN_TEXTURE_TARGET_BUFFER, and image buffers), as plan says
/// (texel_codec.h; vk_shader.h texel_plan for a count-1 descriptor, texel_plan_native for an array): a view of plan.view (the
/// format's own, an alias, a typed access's declared format, or a carrier R8, R16 or R32 UINT) over the texture's bytes from t->gpu,
/// keyed (format, offset, range) with its backing, so a carrier's and a native view of one backing coexist and
/// release_texel_buffer_views takes both. Its range: whole texels, at most maxTexelBufferElements of the view's elements (elements
/// of plan.element_bytes, else the bound format's bpb; a longer view binds whole only as pieces, texel_piece_views). plan.zero: a
/// 16-byte view of plan.view over zeros (texel_zero_view), no binding. plan.view UNDEFINED, or nothing bound: VK_NULL_HANDLE (the
/// caller binds the stand-in where null_dummies_on). Without texel codecs the plan is the format's own view and nothing changes
VkBufferView texel_buffer_view(const nvn_tex* t, const nvn_view* v, bool storage, const texel_codec::Plan& plan);
/// (TexelDesc) Whether the null descriptors' stand-ins are made and bound (null_dummies.h wanted): on Apple without nullDescriptor
bool null_dummies_on();
/// (TexelDesc) The texel stand-in of format f (null_dummies.h texel_zero_format gives it): a 16-byte view of f over zeros with both
/// texel usages, cached for the run; the storage ones over other bytes than the uniform ones. VK_NULL_HANDLE where no stand-ins are
/// made (null_dummies_on false: before, as with nullDescriptor) or f has none. Any recording thread
VkBufferView texel_zero_view(VkFormat f, bool storage);
/// (TexelDesc) The image and sampler stand-ins (null_dummies.h; reports/2026-11-14-null-descriptors-design.md 3.1, 3.6, 3.7), made
/// once by null_dummies_make and read by vk_draw.cpp build_descriptors. VK_NULL_HANDLE where none is made (another device, or a
/// combination the device lacks: logged at startup as an error)
struct NullDummies {
    static constexpr uint32_t kViewTypes = 7, kClasses = 3, kStorageFormats = 9;   // (null_dummies.h's: asserted there)
    VkImageView sampled[kViewTypes][kClasses][2]{};   // [VkImageViewType][null_dummies::SampledClass][multisample]
    VkImageView storage[kViewTypes][kStorageFormats]{};   // [VkImageViewType][null_dummies::storage_index]
    VkSampler null_sampler = VK_NULL_HANDLE;           // (a stand-in element's: nearest, clamp to edge, LOD 0)
    VkSampler null_compare_sampler = VK_NULL_HANDLE;   // (a depth stand-in's: the same, comparing NEVER: reads 0)
    VkSampler default_sampler = VK_NULL_HANDLE;           // (a real view whose sampler could not be made: linear, repeat)
    VkSampler default_compare_sampler = VK_NULL_HANDLE;   // (the same comparing LESS_OR_EQUAL)
    bool made = false;
    // (vk_draw.cpp make_dummies, main's #403) the generic 1x1 RGBA8 view of each VkImageViewType, made on every device without
    // nullDescriptor whether or not the stand-ins above are: what build_descriptors binds where no stand-in is
    VkImageView view[kViewTypes]{};
    VkImageView depth_view[kViewTypes]{};   // (main's: the depth-format 1x1 view of each type, for a depth sampler where no stand-in is)
};
/// Makes them where null_dummies_on (once: true from then on; false where none are wanted): 1x1 zero images by kind and format,
/// their views, the texel zero views and four samplers, each combination checked first with
/// vkGetPhysicalDeviceImageFormatProperties, with one clear submit of its own waited for. A combination that cannot be made is
/// logged as an error naming it. The replay thread, before the first recording (vk_draw.cpp make_stand_ins)
bool null_dummies_make(NullDummies* out);
/// (longshot) The guest bytes such a view covers, as texel_buffer_view binds them (from t->gpu, size bytes), its format and bytes per
/// texel; false: no view. texel_buffer_view's, and the operation resolver's (vk_draw.cpp draw_demands)
bool texel_buffer_extent(const nvn_tex* t, const nvn_view* v, VkFormat* f, uint32_t* bpb, uint64_t* size);
/// (C0; TexelDesc, L3, fills the body) How many piece views texel_piece_views would write for this texel descriptor element now,
/// binding nothing. SegBind's SegSig builder asks it for each count-1 texel descriptor (vk_shader.h SegSig, TexBuf / ImgBuf entries).
/// 1 unless the element's bytes, as texel_buffer_view binds them under plan (from t->gpu, texel_buffer_extent's size, in elements of
/// plan's carrier or alias where it has one), either cross a segment's cut (gpu_span_layout; span_segments::texel_pieces cuts
/// them in those elements, at 16-byte-aligned offsets), or, on Apple only, hold more elements than maxTexelBufferElements (one view
/// per run of at most that many, native and codec views alike, by the parent's gate decision; elsewhere such a view stays clamped
/// as today). Never 0. Off Apple, and with no domain (gpu_span_any() false) and no over-long view, it is 1: the common path. Any
/// recording thread; it takes the span-layout lock only when gpu_span_any(). C0's stub returns 1
uint32_t texel_view_pieces(const nvn_tex* t, const nvn_view* v, bool storage, const texel_codec::Plan& plan);
/// (C0; TexelDesc fills the body) The piece views of such an element, out[0 .. pieces) in ascending guest order: each a VkBufferView
/// of format plan.view over one piece (gpu_span's import buffer for a cut, a run of maxTexelBufferElements elements for an
/// over-long view), offsets on minTexelBufferOffsetAlignment, ranges in whole elements, cached with their backing as
/// texel_buffer_view's views are (released by release_texel_buffer_views). pieces: the count the variant was translated for (its
/// SegSig entry); another count now, or any piece that cannot be viewed, is a failure. true: all pieces written. false: nothing to
/// bind (out unspecified). The caller then makes the whole element absent: every slot gets the null-dummies zero view of the
/// variant's answer and its presence bit is cleared (null design 3.5; numbering in shader_recompiler/backend/bindings.h), logged and
/// counted; never VK_NULL_HANDLE where dev.null_descriptor is false, never a partial array. A storage element marks what it covers
/// written (texture_gpu_wrote), as texel_buffer_view does. Recording threads, after the operation's admission. C0's stub returns
/// false and logs it: it is asked only once texel_view_pieces says more than 1, which the stub never does
bool texel_piece_views(const nvn_tex* t, const nvn_view* v, bool storage, const texel_codec::Plan& plan, uint32_t pieces,
                       VkBufferView* out);
/// (longshot) The guest bytes an upload of t's image binds when it takes the GPU unswizzle (vk_texture.cpp upload_unswizzle_gpu's
/// source: from t->gpu, size bytes), from the same shape test, with no image made and nothing bound; false: it never takes it.
/// The operation resolver's (vk_draw.cpp descriptor_demands, upscale_stub_demands; vk_replay.cpp texture_admit): a texture an
/// operation samples or writes may be uploaded as it is resolved
bool texture_unswizzle_source(const nvn_tex* t, uint64_t* gpu, uint64_t* size);
/// Release an imported buffer's views immediately before its completed destruction (memory.cpp).
void release_texel_buffer_views(VkBuffer buffer);
/// The texture whose image was rendered for the window (present): t's own, or one rendered at its storage
Texture* texture_for_present(const nvn_tex* t);
void texture_complete_writes(uint64_t completed);
/// Ages the cache by one present; images nothing used for a while go, after the work that last read them
void texture_frame(uint64_t completed_value);
/// (longshot, #1879: vk_replay.cpp submit_refused_tell, any thread) The driver refused a submit for want of memory: the next
/// texture_frame frees every idle staging arena and the reaper's whole queue
void texture_memory_refused();
/// (RX_VK_TEX_BTREE_GET_FAST=check) Logs the dual-shadow parity summary when the window closes.
void texture_btree_fast_close();
void texture_released(const nvn_tex* t);
/// (longshot, RX_VK_TEX_MOVES: tex_move.h) The game's heap compaction made the texture that was at `from` again as t, the same
/// bytes copied to a new place: its image goes along, nothing is made, uploaded or copied. watch: memory_move_open's. stopped: a stopped queue's work may still go on. In order with the submits, the replay's lock held
void texture_moved(const nvn_tex* t, uint64_t from, uint64_t watch, bool stopped);
uint64_t texture_move_hash(uint64_t gpu, uint64_t size);
/// (diagnostics: what guest memory holds of a texture's storage now, level by level, logged)
void texture_log_guest(const Texture* t);
/// (diagnostics, the replay's lock held) the textures the GPU wrote in [gpu, gpu + size), appended to out
void texture_describe_written(uint64_t gpu, uint64_t size, std::string& out);
/// (a host hook's fast check, any thread) whether a texture the GPU wrote may lie in virtual pages [gpu, gpu + size)
bool texture_gpu_written_in(uint64_t gpu, uint64_t size);
bool texture_gpu_written_ever(uint64_t gpu, uint64_t size);   // (longshot) its list ever, without a lock: invalidate_quick
/// Textures the GPU wrote in [gpu, gpu + size) read back and written into their memory, block linear, as the GPU
/// would have left them there: before those virtual pages are unmapped or remapped (the work recorded before is
/// submitted; the replay's lock held). How many were.
int texture_flush_to_guest(uint64_t gpu, uint64_t size);
size_t texture_count();
uint64_t texture_made();
/// (and by kind: 0 colour targets, 1 depth, 2 ASTC or BC, 3 other; with their bytes)
void texture_made_kinds(uint64_t n[4], uint64_t bytes[4]);
void texture_unswizzle_stats(int64_t* bytes, int64_t* ns);
uint64_t texture_bytes();
/// A full memory barrier (all commands, all accesses): what separates dependent work for now
/// (why: its label in RX_VK_PASS_TIMING's barrier lines)
void full_barrier(VkCommandBuffer cmd, const char* why = "barrier (other)");
/// (RX_VK_FALLBACK_BARRIERS=0: off) Narrow stage/access memory barrier for mesh-fallback compute and indirect-mesh conversion.
/// When disabled, delegates to full_barrier(). Dedupes against an immediately preceding full_barrier on cmd without advancing
/// last_barrier_epoch, so a subsequent full_barrier is never skipped.
bool fallback_narrow_barriers_on();
void stage_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                   VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access, const char* why = "barrier (stage)");
int64_t stage_barriers_made();
bool barrier_cmd_is(VkCommandBuffer cmd);
uint64_t barrier_last_epoch();
bool barrier_or_frag_clean(VkCommandBuffer cmd);
/// (longshot) The barrier before a dispatch of the game's: a full one, left out after nothing but dispatches of the game's since
/// the last full barrier (RX_VK_DISPATCH_WAIT=1: never left out)
void dispatch_start_barrier(VkCommandBuffer cmd);
/// Around the one command that is the game's dispatch: it goes on such a run
struct GameDispatch {
    const bool run;
    explicit GameDispatch(VkCommandBuffer cmd);
    ~GameDispatch();
};
/// dispatch()'s way out, whichever it takes: nothing is owed past it (vk_work.h dispatch_barrier_owed)
struct DispatchOwedEnd {
    ~DispatchOwedEnd();
};
/// Around the renderer's copy of an indirect dispatch's grid: it reads the 12 bytes the dispatch itself reads, so what holds for
/// the dispatch holds for it, and no barrier is owed to it
struct DispatchArgsRead {
    const bool owed;
    DispatchArgsRead();
    ~DispatchArgsRead();
};
/// The left-out dispatch barriers recorded after all, before work of the renderer's own, since the start
int64_t dispatch_barriers_owed();
/// Marks cmd clean for pass_start_barrier (clears other_work_since_barrier and syncs last_frag_epoch to work_epoch) after
/// self-contained fallback/meshconv work that ran after a full_barrier and only wrote private buffers already synced by stage_barrier.
void note_pass_start_clean(VkCommandBuffer cmd);
inline bool is_depth_texture(const Texture* t) {
    return t && (t->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0;
}
/// Transitions a depth/stencil texture to `target` layout on `cmd` if its current layout differs (no-op for colour
/// textures or when already in `target`). When `discard` is true, `oldLayout` is UNDEFINED (caller guarantees the whole
/// image is overwritten next).
void texture_transition_layout(VkCommandBuffer cmd, Texture* tex, VkImageLayout target, bool discard = false);
/// Full barriers recorded and left out (RX_VK_BARRIER_DEDUPE_OFF=1: none), since the start
void barrier_stats(int64_t* made, int64_t* left_out);
/// (longshot) Set around a draw's sampled-texture lookups (vk_draw.cpp): a new ASTC texture there may wait for a later frame
/// once this frame's uploads passed their budget (texture_touch). Never for compute: a dispatch may bake what it reads once
extern thread_local bool upload_defer_ok;
/// The barrier a draw pass starts with: vk_texture.cpp, the rule above its definition (full where anything but draw passes came
/// since the last full barrier on cmd; else every earlier write made visible to the pass's fragment-side stages)
void pass_start_barrier(VkCommandBuffer cmd);
/// The game's barrier with fragment ordering only, made on the same rule (RX_VK_GAME_BARRIER_FRAG): true when made so,
/// false when it must be a full one
bool game_fragment_barrier(VkCommandBuffer cmd, int32_t bits);
/// The game's barriers made so, since the start
int64_t game_barriers_relaxed();
/// Pass starts with the fragment-stage barrier, since the start
int64_t pass_barriers_relaxed();
void texture_stats(int64_t* uploads, int64_t* astc_gpu, int64_t* bytes_uploaded);
/// (longshot) whether texture_read_texels' walk of r at that row stride (0: the region's own) and its own image stride
/// stays within avail bytes of the data it is given (overflow-checked: the stride is the game's)
bool texels_fit(const nvn_tex* t, const NVNcopyRegion* r, uint64_t row, uint64_t avail);
/// ReadTexels / WriteTexels: the CPU's copy of a region of the texture in guest memory (vk_texture.cpp)
void texture_read_texels(const nvn_tex* t, unsigned level, unsigned layer0, const NVNcopyRegion* r, uint8_t* dst,
                         uint64_t row, uint64_t img, bool write);

/// (longshot) Called first on a thread that the replaying thread may have made: on Linux a new thread inherits its maker's
/// affinity, the replay's one core inside a ReplayPin (vk_replay.cpp), until it registers with host/posix/win32_posix.c,
/// which gives it the process's affinity, as Windows starts a new thread. Nothing on Windows (vk_texture.cpp)
void helper_thread_start();

} // namespace mkwvk
