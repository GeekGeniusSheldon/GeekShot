// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) vk_draw.cpp's draw-side driver workarounds, each next to its header: CountDraws (count_draws.h), DrawIdDirect
// (drawid_direct.h), IndirectQuads (quad_draws.h), FanIndirect (fan_indirect.h), ProvokingFirst (provoking_first.h) and Widen8
// (widen8.h). draw() in vk_draw.cpp calls them through vk_draw_quirks.h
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
#include <pthread/qos.h>   // (the precompile's workers below the game's QoS class: compile_qos_apply)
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
#include "prepare_workers.h"   // (kEveryCpu: the preparation's log line)
#include "worker_caches.h"     // (a pipeline cache per preparation worker: dev.policy.worker_caches)
#include "pcache_load.h"     // (longshot: whether the pipeline cache file is read)
#include "nvidia_cache_limit.h"   // (longshot: how big NVIDIA's own shader cache may grow)
#include "precompile_handoff.h"   // (the precompile behind the game, slow compiles named: dev.policy.compiler_service)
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
#include "private_memory.h"   // (MetalScratch: RX_VK_LMEM_LOG's first binds; log-only)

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
#include "vk_perf.h"   // (PerfInstr: RX_VK_PERF_LINES, RX_VK_GPU_TIMELINE)
#include "tex_desc_memo.h"   // (RX_VK_TEX_DESC_MEMO: per-thread 2-way memo for sampled texture descriptors)
#include "pipe_fast.h"       // (RX_VK_PIPE_FAST: EDS3-aware 256x2 L1 pipeline cache & direct key computation)
#include "ubo_ssbo_fast.h"   // (RX_VK_UBO_SSBO_FAST: g_ub_active bypass and 64x2-way L1 ReadSpanTable)
#include "vk_dlssg.h"        // (dlssg_loaded for temporal scene gating)
#include "xess_rules.h"      // (xess_rules::env_mode for temporal scene gating)
#include "draw_overhead_lean.h"   // (RX_VK_DRAW_OVERHEAD_LEAN: inline draw/descriptor/pass lean guards)
#include "vk_draw_quirks.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {

// ---- (longshot, CountDraws: count_draws.h) A count draw on a device without drawIndirectCount: its records rewritten on the GPU into
// the recording's arena (count_rewrite, at draw()'s pre-pass point), then drawn as a plain indirect draw of maxDrawCount records.
// Counted for the frame statistics (draw_count_report): how many, how large their maxDrawCount, how many were indexed, had 8-bit
// indices (which MoltenVK widens to the index pool's end) or were tessellated (MoltenVK's indirect tessellation temporaries), and
// how many passes they broke. Devices with the feature record what they did before; they print nothing of this. On macOS only
// (MoltenVK's empty count draws): every other system gives a count draw to the driver's vkCmdDraw*IndirectCount, as before ----
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
bool count_rewrite_on() {
#if defined(__APPLE__)
    static const bool forced = env_on("RX_VK_COUNT_REWRITE");   // (on a device with the feature too: to compare the two there)
    return count_draws::rewrite(dev.vk12.drawIndirectCount == VK_TRUE, forced);
#else
    return false;   // (Windows and Linux: the driver's count draw, as before)
#endif
}
#endif
struct CountTally {
    std::atomic<int64_t> draws{0}, indexed{0}, index8{0}, tess{0}, breaks{0}, lost{0}, dispatches{0};
    std::atomic<uint64_t> max_sum{0}, max_most{0};
};
CountTally count_tally;
bool count_lost(const DrawArgs& d, const char* why) {
    const int64_t n = ++count_tally.lost;
    if (n <= 16 || n % 1000 == 0)
        logf_at(log_error, "vk: a count draw left out: %s (records at %#llx, count at %#llx, maxDrawCount %d, stride %d; %lld so far)", why,
                (unsigned long long)d.indirect, (unsigned long long)d.count_addr, d.max, d.stride, (long long)n);
    return false;
}
struct CountPipe {
    VkPipeline pipe = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
};
/// shaders/count_draws.comp: three storage buffers pushed (the game's records, its count, the arena's records) and count_draws::Push.
/// Made at the first count draw; none without push descriptors (as every compute pass of the back end's own)
const CountPipe& count_pipe() {
    static const CountPipe made = [] {
        CountPipe c;
        if (dev.push_descriptor && vkCmdPushDescriptorSetKHR) {
            VkDescriptorSetLayoutBinding b[3];
            for (uint32_t i = 0; i < 3; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
            li.bindingCount = 3, li.pBindings = b;
            VkDescriptorSetLayout set = VK_NULL_HANDLE;
            const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(count_draws::Push)};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = sizeof COUNT_DRAWS_COMP_SPV, mi.pCode = COUNT_DRAWS_COMP_SPV;
            VkShaderModule m = VK_NULL_HANDLE;
            if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) == VK_SUCCESS &&
                vkCreatePipelineLayout(dev.device, &pi, nullptr, &c.layout) == VK_SUCCESS &&
                vkCreateShaderModule(dev.device, &mi, nullptr, &m) == VK_SUCCESS) {
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
                ci.layout = c.layout;
                if (vkCreateComputePipelines(dev.device, VK_NULL_HANDLE, 1, &ci, nullptr, &c.pipe) != VK_SUCCESS) c.pipe = VK_NULL_HANDLE;
            }
            if (m) vkDestroyShaderModule(dev.device, m, nullptr);
        }
        // (MeshCountDraws: the mesh fallback's count draws use it too, on every device the fallback draws on)
        logf("vk: count draws: their records are rewritten on the GPU (%s), then drawn as plain indirect draws of maxDrawCount records "
             "(and the mesh fallback's count draws dispatched record by record): %s",
             !dev.vk12.drawIndirectCount ? "the device has no drawIndirectCount"
             : count_rewrite_on()        ? "RX_VK_COUNT_REWRITE=1"
                                         : "for the mesh fallback's count draws only",
             c.pipe ? "ready" : !dev.push_descriptor ? "no push descriptors, every count draw is left out" : "the pipeline was not made, "
             "every count draw is left out");
        return c;
    }();
    return made;
}
/// Records rewritten into the recording's arena, outside the pass, between two full barriers: the first orders every earlier write of
/// the records and the count (a culling dispatch's, a copy's, a draw's) before the dispatches read them; the second orders the
/// dispatches' writes before they are read as indirect commands (a draw's, or the mesh fallback's dispatches'). max_draws records,
/// `stride` bytes apart from `at` in args.buffer (the first word read of record 0), their count at cnt, read and written as `l` says
/// (count_draws.h). out: the arena's records, l.record() bytes apart; each dispatch counted in `dispatches`. False, nothing recorded:
/// *why says why
bool count_rewrite_records(VkCommandBuffer cmd, const BufferRef& args, uint64_t at, uint32_t stride, uint32_t max_draws,
                           const BufferRef& cnt, count_draws::Layout l, std::atomic<int64_t>& dispatches, BufferRef& out,
                           const char** why) {
    if (!count_draws::words(at, stride, cnt.offset))
        return *why = "its records, their stride or its count are not on 4-byte boundaries (invalid on every driver)", false;
    const CountPipe& cp = count_pipe();
    if (!cp.pipe) return *why = "no pipeline for the rewrite", false;
    const uint32_t read = l.read(), record = l.record();
    const uint64_t align = std::max<uint64_t>(dev.props.limits.minStorageBufferOffsetAlignment, 4);
    const uint64_t range = dev.props.limits.maxStorageBufferRange;
    const uint32_t most = dev.props.limits.maxComputeWorkGroupCount[0];
    // (the dispatches' plan, tried before anything is recorded: a range too small for one record has none)
    if (!count_draws::each_chunk(at, stride, max_draws, read, record, 0, align, range, most, [](const count_draws::Chunk&) {}))
        return *why = "maxStorageBufferRange holds no record", false;
    const SegArenaRef dst = seg_arena_take((uint64_t)max_draws * record, align);
    if (!dst) return *why = "no room in the recording's arena for its records", false;
    const count_draws::Window cw = count_draws::window(cnt.offset, 4, align);
    perf_lines::why(perf_lines::PassEnd::CountDraw);
    end_pass(cmd);
    full_barrier(cmd, "barrier (before a count draw's records)");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp.pipe);
    count_draws::each_chunk(at, stride, max_draws, read, record, dst.offset, align, range, most, [&](const count_draws::Chunk& c) {
        const VkDescriptorBufferInfo bi[3] = {{args.buffer, c.src.offset, c.src.range}, {cnt.buffer, cw.offset, cw.range},
                                              {dst.buffer, c.dst.offset, c.dst.range}};
        VkWriteDescriptorSet w[3]{};
        for (uint32_t i = 0; i < 3; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstBinding = i, w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[i].pBufferInfo = &bi[i];
        }
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp.layout, 0, 3, w);
        const count_draws::Push pc = count_draws::push(c, stride, cw.word, l);
        vkCmdPushConstants(cmd, cp.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, count_draws::groups(c), 1, 1);
        dispatches++;
    });
    descriptors_disturbed();   // (what bind_descriptors remembers pushing at the compute bind point is not what is bound now)
    full_barrier(cmd, "barrier (after a count draw's records)");
    out = BufferRef{dst.buffer, dst.offset, dst.size, dst.address};
    return true;
}
/// The count draw's records rewritten (count_rewrite_records, count_draws::plain): out, the arena's records, record_bytes(d.indexed)
/// apart. args and cnt: the game's records (or SegBind's gather of them) and its count, as draw() binds them. False: not done, and
/// said why (logged at error level and counted): the draw is left out, never given to the driver's count draw
bool count_rewrite(VkCommandBuffer cmd, const DrawArgs& d, const BufferRef& args, const BufferRef& cnt, VkPrimitiveTopology topo,
                   BufferRef& out) {
    CountTally& t = count_tally;
    const uint32_t max_draws = (uint32_t)std::max(d.max, 1), stride = (uint32_t)std::max(d.stride, d.indexed ? 20 : 16);
    t.draws++, t.indexed += d.indexed, t.index8 += d.indexed && d.itype == 0, t.tess += topo == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    t.max_sum += max_draws;
    for (uint64_t m = t.max_most.load(std::memory_order_relaxed); max_draws > m && !t.max_most.compare_exchange_weak(m, max_draws);) {
    }
    const bool broke = draw_glue::pass_open();
    const char* why = nullptr;
    if (!count_rewrite_records(cmd, args, args.offset, stride, max_draws, cnt, count_draws::plain(d.indexed), t.dispatches, out, &why))
        return count_lost(d, why);
    t.breaks += broke;
    return true;
}
/// (CountDraws) The count draws since the last report, a frame over `frames` frames, and in all; nothing where the device draws them
/// itself. Log-only
void draw_count_report(const char* when, double frames) {
    if (!count_rewrite_on()) return;
    const CountTally& t = count_tally;
    static int64_t l_draws, l_indexed, l_index8, l_tess, l_breaks;
    static uint64_t l_sum;
    const int64_t draws = t.draws.load(), indexed = t.indexed.load(), index8 = t.index8.load(), tess = t.tess.load(),
                  breaks = t.breaks.load();
    const uint64_t sum = t.max_sum.load();
    const int64_t n = draws - l_draws;
    logf("vk: count draws (%s; no drawIndirectCount: each one's records rewritten on the GPU, then a plain indirect draw of "
         "maxDrawCount records): %.1f a frame (%.1f indexed, %.1f of them with 8-bit indices; %.1f tessellated), %.1f pass breaks a "
         "frame; maxDrawCount %.1f on average, %llu at most; %lld so far, %lld left out, %lld dispatches",
         when, n / frames, (indexed - l_indexed) / frames, (index8 - l_index8) / frames, (tess - l_tess) / frames,
         (breaks - l_breaks) / frames, n ? (double)(sum - l_sum) / (double)n : 0.0, (unsigned long long)t.max_most.load(),
         (long long)draws, (long long)t.lost.load(), (long long)t.dispatches.load());
    l_draws = draws, l_indexed = indexed, l_index8 = index8, l_tess = tess, l_breaks = breaks, l_sum = sum;
}

// ---- (longshot, DrawIdDirect: drawid_direct.h, reports/2026-11-14-drawid-direct.md) On MoltenVK a direct draw of a program that reads
// the draw index is recorded as a one-record vkCmdDraw(Indexed)Indirect from the recording's stream: MoltenVK 1.4.2 writes a direct
// draw's draw index into the first word of its temporary's MTLBuffer, not its own word (MVKCmdDraw.mm:212, :495), and writes
// an indirect draw's. Counted for the frame statistics (draw_drawid_report): those drawn so, and those kept direct by why. Every other
// driver records the direct draw as before and prints nothing of this ----
struct DrawIdTally {
    std::atomic<int64_t> indirect{0}, indexed{0}, tess{0}, fan{0}, first_instance{0}, unstaged{0};
};
DrawIdTally drawid_tally;
/// Whether p's stages read the draw index: the SPIR-V back end declares BuiltIn DrawIndex for a stage exactly when its Info loads
/// IR::Attribute::DrawID (spirv_emit_context.cpp; its other declaration is the task stage's mesh-first path, native mesh shaders only,
/// which MoltenVK lacks; a mesh fallback's task and mesh stages read theirs pushed, MeshCountDraws, and draw() records no direct draw of
/// them). Info is kept whole in the program cache (vk_progcache.cpp put_info)
bool program_reads_draw_index(const Program& p) {
    for (const Stage& st : p.stages)
        if (st.info.loads[Shader::IR::Attribute::DrawID]) return true;
    return false;
}
void drawid_kept(std::atomic<int64_t>& n, const Program& p, const char* why) {
    const int64_t k = ++n;
    if (k <= 16 || k % 1000 == 0)
        logf_at(log_error, "vk: a direct draw of program %016llx, which reads the draw index, recorded direct on MoltenVK (%s): MoltenVK "
                "1.4.2 writes a direct draw's draw index to the wrong word (%lld so far)", (unsigned long long)p.key, why, (long long)k);
}
/// draw()'s direct draw r (its parameters as the record that draws the same, drawid_direct.h) of program p, topology topo: on
/// MoltenVK, when p reads the draw index, recorded as vkCmdDraw(Indexed)Indirect of that one record from the recording's stream (cmd
/// must record into the recording: rec_cmd, or the open mesh batch's segment, records_into_recording), and true. False: the caller
/// records the direct draw from r's words, as every other driver does
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
bool drawid_indirect(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const drawid_direct::Record& r) {
    if (!dev.policy.drawid_indirect) return false;
    using drawid_direct::Way;
    DrawIdTally& t = drawid_tally;
    switch (drawid_direct::choose(true, program_reads_draw_index(p), topo == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST,
                                  topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, r.w[0], r.w[1], r.w[r.indexed() ? 4 : 3],
                                  dev.features.drawIndirectFirstInstance == VK_TRUE)) {
    case Way::Indirect: break;
    case Way::Tessellated: t.tess++; return false;   // (DI-01: their direct draw index read 0; the indirect form costs ~135 MB a draw)
    case Way::Fan: t.fan++; return false;   // (MoltenVK writes a fan pipeline's direct draw index itself)
    case Way::FirstInstance:
        drawid_kept(t.first_instance, p, "a first instance, and no drawIndirectFirstInstance");
        return false;
    default: return false;   // (Driver, NoDrawIndex, Empty)
    }
    const bool ours = draw_glue::into_recording(cmd);
    const uint64_t at = ours && draw_glue::stream() && draw_glue::stream_mapped() ? draw_glue::alloc(r.bytes, drawid_direct::kAlign) : UINT64_MAX;
    if (at == UINT64_MAX) {
        drawid_kept(t.unstaged, p, !draw_glue::stream_mapped() ? "no recording"
                                   : !ours                               ? "not the recording's command buffer"
                                                                         : "no room in the recording's stream");
        return false;
    }
    std::memcpy(draw_glue::stream_mapped() + at, r.w, r.bytes);   // (cur->stream is the stream at's in after stream_alloc; flushed at the submit)
    if (r.indexed()) vkCmdDrawIndexedIndirect(cmd, draw_glue::stream(), at, 1, r.bytes);
    else vkCmdDrawIndirect(cmd, draw_glue::stream(), at, 1, r.bytes);
    t.indirect++, t.indexed += r.indexed();
    return true;
}
#endif
static_assert(sizeof(VkDrawIndirectCommand) == 16 && sizeof(VkDrawIndexedIndirectCommand) == 20 &&
                  offsetof(VkDrawIndexedIndirectCommand, vertexOffset) == 12 && offsetof(VkDrawIndirectCommand, firstInstance) == 12,
              "drawid_direct::Record is VkDrawIndirectCommand or VkDrawIndexedIndirectCommand word for word");
/// (DrawIdDirect) Only on MoltenVK: the direct draws of programs that read the draw index since the last report, a frame over `frames`
/// frames: drawn as one-record indirect draws (indexed among them), and kept direct by why; with the totals. Log-only
void draw_drawid_report(const char* when, double frames) {
    if (!dev.policy.driver_census) return;
    const DrawIdTally& t = drawid_tally;
    static int64_t l_ind, l_idx, l_tess, l_fan, l_fi, l_un;
    const int64_t ind = t.indirect.load(), idx = t.indexed.load(), tess = t.tess.load(), fan = t.fan.load(), fi = t.first_instance.load(),
                  un = t.unstaged.load();
    logf("vk: direct draws reading the draw index (%s; MoltenVK 1.4.2 writes a direct draw's draw index to the wrong word: each drawn as a "
         "one-record indirect draw from the stream): %.1f a frame (%.1f indexed); kept direct, a frame: %.1f tessellated, %.1f fans, "
         "%.1f with a first instance and no drawIndirectFirstInstance, %.1f not in the stream; %lld so far, %lld kept direct",
         when, (ind - l_ind) / frames, (idx - l_idx) / frames, (tess - l_tess) / frames, (fan - l_fan) / frames, (fi - l_fi) / frames,
         (un - l_un) / frames, (long long)ind, (long long)(tess + fan + fi + un));
    l_ind = ind, l_idx = idx, l_tess = tess, l_fan = fan, l_fi = fi, l_un = un;
}

/// (PerfInstr: RX_VK_PERF_LINES L3, L4, L6; RX_VK_GPU_TIMELINE's pass labels) a draw recorded into the open pass
void perf_drawn(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo, int pass_draws) {
    if (perf_lines::lines()) {
        perf_lines::DrawFacts f;
        f.index8 = d.indexed && d.itype == 0 && d.prim != NVN_DRAW_PRIMITIVE_QUADS && !draw_glue::drawn_16bit();   // (Widen8: bound 16-bit)
        f.fan = topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
        f.occ = d.occ_pool != VK_NULL_HANDLE;
        f.fallback = p.fallback && d.mesh;
        f.writes_memory = draw_glue::writes_memory(p);
        perf_lines::pass_draw(f);
        for (const Texture* t : draw_glue::sampled()) perf_lines::discard_read(t->gpu, perf_lines::Read::Sampled);
    }
    if (perf_timeline_on() && pass_draws == 1) perf_span_prog(cmd, p.key);
}

// ---- (longshot, IndirectQuads) Quad draws, counted for the frame statistics (draw_quad_report). Quads have no Vulkan topology:
// draw() makes a direct quad draw's triangles in the stream ({v0, v1, v2, v0, v2, v3} a quad, quad_draws.h), and rewrites an indirect
// one's records on the GPU (quad_rewrite below). Counted: the direct and indirect ones, those whose fragment program reads what the
// split into two triangles decides (a flat-interpolated input, NVN's constant IMAP: which vertex provokes; the primitive id: one a
// triangle, not one a quad), the indirect ones' count buffers, indices and maxDrawCount, the passes they broke, and those left out ----
QuadTally quad_tally;
/// (quad_draws.h) Whether a quad's triangles are rotated so that the first vertex provokes what the last does elsewhere: on Apple,
/// where the device has no VK_EXT_provoking_vertex (build_graphics then chains no provoking-vertex state: the first vertex provokes)
bool quad_rotated() {
#if defined(__APPLE__)
    return quad_draws::rotated(true, dev.provoking_vertex);
#else
    return quad_draws::rotated(false, dev.provoking_vertex);
#endif
}
/// What p's fragment stage reads that a quad's two triangles decide: bit 0 a flat-interpolated generic it loads, bit 1 the
/// primitive id
uint32_t quad_split_reads(const Program& p) {
    uint32_t bits = 0;
    for (const Stage& st : p.stages) {
        if (st.vk_stage != VK_SHADER_STAGE_FRAGMENT_BIT) continue;
        for (size_t i = 0; i < st.info.interpolation.size(); i++)
            if (st.info.interpolation[i] == Shader::Interpolation::Flat && st.info.loads.Generic(i)) bits |= 1u;
        if (st.info.loads[Shader::IR::Attribute::PrimitiveId]) bits |= 2u;
    }
    return bits;
}
/// A quad draw recorded: direct (its triangles made in the stream) or indirect (its records rewritten); what its program reads
void quad_drawn(const Program& p, bool indirect) {
    QuadTally& t = quad_tally;
    const uint32_t reads = quad_split_reads(p);
    t.direct += !indirect, t.flat += (reads & 1u) != 0, t.prim_id += (reads & 2u) != 0;
}
/// An indirect quad draw left out: counted and said why (error level, the first 16 and every 1000th). False
bool quad_lost(const DrawArgs& d, const char* why) {
    const int64_t n = ++quad_tally.lost;
    if (n <= 16 || n % 1000 == 0)
        logf_at(log_error, "vk: an indirect quad draw left out: %s (%s, records at %#llx, count at %#llx, maxDrawCount %d, stride %d; "
                "%lld so far)", why, d.indexed ? "indexed" : "not indexed", (unsigned long long)d.indirect,
                (unsigned long long)d.count_addr, d.max, d.stride, (long long)n);
    return false;
}
// An indirect quad draw, with or without a count, on every driver (quad_draws.h): its records rewritten on the GPU into indexed
// triangle-list records (quad_rewrite, at draw()'s pre-pass point, outside the pass), an indexed one's triangles made from its indices
// into the device's triangles buffer, then drawn with one vkCmdDrawIndexedIndirect of maxDrawCount records over the device's pattern
// (not indexed) or those triangles. Device-wide, under QuadDevice::mu: the pattern (host-visible, written by the CPU before any
// recording names it), the triangles buffer (written and read only inside recordings, between full barriers: a barrier's first scope
// holds every earlier submission on the queue, so one draw's triangles are read before the next draw writes them, whatever recording
// holds it) and the census (host-cached: what no record could draw, read for the report and the pattern's growth). Grown, never
// shrunk; a replaced buffer is destroyed once a submission after every recording that may hold it is done (vk_retirement_value)
struct QuadPipe {
    VkPipeline pipe = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
};
/// shaders/quad_draws.comp: five storage buffers pushed (source, count, destination, state, census) and quad_draws::Push. Made at the
/// first indirect quad draw; none without push descriptors (as every compute pass of the back end's own)
const QuadPipe& quad_pipe() {
    static const QuadPipe made = [] {
        QuadPipe c;
        if (dev.push_descriptor && vkCmdPushDescriptorSetKHR) {
            VkDescriptorSetLayoutBinding b[5];
            for (uint32_t i = 0; i < 5; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
            li.bindingCount = 5, li.pBindings = b;
            VkDescriptorSetLayout set = VK_NULL_HANDLE;
            const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(quad_draws::Push)};
            VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pi.setLayoutCount = 1, pi.pSetLayouts = &set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = sizeof QUAD_DRAWS_COMP_SPV, mi.pCode = QUAD_DRAWS_COMP_SPV;
            VkShaderModule m = VK_NULL_HANDLE;
            if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set) == VK_SUCCESS &&
                vkCreatePipelineLayout(dev.device, &pi, nullptr, &c.layout) == VK_SUCCESS &&
                vkCreateShaderModule(dev.device, &mi, nullptr, &m) == VK_SUCCESS) {
                VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
                ci.layout = c.layout;
                if (vkCreateComputePipelines(dev.device, VK_NULL_HANDLE, 1, &ci, nullptr, &c.pipe) != VK_SUCCESS) c.pipe = VK_NULL_HANDLE;
            }
            if (m) vkDestroyShaderModule(dev.device, m, nullptr);
        }
        logf("vk: indirect quad draws: their records are rewritten on the GPU into indexed triangle lists, an indexed one's triangles "
             "made from its indices: %s", c.pipe ? "ready" : !dev.push_descriptor ? "no push descriptors, every indirect quad draw is "
             "left out" : "the pipeline was not made, every indirect quad draw is left out");
        return c;
    }();
    return made;
}
struct QuadBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    uint64_t bytes = 0;
};
struct QuadDevice {
    std::mutex mu;
    QuadBuffer pattern, triangles, census;
    uint32_t pattern_quads = 0, pattern_corners = 0;   // (the quads the pattern holds; quad_draws::packed of its corners)
    volatile uint32_t* census_words = nullptr;
    std::vector<std::pair<uint64_t, QuadBuffer>> retired;
};
QuadDevice& quad_device() {
    static QuadDevice q;
    return q;
}
/// A buffer replaced: destroyed once vk_retirement_value()'s submission is done (q.mu held)
void quad_retire(QuadDevice& q, QuadBuffer& b) {
    if (b.buffer) q.retired.push_back({vk_retirement_value(), b});
    b = {};
}
void quad_free_retired(QuadDevice& q) {
    const uint64_t done = vk_timeline_completed();
    for (size_t i = 0; i < q.retired.size();) {
        if (q.retired[i].first && done >= q.retired[i].first) {
            destroy_buffer(q.retired[i].second.buffer, q.retired[i].second.alloc);
            q.retired[i] = q.retired.back();
            q.retired.pop_back();
        } else {
            i++;
        }
    }
}
/// The census, made at the first use (q.mu held): zero, host-visible. False: not made
bool quad_census(QuadDevice& q) {
    if (q.census_words) return true;
    void* mapped = nullptr;
    const uint64_t bytes = 4 * quad_draws::kCensusWords;
    if (!create_buffer_cached(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, q.census.buffer, q.census.alloc, &mapped, false) || !mapped) {
        if (q.census.buffer) destroy_buffer(q.census.buffer, q.census.alloc);
        q.census = {};
        return false;
    }
    std::memset(mapped, 0, bytes);
    flush_mapped(q.census.alloc, bytes);
    q.census.bytes = bytes;
    q.census_words = (volatile uint32_t*)mapped;
    return true;
}
/// Census word w as the GPU has left it so far (the report and the pattern's growth only: no fence is waited on)
uint32_t quad_census_word(QuadDevice& q, uint32_t w) {
    if (!q.census_words) return 0;
    invalidate_mapped(q.census.alloc, q.census.bytes);
    return q.census_words[w];
}
/// The pattern, holding at least `quads` quads of these corners (q.mu held): made or grown here, written by the CPU. False: not made
bool quad_pattern(QuadDevice& q, uint32_t quads, const uint32_t* corners) {
    const uint32_t packed = quad_draws::packed(corners);
    if (q.pattern.buffer && q.pattern_quads >= quads && q.pattern_corners == packed) return true;
    QuadBuffer b;
    void* mapped = nullptr;
    b.bytes = (uint64_t)quads * 6 * 4;
    if (!create_buffer(b.bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true, b.buffer, b.alloc, &mapped, true) || !mapped) {
        if (b.buffer) destroy_buffer(b.buffer, b.alloc);
        return false;
    }
    quad_draws::pattern(quads, corners, (uint32_t*)mapped);
    flush_mapped(b.alloc, b.bytes);
    quad_retire(q, q.pattern);
    q.pattern = b, q.pattern_quads = quads, q.pattern_corners = packed;
    logf("vk: indirect quad draws: the pattern holds %u quads (%llu MB)", quads, (unsigned long long)(b.bytes >> 20));
    return true;
}
/// The triangles buffer, at least `bytes` (q.mu held): made or grown here. False: not made
bool quad_triangles(QuadDevice& q, uint64_t bytes) {
    if (q.triangles.buffer && q.triangles.bytes >= bytes) return true;
    QuadBuffer b;
    b.bytes = bytes;
    if (!create_device_buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, b.buffer, b.alloc, true) ||
        !b.buffer) {
        if (b.buffer || b.alloc) destroy_buffer(b.buffer, b.alloc);
        return false;
    }
    quad_retire(q, q.triangles);
    q.triangles = b;
    logf("vk: indirect quad draws: the triangles buffer holds %llu MB", (unsigned long long)(bytes >> 20));
    return true;
}
/// The vertices program p's per-vertex streams can address at this draw: each stream's bytes (its size, or to its pool's end where it
/// is bound whole) over its stride, the most of them; 0 with none
uint64_t quad_stream_vertices(const NvnState& s, const Program& p) {
    uint64_t most = 0;
    for (const Stage& st : p.stages) {
        if (st.vk_stage != VK_SHADER_STAGE_VERTEX_BIT) continue;
        for (uint32_t i = 0; i < 16 && (int)i < s.nvattr; i++) {
            if (!st.info.loads.Generic(i)) continue;
            const nvn_va_st a = *reinterpret_cast<const nvn_va_st*>(&s.vattr[i]);
            if (a.stream >= 15) continue;
            const uint64_t addr = s.vbuf[a.stream].address, stride = s.vstream[a.stream].stride;
            if (!addr || !stride || s.vstream[a.stream].divisor) continue;   // (per-instance streams address no vertex)
            uint64_t bytes = s.vbuf[a.stream].size;
            if (!bytes) {
                const uint64_t end = gpu_pool_end(addr);
                bytes = end > addr ? end - addr : 0;
            }
            most = std::max(most, bytes / stride);
        }
    }
    return most;
}
/// The most indirect records one call draws on this device (1 without multiDrawIndirect)
uint32_t quad_draw_most() {
    return dev.features.multiDrawIndirect ? std::max(1u, dev.props.limits.maxDrawIndirectCount) : 1u;
}
/// What an indirect quad draw is drawn from: its rewritten records and the index buffer they index
/// The quad draw's records rewritten (and an indexed one's triangles made) outside the pass: a full barrier before (every earlier
/// write of the records, the count and the indices before the dispatches read them, and every earlier draw's reads of the triangles
/// buffer before it is written again), one after each stage the next reads, and one after the last (the records and triangles before
/// the draw reads them as indirect commands and indices). args, cnt, ib: the game's records, its count (none: every record is drawn)
/// and an indexed draw's index extent (ib.size bytes; SegBind's gathers of any of them), as draw() binds them. False: not done, said
/// why (error level, counted): the draw is left out
bool quad_rewrite(VkCommandBuffer cmd, const NvnState& s, const Program& p, const DrawArgs& d, const BufferRef& args,
                  const BufferRef& cnt, const BufferRef& ib, QuadDraw& out) {
    QuadTally& t = quad_tally;
    const uint32_t max_draws = (uint32_t)std::max(d.max, 1), stride = (uint32_t)std::max(d.stride, d.indexed ? 20 : 16);
    const uint32_t read = quad_draws::record_in(d.indexed), unit = d.itype == 0 ? 1 : d.itype == 1 ? 2 : 4;
    t.indirect++, t.counted += cnt ? 1 : 0, t.indexed += d.indexed;
    t.max_sum += max_draws;
    for (uint64_t m = t.max_most.load(std::memory_order_relaxed); max_draws > m && !t.max_most.compare_exchange_weak(m, max_draws);) {
    }
    if (!args) return quad_lost(d, "its records are in no pool");
    if (d.indexed && !ib) return quad_lost(d, "its index extent is in no pool");
    if (!count_draws::words(args.offset, stride, cnt ? cnt.offset : 0))
        return quad_lost(d, "its records, their stride or its count are not on 4-byte boundaries (invalid on every driver)");
    // (drawn below as many records to a call as the device draws at once; the draw index starts again at each call, and a
    // program that reads it is pushed each call's first record as its base, DrawBase: every record is drawn with its own index)
    const QuadPipe& qp = quad_pipe();
    if (!qp.pipe) return quad_lost(d, "no pipeline for the rewrite");
    const uint64_t align = std::max<uint64_t>(dev.props.limits.minStorageBufferOffsetAlignment, 4);
    const uint64_t range = dev.props.limits.maxStorageBufferRange;
    const uint32_t gx = dev.props.limits.maxComputeWorkGroupCount[0], gy = dev.props.limits.maxComputeWorkGroupCount[1];
    // (the plans, tried before anything is recorded)
    if (!quad_draws::each_chunk(args.offset, stride, max_draws, read, quad_draws::kRecordOut, 0, align, range, gx,
                                [](const quad_draws::Chunk&) {}))
        return quad_lost(d, "maxStorageBufferRange holds no record");
    quad_draws::Expansion e;
    if (d.indexed && !quad_draws::expansion(ib.size, unit, max_draws, align, range, gx, gy, e))
        return quad_lost(d, "its index extent holds no quad, or no piece of it fits a binding");
    const uint32_t* corners = quad_draws::corners(quad_rotated());
    QuadDevice& q = quad_device();
    VkBuffer pattern = VK_NULL_HANDLE, triangles = VK_NULL_HANDLE, census = VK_NULL_HANDLE;
    uint32_t pattern_quads = 0;
    {
        std::lock_guard lk(q.mu);
        quad_free_retired(q);
        if (!quad_census(q)) return quad_lost(d, "no census buffer");
        census = q.census.buffer;
        if (d.indexed) {
            if (!quad_triangles(q, e.out_bytes)) return quad_lost(d, "no memory for its triangles");
            triangles = q.triangles.buffer;
        } else {
            const uint32_t want = quad_draws::pattern_quads(quad_stream_vertices(s, p), quad_census_word(q, quad_draws::kMostAsked));
            if (!quad_pattern(q, std::max(want, q.pattern_quads), corners)) return quad_lost(d, "no memory for the pattern");
            pattern = q.pattern.buffer, pattern_quads = q.pattern_quads;
        }
    }
    const SegArenaRef dst = seg_arena_take((uint64_t)max_draws * quad_draws::kRecordOut, align);
    if (!dst) return quad_lost(d, "no room in the recording's arena for its records");
    SegArenaRef state{};
    if (d.indexed && !(state = seg_arena_take(4 * quad_draws::state_words(e.slots, e.pieces), align)))
        return quad_lost(d, "no room in the recording's arena for its state");
    const count_draws::Window none{0, 4 * quad_draws::kCensusWords, 0};   // (an unused binding: the census stands in, never read)
    const count_draws::Window cw = cnt ? count_draws::window(cnt.offset, 4, align) : none;
    const count_draws::Window sw = d.indexed ? count_draws::window(state.offset, state.size, align) : none;
    const VkBuffer count_buffer = cnt ? cnt.buffer : census, state_buffer = d.indexed ? state.buffer : census;
    quad_draws::Push pc{};
    pc.stride_words = stride / 4, pc.count_word = cw.word, pc.has_count = cnt ? 1 : 0, pc.corners = quad_draws::packed(corners);
    pc.pattern_quads = pattern_quads, pc.positions = e.positions, pc.unit = unit, pc.out16 = e.out_unit == 2 ? 1 : 0;
    pc.slot_entries = e.slot_entries, pc.slots = e.slots, pc.piece_quads = e.piece_quads, pc.pieces = e.pieces, pc.max_groups = gx;
    pc.state_word = sw.word;
    const auto push = [&](const count_draws::Window& src_w, VkBuffer src_b, const count_draws::Window& dst_w, VkBuffer dst_b) {
        const VkDescriptorBufferInfo bi[5] = {{src_b, src_w.offset, src_w.range}, {count_buffer, cw.offset, cw.range},
                                              {dst_b, dst_w.offset, dst_w.range}, {state_buffer, sw.offset, sw.range},
                                              {census, 0, 4 * quad_draws::kCensusWords}};
        VkWriteDescriptorSet w[5]{};
        for (uint32_t i = 0; i < 5; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstBinding = i, w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[i].pBufferInfo = &bi[i];
        }
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, qp.layout, 0, 5, w);
        vkCmdPushConstants(cmd, qp.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    };
    const auto records = [&](uint32_t mode) {   // (a pass over the records: modes 0-2)
        pc.mode = mode;
        quad_draws::each_chunk(args.offset, stride, max_draws, read, quad_draws::kRecordOut, dst.offset, align, range, gx,
                               [&](const quad_draws::Chunk& c) {
            pc.first = c.first, pc.n = c.n, pc.src_word = c.src.word, pc.dst_word = c.dst.word;
            push(c.src, args.buffer, c.dst, dst.buffer);
            vkCmdDispatch(cmd, quad_draws::groups(c), 1, 1);
            t.dispatches++;
        });
    };
    if (draw_glue::pass_open()) t.breaks++;
    end_pass(cmd);
    full_barrier(cmd, "barrier (before a quad draw's records)");
    if (d.indexed) {   // (the state: no phase used; each phase's first quad past any, its end before any)
        vkCmdFillBuffer(cmd, state.buffer, state.offset, 4, 0);
        vkCmdFillBuffer(cmd, state.buffer, state.offset + 4, 16, 0xFFFFFFFFu);
        vkCmdFillBuffer(cmd, state.buffer, state.offset + 20, 16, 0);
        full_barrier(cmd, "barrier (after a quad draw's state is set)");
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, qp.pipe);
    if (!d.indexed) {
        records(quad_draws::kPlainRecords);
    } else {
        records(quad_draws::kIndexedSpans);
        full_barrier(cmd, "barrier (after a quad draw's spans)");
        records(quad_draws::kIndexedRecords);
        full_barrier(cmd, "barrier (after a quad draw's dispatch sizes)");
        pc.mode = quad_draws::kExpand, pc.n = 0, pc.src_word = 0;
        for (uint32_t slot = 0; slot < e.slots; slot++)
            for (uint32_t j = 0; j < e.pieces; j++) {
                const count_draws::Window iw = quad_draws::index_window(e, unit, ib.offset, ib.size, j, align);
                const count_draws::Window ow = quad_draws::out_window(e, slot, j, align);
                pc.first = j, pc.slot = slot, pc.index_byte = quad_draws::index_byte(e, unit, ib.offset, j, align), pc.dst_word = ow.word;
                push(iw, ib.buffer, ow, triangles);
                vkCmdDispatchIndirect(cmd, state.buffer, state.offset + quad_draws::args_byte(slot, j, e.pieces));
                t.dispatches++;
            }
    }
    descriptors_disturbed();   // (what bind_descriptors remembers pushing at the compute bind point is not what is bound now)
    full_barrier(cmd, "barrier (after a quad draw's records)");
    out.records = BufferRef{dst.buffer, dst.offset, dst.size, dst.address};
    out.index = d.indexed ? triangles : pattern;
    out.type = d.indexed && e.out_unit == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    return true;
}
/// (IndirectQuads) The quad draws since the last report, a frame over `frames` frames, and in all; nothing until the first quad draw.
/// Log-only
void draw_quad_report(const char* when, double frames) {
    if (!draw_reports_on()) return;
    const QuadTally& t = quad_tally;
    static int64_t l_direct, l_indirect, l_flat, l_prim_id, l_counted, l_indexed, l_breaks;
    static uint64_t l_sum;
    const int64_t direct = t.direct.load(), indirect = t.indirect.load(), flat = t.flat.load(), prim_id = t.prim_id.load(),
                  counted = t.counted.load(), indexed = t.indexed.load(), breaks = t.breaks.load(), lost = t.lost.load();
    const uint64_t sum = t.max_sum.load();
    if (!direct && !indirect) return;
    uint32_t census[quad_draws::kCensusWords] = {};
    {
        QuadDevice& q = quad_device();
        std::lock_guard lk(q.mu);
        for (uint32_t w = 0; w < quad_draws::kCensusWords; w++) census[w] = quad_census_word(q, w);
    }
    const int64_t n = indirect - l_indirect;
    logf("vk: quad draws (%s): %.1f a frame direct, %.1f indirect (%.1f with a count, %.1f indexed; maxDrawCount %.1f on average, %llu "
         "at most), %.1f with flat-interpolated inputs, %.1f reading the primitive id, %.1f pass breaks a frame; %lld direct and %lld "
         "indirect so far, %lld left out, %lld dispatches; records past the pattern %u (the most quads asked %u), records with quads "
         "past their index extent %u (%u quads); triangles %s",
         when, (direct - l_direct) / frames, n / frames, (counted - l_counted) / frames, (indexed - l_indexed) / frames,
         n ? (double)(sum - l_sum) / (double)n : 0.0, (unsigned long long)t.max_most.load(), (flat - l_flat) / frames,
         (prim_id - l_prim_id) / frames, (breaks - l_breaks) / frames, (long long)direct, (long long)indirect, (long long)lost,
         (long long)t.dispatches.load(), census[quad_draws::kPastPattern], census[quad_draws::kMostAsked],
         census[quad_draws::kPastExtent], census[quad_draws::kQuadsPastExtent],
         quad_rotated() ? "{2,0,1, 3,0,2} (the device provokes the first vertex)" : "{0,1,2, 0,2,3}");
    l_direct = direct, l_indirect = indirect, l_flat = flat, l_prim_id = prim_id, l_counted = counted, l_indexed = indexed;
    l_breaks = breaks, l_sum = sum;
}
// ---- (longshot, FanIndirect: fan_indirect.h, reports/2026-11-14-fan-indirect.md) On MoltenVK, the indirect fan draws: MoltenVK
// 1.4.2 converts all of a draw's records into one temporary, each record's triangles from its own first index (first vertex), so the
// records of a draw of more than one were drawn from each other's indices. Such a draw is recorded as one call a record, record i
// from its own address (fan_indirect_split); a program that reads the draw index keeps its one call, counted and logged. Counted for
// the frame statistics (draw_fan_indirect_report): how many, indexed, with a count, those of more than one record with their
// records and the most, those drawn a call a record (and their count draws rewritten for it) and those kept. Every other driver
// records as before and counts and prints nothing ----
struct FanIndirectTally {
    std::atomic<int64_t> fans{0}, indexed{0}, counted{0}, multi{0}, split{0}, rewritten{0}, kept{0};
    std::atomic<uint64_t> records{0}, most{0}, calls{0};
};
FanIndirectTally fan_indirect_tally;
/// How draw() records d, of program p and topology topo (fan_indirect::choose); the program is asked only for a MoltenVK indirect fan
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
fan_indirect::Way fan_indirect_way(const Program& p, VkPrimitiveTopology topo, const DrawArgs& d) {
    const bool moltenvk = dev.policy.fan_indirect, indirect = d.indirect != 0 && !d.mesh;
    const bool fan = fan_indirect::counted(moltenvk, indirect, (int)topo);
    return fan_indirect::choose(moltenvk, indirect, (int)topo, d.max, fan && program_reads_draw_index(p));
}
#endif
/// (Way::Split) An indirect fan's records [0, records(max)) of `records`, `stride` bytes apart, each drawn by a call of its own:
/// record i from records.offset + i × stride (the stride is the draw's own, which Vulkan does not read for one record)
void fan_indirect_split(VkCommandBuffer cmd, bool indexed, const BufferRef& records, uint32_t stride, int max) {
    const uint32_t n = fan_indirect::records(max);
    for (uint32_t i = 0; i < n; i++) {
        const VkDeviceSize at = fan_indirect::record_at(records.offset, stride, i);
        if (indexed) vkCmdDrawIndexedIndirect(cmd, records.buffer, at, 1, stride);
        else vkCmdDrawIndirect(cmd, records.buffer, at, 1, stride);
    }
}
/// An indirect draw draw() recorded (d, of program p, the way w), on MoltenVK: counted if it is a fan. rewrote: its count's records
/// were rewritten above (count_rewrite)
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
void fan_indirect_note(fan_indirect::Way w, const Program& p, const DrawArgs& d, bool rewrote) {
    if (!dev.policy.fan_indirect) return;
    using fan_indirect::Way;
    if (w == Way::Driver || w == Way::NotFan) return;
    FanIndirectTally& t = fan_indirect_tally;
    const uint32_t n = fan_indirect::records(d.max);
    t.fans++, t.indexed += d.indexed, t.counted += d.count_addr != 0;
    if (w == Way::One) return;
    t.multi++, t.records += n;
    for (uint64_t m = t.most.load(std::memory_order_relaxed); n > m && !t.most.compare_exchange_weak(m, n);) {
    }
    if (w == Way::Split) {
        t.split++, t.calls += n, t.rewritten += rewrote && !count_rewrite_on();
        return;
    }
    const int64_t k = ++t.kept;   // (Way::DrawIndex)
    if (k <= 16 || k % 1000 == 0)
        logf_at(log_error, "vk: an indirect fan of %u records of program %016llx, which reads the draw index, drawn as one call on "
                "MoltenVK: MoltenVK 1.4.2 may draw its records from each other's indices, and a call a record would give each draw "
                "index 0 (%lld so far)", n, (unsigned long long)p.key, (long long)k);
}
#endif
static_assert(fan_indirect::kTriangleFan == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, "fan_indirect.h's fan is Vulkan's");
/// (FanIndirect) Only on MoltenVK: the indirect fan draws since the last report, a frame over `frames` frames (indexed, with a count;
/// of more than one record with their records and the most; drawn a call a record with their calls and the count draws rewritten
/// for it; kept as one call for the draw index), and in all. Log-only
void draw_fan_indirect_report(const char* when, double frames) {
    if (!dev.policy.driver_census) return;
    const FanIndirectTally& t = fan_indirect_tally;
    static int64_t l_fans, l_idx, l_cnt, l_multi, l_split, l_rw, l_kept;
    static uint64_t l_rec, l_calls;
    const int64_t fans = t.fans.load(), idx = t.indexed.load(), cnt = t.counted.load(), multi = t.multi.load(), split = t.split.load(),
                  rw = t.rewritten.load(), kept = t.kept.load();
    const uint64_t rec = t.records.load(), calls = t.calls.load();
    logf("vk: indirect fans on MoltenVK (%s; MoltenVK 1.4.2 converts a draw's records into one temporary, each record's 3(n-2) "
         "triangle indices from its own first index or first vertex, so records closer than that write over each other's): %.1f a "
         "frame (%.1f indexed, %.1f with a count); of more than one record %.1f a frame (%.1f records a frame, %llu at most): %.1f "
         "drawn a call a record (%.1f calls a frame, %.1f count draws rewritten for it), %.1f kept as one call (their program reads "
         "the draw index); %lld so far, %lld of more than one record, %lld kept as one call",
         when, (fans - l_fans) / frames, (idx - l_idx) / frames, (cnt - l_cnt) / frames, (multi - l_multi) / frames,
         (double)(rec - l_rec) / frames, (unsigned long long)t.most.load(), (split - l_split) / frames,
         (double)(calls - l_calls) / frames, (rw - l_rw) / frames, (kept - l_kept) / frames, (long long)fans, (long long)multi,
         (long long)kept);
    l_fans = fans, l_idx = idx, l_cnt = cnt, l_multi = multi, l_split = split, l_rw = rw, l_kept = kept, l_rec = rec, l_calls = calls;
}
// ---- (longshot, ProvokingFirst: provoking.h, reports/2026-11-14-provoking-first.md) On a device without provokingVertexLast (MoltenVK:
// Metal's [[flat]] takes a primitive's first vertex) the draws whose rasterized result depends on the provoking vertex, counted by
// topology and kind for the frame statistics (draw_provoking_report). A device with it draws NVN's last vertex as asked: nothing is
// counted or printed there. On macOS only (provoking_first): Windows and Linux record and print as before, whatever their device ----
struct ProvokingTally {
    std::atomic<int64_t> draws{0}, by[provoking::kKinds][provoking::kTopos]{}, flat{0}, layer{0}, geometry{0}, unfilled{0}, restart{0};
    // (of them, the indirect and count draws: indexed, their records (maxDrawCount), and an indexed one's bound index range: the bytes
    // to its pool's end, index_extent, which a rewrite of its indices on the GPU could read)
    std::atomic<int64_t> ind{0}, ind_indexed{0}, ind_records{0}, ind_bound{0}, ind_bound_most{0};
    // (the fix: direct draws drawn as lists with each primitive's last vertex first, those drawn as they were, the mesh fallback's draws
    // drawn through its rotation list, and the mesh fallback's rotated draws whose records area was cut to what their list covers: the
    // corners past it are cut, the census's)
    std::atomic<int64_t> listed{0}, kept{0}, rotated{0}, cut{0};
    // (every adjacency draw, of any program: MoltenVK has no geometry stage and draws them as plain lists, mvk_datatypes.mm:497-512)
    std::atomic<int64_t> adj[provoking::kKinds]{}, adj_geometry{0};
};
ProvokingTally provoking_tally;
/// Whether the draws that depend on the provoking vertex are counted and converted here: a device without provokingVertexLast, on
/// macOS only (MoltenVK 1.4.2 offers it only with Metal's private API). Windows and Linux record and print as before, whatever their
/// device says: taking the count and the lists to every device without provokingVertexLast is a change for every platform
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
bool provoking_first() {
#if defined(__APPLE__)
    return !dev.provoking_vertex;
#else
    return false;   // (Windows and Linux: NVN's last vertex asked of the device, as before)
#endif
}
#endif
static_assert((int)Shader::IR::Attribute::Generic0X == 32, "provoking::generics reads generic i at mask bits 32 + 4i");
/// Why p's rasterized result depends on the provoking vertex (provoking::Need): its fragment stage reads a generic that is flat
/// (Shader::Info::interpolation, the fragment program's own, PixelImap::Constant: the SPIR-V back end decorates exactly those Flat,
/// spirv_emit_context.cpp, as the fragment stage's input types are all float) and that its last stage before rasterization writes
/// (that stage's Info::stores: the back end declares no input the previous stage does not store), or that stage writes the layer,
/// viewport index or viewport mask. The mesh fallback's last stage is its generated vertex stage, which writes what the mesh program
/// stores (its Info is the mesh stage's): its per-primitive generics are Flat in the fragment program too (vk_shader.cpp), the same
/// value at every corner. Info is kept whole in the program cache (vk_progcache.cpp put_info)
uint8_t provoking_need(const Program& p) {
    const Stage* frag = nullptr;
    const Stage* last = nullptr;
    int rank = -1;
    for (const Stage& st : p.stages) {
        if (st.vk_stage == VK_SHADER_STAGE_FRAGMENT_BIT) frag = &st;
        if (p.fallback ? st.info.is_mesh : provoking::raster_rank((uint32_t)st.vk_stage) > rank)
            rank = provoking::raster_rank((uint32_t)st.vk_stage), last = &st;
    }
    if (!last) return 0;
    uint32_t flat = 0;
    for (uint32_t i = 0; frag && i < 32; i++) flat |= (uint32_t)(frag->info.interpolation[i] == Shader::Interpolation::Flat) << i;
    if (frag) flat &= provoking::generics(frag->info.loads.mask);
    const auto& o = last->info.stores;
    return provoking::need(flat, provoking::generics(o.mask), o[Shader::IR::Attribute::Layer] || o[Shader::IR::Attribute::ViewportIndex] ||
                                                                  o.AnyComponent(Shader::IR::Attribute::ViewportMask));
}
/// A draw recorded: counted when the device has no provokingVertexLast and p depends on it; an adjacency draw, counted of any program
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
void provoking_note(const NvnState& s, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo) {
    if (!provoking_first()) return;
    ProvokingTally& t = provoking_tally;
    t.draws++;
    const provoking::Topo pt = provoking::topo_of((uint32_t)topo, !d.mesh && d.prim == NVN_DRAW_PRIMITIVE_QUADS);
    const provoking::Kind k = provoking::kind_of(d.mesh, p.fallback, d.indirect != 0, d.count_addr != 0);
    bool geometry = false;
    for (const Stage& st : p.stages) geometry |= st.vk_stage == VK_SHADER_STAGE_GEOMETRY_BIT;
    if (provoking::adjacency(pt)) t.adj[(int)k]++, t.adj_geometry += geometry;
    const uint8_t need = provoking_need(p);
    if (!provoking::counted(dev.provoking_vertex, need)) return;
    t.by[(int)k][(int)pt]++;
    t.flat += (need & provoking::kFlat) != 0, t.layer += (need & provoking::kLayer) != 0;
    t.geometry += geometry;
    t.unfilled += !d.mesh && s.poly.mode <= 1;   // (vk_draw.cpp's pipelines: 0 points, 1 lines, the rest filled)
    t.restart += !d.mesh && d.indexed && s.restart &&
                 (pt == provoking::Topo::TriStrip || pt == provoking::Topo::TriFan || pt == provoking::Topo::LineStrip);
    if (k == provoking::Kind::Indirect || k == provoking::Kind::Count) {
        t.ind++, t.ind_indexed += d.indexed, t.ind_records += std::max(d.max, 1);
        if (d.indexed) {
            const int64_t bound = (int64_t)draw_glue::index_extent(d);
            t.ind_bound += bound;
            for (int64_t m = t.ind_bound_most.load(std::memory_order_relaxed);
                 bound > m && !t.ind_bound_most.compare_exchange_weak(m, bound);) {
            }
        }
    }
}
#endif
/// (the fix) A direct draw drawn as a triangle list with each triangle's last vertex first. provoking_list decides it before the
/// pipeline is chosen (the list's) and reads the game's indices; provoking_room takes the list's room in the stream of the recording
/// the draw is recorded in: after the memory admission, which may have handed the draw to a new recording (vk_replay.cpp
/// admission_handoff), whose stream it must read (the old one's is rewritten once its slot is reused), and before anything else of the
/// draw takes room there; provoking_write writes the list into that room as the draw is recorded, in the recording's command buffer or
/// the open mesh batch's segment (records_into_recording). The index bytes are the thread's buffer, lent to the list and given back
/// when it goes
std::vector<uint8_t>& provoking_spare() {
    thread_local std::vector<uint8_t> spare;
    return spare;
}
ProvokingList provoking_kept(const DrawArgs& d, const char* why) {
    const int64_t n = ++provoking_tally.kept;
    if (n <= 16 || n % 1000 == 0)
        logf_at(log_error, "vk: a draw depending on the provoking vertex drawn as it was, its flat values from each primitive's first "
                "vertex: %s (count %d, %s; %lld so far)", why, d.count, d.indexed ? "indexed" : "not indexed", (long long)n);
    return {};
}
/// On a device without provokingVertexLast, a direct draw of a convertible topology topo (triangles, strips, fans and the triangle
/// adjacency topologies; not lines, provoking.h) whose pipeline p depends on the provoking vertex and has no geometry stage: made
/// (drawn as provoking_write's list) when the recording's stream has room for the list now (taken after the admission: provoking_room)
/// and an indexed draw's indices read on the CPU as they were submitted (as draw()'s quads are). Not made (made false): another device
/// or draw, or logged at error level and counted, the draw then drawn as it was
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
bool provoking_may(const Program& p, const DrawArgs& d, VkPrimitiveTopology topo) {
    if (!provoking_first()) return false;
    if (d.mesh || d.indirect || d.prim == NVN_DRAW_PRIMITIVE_QUADS || d.count <= 0) return false;
    const provoking::Topo t = provoking::topo_of((uint32_t)topo, false);
    if (!provoking::convertible(t)) return false;
    for (const Stage& st : p.stages)
        if (st.vk_stage == VK_SHADER_STAGE_GEOMETRY_BIT) return false;   // (its primitives are the geometry stage's own)
    return provoking_need(p);
}
ProvokingList provoking_list(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo) {
    if (!provoking_may(p, d, topo)) return {};
    if (!draw_glue::into_recording(cmd)) return provoking_kept(d, "outside the recording's command buffer");
    if (!draw_glue::reserve(provoking::list_bound((uint32_t)d.count) * 4, 4)) return provoking_kept(d, "no room in the recording's stream");
    ProvokingList l;
    if (d.indexed) {
        l.raw.swap(provoking_spare());
        l.raw.resize((size_t)d.count * (d.itype == 0 ? 1 : d.itype == 1 ? 2 : 4));
        if (!memory_read_as_submitted(d.ibuf, l.raw.data(), l.raw.size()))
            return provoking_kept(d, "its indices are not readable on the CPU");
    }
    l.made = true;
    return l;
}
#endif
/// The list provoking_list made for the draw d of topology topo (the game's), written into the room provoking_room took for it as the
/// draw is recorded: its positions as the triangle list with each triangle's last vertex first (provoking::convert), from the game's
/// indices or, for a draw without indices, the positions themselves (drawn from its first vertex as the vertex offset). Primitive
/// restart as dynamic_state enables it: indexed strips, fans and adjacency. Returns the indices written (list_bound at most: the room's)
uint32_t provoking_write(const NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo, const ProvokingList& l, const ProvokingRoom& room) {
    const uint32_t n = (uint32_t)d.count, unit = d.itype == 0 ? 1 : d.itype == 1 ? 2 : 4;
    uint32_t* out = reinterpret_cast<uint32_t*>(room.mapped);
    const uint8_t* idx = l.raw.data();
    const auto src = [&](uint32_t i) {
        if (!d.indexed) return i;
        uint32_t v = 0;
        std::memcpy(&v, idx + (size_t)i * unit, unit);
        return v;
    };
    const bool restart = d.indexed && s.restart && topo != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;   // (dynamic_state's rule)
    const uint32_t written = (uint32_t)provoking::convert(provoking::topo_of((uint32_t)topo, false), n, src, restart,
                                                          provoking::restart_value(d.itype), [&](uint32_t v) { *out++ = v; });
    provoking_tally.listed++;
    return written;
}
/// (the fix for the mesh fallback) The static index list provoking::rotation(j) for j < n (triangles), in a host-visible index buffer
/// made at the first draw that needs it and made again, larger, when one needs more: the old ones are kept, as a recording may still
/// read them. want: the corners the draw's records area holds for its program; first: those the first area holds for it, always
/// made. Past those (MeshCountDraws: the area grows) only while the renderer's allowance holds the list, as the area's own rule
/// (mesh_area::affordable against vram_usage: on unified memory, unified_budget.h's); else the first's. The list it has: n fewer than
/// want when held back (provoking_fallback cuts the draw's area to it); buffer VK_NULL_HANDLE: none made
struct ProvokingRotation {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t n = 0;
};
ProvokingRotation provoking_rotation(uint64_t want, uint64_t first) {
    struct List {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation alloc = nullptr;
        uint64_t n = 0;
    };
    static std::mutex mu;
    static List l;
    static std::vector<List> kept;
    std::lock_guard lk(mu);
    if (l.n >= want) return {l.buffer, l.n};
    uint64_t n = want;
    if (n > first) {
        uint64_t used = 0, allowed = 0;
        const bool known = vram_usage(&used, &allowed);
        if (!known || !mesh_area::affordable(n * 4, used, allowed)) {
            static std::atomic<int> told{0};
            if (told++ < 8)
                logf("vk: provoking vertex: the mesh fallback's rotation list stays at %llu indices, not %llu: %llu MB of the GPU's memory "
                     "in use, %llu MB allowed%s; a draw's corners past it are cut, and counted (vk: mesh fallback cuts)",
                     (unsigned long long)std::max(first, l.n), (unsigned long long)want, (unsigned long long)(used >> 20),
                     (unsigned long long)(allowed >> 20), known ? "" : " (unknown)");
            n = first;
        }
    }
    if (n <= l.n) return {l.buffer, l.n};
    List made;
    void* mapped = nullptr;
    if (!create_buffer(n * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true, made.buffer, made.alloc, &mapped, true) || !mapped) {
        if (made.buffer || made.alloc) destroy_buffer(made.buffer, made.alloc);
        return {l.buffer, l.n};
    }
    uint32_t* w = static_cast<uint32_t*>(mapped);
    for (uint64_t j = 0; j < n; j++) w[j] = provoking::rotation((uint32_t)j);   // (n < 2^32: the area's words are a u32)
    if (!flush_mapped_checked(made.alloc, n * 4)) {
        destroy_buffer(made.buffer, made.alloc);
        return {l.buffer, l.n};
    }
    made.n = n;
    if (l.buffer) kept.push_back(l);
    l = made;
    logf("vk: provoking vertex: the mesh fallback's triangles drawn with their last corner first through a list of %llu indices",
         (unsigned long long)n);
    return {l.buffer, l.n};
}
/// On a device without provokingVertexLast, fallback_record's decision for the mesh fallback program p's draw d on the records f, when
/// p draws triangles and depends on the provoking vertex: its commands drawn indexed through the rotation list. A single draw's is
/// the records' header as a VkDrawIndexedIndirectCommand (the vertex count is its index count; the allocator's word after the
/// header's four is its first instance, which nothing reads: the generated vertex stage reads only its vertex index and has no vertex
/// input, so it needs drawIndirectFirstInstance); a count draw's (MeshCountDraws) are its maxDrawCount commands in the arena, written
/// as such by fallback_record_count (first instance 0). The list covers the corners f's area holds for p (provoking::fallback_corners,
/// the epilogue's fit; the area grows); where it covers fewer (the allowance held it back), the header carries what it covers
/// (provoking::fallback_area), so the epilogue cuts the corners past it as past the area and the census counts them: no index past
/// the list is read. area: the words the draw's header carries. No list: drawn as before (another device, points or lines (counted
/// only, provoking.h), a program that does not depend on it; or, with kept's reason, logged and counted at the draw). On macOS only
/// (provoking_first): Windows and Linux draw the fallback as before, whatever their device
FallbackRotation provoking_fallback(const Program& p, const DrawArgs& d, uint64_t area_words) {
    if (!provoking_first()) return FallbackRotation(area_words);
    FallbackRotation r(area_words);
    if (p.fallback_topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST || !provoking_need(p)) return r;
    if (!d.count_addr && dev.features.drawIndirectFirstInstance != VK_TRUE) {
        r.kept = "the mesh fallback's draw, and no drawIndirectFirstInstance";
        return r;
    }
    // (a record's words in the area as the stages divide it: a Packed4 record's without the validity word, provoking.h
    // fallback_fit_words)
    const uint32_t words = provoking::fallback_fit_words(p.fallback_record_words, mesh_fallback_layout() == 2);
    const ProvokingRotation l = provoking_rotation(provoking::fallback_corners(area_words, words),
                                                   provoking::fallback_corners(Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS, words));
    if (!l.buffer) {
        r.kept = "the mesh fallback's draw, and its rotation list was not made";
        return r;
    }
    r.list = l.buffer, r.corners = l.n;
    r.area = provoking::fallback_area(area_words, l.n, words);
    return r;
}
/// (the fix for the mesh fallback, at its draw) provoking_fallback's decision counted: drawn through the list (and, where the list
/// covered fewer corners than the area holds, the area cut to it: logged at error level, counted. Only then: an area whose last
/// words hold less than a record is not cut, provoking::fallback_area), or drawn as it was (logged at error level, counted), or
/// neither (another device or program; Windows and Linux)
#if LS_MAC_PATHS   // (elsewhere vk_draw_quirks.h's stand-in: mac_paths.h)
void provoking_fallback_drawn(const Program& p, const DrawArgs& d, const FallbackRotation& r) {
    if (!provoking_first()) return;
    if (r.kept) provoking_kept(d, r.kept);
    if (!r.list) return;
    provoking_tally.rotated++;
    if (r.area >= r.records) return;
    const int64_t n = ++provoking_tally.cut;
    if (n <= 16 || n % 1000 == 0)
        logf_at(log_error, "vk: the mesh fallback's %sdraw of %016llx drawn with each primitive's last corner first, its records area "
                "cut from %llu to %llu words: its rotation list covers %llu corners of the %llu the area holds, and the corners it takes "
                "past them are not drawn, and counted (vk: mesh fallback cuts) (%lld so far)", d.count_addr ? "count " : "",
                (unsigned long long)p.key, (unsigned long long)r.records, (unsigned long long)r.area, (unsigned long long)r.corners,
                (unsigned long long)provoking::fallback_corners(
                    r.records, provoking::fallback_fit_words(p.fallback_record_words, mesh_fallback_layout() == 2)),
                (long long)n);
}
#endif
/// (ProvokingFirst) Only on a device without provokingVertexLast: the draws depending on the provoking vertex since the last report, a
/// frame over `frames` frames, of all the draws, by kind and topology (the cells that are not 0), the indirect and count ones among
/// them, and the adjacency draws of any program; with the totals. Log-only
void draw_provoking_report(const char* when, double frames) {
    if (!provoking_first()) return;
    const ProvokingTally& t = provoking_tally;
    static int64_t l_draws, l_by[provoking::kKinds][provoking::kTopos], l_flat, l_layer, l_geometry, l_unfilled, l_restart, l_ind,
        l_ind_indexed, l_ind_records, l_ind_bound, l_adj[provoking::kKinds], l_adj_geometry, l_listed, l_rotated;
    std::string cells, adj;
    int64_t sum = 0, total = 0, adj_sum = 0, adj_total = 0;
    for (int k = 0; k < provoking::kKinds; k++) {
        for (int o = 0; o < provoking::kTopos; o++) {
            const int64_t n = t.by[k][o].load();
            total += n, sum += n - l_by[k][o];
            if (n != l_by[k][o]) {
                char c[96];
                snprintf(c, sizeof c, "%s%s %s %.1f", cells.empty() ? "" : ", ", provoking::kind_name((provoking::Kind)k),
                         provoking::topo_name((provoking::Topo)o), (n - l_by[k][o]) / frames);
                cells += c;
            }
            l_by[k][o] = n;
        }
        const int64_t a = t.adj[k].load();
        adj_total += a, adj_sum += a - l_adj[k];
        if (a != l_adj[k]) {
            char c[64];
            snprintf(c, sizeof c, "%s%s %.1f", adj.empty() ? "" : ", ", provoking::kind_name((provoking::Kind)k), (a - l_adj[k]) / frames);
            adj += c;
        }
        l_adj[k] = a;
    }
    const int64_t draws = t.draws.load(), flat = t.flat.load(), layer = t.layer.load(), geometry = t.geometry.load(),
                  unfilled = t.unfilled.load(), restart = t.restart.load(), ind = t.ind.load(), ind_indexed = t.ind_indexed.load(),
                  ind_records = t.ind_records.load(), ind_bound = t.ind_bound.load(), adj_geometry = t.adj_geometry.load(),
                  listed = t.listed.load(), rotated = t.rotated.load();
    logf("vk: provoking vertex (%s; no provokingVertexLast: flat values from each primitive's first vertex, NVN's from its last): "
         "%.1f draws a frame depend on it, of %.1f (%.1f with flat inputs, %.1f writing the layer or viewport)%s%s; of them %.1f with a "
         "geometry stage, %.1f not filled, %.1f indexed strips, fans or line strips with restart on; indirect or count %.1f a frame "
         "(%.1f indexed, %.1f records, %.1f MB of bound index range, %lld bytes at most); %lld so far. Adjacency draws, any program: "
         "%.1f a frame%s%s%s, %.1f with a geometry stage; %lld so far. Drawn as lists with each primitive's last vertex first: %.1f a "
         "frame, %lld so far; the mesh fallback's draws with each primitive's last corner first: %.1f a frame, %lld so far (of them "
         "with their records area cut to what the list covers: %lld so far); drawn as they were: %lld so far",
         when, sum / frames, (draws - l_draws) / frames, (flat - l_flat) / frames, (layer - l_layer) / frames, cells.empty() ? "" : ": ",
         cells.c_str(), (geometry - l_geometry) / frames, (unfilled - l_unfilled) / frames, (restart - l_restart) / frames,
         (ind - l_ind) / frames, (ind_indexed - l_ind_indexed) / frames, (ind_records - l_ind_records) / frames,
         (double)(ind_bound - l_ind_bound) / frames / 1048576.0, (long long)t.ind_bound_most.load(), (long long)total, adj_sum / frames,
         adj.empty() ? "" : " (", adj.c_str(), adj.empty() ? "" : ")", (adj_geometry - l_adj_geometry) / frames, (long long)adj_total,
         (listed - l_listed) / frames, (long long)listed, (rotated - l_rotated) / frames, (long long)rotated, (long long)t.cut.load(),
         (long long)t.kept.load());
    l_draws = draws, l_flat = flat, l_layer = layer, l_geometry = geometry, l_unfilled = unfilled, l_restart = restart;
    l_ind = ind, l_ind_indexed = ind_indexed, l_ind_records = ind_records, l_ind_bound = ind_bound, l_adj_geometry = adj_geometry;
    l_listed = listed, l_rotated = rotated;
}

} // namespace mkwvk
