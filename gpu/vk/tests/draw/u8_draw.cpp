// Adapted from llun’s 8-bit index tests in Longshot PR 3614.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "gpu/vk/quad_draws.h"
#include "gpu/vk/drawid_direct.h"
#include "gpu/vk/fan_indirect.h"
static int fails;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

// (Vulkan's names, as far as the cut reads them)
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkBuffer_T* VkBuffer;
typedef uint64_t VkDeviceSize;
typedef struct VkPipelineLayout_T* VkPipelineLayout;
typedef uint32_t VkShaderStageFlags;
enum VkIndexType { VK_INDEX_TYPE_UINT16 = 0, VK_INDEX_TYPE_UINT32 = 1, VK_INDEX_TYPE_UINT8_EXT = 1000265000 };
enum VkPrimitiveTopology { VK_PRIMITIVE_TOPOLOGY_POINT_LIST = 0, VK_PRIMITIVE_TOPOLOGY_LINE_LIST = 1,
                           VK_PRIMITIVE_TOPOLOGY_LINE_STRIP = 2, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3,
                           VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP = 4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN = 5,
                           VK_PRIMITIVE_TOPOLOGY_PATCH_LIST = 10 };
enum { NVN_DRAW_PRIMITIVE_TRIANGLES = 4, NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP = 5, NVN_DRAW_PRIMITIVE_QUADS = 7 };

struct BufferRef {
    VkBuffer buffer = nullptr;
    uint64_t offset = 0, size = 0, address = 0;
    explicit operator bool() const { return buffer != nullptr; }
};
struct DrawArgs {
    int prim = 0;
    bool indexed = false;
    int itype = 0;
    int count = 0, first = 0, base_vertex = 0, base_instance = 0, instances = 1;
    uint64_t ibuf = 0;
    uint64_t indirect = 0, count_addr = 0;
    int max = 0, stride = 0;
};
struct NvnState { bool restart = false; };
struct Program { uint64_t key = 0, variant = 0; bool draw_base = false; VkPipelineLayout layout = nullptr; VkShaderStageFlags push_stages = 0; };
namespace Shader::Backend::SPIRV { constexpr uint32_t DRAW_BASE_PUSH_OFFSET = 60; }   // (emit_spirv.h)
struct Targets {};

namespace stub {
static struct { bool index_uint8 = false; uint32_t driver_id = 0; bool index8_size = false; struct { bool driver_census = false; } policy; } dev;   // (driver_id: not MoltenVK, no Index8 notes)
template <class D> static void index8_note(const D&) {}
static uint32_t quad_draw_most() { return 1u << 30; }   // (vk_draw.cpp: the device's draw limit, none here)
constexpr uint32_t VK_DRIVER_ID_MOLTENVK = 14;

// (guest memory, as submitted: the game's indices, records and counts. Addresses from 2^40 are the GPU's own, mapped a
// page at a time: page k of them is guest page kMapped[k], pages apart, as the game's GPU mappings can be)
static std::vector<uint8_t> guest(18u << 20);
static constexpr uint64_t kGpuVa = 1ull << 40;
static constexpr uint64_t kMapped[4] = {0x200000, 0x204000, 0x202000, 0x206000};
static struct {
    uint64_t gpu_guest(uint64_t a) const {
        if (a < kGpuVa) return a;
        const uint64_t page = (a - kGpuVa) >> 12;
        return page < 4 ? kMapped[page] + (a & 4095) : 0;
    }
} host_, *host = &host_;
static int reads;
static bool memory_read_as_submitted(uint64_t gpu, void* dst, uint64_t n) {
    if (gpu == 0x700) return false;
    reads++;
    for (uint64_t at = 0; at < n;) {
        const uint64_t bytes = gpu < kGpuVa ? n : std::min<uint64_t>(n - at, 4096 - ((gpu + at) & 4095));
        const uint64_t g = host->gpu_guest(gpu + at);
        if ((gpu >= kGpuVa && !g) || g > guest.size() || bytes > guest.size() - g) return false;
        std::memcpy(static_cast<uint8_t*>(dst) + at, guest.data() + g, bytes);
        at += bytes;
    }
    return true;
}
// (the game's pools, in the GPU's addresses: [lo, hi) each, as gpu_pool_piece answers, a piece at a time)
struct Pool { uint64_t lo, hi; };
static std::vector<Pool> pools;
static void default_pools() { pools = {{0x100, 18u << 20}, {kGpuVa, kGpuVa + 0x4000}}; }
static uint64_t gpu_pool_piece(uint64_t gpu, uint64_t n, bool& in_pool) {
    for (const Pool& p : pools)
        if (gpu >= p.lo && gpu < p.hi) {
            in_pool = true;
            return std::min(n, p.hi - gpu);
        }
    in_pool = false;
    return n;
}
// (GPU writes that guest memory may not have yet, in guest addresses: 1 one in the submission being recorded, 2 one in an
// earlier submission the GPU has not done. Asked as vk_memory.cpp's memory_u8_written, or as the guard's memory_gpu_written
// the widening asked before the review of #3614)
struct GpuWrite { uint64_t lo, hi; int when; };
static std::vector<GpuWrite> gpu_writes;
static bool memory_gpu_writes_any() { return !gpu_writes.empty(); }
static int memory_gpu_written(uint64_t guest, uint64_t size) {
    for (const GpuWrite& w : gpu_writes)
        if (guest < w.hi && w.lo < guest + size) return w.when;
    return 0;
}
static bool memory_u8_written(uint64_t guest, uint64_t size) { return memory_gpu_written(guest, size) != 0; }

// (the recording's stream)
static VkBuffer const kStream = reinterpret_cast<VkBuffer>(0x5e);
static std::vector<uint8_t> stream_bytes(40u << 20);
struct Rec { VkBuffer stream; uint8_t* mapped; uint64_t used, size; };
static Rec rec{kStream, nullptr, 0, 0};
static Rec* cur = &rec;
static int stream_allocs;
static uint64_t stream_alloc(uint64_t n, uint64_t align) {
    stream_allocs++;
    const uint64_t at = (cur->used + align - 1) & ~(align - 1);
    if (at + n > cur->size) return UINT64_MAX;
    cur->used = at + n;
    return at;
}

// (the game's memory as bound: one VkBuffer at the address; bind_from_stream: served from a copy in the stream instead,
// as RX_VK_ASYNC_IMPORT=1 serves a read of a range no import covers yet. A range the GPU writes was imported when it was
// bound for that write, so it is bound in the game's memory, where the GPU's write lands, never copied: vk_memory.cpp's
// gpu_buffer_bind copies only for import_in_background)
static VkBuffer const kGame = reinterpret_cast<VkBuffer>(0x6a);
static bool bind_from_stream, fail_count;
static BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool, bool may_copy = true) {
    if (!gpu || (fail_count && gpu == 0x600)) return {};
    BufferRef r;
    if (bind_from_stream && may_copy && !memory_gpu_written(gpu, size)) {
        const uint64_t at = stream_alloc(size, 16);
        if (at == UINT64_MAX) return {};
        std::memcpy(cur->mapped + at, guest.data() + gpu, size);
        r.buffer = kStream, r.offset = at, r.size = size;
        return r;
    }
    r.buffer = kGame, r.offset = gpu, r.size = size;
    return r;
}
static BufferRef fast_vi_bind(uint64_t gpu, uint64_t size, bool may_copy = true) {
    return gpu_buffer_bind(gpu, size, false, may_copy);
}
static int logged;
static void logf(const char*, ...) { logged++; }

// (what the cut recorded)
static struct { VkBuffer buffer; uint64_t offset; VkIndexType type; int binds; } ib;
static struct { int kind; uint32_t count, first; VkBuffer args; uint64_t args_offset; bool counted; VkBuffer cnt; uint64_t cnt_offset; uint32_t max; int stride; } dc;
enum { kNone, kIndexed, kIndexedIndirect, kIndirect, kPlain };
static void bind_index(VkCommandBuffer, VkBuffer b, VkDeviceSize o, VkIndexType t, VkDeviceSize = ~0ull) { ib.buffer = b, ib.offset = o, ib.type = t, ib.binds++; }
static void vkCmdDrawIndexed(VkCommandBuffer, uint32_t count, uint32_t, uint32_t first, int32_t, uint32_t) {
    dc.kind = kIndexed, dc.count = count, dc.first = first;
}
static void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) {}   // (no draw base here)
static void vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer a, VkDeviceSize o, uint32_t max, uint32_t stride) {
    dc.kind = kIndexedIndirect, dc.args = a, dc.args_offset = o, dc.counted = false, dc.max = max, dc.stride = (int)stride;
}
static void vkCmdDrawIndexedIndirectCount(VkCommandBuffer, VkBuffer a, VkDeviceSize o, VkBuffer c, VkDeviceSize co, uint32_t max, uint32_t stride) {
    dc.kind = kIndexedIndirect, dc.args = a, dc.args_offset = o, dc.counted = true, dc.cnt = c, dc.cnt_offset = co, dc.max = max;
    dc.stride = (int)stride;
}
static void vkCmdDrawIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { dc.kind = kIndirect; }
static void vkCmdDrawIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { dc.kind = kIndirect; }
static void vkCmdDraw(VkCommandBuffer, uint32_t count, uint32_t, uint32_t first, uint32_t) { dc.kind = kPlain, dc.count = count, dc.first = first; }
struct Occ { void issue() {} void end() {} void drop(int) {} };
enum { kOccVertexInput = 1 };
enum { FT_VERTEX, FT_DRAWCALL, FC_IBIND };
#define FINE_SCOPE(x) (void)0
#define FINE_N(x, n) (void)0
namespace rt {
static bool on() { return false; }
static bool scene_xfb_wanted(const Program&) { return false; }
static void scene_xfb_drop() {}
}
static void rt_xfb_capture(VkCommandBuffer, const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, const DrawArgs&, uint32_t) {}
// (the motion capture after an indexed draw, #1449: a function of its own in vk_draw.cpp, not this check's)
template <class Query>
static void motion_capture_after(VkCommandBuffer, const Program&, uint64_t, const NvnState&, const Targets&, VkPrimitiveTopology, const DrawArgs&,
                                 uint32_t, bool, Query&) {}
static int st_draws, skipped_at;
static struct { int draws; } ps;
#define SKIP_HERE() do { skipped_at = __LINE__; return; } while (0)
// (vk_draw.cpp's per-thread object: name(), the calling thread's)
#define TLS_OBJECT(name, ...) inline __VA_ARGS__& name() { thread_local __VA_ARGS__ object; return object; }



static bool available = true;
static bool memory_u8_available(uint64_t, uint64_t) { return available; }
static bool memory_u8_read(uint64_t a, void* dst, uint64_t n) { return memory_read_as_submitted(a, dst, n); }
constexpr uint64_t VK_WHOLE_SIZE = ~0ull;
#include "cut/u8_helpers.inc"
// (SegBind, ProvokingFirst, Widen8, FanIndirect, CountDraws and DrawIdDirect: MoltenVK's or off here, none of them in these draws)
using VkPipeline = void*;
struct W8Bind { VkBuffer buffer = nullptr; uint64_t offset = 0; explicit operator bool() const { return buffer != nullptr; } };
template <class D> static W8Bind widen8_range(VkCommandBuffer, const D&, const BufferRef&, bool) { return {}; }
struct ProvokingRoom { VkBuffer buffer = nullptr; uint64_t at = 0; explicit operator bool() const { return buffer != nullptr; } };
struct ProvokingList {};
template <class... A> static uint32_t provoking_write(A&&...) { return 0; }
template <class... A> static bool drawid_indirect(A&&...) { return false; }
template <class... A> static void census_restart(A&&...) {}
template <class... A> static void fan_indirect_split(A&&...) {}
template <class... A> static void fan_indirect_note(A&&...) {}
// (IndirectQuads, quad_draws.h: the triangles and the rewritten records; the census and perf lines off)
struct QuadDraw { BufferRef records; VkBuffer index = nullptr; VkIndexType type = VK_INDEX_TYPE_UINT32; };
static struct { int indirect = 0; } quad_tally;
template <class D> static void quad_lost(const D&, const char*) {}
static bool quad_rotated() { return false; }
static void quad_drawn(const Program&, bool) {}
struct PipeEntry {};
template <class... A> static void census_draw(A&&...) {}
template <class... A> static void census_fan_draw(A&&...) {}
template <class... A> static void provoking_note(A&&...) {}
template <class... A> static void perf_drawn(A&&...) {}
static bool perf_timeline_on() { return false; }
namespace perf_lines { inline bool lines() { return false; } }
static void draw_tail(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo) {
    const Program p;
    const Program& looked = p;
    const Targets at;
    struct { void* cmd = nullptr; } stats_query;
    Occ occ;
    const bool vertex_complete = true;
    const VkPrimitiveTopology game_topo = topo;
    QuadDraw quad_records{};
    const BufferRef seg_ib{}, seg_args{}, count_records{};
    const ProvokingRoom room{};
    const ProvokingList pv{};
    const fan_indirect::Way fan_way = fan_indirect::Way::Driver;
    struct { struct { bool on = false; } ib; struct { bool restart = false; } dyn; } cb;
    PipeEntry e, *pe = &e;
    VkPipeline pl = nullptr;
    (void)cb;
#include "cut/u8_tail.inc"
}
// (in draw(), ahead of the capture-only path and the count rewrite: a count draw of maxDrawCount 0 draws nothing, of any primitive)
static void count_zero(const DrawArgs& d) {
#include "cut/u8_count_zero.inc"
}
}  // namespace stub
using namespace stub;

static NvnState state;
static uint64_t stream_room;   // (the stream's size, when not 0: room for some of a draw's allocations only)
static void reset() {
    ib = {}, dc = {};
    skipped_at = 0, reads = 0, stream_allocs = 0;
    // (the stream partly used already: a draw widened into it sits at an offset, which its first index must count in 16-bit units)
    rec.mapped = stream_bytes.data(), rec.size = stream_room ? stream_room : stream_bytes.size(), rec.used = 0x1230;
}
static bool run(const DrawArgs& d, VkPrimitiveTopology topo, bool restart) {
    reset();
    state.restart = restart;
    draw_tail(nullptr, state, d, topo);
    return !skipped_at && dc.kind != kNone;
}
// (index i of the draw as the GPU reads it: from the bound buffer at its offset, from the draw's first index on)
static uint32_t index_at(uint32_t i) {
    const unsigned unit = ib.type == VK_INDEX_TYPE_UINT8_EXT ? 1 : ib.type == VK_INDEX_TYPE_UINT16 ? 2 : 4;
    const uint8_t* base = ib.buffer == kStream ? stream_bytes.data() : guest.data();
    const uint64_t at = ib.offset + (uint64_t)(dc.kind == kIndexed ? dc.first + i : i) * unit;
    uint32_t v = 0;
    std::memcpy(&v, base + at, unit);
    return v;
}
// (an indirect draw's indices widened into the stream: the last allocation, so up to the stream's end)
static uint64_t widened() { return (rec.used - ib.offset) / 2; }
// (how far the records the GPU runs reach, read where the draw command points it, by then: first index + count of each
// that draws, every record up to the command's most)
static uint64_t args_reach() {
    const uint8_t* base = dc.args == kStream ? stream_bytes.data() : guest.data();
    uint64_t end = 0;
    for (uint32_t r = 0; r < dc.max; r++) {
        uint32_t c[5];
        std::memcpy(c, base + dc.args_offset + (uint64_t)r * (uint64_t)dc.stride, sizeof c);
        if (c[0] && c[1]) end = std::max(end, (uint64_t)c[2] + c[0]);
    }
    return end;
}
static void record(uint64_t at, uint32_t count, uint32_t instances, uint32_t first) {
    const uint32_t w[5] = {count, instances, first, 0, 0};
    std::memcpy(guest.data() + at, w, sizeof w);
}

int main(int argc, char** argv) {
    // ("rebase": RX_VK_INDEX_REBASE unset, the index buffer bound at its buffer's start; "bind": =0, at the draw's own place)
    const bool rebase = argc > 1 && !std::strcmp(argv[1], "rebase");
    default_pools();
    for (int i = 0; i < 256; i++) guest[0x100 + i] = (uint8_t)i;
    DrawArgs d;
    d.indexed = true, d.itype = 0, d.ibuf = 0x100, d.count = 256, d.prim = NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP;

    // (a card without 8-bit index buffers: on main the draw was left out at draw()'s check, and the picture was black)
    dev.index_uint8 = false;
    if (!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true)) {
        std::printf("FAIL: a direct draw with 8-bit indices is left out on a card without 8-bit index buffers (line %d)\n", skipped_at);
        return 1;
    }
    CHECK(dc.kind == kIndexed && dc.count == 256);
    CHECK(ib.buffer == kStream && ib.type == VK_INDEX_TYPE_UINT16);   // (16-bit, from the stream)
    if (rebase) CHECK(ib.offset == 0 && dc.first == 0x1230 / 2);     // (its place in the stream, in 16-bit indices)
    else CHECK(ib.offset == 0x1230 && dc.first == 0);
    for (uint32_t i = 0; i < 255; i++) CHECK(index_at(i) == i);
    CHECK(index_at(255) == 0xFFFF);   // (a strip with restart on: 0xFF restarts, so 0xFFFF)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, false) && index_at(255) == 255);   // (restart off: vertex 255)
    d.prim = NVN_DRAW_PRIMITIVE_TRIANGLES;   // (a list restarts nothing: the dynamic state's restart is off for lists)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true) && index_at(255) == 255 && index_at(7) == 7);

    // (a card with them: the game's buffer as 8-bit, nothing widened, as before)
    dev.index_uint8 = true;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true));
    CHECK(ib.buffer == kGame && ib.type == VK_INDEX_TYPE_UINT8_EXT && stream_allocs == 0);
    if (rebase) CHECK(ib.offset == 0 && dc.first == 0x100);
    else CHECK(ib.offset == 0x100 && dc.first == 0);
    for (uint32_t i = 0; i < 256; i++) CHECK(index_at(i) == i);
    dev.index8_size = true;   // (MoltenVK: 8-bit indices keep their offset in the bind, rebased or not)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true));
    CHECK(ib.offset == 0x100 && dc.first == 0);
    dev.index8_size = false;
    dev.index_uint8 = false;

    // (16M indices at most: the game's count once sized host vectors of up to 16 GB, as the quads' limit says)
    d.ibuf = 0x10000, d.count = 1 << 24;
    guest[0x10000 + (1 << 24) - 1] = 0x7b;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.count == (1u << 24) && index_at((1 << 24) - 1) == 0x7b);
    d.count = (1 << 24) + 1;
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    CHECK(reads == 0 && stream_allocs == 0);   // (left out before anything is read or allocated)
    d.count = 4;   // (guest memory that cannot be read: left out, nothing drawn from it)
    guest.resize(0x100000);
    d.ibuf = 0x100000 - 2;
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    guest.resize(18u << 20);

    // (indirect: as far as the records it runs reach, first index + count; records of no instances drawn nothing)
    d.ibuf = 0x100, d.count = 0;
    for (int i = 0; i < 256; i++) guest[0x100 + i] = (uint8_t)i;
    d.indirect = 0x400, d.max = 3, d.stride = 20;
    record(0x400, 6, 1, 10);
    record(0x414, 4, 0, 200);
    record(0x428, 8, 2, 30);
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true));
    CHECK(dc.kind == kIndexedIndirect && !dc.counted && dc.max == 3 && dc.stride == 20);
    CHECK(ib.buffer == kStream && ib.type == VK_INDEX_TYPE_UINT16 && widened() == 38);
    for (uint32_t i = 0; i < 38; i++) CHECK(index_at(i) == i);
    // (the records the GPU runs are the ones the widening was sized from: copies in the stream, so records the game or the
    // GPU changes after the widening read them, before the GPU reads them, reach no further than what was widened. Read
    // from their own memory, the second would draw now, and the first reach 0x1000 indices past the widened 38: BeanBot's
    // L3 on #3614)
    record(0x400, 6, 1, 0x1000);
    record(0x414, 4, 1, 200);
    CHECK(dc.args == kStream && args_reach() == 38 && args_reach() <= widened());
    record(0x400, 6, 1, 10);
    record(0x414, 4, 0, 200);
    d.count_addr = 0x600;   // (a count buffer the CPU reads: the records it counts, the draw run as many, the count not bound)
    uint32_t n = 1;
    std::memcpy(guest.data() + 0x600, &n, 4);
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true) && !dc.counted && dc.max == 1 && widened() == 16);
    CHECK(dc.args == kStream && args_reach() == 16);
    n = 0;   // (none counted: nothing to draw)
    std::memcpy(guest.data() + 0x600, &n, 4);
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true));
    d.count_addr = 0, d.stride = 32;   // (records further apart than the command)
    record(0x400, 5, 1, 2);
    record(0x420, 3, 1, 50);
    d.max = 2;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && widened() == 53 && dc.stride == 32 && args_reach() == 53);
    d.max = 0;   // (a max of 0 runs one record, as the draw command is given)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && widened() == 7 && dc.max == 1);
    d.max = 1, d.stride = 20;
    record(0x400, 0x10, 1, 0xFFFFFF00u);   // (reaching past 16M indices: left out)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.binds == 0 && stream_allocs == 0);
    d.max = 3;   // (no record draws: nothing to widen, nothing put in the stream)
    record(0x400, 6, 0, 0);
    record(0x414, 0, 1, 0);
    record(0x428, 0, 0, 9);
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && stream_allocs == 0);
    d.max = 1;

    // (4097 records, only the last one drawing: every record the draw runs is read)
    d.max = 4097, d.ibuf = 0x100000;
    for (uint32_t i = 0; i < 4096; i++) record(0x400 + (uint64_t)i * 20, 0, 1, 0);
    record(0x400 + (uint64_t)4096 * 20, 4, 1, 30000);
    for (uint32_t i = 0; i < 30004; i++) guest[0x100000 + i] = (uint8_t)(i % 251);
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && widened() == 30004 && args_reach() == 30004);
    CHECK(index_at(30003) == 30003 % 251 && index_at(30000) == 30000 % 251);
    d.count_addr = 0x40000;   // (the count buffer counting the first 4096: none of them draws)
    n = 4096;
    std::memcpy(guest.data() + 0x40000, &n, 4);
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    n = 4097;
    std::memcpy(guest.data() + 0x40000, &n, 4);
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !dc.counted && dc.max == 4097 && widened() == 30004);
    d.count_addr = 0, d.max = (16 << 20) / 20 + 2;   // (records past 16 MB: left out, none read)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && reads == 0 && stream_allocs == 0);
    d.indirect = 0, d.max = 0;

    // (bytes the GPU writes before the draw, in work guest memory does not have yet: the CPU would widen stale ones. Such a
    // draw is left out, as before, and said; a count the GPU writes is not read: every record up to the draw's most is
    // widened for, and the GPU's count bound)
    for (int i = 0; i < 256; i++) guest[0x100 + i] = (uint8_t)i;
    d.ibuf = 0x100, d.count = 64, d.prim = NVN_DRAW_PRIMITIVE_TRIANGLES;
    gpu_writes = {{0x1000, 0x2000, 1}};   // (elsewhere: drawn)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.buffer == kStream && index_at(63) == 63);
    int said = logged;
    for (int when : {1, 2}) {   // (in this submission, or in an earlier one not done)
        gpu_writes = {{0x13f, 0x140, when}};   // (its last index)
        CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && stream_allocs == 0);
    }
    CHECK(logged > said);
    gpu_writes = {{0x140, 0x150, 1}};   // (just past its indices: drawn)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    d.indirect = 0x400, d.max = 2, d.stride = 20, d.count = 0;
    record(0x400, 6, 1, 0);
    record(0x414, 8, 1, 4);
    gpu_writes = {{0x420, 0x424, 1}};   // (the second record's first index)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && stream_allocs == 0);
    gpu_writes = {{0x10a, 0x10b, 2}};   // (an index the records reach: nothing put in the stream for the records either)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.binds == 0 && stream_allocs == 0);
    d.count_addr = 0x600;   // (the count the GPU writes: it may run both records, whatever guest memory's count says)
    n = 1;
    std::memcpy(guest.data() + 0x600, &n, 4);
    gpu_writes = {};
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !dc.counted && dc.max == 1 && widened() == 6);
    gpu_writes = {{0x600, 0x604, 1}};
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.counted && dc.max == 2 && widened() == 12);
    CHECK(dc.args == kStream && args_reach() == 12 && dc.cnt == kGame && dc.cnt_offset == 0x600);   // (the game's count)
    available = false;
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !ib.binds && !stream_allocs);
    available = true;
    fail_count = true;
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !ib.binds && rec.used == 0x1230 && !stream_allocs);
    fail_count = false;
    gpu_writes = {};
    d.count_addr = (18u << 20) - 2;
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !reads);
    d.count_addr = 0x700;   // (a count the CPU cannot read: the GPU's, as one it writes)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.counted && dc.max == 2 && widened() == 12);
    CHECK(dc.cnt == kGame && dc.cnt_offset == 0x700);
    for (uint32_t i = 0; i < 12; i++) CHECK(index_at(i) == i);
    d.indirect = 0, d.count_addr = 0, d.max = 0;
    // (the GPU's own addresses: each page asked as the guest page it maps to)
    for (int i = 0; i < 0x2000; i++) guest[kMapped[i >> 12] + (i & 4095)] = (uint8_t)(i * 7);
    d.ibuf = kGpuVa + 0xff0, d.count = 0x40;   // (two pages: kMapped[0]'s end, kMapped[1]'s start)
    gpu_writes = {};
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && index_at(0) == (uint8_t)(0xff0 * 7) && index_at(0x20) == (uint8_t)(0x1010 * 7));
    gpu_writes = {{kMapped[1] + 0x20, kMapped[1] + 0x21, 1}};   // (on the second page only)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    gpu_writes = {{kMapped[2], kMapped[2] + 0x1000, 1}};   // (a page it does not read)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false));
    gpu_writes = {};

    // (indices or records outside the game's pools: guest memory there is unrelated bytes, or pages never touched, that no
    // bind of the draw could reach. Left out, nothing read: BeanBot's L5 on #3614)
    for (int i = 0; i < 256; i++) guest[0x100 + i] = (uint8_t)i;
    d.ibuf = 0x100, d.count = 64;
    pools = {{0x100, 0x13f}};   // (its last index past the pool's end)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && reads == 0 && stream_allocs == 0);
    pools = {{0x100, 0x120}, {0x121, 18u << 20}};   // (a hole of a byte in the middle)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && reads == 0);
    pools = {{0x100, 0x120}, {0x120, 18u << 20}};   // (two pools that meet: read across)
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && index_at(0x1f) == 0x1f && index_at(63) == 63);
    d.indirect = 0x400, d.max = 2, d.stride = 20, d.count = 0;
    record(0x400, 6, 1, 0);
    record(0x414, 8, 1, 4);
    pools = {{0x100, 0x427}};   // (the second record's last byte past it)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && reads == 0);
    pools = {{0x100, 0x10b}, {0x400, 0x428}};   // (the records in a pool, the indices they reach past its end: nothing in the stream)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && stream_allocs == 0);
    default_pools();
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && widened() == 12 && dc.args == kStream && args_reach() == 12);
    // (a stream with room for the records but not the indices: the draw is left out with none of the stream used, the
    // records' copy not kept for a draw that never runs: BeanBot's third review on #3614)
    stream_room = 0x1230 + 0x30;   // (the 40 bytes of records fit, aligned; the 12 indices' 24 bytes past them do not)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.binds == 0 && rec.used == 0x1230);
    stream_room = 0;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && widened() == 12 && args_reach() == 12);
    // (a count served from a copy in the stream, as RX_VK_ASYNC_IMPORT=1 binds a range not yet imported: bound only where
    // the widened draw binds it, a count the GPU writes, so a draw left out, or one whose count the CPU read, takes none of
    // the stream for it: BeanBot's fourth review on #3614)
    bind_from_stream = true, d.count_addr = 0x600;
    n = 2;
    std::memcpy(guest.data() + 0x600, &n, 4);
    pools = {{0x100, 0x10b}, {0x400, 0x428}, {0x600, 0x604}};   // (the indices the records reach past their pool: left out)
    CHECK(!run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.binds == 0 && stream_allocs == 0 && rec.used == 0x1230);
    default_pools();
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && !dc.counted && dc.max == 2 && stream_allocs == 1);
    // (the GPU's count: bound after the widening, in the game's memory where its write lands, the draw counting what the
    // GPU wrote there, not a copy of guest memory's)
    gpu_writes = {{0x600, 0x604, 1}};
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.counted && dc.max == 2 && stream_allocs == 1);
    CHECK(dc.cnt == kGame && dc.cnt_offset == 0x600 && dc.args == kStream && args_reach() == 12 && ib.buffer == kStream);
    gpu_writes = {}, bind_from_stream = false, d.count_addr = 0;
    // (16-bit indices, not widened, the records and the indices bindable from a copy in the stream, as RX_VK_ASYNC_IMPORT=1
    // binds a range not yet imported: the indices the records reach are the GPU's to find, so the index buffer is bound in
    // the game's memory, never as a copy of the 4 bytes asked for: BeanBot's F8 on #3412)
    bind_from_stream = true, d.itype = 1;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.kind == kIndexedIndirect && dc.max == 2);
    CHECK(ib.buffer == kGame && ib.offset == 0x100 && ib.type == VK_INDEX_TYPE_UINT16 && dc.args == kStream);
    bind_from_stream = false, d.itype = 0;
    d.indirect = 0, d.max = 0, d.stride = 0;

    // (quads and draws without indices: as before)
    d.prim = NVN_DRAW_PRIMITIVE_QUADS, d.ibuf = 0x100, d.count = 8;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && ib.type == VK_INDEX_TYPE_UINT32 && dc.count == 12);
    CHECK(index_at(0) == 0 && index_at(2) == 2 && index_at(5) == 3);
    d.prim = NVN_DRAW_PRIMITIVE_TRIANGLES, d.indexed = false, d.first = 3, d.count = 9;
    CHECK(run(d, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false) && dc.kind == kPlain && dc.count == 9 && dc.first == 3);

    // (a count draw of maxDrawCount 0 draws nothing, triangles as quads; a plain indirect draw's 0 is one record; a count
    // draw of 1 or more goes on)
    const auto zero_skipped = [](const DrawArgs& z) { skipped_at = 0; count_zero(z); return skipped_at != 0; };
    DrawArgs z;
    z.indirect = 0x400, z.count_addr = 0x600, z.max = 0;
    for (int prim : {NVN_DRAW_PRIMITIVE_TRIANGLES, NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP, NVN_DRAW_PRIMITIVE_QUADS}) {
        z.prim = prim;
        CHECK(zero_skipped(z));
    }
    z.prim = NVN_DRAW_PRIMITIVE_TRIANGLES, z.max = 1;
    CHECK(!zero_skipped(z));
    z.max = 0, z.count_addr = 0;
    CHECK(!zero_skipped(z));
    z.indirect = 0;
    CHECK(!zero_skipped(z));
    return fails ? 1 : 0;
}
