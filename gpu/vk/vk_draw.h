// Draws and dispatches (vk_draw.cpp).
#pragma once

#include <memory>
#include <vector>

#include "vk_internal.h"
#include "vk_present_rect.h"
#include "vk_state.h"

namespace mkwvk {
/// Reserve a clean screenshot or try inserting the body at the native marker (replay_mu).
bool pause_body_in_scene(uint64_t display);
/// Only a recorded draw can cancel the fallback for this present.
void pause_body_recorded();
/// After a clean capture or a missed marker, present can restore the published surface before output grading.
bool record_pause_body(VkCommandBuffer cmd, VkImageView view, VkFormat format, PresentSourceRect picture, uint64_t value,
                       uint64_t display, bool after_capture = false);
/// Something other than the draw path pushed or bound descriptors in the recording (its next push is whole)
void descriptors_disturbed();
/// Something other than the draw path bound its own pipeline, layout and descriptors in the recording (a screen effect):
/// what this thread remembers as bound is forgotten, so the next draw binds and pushes all of its own again
void draw_state_disturbed();

/// A graphics pipeline as longshot_pipelines.bin keeps it (the precompile's notes): what built it
struct PipeNote {
    uint64_t key, prog, variant;
    uint32_t topo, n, samples, depth_format, has_depth;
    uint32_t color_format[8];
    NvnState s;
};
/// (vk_predict.cpp) What the prediction left out: pipelines whose vertex layout or targets have types the program was not made for
/// (no draw asks for them), and the program variants left with none; and the notes whose own types do not fit (0: else the rule
/// that leaves them out is wrong)
struct PredictCounts {
    size_t vertex_types = 0, output_types = 0, variants_unfit = 0, notes_unfit = 0;
    size_t refit = 0;   // (program variants whose signature fallback took a less common class, the most common not fitting)
};
/// (vk_predict.cpp) The pipelines the notes predict for the kept graphics program variants no note names (key 0: not made yet)
std::vector<std::unique_ptr<PipeNote>> predict_pipelines(const std::vector<std::unique_ptr<PipeNote>>& notes, size_t* programs,
                                                         PredictCounts* left_out = nullptr);
/// The colour output types a note's targets give a program (Shader::AttributeType, as a draw's: color_types_of)
void note_color_types(const PipeNote& n, uint8_t types[8]);
}

#include <functional>

#include "vk_internal.h"
#include "vk_state.h"

namespace mesh_conv {
struct Item;   // (mesh_conv.h)
}

namespace mkwvk {

struct DrawArgs {
    int prim = 0;
    bool indexed = false;
    int itype = 0;            // NVNindexType: byte, short, int
    int count = 0, first = 0, base_vertex = 0, base_instance = 0, instances = 1;
    uint64_t ibuf = 0;
    uint64_t pause_body = 0;   // displayed page at the native header draw, zero on ordinary draws
    // indirect: arguments at indirect (stride, up to max), their count at count_addr (or 0)
    uint64_t indirect = 0, count_addr = 0;
    int max = 0, stride = 0;
    // mesh shading (NVN2 task / mesh programs): workgroups, or indirect as above
    bool mesh = false;
    int groups[3] = {0, 1, 1};
    uint32_t first_task = 0;   // (longshot: a direct mesh draw's first task workgroup, NVN's DrawMeshTasks(first, count))
    // (longshot) an occlusion query around the draw, inside its pass (vk_replay.cpp, RX_VK_OCC_QUERIES); none when null
    VkQueryPool occ_pool = VK_NULL_HANDLE;
    uint32_t occ_query = 0;
    // (longshot) its op in the stream (a mesh draw's: RX_VK_MESH_CONV=2 finds its arguments converted at the barrier before it)
    const void* op = nullptr;
};

/// A recording starts (its slot's descriptor pool and upload stream are reset); value: the timeline value it signals
void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value);
/// Publish CPU writes from this slot's used streams before its commands reach the GPU.
void draw_flush_recording(int slot);
/// The recording's stream still holds [at, at + n) in the mapping at base (a reset starts used over)
bool stream_holds(const uint8_t* base, uint64_t at, uint64_t n);
/// The open render pass ends (before transfers, clears, barriers and the recording's end)
void end_pass(VkCommandBuffer cmd);
/// (RX_VK_CLEAR_LOAD_OP) Clears waiting for a pass go out now, in one of their own; an open pass stays open
void flush_pending_clears(VkCommandBuffer cmd);
void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d);
/// (longshot) the occlusion queries draw() left unbegun since the last call, by why: the draw returned before drawing, its
/// vertex input was not all bound, a mesh fallback's task batches (vk_replay.cpp's RX_VK_OCC_LOG line)
void occ_draw_counts(uint64_t out[3]);
/// Clears of the bound targets, inside the open pass (NOP_CLEAR_COLOR, NOP_CLEAR_DS)
void clear_color_target(VkCommandBuffer cmd, NvnState& s, int index, const float rgba[4], uint32_t mask);
void clear_depth_stencil(VkCommandBuffer cmd, NvnState& s, float depth, bool depth_mask, uint32_t stencil,
                         uint32_t stencil_mask);
void clear_stats(int64_t* clears, int64_t* masked, int64_t* load_op = nullptr);
/// (longshot, RX_VK_MESH_CONV: mesh_conv.h) Whether this recording converts the indirect mesh draws after each barrier of the
/// game's at once (2, with mesh shaders); its value; the batch's conversion right after such a barrier, of the draws scanned
/// after it (none: the last batch let go); and the counts since the last call (vk_draw.cpp mesh_conv_stats)
bool mesh_conv_batching();
int mesh_conv_mode();
void mesh_conv_batch(VkCommandBuffer cmd, const mesh_conv::Item* items, size_t n);
void mesh_conv_stats(int64_t out[7]);
struct TurfActorSnapshot {
    float position[3]{};
    bool valid = false;
    bool actor_turf = false;
};
/// indirect: the workgroup counts' GPU address (x, y, z unused)
void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,
              const TurfActorSnapshot& turf_actor);
void draw_stats(int64_t* draws, int64_t* skipped, int64_t* dispatches, int64_t* pipelines);
int turf_stats(MkwVkTurfStats* out);
void draw_stats2(int64_t* passes, int64_t* mesh, double* pipeline_ms);
void draw_stats3(int64_t* pending_skips, int64_t* waits, double* wait_ms);
/// (longshot) pipelines linked from stage libraries in the draw, and the libraries asked of the driver for them: had, and cold;
/// of the cold, those a worker has built since, and the workers' time in them. False: no stage libraries (RX_VK_GPL)
bool draw_stats4(int64_t* links, double* link_ms, int64_t* lib_hits, int64_t* lib_cold, int64_t* lib_built, double* lib_build_ms);
void draw_skip_report(double frames);   // (longshot) skips by the line that made them
void pipe_fast_close();   // (longshot, RX_VK_PIPE_FAST: summary/check counts at shutdown)
int64_t draw_desc_reused();
/// (Descriptor reuse) Of those, the reuses the global registrations' generation check would have rebuilt for
int64_t draw_slotgen_saves();
/// RX_VK_FLASH_RECORD=<key>,...: the last frames' draws of those programs, written to the log for frames around a flash
void draw_records_log(uint64_t frame_lo, uint64_t frame_hi);
void pass_traces_log(uint64_t frame_lo, uint64_t frame_hi);   // (RX_VK_PASS_TRACE=1)
/// (longshot) The latest Linux memory-pressure shortfall (bytes) and sample number from texture_frame() without holding pools_mu
uint64_t linux_pressure_shortfall(uint64_t* seq = nullptr);
/// Changes with every uniform update the stream makes (vk_replay.cpp): descriptors bound before may be stale
uint64_t ub_generation();
// (vk_draw.cpp, RX_VK_FALLBACK_OVERLAP: the mesh fallback's draws waiting in a batch, for the replay's loop. fallback_overlap.h)
bool fallback_batch_pending();
bool fallback_batch_able();
bool fallback_batch_room(bool indirect);
uint32_t fallback_batch_capacity();
void fallback_batch_flush(VkCommandBuffer cmd);
/// A background thread (shader translation, pipeline builds) reads guest memory from the captures only, never the stream's
/// uniform updates: that list is the replay's, which grows and is pruned while such a thread runs
void ub_thread_off();
/// The pipeline cache to disk (force: whatever was built since the last save; else only after a few new ones)
void pipeline_cache_save(bool force);
/// (longshot) the serial builds' thread between two builds: a save put off for builds under way, run there (vk_jobs.cpp)
void pipeline_cache_between_builds();
/// (longshot) the Debug tab's Descriptor reuse and Sampler cache rows as the menu has them: they apply in play
void debug_rows_apply(int descriptor_reuse, int sampler_cache);
void pipeline_cache_save_play();   // what play made since the last save, into a play file now
// (the window closed: what play made since the last save, a few ms; the start's cache is not written there, as before)
void pipeline_cache_close();
void pipeline_cache_play();   // (the start-up done: what play makes goes into play files of its own)
/// (longshot) longshot_pipeline_states.bin written out, no record half written, and its path (Save my pipeline list)
std::string state_list_flush();

/// The stream's uniform updates (UPDATE_UB, vk_replay.cpp) that overlap [addr, addr + n) and may not be in guest
/// memory yet when the GPU reads it: a copy of the range with them applied, at the offset alloc(n, align) returns in
/// the recording's stream (mapped at base), or UINT64_MAX when none overlaps
uint64_t ub_overlay(uint64_t addr, uint64_t n, uint8_t* base, uint64_t (*alloc)(uint64_t n, uint64_t align), uint64_t align);
/// Guest memory as the stream's place sees it: as submitted, the stream's uniform updates before it over it
bool ub_read(uint64_t addr, void* dst, uint64_t n);

/// (longshot) vkCreate* that a driver's compiler can fault inside. A fault leaves that one out (result -77) instead of
/// ending the process. On Windows, Intel's compiler is entered by one thread (IntelDriverGate). The calls themselves
/// live in vk_draw.cpp's unnamed namespace; these are the ones the other files link to.
VkResult extern_guarded_graphics(VkPipelineCache cache, const VkGraphicsPipelineCreateInfo* ci, VkPipeline* pl);
VkResult extern_guarded_compute(VkPipelineCache cache, const VkComputePipelineCreateInfo* ci, VkPipeline* pl);
VkResult extern_guarded_shader_module(const VkShaderModuleCreateInfo* ci, VkShaderModule* m);
/// (longshot, vk_texture.cpp) One of the renderer's own compute pipelines (the texture pipelines; vk_draw.cpp's upscale and mask
/// helpers): through the pipeline cache, and without the optimizer where the driver refuses it. The caller holds no
/// IntelDriverGate
VkResult texture_compute_pipeline(const VkComputePipelineCreateInfo& ci, VkPipeline& out);
/// (longshot) The programs the driver faulted on (driver_faults.h): asked before a program's modules are made, and noted
/// when making one faulted (vk_shader.cpp make_module)
bool driver_faulted_program(uint64_t key);
void driver_faulted_module(uint64_t key);

} // namespace mkwvk
