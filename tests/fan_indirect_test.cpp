// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, FanIndirect) tests/test_fan_indirect.py: gpu/vk/fan_indirect.h, vk_draw.cpp's FanIndirect block (the way, the split, the
// census and its report: CUT_FAN_INDIRECT; DrawIdDirect's program_reads_draw_index: CUT_DRAWINDEX) and draw()'s four sites (the way,
// the count rewrite's gate, the indirect draw, the census: CUT_SITE_*), cut out of the source, run on models of the GPU's memory,
// of CountDraws' rewrite (count_draws.h's rule: records [0, n) copied, [n, maxDrawCount) zero) and of MoltenVK 1.4.2's indirect fan
// path read from its source (MVKCmdDraw.mm:676-734, :1032-1211; MVKCommandPipelineStateFactoryShaderSource.h:227-332): all of a
// call's records converted into one temporary, record i's triangles (k+1, k+2, 0) written from its first index (a plain draw: first
// vertex, over identity indices), then record i drawn from there with its vertex offset, instances, first instance and draw index i.
// The threads' order is not known, so every call is run in three orders (record order, its reverse, and the lowest first index
// written last, as threads in lockstep do). Every record drawn must be the record drawn alone, in every order. Every draw the fix
// does not split must be recorded as the base 9667c26d recorded it (written out below as `before`).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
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
#include <thread>
#include <vector>

#include "count_draws.h"
#include "fan_indirect.h"
#define LS_MAC_PATHS 1   // (gpu/vk/mac_paths.h: the macOS paths this models, as an Apple build has them)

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

constexpr int NVN_DRAW_PRIMITIVE_QUADS = 0x7;   // (nvn_api.h)

namespace mkwvk {
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
std::vector<std::string> lines;   // (every log line, with its level)
void logv(LogLevel level, const char* fmt, va_list ap) {
    char b[2048];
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
// (device_policy.h: fan_indirect and driver_census are MoltenVK's; read from driver_id, which the cases set)
struct Device;
extern Device dev;
struct MvkFlag {
    operator bool() const;
};
struct Policy {
    MvkFlag fan_indirect, driver_census;
};
struct Device {
    VkDriverId driver_id{};
    bool index_uint8 = true;
    Policy policy;
} dev;
MvkFlag::operator bool() const { return dev.driver_id == VK_DRIVER_ID_MOLTENVK; }
struct DrawArgs {   // (vk_draw.h's fields the cut code reads)
    int prim = 0;
    bool indexed = false;
    int itype = 0;   // NVNindexType: byte, short, int
    int count = 0, first = 0, base_vertex = 0, base_instance = 0, instances = 1;
    uint64_t ibuf = 0;
    uint64_t indirect = 0, count_addr = 0;
    int max = 0, stride = 0;
    bool mesh = false;
};
struct BufferRef {   // (vk_internal.h)
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0;
    VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct SegArenaRef {   // (SegBind's gathers: none here)
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0;
    VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct NvnState {};

// ---- the GPU's memory: the guest's pool (records, counts, indices) and the recording's arena ----
const VkBuffer kGuest = reinterpret_cast<VkBuffer>(uintptr_t(0x6000)), kArena = reinterpret_cast<VkBuffer>(uintptr_t(0x7000));
constexpr uint64_t kGuestBase = 0x100000000ull;
std::map<VkBuffer, std::vector<uint8_t>> mem;
uint64_t unbound_addr = 0;   // (an address no pool holds: gpu_buffer_bind fails for it)
BufferRef gpu_buffer_bind(uint64_t addr, uint64_t bytes, bool) {
    if (!addr || addr == unbound_addr) return {};
    return BufferRef{kGuest, addr - kGuestBase, bytes, addr};
}
uint64_t indirect_bytes(const DrawArgs& d) {   // (vk_draw.cpp's)
    return (uint64_t)std::max(d.max, 1) * (uint64_t)std::max(d.stride, d.indexed ? 20 : 16);
}
uint32_t word(VkBuffer b, uint64_t at) {
    uint32_t w = 0;
    std::memcpy(&w, mem[b].data() + at, 4);
    return w;
}

// ---- the commands ----
struct Command {
    int kind = 0;   // 3 vkCmdDrawIndirect, 4 vkCmdDrawIndexedIndirect, 5 vkCmdDrawIndirectCount, 6 vkCmdDrawIndexedIndirectCount, 7 bind_index
    VkBuffer buffer = VK_NULL_HANDLE, count_buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, count_offset = 0;
    uint32_t count = 0, stride = 0;
    VkIndexType itype = VK_INDEX_TYPE_UINT16;
    bool operator==(const Command& o) const {
        return kind == o.kind && buffer == o.buffer && count_buffer == o.count_buffer && offset == o.offset &&
               count_offset == o.count_offset && count == o.count && stride == o.stride && (kind != 7 || itype == o.itype);
    }
};
std::vector<Command> commands;
void vkCmdDrawIndirect(VkCommandBuffer, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride) {
    commands.push_back(Command{3, b, VK_NULL_HANDLE, off, 0, n, stride});
}
void vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer b, VkDeviceSize off, uint32_t n, uint32_t stride) {
    commands.push_back(Command{4, b, VK_NULL_HANDLE, off, 0, n, stride});
}
void vkCmdDrawIndirectCount(VkCommandBuffer, VkBuffer b, VkDeviceSize off, VkBuffer cb, VkDeviceSize coff, uint32_t n, uint32_t stride) {
    commands.push_back(Command{5, b, cb, off, coff, n, stride});
}
void vkCmdDrawIndexedIndirectCount(VkCommandBuffer, VkBuffer b, VkDeviceSize off, VkBuffer cb, VkDeviceSize coff, uint32_t n,
                                   uint32_t stride) {
    commands.push_back(Command{6, b, cb, off, coff, n, stride});
}
void bind_index(VkCommandBuffer, VkBuffer b, uint64_t off, VkIndexType t) {
    Command k;
    k.kind = 7, k.buffer = b, k.offset = off, k.itype = t;
    commands.push_back(k);
}
void census_restart(const NvnState&, const DrawArgs&, VkPrimitiveTopology, uint64_t) {}
struct Occ {
    int issued = 0;
    void issue() { issued++; }
} occ;

// ---- CountDraws: count_rewrite_on()'s answer and count_rewrite's contract (count_draws.h) ----
bool rewrite_on = true;
bool count_rewrite_on() { return rewrite_on; }
int rewrites = 0;
BufferRef last_rewrite{};
bool count_rewrite(VkCommandBuffer, const DrawArgs& d, const BufferRef& args, const BufferRef& cnt, VkPrimitiveTopology, BufferRef& out) {
    rewrites++;
    const uint32_t max = (uint32_t)std::max(d.max, 1), stride = (uint32_t)std::max(d.stride, d.indexed ? 20 : 16);
    const uint32_t rec = count_draws::record_bytes(d.indexed), n = std::min(word(cnt.buffer, cnt.offset), max);
    auto& a = mem[kArena];
    const uint64_t at = (a.size() + 255) & ~uint64_t(255);
    a.resize(at + (uint64_t)max * rec, 0);
    for (uint32_t i = 0; i < n; i++) std::memcpy(a.data() + at + (uint64_t)i * rec, mem[args.buffer].data() + args.offset + (uint64_t)i * stride, rec);
    out = BufferRef{kArena, at, (uint64_t)max * rec, 0};
    last_rewrite = out;
    return true;
}

namespace {
/* CUT_DRAWINDEX */
}   // namespace

/* CUT_FAN_INDIRECT */

// ---- draw()'s sites, as draw() runs them for an indirect draw (SegBind's gathers none) ----
bool skipped = false;
#define SKIP_HERE()                                                                                                                    \
    do {                                                                                                                               \
        skipped = true;                                                                                                                \
        return;                                                                                                                        \
    } while (0)
// (Widen8: the indirect site asks widen8_range where to bind 16-bit indices; nowhere here, as on every driver but MoltenVK: its 8-bit
// bind as before)
struct W8Bind {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
W8Bind widen8_range(VkCommandBuffer, const DrawArgs&, const BufferRef&, bool) { return {}; }
// (u8 widening: never here; its draw is another test's)
struct U8Widened {
    BufferRef ib, args, cnt;
    bool gpu_count = false;
    uint32_t records = 0;
};
U8Widened u8_indices_widened(const DrawArgs&, bool) { return {}; }
void draw_sites(VkCommandBuffer cmd, const Program& p, VkPrimitiveTopology topo, const DrawArgs& d) {
    NvnState s;
    SegArenaRef seg_args, seg_ib;
    struct {
        struct {
            bool on = true;
        } ib;
        struct {
            VkBool32 restart = VK_FALSE;
        } dyn;
    } cb;
    const bool widen_u8 = false, restart_on = false;
    const VkIndexType itype = d.itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : d.itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    /* CUT_SITE_WAY */
    /* CUT_SITE_GATE */
    /* CUT_SITE_INDIRECT */
    /* CUT_SITE_NOTE */
    (void)s, (void)cb, (void)widen_u8, (void)restart_on;
}
#undef SKIP_HERE

}   // namespace mkwvk

using namespace mkwvk;

static int checks = 0, failures = 0;
#define CHECK(c, ...)                                                                                                                  \
    do {                                                                                                                               \
        checks++;                                                                                                                      \
        if (!(c)) {                                                                                                                    \
            if (++failures <= 40) {                                                                                                    \
                std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                      \
                std::printf(__VA_ARGS__);                                                                                              \
                std::printf("\n");                                                                                                     \
            }                                                                                                                          \
        }                                                                                                                              \
    } while (0)

// ---- the base 9667c26d's commands for the same draw: bind (indexed), then one call (draw()'s indirect block before the fix) ----
static std::vector<Command> before(const DrawArgs& d, const BufferRef& args, const BufferRef& cnt, const BufferRef& ib, VkIndexType itype,
                                   const BufferRef& rewritten) {
    std::vector<Command> out;
    const uint32_t n = (uint32_t)std::max(d.max, 1), stride = (uint32_t)std::max(d.stride, d.indexed ? 20 : 16);
    if (d.indexed) {
        Command b;
        b.kind = 7, b.buffer = ib.buffer, b.offset = ib.offset, b.itype = itype;
        out.push_back(b);
    }
    const int plain = d.indexed ? 4 : 3, counted = d.indexed ? 6 : 5;
    if (rewritten) out.push_back(Command{plain, rewritten.buffer, VK_NULL_HANDLE, rewritten.offset, 0, n, count_draws::record_bytes(d.indexed)});
    else if (cnt) out.push_back(Command{counted, args.buffer, cnt.buffer, args.offset, cnt.offset, n, stride});
    else out.push_back(Command{plain, args.buffer, VK_NULL_HANDLE, args.offset, 0, n, stride});
    return out;
}

// ---- MoltenVK 1.4.2's indirect fan path, from its source ----
struct Drawn {   // (one record as drawn: its triangles' vertex indices, its instances, first instance and draw index)
    std::vector<std::array<uint32_t, 3>> tris;
    uint32_t instances = 0, first_instance = 0, draw_index = 0;
    bool same_as(const Drawn& o) const { return tris == o.tris && instances == o.instances && first_instance == o.first_instance; }
};
enum Order { kRecordOrder, kReverse, kLowestFirstLast };
struct Record {
    uint32_t n = 0, instances = 0, first = 0, first_instance = 0;
    int32_t vertex_offset = 0;
};
struct Bound {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0;
    VkIndexType type = VK_INDEX_TYPE_UINT16;
};
static uint32_t index_at(const Bound& b, uint64_t pos) {
    const uint32_t unit = b.type == VK_INDEX_TYPE_UINT8_EXT ? 1 : b.type == VK_INDEX_TYPE_UINT16 ? 2 : 4;   // (MoltenVK widens 8 to 16)
    uint32_t v = 0;
    std::memcpy(&v, mem[b.buffer].data() + b.offset + pos * unit, unit);
    return v;
}
static Record read_record(VkBuffer b, uint64_t at, bool indexed) {
    Record r;
    r.n = word(b, at), r.instances = word(b, at + 4), r.first = word(b, at + 8);
    if (indexed) r.vertex_offset = (int32_t)word(b, at + 12), r.first_instance = word(b, at + 16);
    else r.first_instance = word(b, at + 12);
    return r;
}
/// The fan's triangles as MoltenVK's conversion writes them (populateTriIndxsFromTriFan, no restart value in these indices): (k+1, k+2, 0)
template <typename Src>
static std::vector<uint32_t> fan_list(const Src& src, uint32_t first, uint32_t n) {
    std::vector<uint32_t> out;
    for (uint32_t k = 0; k + 2 < n; k++) out.push_back(src(first + k + 1)), out.push_back(src(first + k + 2)), out.push_back(src(first));
    return out;
}
/// What the GPU draws for the commands on MoltenVK with a fan pipeline: each call's records in order, run in `order`
static std::vector<Drawn> moltenvk_draws(const std::vector<Command>& cmds, Order order) {
    std::vector<Drawn> out;
    Bound bound;
    for (const Command& c : cmds) {
        if (c.kind == 7) {
            bound = Bound{c.buffer, c.offset, c.itype};
            continue;
        }
        const bool indexed = c.kind == 4 || c.kind == 6;
        std::vector<Record> rs;
        for (uint32_t i = 0; i < c.count; i++) rs.push_back(read_record(c.buffer, c.offset + (uint64_t)i * c.stride, indexed));
        if (c.kind == 5 || c.kind == 6)   // (MoltenVK main's count conversion: instanceCount 0 past the count; converted all the same)
            for (uint32_t i = word(c.count_buffer, c.count_offset); i < c.count; i++) rs[i].instances = 0;
        // the one temporary of the call: every position a record writes, the rest stale
        std::map<uint64_t, uint32_t> temp;
        const auto src = [&](uint64_t pos) { return indexed ? index_at(bound, pos) : (uint32_t)pos; };   // (plain: identity indices)
        std::vector<uint32_t> idx(rs.size());
        for (uint32_t i = 0; i < idx.size(); i++) idx[i] = i;
        if (order == kReverse) std::reverse(idx.begin(), idx.end());
        if (order == kLowestFirstLast) std::stable_sort(idx.begin(), idx.end(), [&](uint32_t a, uint32_t b) { return rs[a].first > rs[b].first; });
        for (uint32_t i : idx) {
            const std::vector<uint32_t> l = fan_list(src, rs[i].first, rs[i].n);
            for (uint32_t j = 0; j < l.size(); j++) temp[(uint64_t)rs[i].first + j] = l[j];
        }
        for (uint32_t i = 0; i < rs.size(); i++) {
            if (!rs[i].instances) continue;
            Drawn dr;
            dr.instances = rs[i].instances, dr.first_instance = rs[i].first_instance, dr.draw_index = i;
            for (uint32_t k = 0; k + 2 < rs[i].n; k++) {
                std::array<uint32_t, 3> t{};
                for (uint32_t v = 0; v < 3; v++) {
                    const uint64_t pos = (uint64_t)rs[i].first + 3 * k + v;
                    const auto it = temp.find(pos);
                    const uint32_t x = it == temp.end() ? 0xEE000000u | (uint32_t)(pos & 0xFFFFFF) : it->second;
                    t[v] = indexed ? x + (uint32_t)rs[i].vertex_offset : x;
                }
                dr.tris.push_back(t);
            }
            out.push_back(dr);
        }
    }
    return out;
}
/// Each record of the draw drawn alone (its own call): what Vulkan asks of the draw, record by record
static std::vector<Drawn> alone(const std::vector<Record>& rs, bool indexed, const Bound& bound) {
    std::vector<Drawn> out;
    for (uint32_t i = 0; i < rs.size(); i++) {
        if (!rs[i].instances) continue;
        Drawn dr;
        dr.instances = rs[i].instances, dr.first_instance = rs[i].first_instance, dr.draw_index = i;
        const auto src = [&](uint64_t pos) { return indexed ? index_at(bound, pos) : (uint32_t)pos; };
        const std::vector<uint32_t> l = fan_list(src, rs[i].first, rs[i].n);
        for (size_t k = 0; k + 2 < l.size(); k += 3) {
            std::array<uint32_t, 3> t{l[k], l[k + 1], l[k + 2]};
            if (indexed)
                for (uint32_t& v : t) v += (uint32_t)rs[i].vertex_offset;
            dr.tris.push_back(t);
        }
        out.push_back(dr);
    }
    return out;
}
static bool same(const std::vector<Drawn>& a, const std::vector<Drawn>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (!a[i].same_as(b[i])) return false;
    return true;
}

struct Rng {
    uint64_t s;
    uint32_t next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return (uint32_t)(s >> 11);
    }
    uint32_t below(uint32_t n) { return next() % n; }
};

enum Layout { kPacked, kSpaced, kSame, kReversed, kFar, kLayouts };
static const char* const kLayoutNames[] = {"packed", "spaced", "same", "reversed", "far"};

struct Census {   // (what the census must hold)
    int64_t fans = 0, indexed = 0, counted = 0, multi = 0, split = 0, rewritten = 0, kept = 0;
    uint64_t records = 0, most = 0, calls = 0;
};
static Census model;
static void same_as_model(const char* where) {
    const FanIndirectTally& t = fan_indirect_tally;
    CHECK(t.fans.load() == model.fans && t.indexed.load() == model.indexed && t.counted.load() == model.counted &&
              t.multi.load() == model.multi && t.split.load() == model.split && t.rewritten.load() == model.rewritten &&
              t.kept.load() == model.kept && t.records.load() == model.records && t.most.load() == model.most &&
              t.calls.load() == model.calls,
          "%s: the census (fans %lld, indexed %lld, counted %lld, multi %lld, split %lld, rewritten %lld, kept %lld, records %llu, "
          "most %llu, calls %llu) is not the model's (%lld, %lld, %lld, %lld, %lld, %lld, %lld, %llu, %llu, %llu)",
          where, (long long)t.fans.load(), (long long)t.indexed.load(), (long long)t.counted.load(), (long long)t.multi.load(),
          (long long)t.split.load(), (long long)t.rewritten.load(), (long long)t.kept.load(), (unsigned long long)t.records.load(),
          (unsigned long long)t.most.load(), (unsigned long long)t.calls.load(), (long long)model.fans, (long long)model.indexed,
          (long long)model.counted, (long long)model.multi, (long long)model.split, (long long)model.rewritten, (long long)model.kept,
          (unsigned long long)model.records, (unsigned long long)model.most, (unsigned long long)model.calls);
}

static Program program(bool reads_draw_index) {
    Program p;
    p.key = reads_draw_index ? 0xD1D1D1D1ull : 0x01010101ull;
    p.stages.resize(2);
    if (reads_draw_index) p.stages[0].info.loads.Set(Shader::IR::Attribute::DrawID);
    p.stages[1].info.loads.Set(Shader::IR::Attribute::Generic0X);
    return p;
}

int main() {
    // ---- fan_indirect.h ----
    using fan_indirect::Way;
    CHECK(fan_indirect::records(INT_MIN) == 1 && fan_indirect::records(0) == 1 && fan_indirect::records(1) == 1 &&
              fan_indirect::records(2) == 2 && fan_indirect::records(INT_MAX) == (uint32_t)INT_MAX,
          "records(): not maxDrawCount, at least one");
    for (int m = 0; m < 2; m++)
        for (int ind = 0; ind < 2; ind++)
            for (int topo = 0; topo <= 10; topo++)
                for (int max : {-1, 0, 1, 2, 3, 1 << 20})
                    for (int r = 0; r < 2; r++) {
                        const Way w = fan_indirect::choose(m, ind, topo, max, r);
                        const Way want = !m                                       ? Way::Driver
                                         : !(ind && topo == fan_indirect::kTriangleFan) ? Way::NotFan
                                         : max < 2                                ? Way::One
                                         : r                                      ? Way::DrawIndex
                                                                                  : Way::Split;
                        CHECK(w == want, "choose(%d, %d, %d, %d, %d) = %d, not %d", m, ind, topo, max, r, (int)w, (int)want);
                        CHECK(fan_indirect::counted(m, ind, topo) == (m && ind && topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN),
                              "counted(%d, %d, %d)", m, ind, topo);
                        for (int on = 0; on < 2; on++)
                            CHECK(fan_indirect::rewrite_count(on, w) == (on || w == Way::Split), "rewrite_count(%d, %d)", on, (int)w);
                    }
    CHECK(fan_indirect::record_at(0x10, 20, 0) == 0x10 && fan_indirect::record_at(0x10, 20, 3) == 0x10 + 60 &&
              fan_indirect::record_at(1ull << 40, 0xFFFFFFF0u, 0xFFFFFFFFu) == (1ull << 40) + 0xFFFFFFF0ull * 0xFFFFFFFFull,
          "record_at(): not offset + i x stride in 64 bits");

    const Program plain = program(false), reading = program(true);
    const VkCommandBuffer cmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xC0));

    // ---- the line, word for word (fresh census): three draws on MoltenVK 1.4.2 over two frames ----
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, rewrite_on = true;
    mem[kGuest].assign(1 << 16, 0);
    {
        DrawArgs a;   // (3 records, plain, no count: split)
        a.indirect = kGuestBase + 0x100, a.max = 3, a.stride = 16;
        for (int i = 0; i < 3; i++) std::memcpy(mem[kGuest].data() + 0x100 + 16 * i, std::array<uint32_t, 4>{5, 1, 10u * i, 0}.data(), 16);
        draw_sites(cmd, plain, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, a);
        DrawArgs b = a;   // (the same, of a program reading the draw index: kept, logged)
        draw_sites(cmd, reading, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, b);
        DrawArgs c = a;   // (one record)
        c.max = 1;
        draw_sites(cmd, plain, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, c);
        model.fans += 3, model.multi += 2, model.records += 6, model.most = 3, model.split += 1, model.calls += 3, model.kept += 1;
    }
    same_as_model("three draws");
    CHECK(lines.size() == 1 && lines[0] == "E vk: an indirect fan of 3 records of program 00000000d1d1d1d1, which reads the draw index, drawn "
                                           "as one call on MoltenVK: MoltenVK 1.4.2 may draw its records from each other's indices, and a "
                                           "call a record would give each draw index 0 (1 so far)",
          "the kept draw's line: %s", lines.empty() ? "(none)" : lines[0].c_str());
    lines.clear();
    draw_fan_indirect_report("at present 120", 2.0);
    const std::string head = "I vk: indirect fans on MoltenVK (at present 120; MoltenVK 1.4.2 converts a draw's records into one temporary, "
                             "each record's 3(n-2) triangle indices from its own first index or first vertex, so records closer than "
                             "that write over each other's): ";
    CHECK(lines.size() == 1 && lines[0] == head + "1.5 a frame (0.0 indexed, 0.0 with a count); of more than one record 1.0 a frame (3.0 "
                                                  "records a frame, 3 at most): 0.5 drawn a call a record (1.5 calls a frame, 0.0 count "
                                                  "draws rewritten for it), 0.5 kept as one call (their program reads the draw index); 3 "
                                                  "so far, 2 of more than one record, 1 kept as one call",
          "the report: %s", lines.empty() ? "(none)" : lines[0].c_str());
    lines.clear();
    draw_fan_indirect_report("at present 120", 2.0);
    CHECK(lines.size() == 1 && lines[0] == head + "0.0 a frame (0.0 indexed, 0.0 with a count); of more than one record 0.0 a frame (0.0 "
                                                  "records a frame, 3 at most): 0.0 drawn a call a record (0.0 calls a frame, 0.0 count "
                                                  "draws rewritten for it), 0.0 kept as one call (their program reads the draw index); 3 "
                                                  "so far, 2 of more than one record, 1 kept as one call",
          "the second report (nothing since): %s", lines.empty() ? "(none)" : lines[0].c_str());
    commands.clear(), lines.clear();

    // ---- every draw: four drivers, three topologies, 1/2/3/7 records (and maxDrawCount 0), five layouts, four forms, five count
    // ---- modes, two programs, two strides ----
    struct Driver {
        VkDriverId id;
        bool rewrite;   // (count_rewrite_on(): MoltenVK 1.4.2 has no drawIndirectCount; MoltenVK main and the others have)
        const char* name;
    };
    const Driver drivers[] = {{VK_DRIVER_ID_MOLTENVK, true, "MoltenVK 1.4.2"}, {VK_DRIVER_ID_MOLTENVK, false, "MoltenVK main"},
                              {VK_DRIVER_ID_NVIDIA_PROPRIETARY, false, "NVIDIA"}, {VK_DRIVER_ID_MESA_RADV, true, "RADV (rewrite forced)"}};
    const VkPrimitiveTopology topos[] = {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    const int maxes[] = {0, 1, 2, 3, 7};
    enum CountMode { kNone, kAll, kFewer, kMore, kUnbound, kCountModes };
    Rng rng{0x9E3779B97F4A7C15ull};
    int64_t draws = 0, split_draws = 0, exact_after = 0, wrong_before = 0, wrong_before_packed = 0, packed_multi = 0,
            right_before_spaced = 0, spaced_multi = 0, same_as_before = 0;
    for (const Driver& drv : drivers)
        for (VkPrimitiveTopology topo : topos)
            for (int max : maxes)
                for (int layout = 0; layout < kLayouts; layout++)
                    for (int form = 0; form < 4; form++)   // (plain, 8-, 16-, 32-bit indices)
                        for (int cm = 0; cm < kCountModes; cm++)
                            for (int reads = 0; reads < 2; reads++)
                                for (int wide = 0; wide < 2; wide++) {
                                    const bool indexed = form != 0;
                                    if (layout == kSame && !indexed) continue;   // (one first vertex: the same vertices)
                                    dev.driver_id = drv.id, rewrite_on = drv.rewrite;
                                    const uint32_t nrec = (uint32_t)std::max(max, 1);
                                    // the records: fans of 3 to 13 vertices
                                    std::vector<Record> rs(nrec);
                                    uint32_t at = layout == kFar ? 96000 : 2 + rng.below(3);
                                    const uint32_t shared_n = 3 + rng.below(11);
                                    for (uint32_t i = 0; i < nrec; i++) {
                                        Record& r = rs[i];
                                        r.n = layout == kSame ? shared_n : 3 + rng.below(11);
                                        r.instances = 1 + rng.below(2), r.first_instance = rng.below(3);
                                        r.vertex_offset = indexed ? (int32_t)(1000 * i + rng.below(50)) : 0;
                                        r.first = layout == kSame ? 2 : at;
                                        const uint32_t room = layout == kPacked || layout == kReversed ? r.n + rng.below(3) : 3 * (r.n - 2) + 1 + rng.below(4);
                                        at += room;
                                    }
                                    if (layout == kReversed) {   // (packed, the records in the other order: first indices falling)
                                        uint32_t pos = 2 + rng.below(3);
                                        for (uint32_t i = nrec; i-- > 0;) rs[i].first = pos, pos += rs[i].n + rng.below(2);
                                        at = pos;
                                    }
                                    // guest memory: records at 0x100, the count at 0x40, indices at 0x10000 (the bound index buffer)
                                    const uint32_t rec = indexed ? 20 : 16, stride = rec + (wide ? 12 : 0);
                                    const uint32_t unit = form == 1 ? 1 : form == 2 ? 2 : 4;
                                    auto& g = mem[kGuest];
                                    g.assign(0x10000 + (uint64_t)(at + 512) * 4 + (layout == kFar ? 0 : 0), 0);
                                    for (uint32_t i = 0; i < nrec; i++) {
                                        const Record& r = rs[i];
                                        const uint32_t w[5] = {r.n, r.instances, r.first, indexed ? (uint32_t)r.vertex_offset : r.first_instance, r.first_instance};
                                        std::memcpy(g.data() + 0x100 + (uint64_t)i * stride, w, rec);
                                    }
                                    for (uint32_t i = 0; i < nrec; i++) {   // (each record's indices: its vertices out of order, below 200)
                                        std::vector<uint32_t> perm(rs[i].n);
                                        for (uint32_t k = 0; k < perm.size(); k++) perm[k] = (layout == kSame ? 0 : 13 * i) + k;   // (disjoint by record)
                                        for (uint32_t k = (uint32_t)perm.size(); k > 1; k--) std::swap(perm[k - 1], perm[rng.below(k)]);
                                        if (layout == kSame && i) continue;
                                        for (uint32_t k = 0; k < perm.size(); k++)
                                            std::memcpy(g.data() + 0x10000 + ((uint64_t)rs[i].first + k) * unit, &perm[k], unit);
                                    }
                                    const uint32_t count_value = cm == kAll ? nrec : cm == kFewer ? nrec - 1 : cm == kMore ? nrec + 5 : 0;
                                    std::memcpy(g.data() + 0x40, &count_value, 4);
                                    DrawArgs d;
                                    d.prim = 4, d.indexed = indexed, d.itype = form == 1 ? 0 : form == 2 ? 1 : 2;
                                    d.ibuf = indexed ? kGuestBase + 0x10000 : 0;
                                    d.indirect = kGuestBase + 0x100, d.count_addr = cm == kNone ? 0 : kGuestBase + 0x40;
                                    d.max = max, d.stride = (int)stride;
                                    unbound_addr = cm == kUnbound ? kGuestBase + 0x40 : 0;
                                    const Program& p = reads ? reading : plain;

                                    commands.clear(), skipped = false, last_rewrite = BufferRef{};
                                    const int rewrites_before = rewrites;
                                    draw_sites(cmd, p, topo, d);
                                    draws++;
                                    CHECK(!skipped, "a draw was left out");
                                    const bool moltenvk = drv.id == VK_DRIVER_ID_MOLTENVK, fan = topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
                                    const bool split = moltenvk && fan && nrec > 1 && !reads;
                                    const bool counted_draw = cm != kNone && cm != kUnbound;   // (a count a pool holds)
                                    const bool rewritten = rewrites != rewrites_before;
                                    CHECK(rewritten == (counted_draw && (drv.rewrite || split)),
                                          "%s: rewrite %d (count mode %d, split %d)", drv.name, rewritten, cm, split);
                                    // the census
                                    if (moltenvk && fan) {
                                        model.fans++, model.indexed += indexed, model.counted += cm != kNone;
                                        if (nrec > 1) {
                                            model.multi++, model.records += nrec, model.most = std::max<uint64_t>(model.most, nrec);
                                            if (split) model.split++, model.calls += nrec, model.rewritten += rewritten && !drv.rewrite;
                                            else model.kept++;
                                        }
                                    }
                                    // the commands: the base's, or one call a record
                                    const BufferRef args = gpu_buffer_bind(d.indirect, indirect_bytes(d), false);
                                    const BufferRef cnt = d.count_addr ? gpu_buffer_bind(d.count_addr, 4, false) : BufferRef{};
                                    const BufferRef ib = indexed ? gpu_buffer_bind(d.ibuf, 4, false) : BufferRef{};
                                    const VkIndexType it = d.itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : d.itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                                    const std::vector<Command> base = before(d, args, cnt, ib, it, (counted_draw && drv.rewrite) ? last_rewrite : BufferRef{});
                                    if (!split) {
                                        CHECK(commands == base, "%s %s %s: not the base's commands", drv.name, kLayoutNames[layout], fan ? "fan" : "other");
                                        same_as_before++;
                                    } else {
                                        split_draws++;
                                        std::vector<Command> want;
                                        if (indexed) want.push_back(base[0]);
                                        const BufferRef from = rewritten ? last_rewrite : args;
                                        const uint32_t step = rewritten ? count_draws::record_bytes(indexed) : stride;
                                        for (uint32_t i = 0; i < nrec; i++)
                                            want.push_back(Command{indexed ? 4 : 3, from.buffer, VK_NULL_HANDLE, from.offset + (uint64_t)i * step, 0, 1, step});
                                        CHECK(commands == want, "%s %s: not one call a record", drv.name, kLayoutNames[layout]);
                                    }
                                    if (!moltenvk || !fan) continue;
                                    // MoltenVK: every record as drawn alone, in every order (the records with the count applied)
                                    std::vector<Record> eff = rs;
                                    if (counted_draw)
                                        for (uint32_t i = std::min(count_value, nrec); i < nrec; i++) eff[i] = Record{};
                                    const Bound bd{kGuest, 0x10000, it};
                                    const std::vector<Drawn> want = alone(eff, indexed, bd);
                                    bool after_ok = true, before_wrong_any = false, before_wrong_all = true;
                                    for (Order o : {kRecordOrder, kReverse, kLowestFirstLast}) {
                                        const std::vector<Drawn> got = moltenvk_draws(commands, o);
                                        after_ok = after_ok && same(got, want);
                                        const bool b = same(moltenvk_draws(base, o), want);
                                        before_wrong_any = before_wrong_any || !b, before_wrong_all = before_wrong_all && !b;
                                    }
                                    if (split) {
                                        CHECK(after_ok, "%s %s form %d, %u records: a record not drawn as alone after the fix", drv.name,
                                              kLayoutNames[layout], form, nrec);
                                        exact_after += after_ok;
                                    }
                                    wrong_before += before_wrong_any;
                                    // the overlaps MoltenVK's one temporary meets: a record's triangles reaching another's first index
                                    const uint32_t live = counted_draw ? std::min(count_value, nrec) : nrec;
                                    const uint32_t writers = counted_draw && drv.rewrite ? live : nrec;   // (the records the base's call converts)
                                    bool overlap_drawn = false, overlap_any = false;
                                    for (uint32_t i = 0; i < writers; i++)
                                        for (uint32_t j = 0; j < writers; j++)
                                            if (i != j && rs[i].first < rs[j].first && rs[j].first < rs[i].first + 3 * (rs[i].n - 2)) {
                                                overlap_any = true;
                                                overlap_drawn = overlap_drawn || (i < live && j < live);
                                            }
                                    if (overlap_drawn) {
                                        packed_multi++, wrong_before_packed += before_wrong_all;
                                        CHECK(before_wrong_all, "%s %s form %d, %u records: drawn right before the fix in some order (the "
                                              "model of MoltenVK misses the overlap)", drv.name, kLayoutNames[layout], form, nrec);
                                    }
                                    if (!overlap_any && live > 1) {
                                        spaced_multi++, right_before_spaced += !before_wrong_any;
                                        CHECK(!before_wrong_any, "%s %s form %d: wrong before the fix without an overlap", drv.name, kLayoutNames[layout], form);
                                    }
                                    CHECK(!(layout == kSpaced || layout == kFar || layout == kSame) || !overlap_any, "%s: the layout overlaps",
                                          kLayoutNames[layout]);
                                }
    same_as_model("every draw");
    {
        int64_t kept_lines = 0;
        for (const std::string& l : lines) kept_lines += l.rfind("E vk: an indirect fan of ", 0) == 0;
        const int64_t k0 = 1, k1 = model.kept;   // (the line-test's kept draw was the first)
        int64_t want = 0;
        for (int64_t k = k0 + 1; k <= k1; k++) want += k <= 16 || k % 1000 == 0;
        CHECK(kept_lines == want, "kept draws logged %lld times, expected %lld (the first 16, then every 1000th)", (long long)kept_lines,
              (long long)want);
    }
    std::printf("%lld draws: %lld split on MoltenVK, every record drawn as alone in three orders: %lld; %lld recorded as the base did\n",
                (long long)draws, (long long)split_draws, (long long)exact_after, (long long)same_as_before);
    std::printf("before the fix on the model of MoltenVK: %lld draws wrong in some order; packed or reversed, two records or more: %lld "
                "of %lld wrong in every order; spaced, far or the same first index: %lld of %lld right in every order\n",
                (long long)wrong_before, (long long)wrong_before_packed, (long long)packed_multi, (long long)right_before_spaced,
                (long long)spaced_multi);
    CHECK(split_draws > 0 && exact_after == split_draws && packed_multi > 0 && spaced_multi > 0, "the grid did not reach every case");

    // ---- eight threads at once on MoltenVK: the census's sums ----
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, rewrite_on = true;
    std::vector<std::thread> threads;
    for (int k = 0; k < 8; k++)
        threads.emplace_back([k, &plain] {
            for (int i = 0; i < 20000; i++) {
                DrawArgs d;
                d.indirect = 0x8000, d.max = (i * 7 + k * 13) % 4096 - 1, d.indexed = i & 1;
                fan_indirect_note(fan_indirect::choose(true, true, 5, d.max, false), plain, d, false);
            }
        });
    for (auto& t : threads) t.join();
    for (int k = 0; k < 8; k++)
        for (int i = 0; i < 20000; i++) {
            const int max = (i * 7 + k * 13) % 4096 - 1;
            const uint64_t n = max > 1 ? (uint64_t)max : 1;
            model.fans++, model.indexed += i & 1;
            if (n > 1) model.multi++, model.records += n, model.most = std::max(model.most, n), model.split++, model.calls += n;
        }
    same_as_model("eight threads");

    // ---- off MoltenVK: nothing counted, nothing printed ----
    const FanIndirectTally& t = fan_indirect_tally;
    const int64_t fans0 = t.fans.load();
    dev.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    lines.clear();
    {
        DrawArgs d;
        d.indirect = 0x8000, d.max = 9;
        fan_indirect_note(Way::Split, plain, d, true);   // (a way only MoltenVK gives; the gate is the driver's)
        draw_fan_indirect_report("at present 9", 120.0);
    }
    CHECK(t.fans.load() == fans0 && lines.empty(), "off MoltenVK: counted or printed");

    std::printf("%d checks, %d failures\n", checks, failures);
    if (failures) return 1;
    std::printf("ALL PASS\n");
    return 0;
}
