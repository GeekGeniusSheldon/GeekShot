// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) vk_draw.cpp's MeshBatch switch (mesh_batch.h), next to its header: RX_VK_MESH_BATCH, whether a recording thread batches
// and the members a batch may hold, and the batches' tally. The batch itself (its segments, opening at begin_pass and emission at
// end_pass) stays in vk_draw.cpp with the recording and pass state it records into, and calls these through vk_draw_mesh_batch.h
#include <algorithm>
#include "thread_stack.h"
#include <filesystem>
#include <iterator>
#include <tuple>
#include <atomic>
#include <chrono>
#include <memory>
#include <new>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <deque>
#include <exception>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include <list>
#include <thread>
#include <setjmp.h>
#include <signal.h>
#if defined(__GLIBC__)
#include <malloc.h>   // (malloc_trim: compute_gate.h trims)
#endif
#if defined(__APPLE__)
#endif

#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/ir_opt/sim_turf_pool_pass.h"   // adaptive simulated-turf lists: sim_turf_private_binding
#include "note_pack.h"
#include "fallback_overlap.h"
#include "sim_turf_capacity.h"
#include "sim_turf_population.h"
#include "host_shaders/turf_population_comp_spv.h"

#include "vk_paths.h"
#include "vk_progress.h"   // (PrepareWork: prepare_run's count of the programs, each at its cost)
#include "pipeline_cache_file.h"
#include "vk_draw.h"
#ifdef TRACY_ENABLE
#include "../../host/hos_tracy.h"   // (LONGSHOT_TRACY: the profiler's zones; nothing in any other build)
#endif
#include "draw_key.h"     // (the draw path's questions answered from their arguments alone: pipe_same, dyn_same, ...)
#include "page_table_census.h"
#include "flat_map.h"
#include "settings/options.h"          // (opts.anisotropy: the Anisotropic filtering row; resolution_scale)
#include "settings/settings.h"         // (settings_now().game_aa: the Anti-aliasing row)
#include "vk_program_hooks.h"   // (longshot: the mods' program hooks, gfx.programs)
#include "upscaler_rows.h"    // (upscale_lod_bias: which upscalers draw the 3D smaller)
#include "dlss_actor.h"
#include "hidden_mesh.h"      // (longshot: a hidden mesh's depth draws left out, hidden_depth_draw)
#include "span_xfer.h"   // (SegXfer: the side readers' copies of a range across a segment's cut, per piece)
#include "vk_rt.h"
#include "vk_temporal.h"
#include "upscale_route.h"   // (the FPS counter footer's record of the gameplay upscale as drawn)
#include "vk_framegen.h"   // (framegen_hud_before: a gameplay upscale's picture, for FSR 3.1 frame interpolation's HUD mark)
#include "vk_world_depth.h"   // (longshot: world_depth_wanted, the mods' World roots' depth test at the gameplay upscale)
#include "reshade/fx_runtime.h"
#include "vk_sharpen.h"    // (longshot: the Sharpness row over the upscaled scene, sharpen_run)
#include "vk_effects.h"    // (longshot: script mods' screen effects at the gameplay upscale, fx_run)
#include "vk_world_layer.h"   // (longshot: script mods' world layer on the gameplay upscale's picture, world_layer_run)
#include "vk_fsr3fi.h"     // (frames_wanted)
#include "vk_fsr3.h"          // (AMD FSR 3.1 in the gameplay upscale's place)
#include "vk_fsr3_inputs.h"
#include "jitter_tie_bias.h"   // (dynamic_state: the see-through effects laid on a surface, with the jitter on)
#include "reactive_policy.h"
#include "upscaler_rows.h"
#include "linux_pressure.h"
#include "pcache_stamp.h"
#include "worker_caches.h"     // (a pipeline cache per preparation worker: dev.policy.worker_caches)
#include "pcache_load.h"     // (longshot: whether the pipeline cache file is read)
#include "nvidia_cache_limit.h"   // (longshot: how big NVIDIA's own shader cache may grow)
#include "skip_log.h"   // (RX_VK_SKIP_LOG: each dispatch left out named once, dispatch's skip_named)
#ifndef _WIN32
#include <unistd.h>          // (sysconf: the RAM, pcache_load_off)
#endif
#include "vk_reactive.h"   // (the upscalers' reactive mask: the scene copied before its transparent draws)
#include "vk_dump.h"
#include "vk_gprof.h"
#include "vk_jobs.h"
#include "vk_shader.h"
#include "vk_texture.h"
#include "null_dummies.h"   // (TexelDesc: the null descriptors' stand-ins and the texel zero views' formats)
#include "movie_upscale_policy.h"
#include "skip_code.h"
#include "driver_faults.h"
#include "driver_cache_env.h"   // (the drivers' own caches as the environment chooses them, Linux)
#include "prepare_journal.h"   // (the --prepare-shaders run's journal of its driver calls)
#include "fallback_size_policy.h"
#include "fallback_lanes.h"
#include "setting_text.h"   // (mesh_fallback_lanes as RX_VK_MESH_LANES's text, for fallback_lanes::parse_lanes)
#include "translate_wait.h"
#include "precompile_save.h"   // (the pipeline cache written before the title after a long precompile)
#include "bounded_wait.h"   // (the load-at-create start's wait for its builds, bounded by their progress)
#include "start_steps.h"    // (a first start's warm and load at create on the bar as one count)
#include "quick_pipe.h"
#include "mode_census.h"   // (ModeCensus: polygon modes and restart-off strips counted for the Apple drivers; log-only)
#include "count_draws.h"   // (CountDraws: a count draw's records rewritten where the device has no drawIndirectCount)
#include "drawid_direct.h"   // (DrawIdDirect: on MoltenVK a direct draw of a program reading the draw index drawn as one indirect record)
#include "provoking.h"   // (ProvokingFirst: draws depending on the provoking vertex, on a device without provokingVertexLast)
#include "fan_key.h"   // (FanKey: on MoltenVK, fans and other triangle draws against the static topology of the pipeline they bind)
#include "mesh_area.h"     // (MeshCountDraws: the mesh fallback's records area, grown on demand within the allowance)
#include "fan_indirect.h"   // (FanIndirect: on MoltenVK, the indirect fan draws of more than one record)
#include "quad_draws.h"   // (IndirectQuads: the triangles a quad becomes)
#include "widen8.h"   // (Widen8: restart-off 8-bit draws' indices widened zero-extended by LS at the draw, MoltenVK only: index8_raw)
#include "mesh_batch.h"   // (MeshBatch: on MoltenVK, a pass's mesh fallback draws in that pass, their dispatches first)

#include "vk_builtin_spv.h"   // (RX_VK_SHADER_DIR)
#include "shaders/clear_f_frag_spv.h"
#include "shaders/clear_i_frag_spv.h"
#include "shaders/clear_u_frag_spv.h"
#include "shaders/clear_vert_spv.h"
#include "shaders/taau_upscale_comp_spv.h"
#include "shaders/taau_upscale_rgba_comp_spv.h"
#include "shaders/history_blend_comp_spv.h"
#include "shaders/fixed_share_upscale_comp_spv.h"
#include "shaders/movie_upscale_comp_spv.h"
#include "shaders/count_draws_comp_spv.h"
#include "shaders/quad_draws_comp_spv.h"
#include "shaders/widen8_comp_spv.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
namespace Shader::Optimization {   // (collect_shader_info_pass.cpp: RX_VK_GP_TABLE=2's programs left unchecked)
extern std::atomic<uint32_t> g_table_check_unchecked;
}
#ifndef LONGSHOT_ENV_H   // (env_on: the switches' one rule)
#include "longshot_env.h"
#endif
#include "vk_programs.h"
#include "vk_pipelines.h"
#include "warm_bounded.h"
#include "crash_markers.h"   // (the files that count the starts that crashed in a step: a close puts them back)
#include "compute_gate.h"
#include "intel_compiles.h"   // (intel_prepare_workers: the preparation's threads where Intel's compiler takes them side by side)
#include "compute_pin.h"
#include "mesh_conv.h"   // (RX_VK_MESH_CONV: the indirect mesh draws' ring slots and the batch at the game's barriers)
#include "tex_desc_memo.h"   // (RX_VK_TEX_DESC_MEMO: per-thread 2-way memo for sampled texture descriptors)
#include "pipe_fast.h"       // (RX_VK_PIPE_FAST: EDS3-aware 256x2 L1 pipeline cache & direct key computation)
#include "ubo_ssbo_fast.h"   // (RX_VK_UBO_SSBO_FAST: g_ub_active bypass and 64x2-way L1 ReadSpanTable)
#include "vk_dlssg.h"        // (dlssg_loaded for temporal scene gating)
#include "xess_rules.h"      // (xess_rules::env_mode for temporal scene gating)
#include "draw_overhead_lean.h"   // (RX_VK_DRAW_OVERHEAD_LEAN: inline draw/descriptor/pass lean guards)
#include "vk_draw_quirks.h"
#include "vk_draw_mesh_batch.h"
#include "perf_lines.h"   // (the bench's B arm: perf_lines::bench_b)
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

MeshBatchTally mesh_batch_tally;
/// RX_VK_MESH_BATCH, read once: the members a batch may hold (0: off)
int mesh_batch_members() {
    static const int n = [] {
        bool bad = false;
        const char* e = getenv("RX_VK_MESH_BATCH");
        const int v = mesh_batch::parse_members(e, &bad);
        if (bad) logf("vk: RX_VK_MESH_BATCH=%s is not 0 or a number from 2 to %d: ignored", e, mesh_batch::kMostMembers);
        return v;
    }();
    return n;
}
/// Whether this recording thread batches now: on MoltenVK alone (KosmicKrisp and every other driver never), with RX_VK_MESH_BATCH not 0 or
/// the bench's B arm asking for it (RX_VK_BENCH_AB=mesh_batch), the replay recording its own command buffers in order (no recorder
/// thread, no parallel replay), and none of the tools that record work around a pass (dumps, probes, draw statistics, a pass a draw)
#if LS_MAC_PATHS   // (elsewhere vk_draw_mesh_batch.h's stand-in: mac_paths.h)
bool mesh_batch_on() {
    if (!dev.policy.mesh_batch) return false;
    static const bool tools = probe_on() || getenv("RX_VK_DRAW_STATS") || env_on("RX_VK_BARRIER_EVERY_DRAW");
    if (tools || dump_on() || rec::on()) return false;
    // (the bench's B arm asked last: only where it turns batching on, perf_lines::bench_b's count)
    return mesh_batch_members() || perf_lines::bench_b("mesh_batch");
}
#endif
/// The members a batch may hold
int mesh_batch_most() {
    const int n = mesh_batch_members();
    return n ? n : mesh_batch::kMembers;
}

} // namespace mkwvk
