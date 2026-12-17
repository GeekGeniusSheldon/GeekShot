// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, StreamRoom: reports/2026-11-15-stream-room.md) tests/test_stream_room.py: no draw that reads a list or record from the
// recording's stream is left out for want of room, whatever the switches. Cut out of gpu/vk/vk_draw.cpp: the recording's resources
// and stream (RecordingRes, stream_insert .. stream_alloc), MeshBatch's command buffer redirect (mesh_batch_cmd) and the recording
// test (records_into_recording, where the tree has it), ProvokingFirst's tally, list, room and write, DrawIdDirect's record, and from
// draw(): the list's decision, what follows its admission, the direct quads and the direct and indirect binds. Around them a model
// of the replay (recordings in slots, a pass, a mesh batch's segments emitted into their primary at the pass's end, the admission's
// handoff, the descriptors' uploads into the stream) and of the GPU (each submission run in order, the segments where their primary
// executes them, indices read from the bound buffer's bytes, triangles assembled by Vulkan's rules with the first vertex
// provoking, as Metal does). No Vulkan device, no game.
//
// Every draw a frame makes must come out of the GPU once, in the game's order: a list draw with the game's triangles and NVN's
// provoking vertex, a draw kept as it was (counted, logged) with the game's triangles. Left out: none. The frame is run #36's shape
// (I40, reports/2026-11-15-mac-startup-36-windowed.md): count-4 strips, not indexed, that depend on the provoking vertex, recorded
// in a pass a mesh fallback draw opened a batch in, between restart-off 8-bit draws.
//
//     stream_room_test CASE    matrix | full-between | handoff-no-room | no-memory | drawid-segment | quads-full
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "count_draws.h"
#include "drawid_direct.h"
#include "fan_indirect.h"
#include "flat_map.h"
#include "mesh_batch.h"
#include "perf_lines.h"
#include "provoking.h"
#include "quad_draws.h"
#define LS_MAC_PATHS 1   // (gpu/vk/mac_paths.h: the macOS paths this models, as an Apple build has them)
constexpr bool kMacPaths = true;

#define FINE_SCOPE(...) ((void)0)
#define FINE_N(...) ((void)0)

namespace Shader {
namespace IR {
enum class Attribute : uint64_t { Generic0X = 32, DrawID = 258 };
}   // namespace IR
struct VaryingState {
    std::bitset<512> mask{};
    void Set(IR::Attribute a, bool on = true) { mask[static_cast<size_t>(a)] = on; }
    bool operator[](IR::Attribute a) const noexcept { return mask[static_cast<size_t>(a)]; }
};
struct Info {
    VaryingState loads;
};
}   // namespace Shader

namespace mkwvk {
using VmaAllocation = void*;
enum { NVN_DRAW_PRIMITIVE_QUADS = 7 };
@DRAWARGS@;
@BUFFERREF@;
@SEGARENAREF@;
struct NvnState {
    bool restart = false;
};
struct Stage {
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    Shader::Info info;
};
struct Program {
    uint64_t key = 0;
    std::vector<Stage> stages;
    bool provoking = false;   // (its fragment stage reads a flat value its vertex stage writes: provoking_need's kFlat)
};
struct Device {
    VkDriverId driver_id = VK_DRIVER_ID_MOLTENVK;
    bool provoking_vertex = false;   // (no provokingVertexLast: MoltenVK)
    bool index8_size = false;
    VkPhysicalDeviceFeatures features{};
    struct { bool drawid_indirect = true; } policy;   // (device_policy.h: MoltenVK's)
} dev;

// ---- logs ----
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
std::vector<std::string> logs;
void logv(const char* fmt, va_list ap) {
    char line[1024];
    vsnprintf(line, sizeof line, fmt, ap);
    logs.push_back(line);
}
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); logv(fmt, ap); va_end(ap); }
void logf_at(LogLevel, const char* fmt, ...) { va_list ap; va_start(ap, fmt); logv(fmt, ap); va_end(ap); }
size_t logged(const char* part) {
    size_t n = 0;
    for (const std::string& l : logs) n += l.find(part) != std::string::npos;
    return n;
}

// ---- buffers: host-visible ones (the streams; a failure on demand), and the game's index buffers ----
std::map<VkBuffer, std::vector<uint8_t>> bufs;
uintptr_t serial = 0x10000;
bool fail_buffer = false;
bool grow_off = false;
uint64_t kStream = 4096;
bool create_buffer(uint64_t size, VkBufferUsageFlags, bool, VkBuffer& b, VmaAllocation& a, void** mapped, bool = false) {
    if (fail_buffer) return false;
    // (main's streams always grow: RX_VK_STREAM_GROW_OFF is gone. The fixture still models the no-room arms of the tests below by
    // refusing a stream's growth when the case asks for a stream that cannot grow, as a system with no buffer would)
    if (grow_off && size > kStream) return false;
    b = reinterpret_cast<VkBuffer>(++serial), a = reinterpret_cast<VmaAllocation>(++serial);
    std::vector<uint8_t>& bytes = bufs[b];
    bytes.assign((size_t)size, 0xA5);
    *mapped = bytes.data();
    return true;
}
void destroy_buffer(VkBuffer b, VmaAllocation) { bufs.erase(b); }
VkBufferUsageFlags stream_usage() { return 0; }
bool stream_grow_off() { return grow_off; }
std::atomic<uint64_t> stream_peak{0}, stream_extra{0}, stream_grown{0};
struct SimTurfSample { uint64_t addr, frame; bool pool; };
@RECORDING_RES@;
std::deque<RecordingRes> res;
thread_local RecordingRes* cur = nullptr;
thread_local VkCommandBuffer rec_cmd = VK_NULL_HANDLE;
@STREAM@

std::map<uint64_t, VkBuffer> guest;   // (an index buffer's guest address: its buffer, bytes in bufs)
bool memory_read_as_submitted(uint64_t gpu, void* dst, uint64_t n) {
    const auto it = guest.find(gpu);
    if (it == guest.end() || bufs[it->second].size() < n) return false;
    std::memcpy(dst, bufs[it->second].data(), (size_t)n);
    return true;
}
BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool) {
    const auto it = guest.find(gpu);
    return it == guest.end() ? BufferRef{} : BufferRef{it->second, 0, size, 0};
}

// ---- command buffers: what each records, run by the GPU model at the submission ----
enum Op { BIND_INDEX, PIPELINE, DRAW, DRAW_INDEXED, DRAW_INDIRECT, DRAW_INDEXED_INDIRECT, EXECUTE, MARK };
struct Cmd {
    Op op;
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0;
    uint32_t w[5] = {};
    VkIndexType type = VK_INDEX_TYPE_UINT32;
    VkPrimitiveTopology topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    bool reads_draw_index = false;
    std::vector<VkCommandBuffer> segs;
};
std::map<VkCommandBuffer, std::vector<Cmd>> lists;
VkCommandBuffer new_cmd() {
    const VkCommandBuffer c = reinterpret_cast<VkCommandBuffer>(++serial);
    lists[c].clear();
    return c;
}
void bind_index(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset, VkIndexType type, VkDeviceSize = VK_WHOLE_SIZE) {
    Cmd c{BIND_INDEX};
    c.buffer = buffer, c.offset = offset, c.type = type;
    lists[cmd].push_back(c);
}
const Program* drawing = nullptr;   // (the draw being recorded: whether its program reads the draw index, for the GPU model)
void record_draw(VkCommandBuffer cmd, Op op, std::initializer_list<uint32_t> w, VkBuffer b = VK_NULL_HANDLE, uint64_t off = 0) {
    Cmd c{op};
    std::copy(w.begin(), w.end(), c.w);
    c.buffer = b, c.offset = off;
    c.reads_draw_index = drawing && drawing->stages.size() && drawing->stages[0].info.loads[Shader::IR::Attribute::DrawID];
    lists[cmd].push_back(c);
}
void vkCmdDraw(VkCommandBuffer c, uint32_t n, uint32_t i, uint32_t f, uint32_t fi) { record_draw(c, DRAW, {n, i, f, fi}); }
void vkCmdDrawIndexed(VkCommandBuffer c, uint32_t n, uint32_t i, uint32_t f, int32_t vo, uint32_t fi) {
    record_draw(c, DRAW_INDEXED, {n, i, f, (uint32_t)vo, fi});
}
void vkCmdDrawIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t) { record_draw(c, DRAW_INDIRECT, {n}, b, o); }
void vkCmdDrawIndexedIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t) {
    record_draw(c, DRAW_INDEXED_INDIRECT, {n}, b, o);
}
void vkCmdDrawIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { std::abort(); }
void vkCmdDrawIndexedIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { std::abort(); }

// ---- MeshBatch: the open batch's pass in segments, which the primary executes at the pass's end ----
struct MeshBatchPass {
    mesh_batch::State st;
    VkCommandBuffer primary = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> segs;
};
MeshBatchPass batch;
MeshBatchPass& mesh_bp() { return batch; }
@MESH_BP_OPEN@
@MESH_BATCH_CMD@
@RECORDS@
@QUIRKS_TYPES@
namespace draw_glue {   // (as vk_draw.cpp's: the recording state vk_draw_quirks.cpp uses)
bool into_recording(VkCommandBuffer cmd) { return records_into_recording(cmd); }
uint64_t alloc(uint64_t n, uint64_t align) { return stream_alloc(n, align); }
bool reserve(uint64_t n, uint64_t align) { return stream_reserve(n, align); }
VkBuffer stream() { return cur ? cur->stream : VK_NULL_HANDLE; }
uint8_t* stream_mapped() { return cur && cur->stream ? cur->mapped : nullptr; }
}   // namespace draw_glue

// ---- ProvokingFirst and DrawIdDirect, as vk_draw.cpp has them ----
uint8_t provoking_need(const Program& p) { return p.provoking ? provoking::kFlat : 0; }
@PROVOKING_FIRST@
@TALLY@;
ProvokingTally provoking_tally;
@PROVOKING@
@DRAWID@
@PROVOKING_ROOM@

// ---- what draw() calls around the cut lines ----
struct Targets {};
struct PipeEntry {
    std::atomic<bool> ready{true};
    std::atomic<VkPipeline> pipeline{VK_NULL_HANDLE};
};
std::map<VkPrimitiveTopology, std::unique_ptr<PipeEntry>> pipes;
PipeEntry* graphics_pipeline(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology topo, const uint8_t*) {
    std::unique_ptr<PipeEntry>& e = pipes[topo];
    if (!e) e = std::make_unique<PipeEntry>(), e->pipeline = reinterpret_cast<VkPipeline>(uintptr_t(0x9100 + (uint32_t)topo));
    return e.get();
}
void wait_for(std::atomic<bool>&) {}
struct Pass {
    int draws = 0;
};
Pass& pass() { static Pass p; return p; }
struct OccGuard {
    void issue() {}
    void end() {}
};
struct U8Widened {   // (8-bit indices widened: never here, the model's device takes 8-bit indices)
    BufferRef ib, cnt, args;
    bool gpu_count = false;
    uint32_t records = 0;
};
U8Widened u8_indices_widened(const DrawArgs&, bool) { std::abort(); }
namespace rt {
bool on() { return false; }
bool scene_xfb_wanted(const Program&) { return false; }
void scene_xfb_drop() {}
}   // namespace rt
struct { VkCommandBuffer cmd = VK_NULL_HANDLE; } stats_query;
template <typename... A> void rt_xfb_capture(A&&...) { std::abort(); }
struct {   // (CmdBound: what the command buffer has bound; draw() reads cb.dyn.restart and clears cb.ib.on for a gathered index)
    struct {
        bool on = false;
    } ib;
    struct {
        VkBool32 restart = VK_FALSE;
    } dyn;
} cb;
struct W8Bind {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
W8Bind widen8_range(VkCommandBuffer, const DrawArgs&, const BufferRef&, bool) { return {}; }
void fan_indirect_split(VkCommandBuffer, bool, const BufferRef&, uint32_t, int) { std::abort(); }
void census_restart(const NvnState&, const DrawArgs&, VkPrimitiveTopology, uint64_t) {}
template <typename... A> void motion_capture_after(A&&...) {}   // (#1449: no program here is listed for the motion capture)
void census_draw(const NvnState&, uint64_t) {}
void provoking_note(const NvnState&, const Program&, const DrawArgs&, VkPrimitiveTopology) {}
void census_fan_draw(PipeEntry&, VkPipeline, VkPrimitiveTopology, int) {}
bool perf_timeline_on() { return false; }
void perf_drawn(VkCommandBuffer, const Program&, const DrawArgs&, VkPrimitiveTopology, int) {}
bool quad_rotated() { return true; }   // (Apple: quad_draws::rotated)
void quad_drawn(const Program&, bool) {}
@SIZES@
int64_t st_draws = 0;
int skipped = 0;
#define SKIP_HERE()     \
    do {                \
        skipped++;      \
        return false;   \
    } while (0)

// ---- the replay around draw(): recordings in slots, the pass, the batch, the admission's handoff, the descriptors' uploads ----
struct Cfg {
    bool mesh_batch = true, grow = true, handoff = false;
    uint64_t stream = 2u << 20;
};
Cfg cfg;
int slot_next = 0;
constexpr int kSlots = 3;
struct Seen {
    uint32_t id = 0;
    bool mark = false, drawid_ok = true;
    std::vector<std::array<uint32_t, 3>> tris;   // (each as its provoking vertex, then the others in the triangle's order)
};
std::vector<Seen> gpu;   // (what the GPU drew, in its order)
void end_pass() {   // (end_pass: the open batch's segments executed in their primary)
    MeshBatchPass& b = mesh_bp();
    if (!b.st.open) return;
    Cmd c{EXECUTE};
    c.segs = b.segs;
    lists[b.primary].push_back(c);
    b.st.close(), b.segs.clear();
}
void begin_recording() {   // (vk_replay.cpp begin_recording, draw_begin_recording: the slot's first stream, its grown ones kept)
    const int slot = slot_next;
    slot_next = (slot_next + 1) % kSlots;
    RecordingRes& r = res[(size_t)slot];   // (reset() made each slot's first stream, as the replay's first use of the slot does)
    const RecordingRes::Stream& s = r.streams[0];
    r.si = 0, r.stream = s.buffer, r.stream_alloc = s.alloc, r.mapped = s.mapped, r.size = s.size, r.used = 0, r.before = 0;
    cur = &r, rec_cmd = new_cmd(), batch = MeshBatchPass{};
}
std::array<uint32_t, 3> first_provokes(uint32_t a, uint32_t b, uint32_t c) { return {a, b, c}; }
/// The triangles of a draw's vertices by Vulkan's rules (lists and strips), each from its provoking vertex: Metal's, the first
void assemble(VkPrimitiveTopology t, const std::vector<uint32_t>& v, Seen& out) {
    if (t == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        for (size_t k = 0; k + 3 <= v.size(); k += 3) out.tris.push_back(first_provokes(v[k], v[k + 1], v[k + 2]));
    else if (t == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        for (size_t k = 0; k + 3 <= v.size(); k++)
            out.tris.push_back(k % 2 ? first_provokes(v[k], v[k + 2], v[k + 1]) : first_provokes(v[k], v[k + 1], v[k + 2]));
    else
        std::abort();
}
void run(VkCommandBuffer cb) {   // (the GPU: a command buffer in order; a secondary begins with nothing bound)
    VkBuffer ib = VK_NULL_HANDLE;
    uint64_t ib_off = 0;
    VkPrimitiveTopology topo = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    for (const Cmd& c : lists[cb]) {
        if (c.op == BIND_INDEX) {
            if (c.type != VK_INDEX_TYPE_UINT32 && c.type != VK_INDEX_TYPE_UINT16) std::abort();
            ib = c.buffer, ib_off = c.offset | (c.type == VK_INDEX_TYPE_UINT16 ? 1ull << 63 : 0);
            continue;
        }
        if (c.op == PIPELINE) { topo = c.topo; continue; }
        if (c.op == EXECUTE) {
            for (VkCommandBuffer s : c.segs) run(s);
            continue;
        }
        Seen seen;
        if (c.op == MARK) {
            seen.id = c.w[0], seen.mark = true;
            gpu.push_back(seen);
            continue;
        }
        uint32_t w[5] = {};
        std::copy(c.w, c.w + 5, w);
        bool indexed = c.op == DRAW_INDEXED || c.op == DRAW_INDEXED_INDIRECT;
        if (c.op == DRAW_INDIRECT || c.op == DRAW_INDEXED_INDIRECT) {   // (one record, read now from the stream's bytes)
            const std::vector<uint8_t>& b = bufs.at(c.buffer);
            if (c.offset + (indexed ? 20 : 16) > b.size()) std::abort();
            std::memcpy(w, b.data() + c.offset, indexed ? 20 : 16);
        } else if (c.reads_draw_index) {
            seen.drawid_ok = false;   // (MoltenVK 1.4.2: a direct draw's draw index is a stale word, drawid_direct.h)
        }
        if (topo == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM) std::abort();
        std::vector<uint32_t> v;
        if (indexed) {
            const bool u16 = ib_off >> 63;
            const uint64_t at = (ib_off & ~(1ull << 63)) + (uint64_t)w[2] * (u16 ? 2 : 4);
            const std::vector<uint8_t>& b = bufs.at(ib);
            for (uint32_t i = 0; i < w[0]; i++) {
                uint32_t x = 0;
                if (at + (uint64_t)(i + 1) * (u16 ? 2 : 4) > b.size()) std::abort();
                std::memcpy(&x, b.data() + at + (uint64_t)i * (u16 ? 2 : 4), u16 ? 2 : 4);
                v.push_back(x + w[3]);
            }
        } else {
            for (uint32_t i = 0; i < w[0]; i++) v.push_back(w[2] + i);
        }
        if (v.empty()) std::abort();
        seen.id = v[0] / 1000;
        assemble(topo, v, seen);
        gpu.push_back(seen);
    }
}
void submit() {   // (the recording's end: its pass ended, then the GPU runs it, the stream flushed before)
    end_pass();
    run(rec_cmd);
    rec_cmd = VK_NULL_HANDLE;
}
VkCommandBuffer handoff() {   // (vk_replay.cpp admission_handoff: the pass ended, the recording submitted and waited for, a new one)
    submit();
    begin_recording();
    return rec_cmd;
}
uint64_t upload_bytes = 512;
void uploads() {   // (build_descriptors: the draw's uniform data copied into the stream, uniform_range's stream_alloc)
    if (upload_bytes) stream_alloc(upload_bytes, 16);   // (none made: its descriptors read the null buffer, never a draw left out)
}
void pipeline(VkCommandBuffer cmd, VkPrimitiveTopology topo) {   // (vkCmdBindPipeline and dynamic_state's topology)
    Cmd c{PIPELINE};
    c.topo = topo;
    lists[cmd].push_back(c);
}

/// draw()'s direct draw: the cut lines in draw()'s order (the list's decision; after the admission; the quads; the binds), the rest as
/// the replay and the stand-ins above. False: left out (SKIP_HERE)
bool draw_model(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d, Program& plain, VkPrimitiveTopology topo, bool hand_off) {
    Pass& ps = pass();
    const Targets at{};
    const uint8_t types[8]{};
    (void)at, (void)types;
    @DECIDE@
    PipeEntry* pe = graphics_pipeline(plain, s, at, topo, types);
    VkPipeline pl = pe->pipeline;
    if (hand_off) cmd = handoff();   // (draw()'s admission: replay_admit may hand the draw to a new recording)
    @ROOM@
    uploads();
    Program& p = plain;
    drawing = &p;
    cmd = mesh_batch_cmd(cmd);   // (draw(): the open batch's draws go into its segment)
    pipeline(cmd, topo);
    const SegArenaRef seg_ib{}, seg_args{};
    const BufferRef count_records{};
    const fan_indirect::Way fan_way = fan_indirect::Way::Driver;
    const bool widen_u8 = false, restart_on = false;
    const VkIndexType itype = d.itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : d.itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    OccGuard occ;
    (void)pl, (void)game_topo;
    if (d.prim == NVN_DRAW_PRIMITIVE_QUADS) {
        @QUADS@
        return true;
    }
    @BINDS@
    st_draws++, ps.draws++;
    return true;
}
}   // namespace mkwvk

using namespace mkwvk;
namespace {
int failures = 0, checks = 0;
void expect(bool ok, const std::string& what) {
    checks++;
    if (!ok && failures++ < 40) std::printf("FAIL: %s\n", what.c_str());
}

/// The game's draws, as the frame makes them: an id (its vertices are id * 1000 and up), what it is, and its triangles with NVN's
/// provoking vertex (the last: lists 3k+2, strips k+2) first
struct Want {
    uint32_t id = 0;
    bool mark = false, quads = false;
    std::vector<std::array<uint32_t, 3>> tris;
};
std::vector<Want> wanted;
uint32_t next_id = 1;
struct Counts {
    int64_t made = 0, left_out = 0, kept = 0, listed = 0, drawid_wrong = 0;
};
Counts counts;

Program provoking_program() {
    Program p;
    p.key = 0x9ABC, p.provoking = true;
    p.stages.resize(2), p.stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    return p;
}
std::array<uint32_t, 3> last_provokes(uint32_t a, uint32_t b, uint32_t c) { return {c, a, b}; }   // (cyclic: the winding kept)
/// A direct draw of the game: a strip or list, indexed (16-bit, its own guest buffer) or not, that depends on the provoking vertex
void game_draw(VkPrimitiveTopology topo, uint32_t count, bool indexed, bool hand_off = false, Program p = provoking_program()) {
    const uint32_t id = next_id++;
    DrawArgs d;
    d.prim = topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? 5 : 4;
    d.count = (int)count, d.indexed = indexed, d.itype = 1;
    std::vector<uint32_t> v(count);
    for (uint32_t i = 0; i < count; i++) v[i] = indexed ? (i * 7 + 3) % count : i;
    if (indexed) {
        const uint64_t at = 0x80000000ull + (uint64_t)id * 0x10000;
        const VkBuffer b = reinterpret_cast<VkBuffer>(++serial);
        std::vector<uint8_t>& bytes = bufs[b];
        bytes.resize(count * 2);
        for (uint32_t i = 0; i < count; i++) {
            const uint16_t x = (uint16_t)v[i];
            std::memcpy(bytes.data() + 2 * i, &x, 2);
        }
        guest[at] = b, d.ibuf = at, d.base_vertex = (int)(id * 1000);
    } else {
        d.first = (int)(id * 1000);
    }
    Want w;
    w.id = id;
    for (uint32_t& x : v) x += id * 1000;
    if (topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        for (size_t k = 0; k + 3 <= v.size(); k += 3) w.tris.push_back(last_provokes(v[k], v[k + 1], v[k + 2]));
    else
        for (size_t k = 0; k + 3 <= v.size(); k++)   // (strip triangle k: even (k, k+1, k+2), odd (k, k+2, k+1); NVN provokes k+2)
            w.tris.push_back(k % 2 ? std::array<uint32_t, 3>{v[k + 2], v[k + 1], v[k]} : last_provokes(v[k], v[k + 1], v[k + 2]));
    wanted.push_back(w);
    NvnState s;
    counts.made++;
    if (!draw_model(rec_cmd, s, d, p, topo, hand_off)) counts.left_out++;
}
void quad_draw(uint32_t quads) {   // (a direct quad draw, not indexed: its triangles made in the stream)
    const uint32_t id = next_id++;
    DrawArgs d;
    d.prim = NVN_DRAW_PRIMITIVE_QUADS, d.count = (int)(quads * 4), d.first = (int)(id * 1000);
    Want w;
    w.id = id, w.quads = true;
    w.tris.resize(quads * 2);
    wanted.push_back(w);
    Program p;
    p.key = 0x9AD5, p.stages.resize(1);
    NvnState s;
    counts.made++;
    if (!draw_model(rec_cmd, s, d, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false)) counts.left_out++;
}
void mark(VkCommandBuffer cmd) {   // (a draw the model does not look into: a fallback draw, an 8-bit draw)
    const uint32_t id = next_id++;
    Want w;
    w.id = id, w.mark = true;
    wanted.push_back(w);
    Cmd c{MARK};
    c.w[0] = id;
    lists[cmd].push_back(c);
}
/// A mesh fallback draw: with MeshBatch on, it joins the open batch (a new segment) while the batch holds fewer than its members, or
/// its pass ends and its own opens a batch; off, its pass ends for its dispatches and it is drawn in the pass begun again
void fallback() {
    MeshBatchPass& b = mesh_bp();
    if (cfg.mesh_batch && b.st.open && b.st.join(true, false, 0, mesh_batch::kMembers) == mesh_batch::Refuse::None) {
        b.st.split(), b.segs.push_back(new_cmd());
    } else {
        end_pass();
        if (cfg.mesh_batch) b.st.begin(), b.primary = rec_cmd, b.segs = {new_cmd()};
    }
    mark(mesh_batch_cmd(rec_cmd));
}
/// A restart-off 8-bit draw (Widen8, index8_raw): its pass ends for its widening at the draw (a batch's pass too)
void restart_off_8bit() {
    end_pass();
    mark(rec_cmd);
}

/// Run #36's frame: a pass a mesh fallback draw opens, two more joining, a count-4 strip (not indexed), an 8-bit draw, another strip,
/// a fallback draw (a new batch), an indexed list, a longer strip; then a pass of its own with two strips about an 8-bit draw
void frame(int f) {
    begin_recording();
    const bool hand_off = cfg.handoff && f % 3 == 1;
    fallback(), fallback(), fallback();
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    restart_off_8bit();
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false, hand_off);
    fallback();
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 12, true);
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 40, false);
    end_pass();
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    restart_off_8bit();
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    submit();
}

void reset(const Cfg& c) {
    cfg = c, grow_off = !c.grow, kStream = c.stream, fail_buffer = false, upload_bytes = 512;
    res.clear(), bufs.clear(), lists.clear(), guest.clear(), gpu.clear(), wanted.clear(), logs.clear(), pipes.clear();
    batch = MeshBatchPass{}, cur = nullptr, rec_cmd = VK_NULL_HANDLE, slot_next = 0, next_id = 1, counts = Counts{};
    skipped = 0;
    provoking_tally.listed = 0, provoking_tally.kept = 0;
    dev.features.drawIndirectFirstInstance = VK_TRUE;
    res.resize(kSlots);
    for (RecordingRes& r : res)
        if (!stream_insert(r, 0, kStream)) std::abort();
}
/// What the GPU drew against the game's draws: each once, in order; a list draw with NVN's triangles, a kept one with the same triangles
/// from another provoking vertex (counted); none missing
void compare(const std::string& name) {
    size_t g = 0;
    int64_t missing = 0;
    for (const Want& w : wanted) {
        if (g < gpu.size() && gpu[g].id == w.id) {
            const Seen& s = gpu[g++];
            counts.drawid_wrong += !s.drawid_ok;
            if (w.mark || w.quads) {
                expect(s.mark == w.mark && s.tris.size() == w.tris.size(), name + ": draw " + std::to_string(w.id) + " drawn as made");
                continue;
            }
            if (s.tris == w.tris) {
                counts.listed++;
                continue;
            }
            bool same = s.tris.size() == w.tris.size();
            for (size_t k = 0; same && k < s.tris.size(); k++) {
                std::array<uint32_t, 3> a = s.tris[k], b = w.tris[k];
                std::sort(a.begin(), a.end()), std::sort(b.begin(), b.end());
                same = a == b;
            }
            expect(same, name + ": draw " + std::to_string(w.id) + ": its triangles");
            counts.kept++;
        } else {
            expect(!w.mark, name + ": marked draw " + std::to_string(w.id) + " not drawn");
            missing++;
        }
    }
    expect(g == gpu.size(), name + ": the GPU drew only the game's draws, in its order");
    expect(missing == counts.left_out, name + ": every draw the GPU did not draw was one draw() left out");
}
std::string cfg_name(const Cfg& c) {
    char b[160];
    snprintf(b, sizeof b, "mesh batch %s, growth %s, %llu KB stream%s", c.mesh_batch ? "on" : "off",
             c.grow ? "on" : "off (RX_VK_STREAM_GROW_OFF)", (unsigned long long)(c.stream >> 10), c.handoff ? ", handoffs" : "");
    return b;
}
void report(const std::string& name) {
    std::printf("%s: %lld draws made, %lld left out, %lld drawn as lists, %lld drawn as they were, %lld with a stale draw index\n",
                name.c_str(), (long long)counts.made, (long long)counts.left_out, (long long)counts.listed, (long long)counts.kept,
                (long long)counts.drawid_wrong);
}

// ---- the cases ----
void case_matrix() {   // (every switch: no draw left out; lists wherever the stream can hold them)
    for (int m = 0; m < 16; m++) {
        Cfg c;
        c.mesh_batch = m & 1, c.grow = !(m & 2), c.stream = m & 4 ? 4096 : 2u << 20, c.handoff = m & 8;
        reset(c);
        if (c.stream == 4096) upload_bytes = 1280;   // (a 4 KB stream fills within a frame: its growth, or with it off its limit)
        for (int f = 0; f < 60; f++) frame(f);
        compare(cfg_name(c));
        report(cfg_name(c));
        expect(counts.left_out == 0 && skipped == 0, cfg_name(c) + ": no draw left out");
        expect(logged("left out") == 0, cfg_name(c) + ": no draw logged as left out");
        if (c.grow || c.stream > 4096) expect(counts.kept == 0, cfg_name(c) + ": every list drawn (room for each)");
        else expect(counts.kept > 0, cfg_name(c) + ": the stream filled (draws decided with no room drawn as they were)");
        expect(counts.listed + counts.kept == 60 * 6, cfg_name(c) + ": every provoking draw drawn, once");
    }
}
void case_full_between() {   // (RX_VK_STREAM_GROW_OFF: room at the decision, the draw's own uploads fill the stream before its draw)
    Cfg c;
    c.mesh_batch = true, c.grow = false, c.stream = 4096;
    reset(c);
    begin_recording();
    upload_bytes = 0;
    const uint64_t list = provoking::list_bound(4) * 4;   // (the room a count-4 strip's list takes: 48 bytes)
    for (int i = 0; i < 8; i++) game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    if (stream_alloc(4096 - 8 * list - 64, 4) == UINT64_MAX) std::abort();   // (64 bytes left: room for the next list at its decision)
    upload_bytes = 48;   // (its descriptors' uploads, after the decision: 16 bytes left, fewer than its list's 48)
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    submit();
    compare("full between");
    report("full between");
    expect(counts.left_out == 0, "full between: no draw left out");
    expect(counts.listed == 9, "full between: every list drawn, the last one's room taken before the uploads");
}
void case_handoff_no_room(bool memory) {   // (a handoff after the decision: the new recording's stream cannot hold the list)
    Cfg c;
    c.mesh_batch = true, c.grow = memory, c.stream = 4096;
    reset(c);
    grow_off = false;   // (the 64 KB stream slot 0 kept from an earlier recording: the case's setup, not a growth of this frame)
    if (!stream_insert(res[0], 1, 64u << 10)) std::abort();   // (slot 0 keeps a 64 KB stream an earlier recording grew into)
    grow_off = !c.grow;
    begin_recording();   // (slot 0: the decision finds room in that stream)
    upload_bytes = 0;
    fallback();
    fail_buffer = memory;   // (no-memory: the system makes no buffer at the room's growth; the decision's room was there)
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 2000, false, true);   // (24 KB of list: slot 1's 4 KB stream cannot hold it)
    fail_buffer = false;
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 4, false);
    submit();
    const std::string name = memory ? "no memory at the handoff" : "handoff, no room";
    compare(name);
    report(name);
    expect(counts.left_out == 0, name + ": no draw left out");
    expect(counts.kept == 1 && logged("after the admission") == 1, name + ": the long strip drawn as it was, logged and counted");
    expect(counts.listed == 1, name + ": the next list drawn");
}
void case_drawid_segment() {   // (DrawIdDirect: a direct draw of a program reading the draw index, in the open batch's segment)
    Cfg c;
    c.mesh_batch = true;
    reset(c);
    begin_recording();
    fallback();
    Program p;
    p.key = 0xD1D, p.stages.resize(1), p.stages[0].info.loads.Set(Shader::IR::Attribute::DrawID);
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 6, false, false, p);
    game_draw(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 9, true, false, p);
    submit();
    compare("draw index in a segment");
    report("draw index in a segment");
    expect(counts.left_out == 0 && counts.drawid_wrong == 0, "draw index in a segment: drawn from its record in the recording's stream");
    expect(logged("not the recording's command buffer") == 0, "draw index in a segment: not logged as another command buffer");
}
void case_quads_full() {   // (RX_VK_STREAM_GROW_OFF: a direct quad draw's triangles, the stream full)
    Cfg c;
    c.mesh_batch = true, c.grow = false, c.stream = 4096;
    reset(c);
    begin_recording();
    stream_alloc(4096 - 64, 4);
    quad_draw(16);   // (16 quads: 384 bytes of triangles)
    submit();
    compare("quads, the stream full");
    report("quads, the stream full");
    expect(counts.left_out == 0 && skipped == 0, "quads, the stream full: the quad draw drawn, the stream grown for its triangles");
}
}   // namespace

int main(int argc, char** argv) {
    const std::string c = argc > 1 ? argv[1] : "";
    if (c == "matrix") case_matrix();
    else if (c == "full-between") case_full_between();
    else if (c == "handoff-no-room") case_handoff_no_room(false);
    else if (c == "no-memory") case_handoff_no_room(true);
    else if (c == "drawid-segment") case_drawid_segment();
    else if (c == "quads-full") case_quads_full();
    else return std::printf("unknown case %s\n", c.c_str()), 2;
    std::printf("%s: %d checks, %d failures\n", c.c_str(), checks, failures);
    if (failures) return 1;
    std::printf("PASS\n");
    return 0;
}
