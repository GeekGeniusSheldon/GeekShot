// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, DrawIdDirect) tests/test_drawid_direct.py: gpu/vk/drawid_direct.h's choice and records, and vk_draw_quirks.cpp's drawid_indirect
// with the frame statistics' report (CUT_DRAWID) and draw()'s three direct-draw sites (CUT_SITE_*), cut out of the source, on a
// model of the recording's stream (stream_alloc's contract, moving to a new stream when one is full) and of MoltenVK 1.4.2: a direct
// draw of a program that reads the draw index sees a stale draw index (MVKCmdDraw.mm:212, :495; reports/2026-11-14-drawid-direct.md),
// an indirect draw's record i sees i (:810, :1141). The commands are logged, then run in order on the model, reading each indirect
// record from the stream bytes as the GPU would after the whole recording. Every case is compared with the direct call draw() made
// before (the base e0e1ea92's three calls, written out below as `before`).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "drawid_direct.h"
#include "mesh_batch.h"
#define LS_MAC_PATHS 1   // (gpu/vk/mac_paths.h: the macOS paths this models, as an Apple build has them)
constexpr bool kMacPaths = true;

namespace Shader {
namespace IR {
enum class Attribute : uint64_t { Generic0X = 32, DrawID = 258, BaseInstance = 259, BaseVertex = 260 };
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
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
std::vector<std::string> lines;   // (every log line, with its level)
void logv(LogLevel level, const char* fmt, va_list ap) {
    char b[1024];
    vsnprintf(b, sizeof b, fmt, ap);
    lines.push_back(std::string(level == log_error ? "E " : "I ") + b);
}
void logf_at(LogLevel level, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv(level, fmt, ap);
    va_end(ap);
}
void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv(log_info, fmt, ap);
    va_end(ap);
}
struct Stage {
    Shader::Info info;
};
struct Program {
    uint64_t key = 0;
    std::vector<Stage> stages;
};
// (device_policy.h: drawid_indirect and driver_census are MoltenVK's; read from driver_id, which the cases set)
struct Device;
extern Device dev;
struct MvkFlag {
    operator bool() const;
};
struct Policy {
    MvkFlag drawid_indirect, driver_census;
};
struct Device {
    VkDriverId driver_id{};
    VkPhysicalDeviceFeatures features{};
    Policy policy;
} dev;
MvkFlag::operator bool() const { return dev.driver_id == VK_DRIVER_ID_MOLTENVK; }
// the recording's streams: buffer handles 0x5000 + i, each its own bytes; stream_alloc moves to the next when one is full
struct RecordingRes {
    VkBuffer stream = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    uint64_t used = 0, size = 0;
};
RecordingRes* cur = nullptr;
VkCommandBuffer rec_cmd = VK_NULL_HANDLE;
std::map<VkBuffer, std::vector<uint8_t>> streams;
std::vector<uint64_t> stream_sizes;   // (the streams a recording may move to, in order)
size_t stream_index = 0;
bool stream_full = false;   // (no room anywhere: stream_alloc fails)
int allocs = 0;
VkBuffer stream_buffer(size_t i) { return reinterpret_cast<VkBuffer>(uintptr_t(0x5000 + i)); }
/// stream_alloc's contract (vk_draw.cpp): room for n bytes at align in the recording's stream, moving to the next stream when this one
/// has none (cur->stream and cur->mapped are then the new one's); UINT64_MAX when there is none
uint64_t stream_alloc(uint64_t n, uint64_t align) {
    allocs++;
    if (!cur || stream_full) return UINT64_MAX;
    uint64_t at = (cur->used + align - 1) & ~(align - 1);
    if (at + n > cur->size) {
        if (stream_index + 1 >= stream_sizes.size()) return UINT64_MAX;
        stream_index++;
        cur->stream = stream_buffer(stream_index);
        auto& bytes = streams[cur->stream];
        bytes.assign(stream_sizes[stream_index], 0xA5);
        cur->mapped = bytes.data(), cur->size = bytes.size(), cur->used = 0;
        at = 0;
    }
    cur->used = at + n;
    return at;
}

struct Command {
    int kind = 0;   // 1 vkCmdDraw, 2 vkCmdDrawIndexed, 3 vkCmdDrawIndirect, 4 vkCmdDrawIndexedIndirect
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    uint32_t w[5] = {};
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0;
    uint32_t count = 0, stride = 0;
    bool operator==(const Command& o) const {
        return kind == o.kind && cmd == o.cmd && !std::memcmp(w, o.w, sizeof w) && buffer == o.buffer && offset == o.offset &&
               count == o.count && stride == o.stride;
    }
};
std::vector<Command> commands;
void vkCmdDraw(VkCommandBuffer c, uint32_t a, uint32_t b, uint32_t x, uint32_t y) {
    Command k;
    k.kind = 1, k.cmd = c, k.w[0] = a, k.w[1] = b, k.w[2] = x, k.w[3] = y;
    commands.push_back(k);
}
void vkCmdDrawIndexed(VkCommandBuffer c, uint32_t a, uint32_t b, uint32_t x, int32_t vo, uint32_t y) {
    Command k;
    k.kind = 2, k.cmd = c, k.w[0] = a, k.w[1] = b, k.w[2] = x, k.w[3] = (uint32_t)vo, k.w[4] = y;
    commands.push_back(k);
}
void vkCmdDrawIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride) {
    Command k;
    k.kind = 3, k.cmd = c, k.buffer = b, k.offset = off, k.count = n, k.stride = stride;
    commands.push_back(k);
}
void vkCmdDrawIndexedIndirect(VkCommandBuffer c, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride) {
    Command k;
    k.kind = 4, k.cmd = c, k.buffer = b, k.offset = off, k.count = n, k.stride = stride;
    commands.push_back(k);
}

// (MeshBatch, vk_draw.cpp: an open batch's pass is recorded in secondary command buffers, a segment a member, which its primary, the
// recording's command buffer, executes at the pass's end in the same submission)
struct MeshBatchPass {
    mesh_batch::State st;
    VkCommandBuffer primary = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> segs;
};
MeshBatchPass batch;
MeshBatchPass& mesh_bp() { return batch; }
/* CUT_MESH_BP_OPEN */
/* CUT_RECORDS */
namespace draw_glue {   // (vk_draw.cpp's, as the source has them)
bool into_recording(VkCommandBuffer cmd) { return records_into_recording(cmd); }
uint64_t alloc(uint64_t n, uint64_t align) { return stream_alloc(n, align); }
VkBuffer stream() { return cur ? cur->stream : VK_NULL_HANDLE; }
uint8_t* stream_mapped() { return cur && cur->stream ? cur->mapped : nullptr; }
}   // namespace draw_glue

/* CUT_DRAWID */

struct DrawArgs {
    bool indexed = false;
    int count = 0, first = 0, base_vertex = 0, base_instance = 0, instances = 1;
};
void site_quads(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const DrawArgs& d, uint32_t quads) {
/* CUT_SITE_QUADS */
}
void site_indexed(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const DrawArgs& d) {
    const uint32_t first_index = 0;   // (the index buffer's offset in its bind, as before; draw()'s rebase is not modelled)
/* CUT_SITE_INDEXED */
}
void site_plain(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const DrawArgs& d) {
/* CUT_SITE_PLAIN */
}
}   // namespace mkwvk

using namespace mkwvk;
namespace {
int failures = 0, checks = 0;
void expect(bool ok, const std::string& what) {
    checks++;
    if (!ok && failures++ < 40) std::printf("FAIL: %s\n", what.c_str());
}

/// A draw as the GPU makes it: indexed or not, its five words (count, instances, first vertex or index, vertex offset, first
/// instance; the plain draw's vertex offset 0) and the draw index its vertices see
struct Made {
    bool indexed = false;
    uint32_t w[5] = {};
    uint32_t draw_index = 0;
    bool operator==(const Made& o) const {
        return indexed == o.indexed && !std::memcmp(w, o.w, sizeof w) && draw_index == o.draw_index;
    }
};
constexpr uint32_t kStale = 0xBAD0D000u;   // (the model's stale draw index of MoltenVK 1.4.2's direct draws)
/// MoltenVK 1.4.2 running command k: a direct draw's draw index is its temporary's stale word (never 0 in the model), an indirect
/// draw's record i has i. Indirect records are read from the stream bytes now, after the whole recording
std::vector<Made> run(const Command& k) {
    std::vector<Made> out;
    if (k.kind == 1 || k.kind == 2) {
        Made m;
        m.indexed = k.kind == 2;
        std::memcpy(m.w, k.w, sizeof m.w);
        if (!m.indexed) m.w[3] = 0, m.w[4] = k.w[3];   // (plain: vertex offset 0, first instance in the last word)
        m.draw_index = kStale;
        out.push_back(m);
        return out;
    }
    const auto it = streams.find(k.buffer);
    const uint32_t bytes = k.kind == 4 ? 20u : 16u;
    for (uint32_t i = 0; i < k.count; i++) {
        Made m;
        m.indexed = k.kind == 4;
        const uint64_t at = k.offset + (uint64_t)i * k.stride;
        if (it == streams.end() || at + bytes > it->second.size()) {
            expect(false, "an indirect record outside the stream");
            continue;
        }
        uint32_t r[5] = {};
        std::memcpy(r, it->second.data() + at, bytes);
        if (m.indexed) std::memcpy(m.w, r, 20);
        else m.w[0] = r[0], m.w[1] = r[1], m.w[2] = r[2], m.w[3] = 0, m.w[4] = r[3];
        m.draw_index = i;
        out.push_back(m);
    }
    return out;
}
/// The draw a direct call means (the specification): its parameters and draw index 0
Made meant(const Command& k) {
    Made m = run(k)[0];
    m.draw_index = 0;
    return m;
}

/// The calls draw() made before (e0e1ea92): quads, indexed, plain
Command before(int site, VkCommandBuffer cmd, const DrawArgs& d, uint32_t quads) {
    Command k;
    k.cmd = cmd;
    const uint32_t inst = (uint32_t)std::max(1, d.instances);
    if (site == 0) {
        k.kind = 2, k.w[0] = quads * 6, k.w[1] = inst, k.w[2] = 0, k.w[3] = (uint32_t)(d.indexed ? d.base_vertex : 0);
        k.w[4] = (uint32_t)d.base_instance;
    } else if (site == 1) {
        k.kind = 2, k.w[0] = (uint32_t)d.count, k.w[1] = inst, k.w[2] = 0, k.w[3] = (uint32_t)d.base_vertex, k.w[4] = (uint32_t)d.base_instance;
    } else {
        k.kind = 1, k.w[0] = (uint32_t)d.count, k.w[1] = inst, k.w[2] = (uint32_t)d.first, k.w[3] = (uint32_t)d.base_instance;
    }
    return k;
}

const VkCommandBuffer kCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xC0));
const VkCommandBuffer kOther = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xC1));
RecordingRes rec;
void begin(std::vector<uint64_t> sizes = {1u << 16}) {
    streams.clear(), commands.clear(), lines.clear();
    stream_sizes = sizes, stream_index = 0, stream_full = false, allocs = 0;
    rec = RecordingRes{};
    rec.stream = stream_buffer(0);
    auto& bytes = streams[rec.stream];
    bytes.assign(sizes[0], 0xA5);
    rec.mapped = bytes.data(), rec.size = bytes.size();
    cur = &rec, rec_cmd = kCmd, batch = MeshBatchPass{};
}
Program program(uint64_t key, int stages, int reads_at) {   // (reads_at: the stage that reads gl_DrawID, -1 none)
    Program p;
    p.key = key;
    p.stages.resize((size_t)stages);
    for (int i = 0; i < stages; i++) p.stages[(size_t)i].info.loads.Set(Shader::IR::Attribute::BaseInstance, i == 0);
    if (reads_at >= 0) p.stages[(size_t)reads_at].info.loads.Set(Shader::IR::Attribute::DrawID);
    return p;
}
void call(int site, VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const DrawArgs& d, uint32_t quads) {
    if (site == 0) site_quads(cmd, p, topo, d, quads);
    else if (site == 1) site_indexed(cmd, p, topo, d);
    else site_plain(cmd, p, topo, d);
}
const char* site_name(int site) { return site == 0 ? "quads" : site == 1 ? "indexed" : "plain"; }

// ---- 1. the choice and the records (drawid_direct.h) ----
void test_choose() {
    using drawid_direct::Way;
    for (int mvk = 0; mvk < 2; mvk++)
        for (int reads = 0; reads < 2; reads++)
            for (int tess = 0; tess < 2; tess++)
                for (int fan = 0; fan < 2; fan++)
                    for (uint32_t count : {0u, 1u, 7u})
                        for (uint32_t inst : {0u, 1u, 3u})
                            for (uint32_t fi : {0u, 5u})
                                for (int feat = 0; feat < 2; feat++) {
                                    const Way w = drawid_direct::choose(mvk, reads, tess, fan, count, inst, fi, feat);
                                    const Way want = !mvk ? Way::Driver : !reads ? Way::NoDrawIndex : !count || !inst ? Way::Empty
                                                     : tess                      ? Way::Tessellated
                                                     : fan                       ? Way::Fan
                                                     : fi && !feat               ? Way::FirstInstance
                                                                                 : Way::Indirect;
                                    expect(w == want, "choose(" + std::to_string(mvk) + "," + std::to_string(reads) + "," +
                                                          std::to_string(tess) + "," + std::to_string(fan) + "," + std::to_string(count) +
                                                          "," + std::to_string(inst) + "," + std::to_string(fi) + "," + std::to_string(feat) + ")");
                                }
}
void test_records() {
    const int32_t offsets[] = {0, 1, -1, 7, -5, INT32_MAX, INT32_MIN};
    const uint32_t values[] = {0u, 1u, 3u, 6u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
    for (uint32_t a : values)
        for (uint32_t b : values)
            for (int32_t vo : offsets) {
                const uint32_t c = a ^ 0x5A5A5A5Au, e = b + 13;
                const drawid_direct::Record p = drawid_direct::plain(a, b, c, e);
                VkDrawIndirectCommand pc{a, b, c, e};
                expect(p.bytes == 16 && !p.indexed() && !std::memcmp(p.w, &pc, 16) && p.w[4] == 0, "plain's record is VkDrawIndirectCommand");
                const drawid_direct::Record x = drawid_direct::indexed(a, b, c, vo, e);
                VkDrawIndexedIndirectCommand xc{a, b, c, vo, e};
                expect(x.bytes == 20 && x.indexed() && !std::memcmp(x.w, &xc, 20), "indexed's record is VkDrawIndexedIndirectCommand");
                expect((int32_t)x.w[3] == vo, "the vertex offset comes back as it went in");
            }
    expect(drawid_direct::kAlign % 4 == 0 && (drawid_direct::kAlign & (drawid_direct::kAlign - 1)) == 0, "the record alignment");
}

// ---- 2. draw()'s sites on every driver, program and topology ----
struct Case {
    DrawArgs d;
    uint32_t quads;
};
std::vector<Case> cases() {
    std::vector<Case> out;
    for (bool indexed : {false, true})
        for (int count : {0, 1, 3, 6, 100000})
            for (int inst : {-2, 0, 1, 2})
                for (int first : {0, 7})
                    for (int bv : {0, -5, 9, INT_MIN})
                        for (int bi : {0, 3}) {
                            Case c;
                            c.d.indexed = indexed, c.d.count = count, c.d.instances = inst, c.d.first = first;
                            c.d.base_vertex = bv, c.d.base_instance = bi;
                            c.quads = (uint32_t)std::max(count, 0) / 4;
                            out.push_back(c);
                        }
    return out;
}
void test_sites() {
    const VkPrimitiveTopology topos[] = {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
                                         VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY,
                                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
    struct Drv {
        VkDriverId id;
        VkBool32 first_instance;
        const char* name;
    } drivers[] = {{VK_DRIVER_ID_MOLTENVK, VK_TRUE, "MoltenVK"},
                   {VK_DRIVER_ID_MOLTENVK, VK_FALSE, "MoltenVK without drawIndirectFirstInstance"},
                   {VK_DRIVER_ID_NVIDIA_PROPRIETARY, VK_TRUE, "NVIDIA"},
                   {VK_DRIVER_ID_MESA_RADV, VK_FALSE, "RADV"},
                   {VK_DRIVER_ID_MESA_KOSMICKRISP, VK_TRUE, "KosmicKrisp"}};
    const Program progs[] = {program(1, 2, 0), program(2, 3, 1), program(3, 2, -1), program(4, 0, -1), program(5, 5, 4)};
    int converted = 0, kept = 0;
    for (const Drv& drv : drivers)
        for (const Program& p : progs)
            for (VkPrimitiveTopology topo : topos)
                for (int site = 0; site < 3; site++)
                    for (const Case& c : cases()) {
                        if (site == 0 && (c.d.count < 4)) continue;   // (draw() records no quad draw under 4 vertices)
                        dev.driver_id = drv.id, dev.features.drawIndirectFirstInstance = drv.first_instance;
                        begin({4096});
                        call(site, kCmd, p, topo, c.d, c.quads);
                        const Command was = before(site, kCmd, c.d, c.quads);
                        const bool reads = std::any_of(p.stages.begin(), p.stages.end(),
                                                       [](const Stage& s) { return s.info.loads[Shader::IR::Attribute::DrawID]; });
                        const bool mvk = drv.id == VK_DRIVER_ID_MOLTENVK;
                        const bool empty = !was.w[0] || !was.w[1];
                        const uint32_t fi = was.kind == 1 ? was.w[3] : was.w[4];
                        const bool convert = mvk && reads && !empty && topo != VK_PRIMITIVE_TOPOLOGY_PATCH_LIST &&
                                             topo != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN && !(fi && !drv.first_instance);
                        const std::string what = std::string(drv.name) + " " + site_name(site) + " program " + std::to_string(p.key) +
                                                 " topology " + std::to_string((int)topo) + " count " + std::to_string(c.d.count) +
                                                 " instances " + std::to_string(c.d.instances) + " first " + std::to_string(c.d.first) +
                                                 " vertex offset " + std::to_string(c.d.base_vertex) + " first instance " +
                                                 std::to_string(c.d.base_instance) + (c.d.indexed ? " indexed" : "");
                        expect(commands.size() == 1, what + ": one command");
                        if (commands.size() != 1) continue;
                        const Command& k = commands[0];
                        if (!convert) {   // (the call draw() made before, and nothing else: no stream bytes, no line unless a reason)
                            expect(k == was, what + ": the direct call as before");
                            expect(rec.used == 0 && allocs == 0, what + ": nothing taken from the stream");
                            const bool tess = mvk && reads && !empty && topo == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
                            const bool first = mvk && reads && !empty && !tess && topo != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN && fi &&
                                               !drv.first_instance;
                            // (a first instance without the feature: its first 16 lines, then every 1000th, by the cut's tally.
                            // Tessellated draws and fans are counted, never logged: DI-01 measured both right direct)
                            const int64_t n = first ? drawid_tally.first_instance.load() : 0;
                            const bool loud = first && (n <= 16 || n % 1000 == 0);
                            expect(lines.size() == (loud ? 1u : 0u), what + ": an error line exactly when kept direct with a reason");
                            if (loud && !lines.empty())
                                expect(lines[0].rfind("E vk: a direct draw of program", 0) == 0 &&
                                           lines[0].find("no drawIndirectFirstInstance") != std::string::npos,
                                       what + ": the error line names its reason");
                            kept++;
                            continue;
                        }
                        // MoltenVK, a program reading the draw index: one record of the stream, the draw the direct call means
                        const bool idx = was.kind == 2;
                        expect(k.kind == (idx ? 4 : 3) && k.cmd == kCmd && k.count == 1 && k.stride == (idx ? 20u : 16u), what + ": one-record indirect");
                        expect(k.buffer == rec.stream && k.offset % drawid_direct::kAlign == 0 && rec.used == k.offset + (idx ? 20u : 16u),
                               what + ": the record in the recording's stream, aligned");
                        const std::vector<Made> made = run(k);
                        expect(made.size() == 1 && made[0] == meant(was), what + ": the same draw, draw index 0");
                        expect(!(run(was)[0] == meant(was)), what + ": (the model) the direct call's draw index is stale");
                        expect(lines.empty(), what + ": no line");
                        converted++;
                    }
    expect(converted > 1000 && kept > 1000, "both forms exercised");
    std::printf("sites: %d converted, %d kept direct\n", converted, kept);
}

// ---- 3. many draws in one recording: in order, the stream moving to a new one, each record where its command reads it ----
void test_recording() {
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, dev.features.drawIndirectFirstInstance = VK_TRUE;
    begin({256, 64, 4096, 1u << 20});   // (small streams: the recording moves twice)
    const Program reads = program(7, 2, 0), plain = program(8, 2, -1);
    std::vector<Command> want;
    int directs = 0;
    for (int i = 0; i < 400; i++) {
        DrawArgs d;
        d.indexed = i % 3 == 0, d.count = 4 + i, d.instances = 1 + i % 4, d.first = i * 7, d.base_vertex = i % 5 - 2, d.base_instance = i % 6;
        const int site = i % 3;
        const bool plain_program = i % 7 == 3;
        const Program& p = plain_program ? plain : reads;
        directs += plain_program;
        const size_t n = commands.size();
        call(site, kCmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d, (uint32_t)d.count / 4);
        expect(commands.size() == n + 1, "one command a draw");
        want.push_back(before(site, kCmd, d, (uint32_t)d.count / 4));
        if (i % 11 == 5) stream_alloc(40, 256);   // (another user of the stream between draws: quads' indices, a copy)
    }
    expect(stream_index == 3, "the recording moved through the streams");
    int indirect = 0;
    for (size_t i = 0; i < want.size(); i++) {   // (run after the whole recording, as the GPU)
        const Command& k = commands[i];
        const bool direct = k.kind == 1 || k.kind == 2;
        expect(direct == (i % 7 == 3), "draw " + std::to_string(i) + ": direct exactly for the program without the draw index");
        const std::vector<Made> made = run(k);
        expect(made.size() == 1 && made[0].indexed == (want[i].kind == 2), "draw " + std::to_string(i) + ": its kind");
        if (direct) expect(k == want[i], "draw " + std::to_string(i) + ": a program without the draw index, direct as before");
        else {
            indirect++;
            expect(made.size() == 1 && made[0] == meant(want[i]), "draw " + std::to_string(i) + ": the record read at the GPU's time");
        }
    }
    expect(indirect == 400 - directs && directs > 0, "the draws of programs reading the draw index were drawn from the stream");
    expect(lines.empty(), "no line in a recording with room");
}

// ---- 3b. in an open mesh batch's segments (MeshBatch): a segment the recording's command buffer executes reads the recording's
// stream as that command buffer does, each draw from its own record; a segment of a batch opened on another command buffer, of a
// closed batch, or an earlier segment than the one recorded is not the recording's ----
void test_segments() {
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, dev.features.drawIndirectFirstInstance = VK_TRUE;
    const Program reads = program(11, 2, 1);
    const VkCommandBuffer seg0 = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xD0)), seg1 = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xD1));
    begin({256, 1u << 16});
    batch.st.begin(), batch.primary = kCmd, batch.segs = {seg0};
    std::vector<Command> want;
    for (int i = 0; i < 24; i++) {
        if (i == 12) batch.st.split(), batch.segs.push_back(seg1);   // (a member joined: a new segment)
        DrawArgs d;
        d.indexed = i % 2 == 0, d.count = 3 + i, d.instances = 1 + i % 3, d.first = 9 * i, d.base_vertex = i % 4, d.base_instance = i % 5;
        const int site = i % 3;
        const VkCommandBuffer cmd = batch.segs.back();
        call(site, cmd, reads, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d, (uint32_t)d.count / 4 + 1);
        want.push_back(before(site, cmd, d, (uint32_t)d.count / 4 + 1));
    }
    expect(stream_index == 1, "the segments' records moved the recording to its next stream");
    expect(commands.size() == want.size(), "one command a draw in the segments");
    for (size_t i = 0; i < want.size() && i < commands.size(); i++) {
        const Command& k = commands[i];
        expect(k.cmd == want[i].cmd, "draw " + std::to_string(i) + ": in its segment");
        expect(k.kind == 3 || k.kind == 4, "draw " + std::to_string(i) + ": drawn from its record in the recording's stream, not direct");
        const std::vector<Made> made = run(k);
        expect(made.size() == 1 && made[0] == meant(want[i]), "draw " + std::to_string(i) + ": the record read at the GPU's time");
    }
    expect(lines.empty(), "no line for draws in the open batch's segments");
    struct Way {
        const char* what;
        int how;
    } ways[] = {{"a segment of a batch opened on another command buffer", 0}, {"a segment of a closed batch", 1},
                {"an earlier segment than the one recorded", 2}};
    for (const Way& w : ways) {
        begin();
        batch.st.begin(), batch.primary = w.how == 0 ? kOther : kCmd, batch.segs = {seg0, seg1};
        if (w.how == 1) batch.st.close();
        DrawArgs d;
        d.count = 6, d.instances = 2, d.first = 4, d.base_instance = 1;
        const VkCommandBuffer cmd = w.how == 2 ? seg0 : seg1;
        site_plain(cmd, reads, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d);
        expect(commands.size() == 1 && commands[0] == before(2, cmd, d, 1), std::string(w.what) + ": the direct call as before");
        expect(lines.size() == 1 && lines[0].find("not the recording's command buffer") != std::string::npos,
               std::string(w.what) + ": an error line with the reason");
    }
}

// ---- 4. kept direct when the record cannot be made: no room, another command buffer, no recording ----
void test_unstaged() {
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, dev.features.drawIndirectFirstInstance = VK_TRUE;
    const Program p = program(9, 2, 0);
    DrawArgs d;
    d.count = 6, d.instances = 2, d.first = 4, d.base_instance = 1;
    struct Way {
        const char* reason;
        int how;
    } ways[] = {{"no room in the recording's stream", 0}, {"not the recording's command buffer", 1}, {"no recording", 2}};
    for (const Way& w : ways) {
        begin();
        if (w.how == 0) stream_full = true;
        VkCommandBuffer cmd = w.how == 1 ? kOther : kCmd;
        if (w.how == 2) cur = nullptr;
        for (int site = 0; site < 3; site++) call(site, cmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d, 1);
        expect(commands.size() == 3, std::string(w.reason) + ": three commands");
        for (int site = 0; site < 3 && site < (int)commands.size(); site++)
            expect(commands[(size_t)site] == before(site, cmd, d, 1), std::string(w.reason) + ": the direct call as before");
        expect(lines.size() == 3 && std::all_of(lines.begin(), lines.end(), [&](const std::string& l) {
                   return l.rfind("E vk: a direct draw of program 0000000000000009", 0) == 0 && l.find(w.reason) != std::string::npos;
               }),
               std::string(w.reason) + ": an error line each, with the reason");
    }
}

// ---- 5. the report: nothing on another driver; on MoltenVK the frame's counts and the totals ----
void test_report() {
    dev.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    lines.clear();
    draw_drawid_report("at present 120", 120.0);
    expect(lines.empty(), "no report on another driver");
    dev.driver_id = VK_DRIVER_ID_MOLTENVK;
    draw_drawid_report("at present 240", 120.0);   // (the tallies of the tests above, as the base)
    expect(lines.size() == 1 && lines[0].find("I vk: direct draws reading the draw index (at present 240;") == 0, "the report's line");
    begin();
    dev.features.drawIndirectFirstInstance = VK_FALSE;
    const Program p = program(10, 2, 0);
    DrawArgs d;
    d.count = 3, d.indexed = true;
    for (int i = 0; i < 240; i++) site_indexed(kCmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d);    // 2 a frame, indexed
    for (int i = 0; i < 120; i++) site_plain(kCmd, p, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST, d);         // 1 tessellated
    for (int i = 0; i < 360; i++) site_plain(kCmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, d);       // 3 fans
    d.base_instance = 2;
    for (int i = 0; i < 60; i++) site_plain(kCmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d);       // 0.5 with a first instance
    stream_full = true;
    d.base_instance = 0;
    for (int i = 0; i < 12; i++) site_plain(kCmd, p, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, d);       // 0.1 not in the stream
    lines.clear();
    draw_drawid_report("at present 360", 120.0);
    const std::string want = "a frame (2.0 indexed); kept direct, a frame: 1.0 tessellated, 3.0 fans, 0.5 with a first instance and no "
                             "drawIndirectFirstInstance, 0.1 not in the stream;";
    expect(lines.size() == 1 && lines[0].find("(at present 360;") != std::string::npos && lines[0].find(": 2.0 " + want) != std::string::npos,
           "the report's counts a frame: " + (lines.empty() ? std::string("(none)") : lines[0]));
}
}   // namespace

int main() {
    test_choose();
    test_records();
    test_sites();
    test_recording();
    test_segments();
    test_unstaged();
    test_report();
    std::printf("%d checks, %d failures\n", checks, failures);
    if (failures) return 1;
    std::printf("ALL PASS\n");
    return 0;
}
