// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) vk_draw.cpp's resolver: what a draw or a dispatch binds of guest memory (vk_internal.h memory_admit), each binding path's
// demands from the helpers it binds with (draw_glue::, vk_draw.cpp), and SegBind's signature of a program's descriptors in pieces.
// draw(), dispatch() and the upscale stand-ins in vk_draw.cpp call them through vk_draw_resolver.h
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
#include "vk_draw_resolver.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

using draw_glue::ub_snapshot_wanted;
using draw_glue::uniform_used;
using draw_glue::uniform_bind_size;
using draw_glue::storage_binding;
using draw_glue::handle_of;
using draw_glue::stats_demands;
using draw_glue::mesh_args_rewrite_on;
using draw_glue::fallback_count_bytes;
using draw_glue::indirect_bytes;
using draw_glue::index_bytes;
using draw_glue::mesh_args_bytes;
using draw_glue::mesh_rewrite_bytes;
using draw_glue::index_extent;
using draw_glue::seg_lost;

// ---- (longshot) The operation's resolver: what a draw or a dispatch binds of guest memory (vk_internal.h memory_admit) ----
// Every buffer the binding paths below bind, from the helpers they bind with, binding none: the uniform buffers (uniform_range:
// uniform_used, uniform_bind_size; a range the stream's updates overlay is admitted too, needed or not), the storage buffers
// (storage_binding, its wide binding and a table entry's first shrink), the texel buffers (texel_buffer_extent), the storage of
// every image it samples or writes, whose upload as the view is made may take the GPU unswizzle (texture_unswizzle_source), the
// vertex, index, indirect, count and mesh argument buffers as draw() and dispatch() bind them (the *_bytes helpers), the
// temporal upscaler's actor motion where a dispatch's stand-in may run it (temporal_actor_demands), and the diagnostic readers'
// copies (RX_VK_DRAW_STATS: stats_demands; RX_VK_DUMP: a mesh draw's arguments). tests/test_resolver_coverage.py holds every
// binding call site of the renderer to one of these.
bool gameplay_network(uint64_t key);   // (below, with the upscale stand-ins)
/// (SegBind, design 3 "Vertex") The bytes vertex stream b's gather takes when they lie across a segment's cut: its size, or for a
/// stream bound whole (size 0, VK_WHOLE_SIZE: the vertex fetch may read up to the end of what holds it) up to its pool's end, clipped
/// to the segmented domain holding its start; 1, the byte draw() binds, when no domain holds it. 0: no stream. Binding nothing
uint64_t vertex_gather_bytes(const NvnState& s, uint32_t b) {
    const uint64_t addr = s.vbuf[b].address;
    if (!addr) return 0;
    if (s.vbuf[b].size) return s.vbuf[b].size;
    SpanLayout l;
    const uint64_t end = gpu_pool_end(addr);
    if (end <= addr + 1 || !gpu_span_layout(addr, 1, &l) || l.hi <= addr) return 1;
    return std::min(end, l.hi) - addr;
}
/// A texture slot's image storage, should the image's upload take the GPU unswizzle when the operation makes its view
/// (texture_view_of, xfer resolve, upscale_stub: texture_get for sampling, upload_unswizzle_gpu)
void texture_demand(uint32_t handle, DemandList& out) {
    nvn_tex t;
    nvn_view v;
    bool has_view = false;
    uint64_t gpu = 0, size = 0;
    if (handle && texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view) && texture_unswizzle_source(&t, &gpu, &size))
        out.push_back({gpu, size, DemandClass::Storage, false});
}
/// A storage descriptor the resolver leaves to build_descriptors: the renderer's own (miss_binding), and a simulated-turf
/// one (Longshot grass), whose buffer build_descriptors chooses at the draw: its private one, or the game's own only when
/// there is none. Read here, the game's range would be planned for (segments, admission) on every draw that binds the
/// private one
static bool resolver_skips(const Shader::StorageBufferDescriptor& d) {
    return (d.count == 1 && d.cbuf_index == 0 && d.cbuf_offset == 0xff0) || Shader::IsSimTurfStorage(d);
}

/// The descriptors' buffers of program p, as build_descriptors binds them
void descriptor_demands(const NvnState& s, const Program& p, DemandList& out) {
    const uint64_t salign = storage_binding_align();
    for (const Stage& st : p.stages) {
        const Shader::Info& info = st.info;
        if (!ub_snapshot_wanted())   // (a snapshot is a copy in the stream; the driver's banks and c1 are the stream's always)
            for (const auto& d : info.constant_buffer_descriptors)
                for (uint32_t k = 0; k < d.count; k++) {
                    const uint32_t index = d.index + k;
                    if (index < 3 || index >= 3 + 16) continue;
                    const nvn_p_bind_buf& u = s.ubo[std::clamp(st.nvn_stage, 0, kNvnStages - 1)][index - 3];
                    if (u.addr) out.push_back({u.addr, uniform_bind_size(u, uniform_used(st, index)), DemandClass::Uniform, false});
                }
        for (const auto& d : info.storage_buffers_descriptors)
            for (uint32_t k = 0; k < d.count; k++) {
                if (resolver_skips(d)) continue;
                const StorageBinding b = storage_binding(s, st, d, k, salign);
                if (!b.addr || !b.plausible) continue;
                const bool written = d.is_written && !b.bare;
                out.push_back({b.base, b.n, DemandClass::Storage, written});
                if (b.wide_n) out.push_back({b.base, b.wide_n, DemandClass::Storage, false});
                if (d.count > 1)   // (a table entry over its pool's end: build_descriptors' first smaller try)
                    if (const uint64_t end = gpu_pool_end(b.base); end > b.base && end - b.base < b.n && end - b.base >= (1ull << 20))
                        out.push_back({b.base, end - b.base, DemandClass::Storage, written});
            }
        const auto texels = [&](const auto& list, bool storage) {
            for (const auto& d : list)
                for (uint32_t k = 0; k < d.count; k++) {
                    const uint32_t handle = handle_of(s, st, d, k);
                    nvn_tex t;
                    nvn_view v;
                    bool has_view = false;
                    VkFormat f = VK_FORMAT_UNDEFINED;
                    uint32_t bpb = 0;
                    uint64_t size = 0;
                    if (handle && texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view) &&
                        texel_buffer_extent(&t, has_view ? &v : nullptr, &f, &bpb, &size))
                        out.push_back({t.gpu, size, DemandClass::Texel, storage});
                }
        };
        texels(info.texture_buffer_descriptors, false);
        texels(info.image_buffer_descriptors, true);
        const auto images = [&](const auto& list) {   // (texture_view_of for sampling or storage: its image may be uploaded)
            for (const auto& d : list)
                for (uint32_t k = 0; k < d.count; k++) texture_demand(handle_of(s, st, d, k), out);
        };
        images(info.texture_descriptors);
        images(info.image_descriptors);
    }
}
/// A draw's buffers once its program p is ready (draw(), from its admission seam on)
void draw_demands(const NvnState& s, const DrawArgs& d, const Program& p, DemandList& out) {
    descriptor_demands(s, p, out);
    stats_demands(s, p.key, d, false, out);
    if (mesh_args_rewrite_on() && d.mesh && d.indirect)   // (draw()'s mesh-args rewrite reads the records)
        out.push_back({d.indirect, mesh_rewrite_bytes(d), DemandClass::Gather, false});
    if (d.mesh) {
        if (p.fallback) {   // (fallback_record: its task program's indirect input; the draw reads its own records)
            if (d.count_addr && d.indirect && d.max >= 0 && d.stride >= 0) {   // (MeshCountDraws: fallback_record_count's records and count)
                out.push_back({d.indirect, fallback_count_bytes(d), DemandClass::Gather, false});
                out.push_back({d.count_addr, 4, DemandClass::Gather, false});
            } else if (p.fallback_task && d.indirect) out.push_back({d.indirect, 8, DemandClass::Gather, false});
            return;
        }
        if (d.indirect) {
            if (d.count_addr) out.push_back({d.count_addr, 4, DemandClass::Gather, false});
            if (d.max >= 0 && d.stride >= 0) out.push_back({d.indirect, mesh_args_bytes(d), DemandClass::Gather, false});
            if (dump_on()) out.push_back({d.indirect, 16, DemandClass::Gather, false});   // (end_pass's dump of its arguments)
        }
        return;
    }
    for (uint32_t b = 0; b < 15; b++)
        if (s.vbuf[b].address) out.push_back({s.vbuf[b].address, std::max<uint64_t>(s.vbuf[b].size, 1), DemandClass::Gather, false});
    if (gpu_span_any())   // (SegBind: a stream bound whole whose start a segmented domain holds: up to its pool's end, its gather's)
        for (uint32_t b = 0; b < 15; b++)
            if (s.vbuf[b].address && !s.vbuf[b].size) out.push_back({s.vbuf[b].address, vertex_gather_bytes(s, b), DemandClass::Gather, false});
    if (d.prim == NVN_DRAW_PRIMITIVE_QUADS && !d.indirect) return;   // (its indices are read on the CPU into the stream)
    if (d.indirect) {
        if (d.max < 0 || d.stride < 0) return;
        out.push_back({d.indirect, indirect_bytes(d), DemandClass::Gather, false});
        if (d.count_addr) out.push_back({d.count_addr, 4, DemandClass::Gather, false});
        if (d.indexed) out.push_back({d.ibuf, index_extent(d), DemandClass::Gather, false});   // (SegBind, O9: all it may read)
    } else if (d.indexed) {
        out.push_back({d.ibuf, index_bytes(d), DemandClass::Gather, false});
    }
}
/// A dispatch's buffers once its program p is ready (dispatch(), from its admission seam on)
void dispatch_demands(const NvnState& s, const Program& p, uint64_t indirect, DemandList& out) {
    descriptor_demands(s, p, out);
    if (indirect) out.push_back({indirect, 12, DemandClass::Gather, false});
    // (temporal_stand_in: the temporal upscaler in place of a network, its actor motion binding the skinned draws' buffers. A
    // superset of its own test: every network the upscaler may take)
    if ((temporal_wanted() || temporal_spatial()) && !p.stages.empty() &&
        (gameplay_network(p.key) || p.stages[0].info.uses_cooperative_matrix))
        temporal_actor_demands(out);
    DrawArgs a{};
    a.indirect = indirect;
    stats_demands(s, p.key, a, true, out);
}
/// (SegBind) The descriptors of p (a plain variant, its draw or dispatch just admitted) bound as pieces: its storage buffers whose
/// bytes, as build_descriptors binds them, lie across a segmented domain's cut (while one exists, gpu_span_any), each with the pieces
/// gpu_span_bind will give (a table's: the most any entry needs; gpu_span_pieces), and its count-1 texel buffers TexelDesc's
/// texel_view_pieces cuts (a cut, or a view past maxTexelBufferElements); binding nothing. seg_sig's signature of them, hash 0 when
/// there are none (the plain variant is drawn). *refused: one needs more pieces than a SegEntry holds (255): left out, logged and
/// counted, never truncated. One span-layout lock a storage descriptor while a domain exists (plan R1e: cache it by (program,
/// bind_gen, cut_gen) once measured)
SegSig seg_sig_of(const NvnState& s, const Program& p, bool* refused) {
    std::vector<SegSig::Entry> entries;
    const uint64_t salign = storage_binding_align();
    const bool spans = gpu_span_any();
    *refused = false;
    const auto add = [&](size_t stage, Shader::SegEntry::Kind kind, size_t desc, uint32_t pieces) {
        if (pieces < 2) return;
        if (pieces > 255) {
            *refused = true;
            return seg_lost("a descriptor across more than 255 segments", p.key, 0, pieces);
        }
        entries.push_back({(uint16_t)stage, {kind, (uint16_t)desc, (uint8_t)pieces}});
    };
    for (size_t si = 0; si < p.stages.size(); si++) {
        const Stage& st = p.stages[si];
        const Shader::Info& info = st.info;
        for (size_t i = 0; spans && i < info.storage_buffers_descriptors.size(); i++) {
            const auto& d = info.storage_buffers_descriptors[i];
            if (resolver_skips(d)) continue;
            uint32_t most = 0;
            for (uint32_t k = 0; k < d.count; k++) {
                const StorageBinding b = storage_binding(s, st, d, k, salign);
                if (!b.addr || !b.plausible) continue;
                most = std::max(most, gpu_span_pieces(b.base, b.n));
                if (b.wide_n) most = std::max(most, gpu_span_pieces(b.base, b.wide_n));   // (a wide binding's pieces)
            }
            add(si, d.count > 1 ? Shader::SegEntry::Kind::Table : Shader::SegEntry::Kind::Storage, i, most);
        }
        for (size_t i = 0; i < info.texture_buffer_descriptors.size(); i++) {   // (TexelDesc's texel_view_pieces: 1 until it lands)
            const auto& d = info.texture_buffer_descriptors[i];
            nvn_tex t;
            nvn_view v;
            bool has_view = false;
            const uint32_t handle = d.count == 1 ? handle_of(s, st, d, 0) : 0;
            if (!handle || !texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view)) continue;
            const texel_codec::Plan plan = texel_plan(vk_format(view_nvn_format(&t, has_view ? &v : nullptr)).format,
                                                      Shader::ImageFormat::Typeless, false);
            add(si, Shader::SegEntry::Kind::TexBuf, i, texel_view_pieces(&t, has_view ? &v : nullptr, false, plan));
        }
        for (size_t i = 0; i < info.image_buffer_descriptors.size(); i++) {
            const auto& d = info.image_buffer_descriptors[i];
            nvn_tex t;
            nvn_view v;
            bool has_view = false;
            const uint32_t handle = d.count == 1 ? handle_of(s, st, d, 0) : 0;
            if (!handle || !texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view)) continue;
            const texel_codec::Plan plan = texel_plan(vk_format(view_nvn_format(&t, has_view ? &v : nullptr)).format, d.format, true);
            add(si, Shader::SegEntry::Kind::ImgBuf, i, texel_view_pieces(&t, has_view ? &v : nullptr, true, plan));
        }
    }
    return seg_sig(std::move(entries));
}
/// What upscale_stub may bind for a dispatch whose program is missing, failed or a slow network (dispatch(), its admission seam
/// before the stub): the images of the program's texture and image slots (it samples the largest texture and writes the largest
/// image, each made as it is resolved) and, when it offers the frame to the temporal upscaler (temporal_rejected_network), the
/// actor motion's buffers
void upscale_stub_demands(const NvnState& s, DemandList& out) {
    uint32_t ntex = 0, nimg = 0;
    cs_slot_counts(s, &ntex, &nimg);
    for (uint32_t i = 0; i < std::min(ntex, 128u); i++) texture_demand((uint32_t)s.tex[5][i], out);
    for (uint32_t i = 0; i < std::min(nimg, 32u); i++) texture_demand((uint32_t)s.img[5][i], out);
    if (temporal_wanted() || temporal_spatial()) temporal_actor_demands(out);
}

} // namespace mkwvk
