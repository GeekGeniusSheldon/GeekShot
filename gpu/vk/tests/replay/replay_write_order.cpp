// The replay's own writes of guest memory (gpu_write, NOP_CLEAR_BUF) reach it in command order: unaligned bytes through the
// stream and a copy, a range across game pools a pool at a time; only bytes outside every pool on the CPU. Against
// recorded commands run at the submit, with Vulkan's alignment rules and missing barriers checked on each.
#define VK_NO_PROTOTYPES
#include "check.h"
#include "settings_stand_in.h"
#include <vulkan/vulkan_core.h>
#include "std_all.h"
#ifndef _Static_assert
#define _Static_assert static_assert
#endif
#include "gpu/render/rx_nvn.h"

namespace mkwvk {
#include "cut/dw_buffer_ref.inc"
;
constexpr uint64_t kSize = 0x50000, kVirt = 1ull << 41;
std::vector<uint8_t> guest(kSize);
enum class DemandClass : uint8_t { Gather, Uniform, Texel, Storage };   // (vk_internal.h)
#include "cut/memory_guest_pool.inc"
;
// game pools 0 and 1 adjacent, a gap, pool 2, and pool 3 whose import fails
std::vector<GuestPool> guest_pools = {{0x10000, 0x20000}, {0x20000, 0x30000}, {0x38000, 0x40000}, {0x40000, 0x48000}};
constexpr size_t kFailing = 3;
std::mutex pools_mu;
const VkCommandBuffer kCb = (VkCommandBuffer)(uintptr_t)7;
const VkBuffer kStream = (VkBuffer)(uintptr_t)0x900;
static VkBuffer pool_buffer(size_t i) { return (VkBuffer)(uintptr_t)(0x100 + i); }
// a virtual pool from 1 TB: [kVirt, +0x1000) maps to pool 0's last page, the next page to pool 2's first
static uint64_t host_gpu_guest(uint64_t gpu) {
    if (gpu < (1ull << 40)) return gpu;
    if (gpu >= kVirt && gpu < kVirt + 0x1000) return 0x1f000 + (gpu - kVirt);
    if (gpu >= kVirt + 0x1000 && gpu < kVirt + 0x2000) return 0x38000 + (gpu - kVirt - 0x1000);
    return 0;
}
static uint8_t* host_gpu_ptr(uint64_t gpu, uint64_t* avail) {
    const uint64_t g = host_gpu_guest(gpu);
    if (!g || g >= kSize) return nullptr;
    *avail = gpu < (1ull << 40) ? kSize - g : 0x1000 - ((gpu - kVirt) & 0xfff);
    return guest.data() + g;
}
struct Host { uint8_t* (*gpu_ptr)(uint64_t, uint64_t*); uint64_t (*gpu_guest)(uint64_t); } the_host{host_gpu_ptr, host_gpu_guest}, *host = &the_host;

// ---- what the code under test did ----
struct Range { uint64_t lo, n; };
struct Cmd { enum Kind { Barrier, Update, Copy, Fill, Read } kind; uint64_t lo = 0, n = 0, src = 0; std::vector<uint8_t> bytes; uint32_t word = 0; int read = -1; };
std::vector<Cmd> cmds;
std::vector<Range> cpu_writes, stamps;
std::vector<std::vector<uint8_t>> seen;   // (each draw's read, as it ran)
struct Access { uint64_t lo, hi; bool write; };
std::vector<Access> pending;              // (since the last barrier)
std::vector<std::string> broken;          // (Vulkan rules, hazards)
int binds = 0;
std::vector<uint8_t> stream_bytes(1 << 16);
uint64_t stream_used = 0;
bool stream_full = false;
static void rule(bool ok, const char* what) { if (!ok) broken.push_back(what); }
static void access(uint64_t lo, uint64_t n, bool write) {
    for (const Access& p : pending) rule(!(lo < p.hi && p.lo < lo + n && (write || p.write)), "a write and an earlier access, no barrier between");
    pending.push_back({lo, lo + n, write});
}
static uint64_t pool_guest(VkBuffer b, uint64_t offset, uint64_t n, const char* what) {
    for (size_t i = 0; i < guest_pools.size(); i++)
        if (b == pool_buffer(i)) {
            const GuestPool& p = guest_pools[i];
            rule(n && offset <= p.hi - p.lo && n <= p.hi - p.lo - offset, what);
            return p.lo + offset;
        }
    rule(false, what);
    return 0;
}
static void logf(const char*, ...) {}
static void end_pass(VkCommandBuffer) {}
struct GprofSpan { GprofSpan(VkCommandBuffer, const char*) {} uint64_t bytes = 0; int items = 0; };
static void full_barrier(VkCommandBuffer cmd, const char* = nullptr) {
    rule(cmd == kCb, "a barrier in another command buffer");
    cmds.push_back({Cmd::Barrier}), pending.clear();
}
static void vkCmdUpdateBuffer(VkCommandBuffer cmd, VkBuffer b, VkDeviceSize offset, VkDeviceSize n, const void* data) {
    rule(cmd == kCb && !(offset & 3) && !(n & 3) && n && n <= 65536, "vkCmdUpdateBuffer: 4-byte aligned, up to 64 KB");
    const uint64_t lo = pool_guest(b, offset, n, "vkCmdUpdateBuffer: inside an imported pool");
    access(lo, n, true);
    Cmd c{Cmd::Update};
    c.lo = lo, c.n = n, c.bytes.assign((const uint8_t*)data, (const uint8_t*)data + n);
    cmds.push_back(c);
}
static void vkCmdFillBuffer(VkCommandBuffer cmd, VkBuffer b, VkDeviceSize offset, VkDeviceSize n, uint32_t word) {
    rule(cmd == kCb && !(offset & 3) && !(n & 3) && n, "vkCmdFillBuffer: 4-byte aligned");
    const uint64_t lo = pool_guest(b, offset, n, "vkCmdFillBuffer: inside an imported pool");
    access(lo, n, true);
    Cmd c{Cmd::Fill};
    c.lo = lo, c.n = n, c.word = word;
    cmds.push_back(c);
}
static void vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t count, const VkBufferCopy* r) {
    rule(cmd == kCb && src == kStream && count, "vkCmdCopyBuffer: from the recording's stream");
    std::vector<Access> regions;
    for (uint32_t i = 0; i < count; i++) {
        rule(r[i].size && r[i].srcOffset + r[i].size <= stream_used, "vkCmdCopyBuffer: from bytes put in the stream");
        const uint64_t lo = pool_guest(dst, r[i].dstOffset, r[i].size, "vkCmdCopyBuffer: inside an imported pool");
        for (const Access& o : regions) rule(!(lo < o.hi && o.lo < lo + r[i].size), "vkCmdCopyBuffer: regions overlap");
        regions.push_back({lo, lo + r[i].size, true});
    }
    for (uint32_t i = 0; i < count; i++) {
        access(regions[i].lo, r[i].size, true);
        Cmd c{Cmd::Copy};
        c.lo = regions[i].lo, c.n = r[i].size, c.src = r[i].srcOffset;
        cmds.push_back(c);
    }
}
static BufferRef stream_copy(const void* src, uint64_t n) {
    const uint64_t at = (stream_used + 255) & ~255ull;
    if (stream_full || !n || at + n > stream_bytes.size()) return {};
    std::memcpy(stream_bytes.data() + at, src, n);
    stream_used = at + n;
    return {kStream, at, n, 0};
}
/// vk_memory.cpp's, as it decides: an import holds a range inside one game pool, pool 3's import fails
static BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t n, bool written) {
    rule(written, "a write bound as a read");
    binds++;
    uint64_t g = gpu, avail = 0;
    if (gpu >= (1ull << 40)) {
        if (!host_gpu_ptr(gpu, &avail) || avail < n) return {};
        g = host_gpu_guest(gpu);
    }
    for (size_t i = 0; i < guest_pools.size(); i++) {
        const GuestPool& p = guest_pools[i];
        if (g >= p.lo && g < p.hi) return i != kFailing && n && n <= p.hi - g ? BufferRef{pool_buffer(i), g - p.lo, n, 0} : BufferRef{};
    }
    return {};
}
static int guest_cpu_write(uint64_t gpu, const void* src, uint64_t n) {
    cpu_writes.push_back({gpu, n});
    for (uint64_t i = 0; i < n; i++) {
        const uint64_t g = host_gpu_guest(gpu + i);
        if (!g || g >= kSize) return 0;
        guest[g] = ((const uint8_t*)src)[i];
    }
    return 1;
}
static void memory_stamp_gpu(uint64_t guest_addr, uint64_t size) { stamps.push_back({guest_addr, size}); }
#include "cut/wo_pool_piece.inc"
std::vector<Range> u8_clear_writes;
void u8_writes_note_gpu(uint64_t gpu, uint64_t size, const uint8_t* = nullptr) { u8_clear_writes.push_back({gpu, size}); }
// (SegXfer, vk_internal.h: no segmented domain here)
struct SpanRef { uint32_t count = 0; };
static bool gpu_span_any() { return false; }
static SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
static bool gpu_write_pieces(VkCommandBuffer, const SpanRef&, const uint8_t*) { return false; }
static void fill_pieces(VkCommandBuffer, const SpanRef&, uint32_t) {}
namespace span_xfer { inline bool aligned(const SpanRef&, uint64_t) { return false; } }
struct OpDemand { uint64_t gpu = 0, size = 0; DemandClass cls = DemandClass::Gather; bool written = false; };
static void op_admit(VkCommandBuffer, std::initializer_list<OpDemand>) {}   // (the memory admission off)
#include "cut/inline_write.inc"
#include "cut/wo_fill.inc"
#include "cut/occ_payload.inc"
static void clear_buf(VkCommandBuffer cmd, uint64_t dst, uint64_t size, uint32_t value) {   // (replay()'s NOP_CLEAR_BUF case)
    nvn_p_clear_buf p{};
    p.dst = dst, p.size = size, p.value = value;
    const uint8_t* a = (const uint8_t*)&p;
    const uint32_t avail = sizeof p;
    switch (NOP_CLEAR_BUF) {
#include "cut/wo_clear.inc"
    default: break;
    }
}
}   // namespace mkwvk
using namespace mkwvk;

static uint8_t old_byte(uint64_t a) { return (uint8_t)(a * 131 + 7); }
static void reset() {
    CHECK(broken.empty());   // (the case before: Vulkan's rules kept, no write over an access without a barrier)
    for (uint64_t a = 0; a < kSize; a++) guest[a] = old_byte(a);
    cmds.clear(), cpu_writes.clear(), stamps.clear(), seen.clear(), pending.clear(), broken.clear();
    binds = 0, stream_used = 0, stream_full = false;
    full_barrier(kCb);   // (the work before the case)
}
static void draw_reads(uint64_t gpu, uint64_t n) {   // (a draw recorded here reads [gpu, gpu + n))
    full_barrier(kCb);
    access(gpu, n, false);
    Cmd c{Cmd::Read};
    c.lo = gpu, c.n = n, c.read = (int)seen.size();
    seen.emplace_back();
    cmds.push_back(c);
}
static void submit() {   // (the commands in order, after every CPU write of record time)
    for (const Cmd& c : cmds) {
        if (c.kind == Cmd::Update) std::memcpy(guest.data() + c.lo, c.bytes.data(), c.n);
        if (c.kind == Cmd::Copy) std::memcpy(guest.data() + c.lo, stream_bytes.data() + c.src, c.n);
        if (c.kind == Cmd::Fill) for (uint64_t i = 0; i < c.n; i += 4) std::memcpy(guest.data() + c.lo + i, &c.word, 4);
        if (c.kind == Cmd::Read) seen[(size_t)c.read].assign(guest.begin() + c.lo, guest.begin() + c.lo + c.n);
    }
}
static int count(Cmd::Kind k) { return (int)std::count_if(cmds.begin(), cmds.end(), [&](const Cmd& c) { return c.kind == k; }); }
static bool covers(const std::vector<Range>& v, uint64_t lo, uint64_t n) {   // (exactly [lo, lo + n), in any number of parts)
    std::vector<uint8_t> hit(n);
    for (const Range& r : v) {
        if (r.lo < lo || r.lo + r.n > lo + n) return false;
        for (uint64_t i = 0; i < r.n; i++) hit[r.lo - lo + i]++;
    }
    return std::all_of(hit.begin(), hit.end(), [](uint8_t h) { return h == 1; });
}
static bool read_old(uint64_t lo) {   // (the draw recorded before the write read the old bytes)
    for (size_t k = 0; k < seen[0].size(); k++) if (seen[0][k] != old_byte(lo + k)) return false;
    return true;
}
static bool holds(uint64_t lo, const std::vector<uint8_t>& want) { return std::equal(want.begin(), want.end(), guest.begin() + lo); }
static std::vector<uint8_t> bytes(uint64_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (uint64_t i = 0; i < n; i++) v[i] = (uint8_t)(seed + i * 29);
    return v;
}
static std::vector<uint8_t> cleared(uint64_t n, uint32_t value) {
    std::vector<uint8_t> v(n);
    for (uint64_t i = 0; i < n; i++) v[i] = (uint8_t)(value >> (8 * (i & 3)));
    return v;
}

TEST_CASE("the replay's writes of guest memory keep command order") {
    reset();
    // (an address, its size, the seed of its bytes, whether a draw reads it first, and what goes on the CPU: its size)
    struct W { const char* what; uint64_t at, n; uint8_t seed; uint64_t read_at, read_n, cpu_at, cpu_n; int updates; };
    for (const W& w : {W{"unaligned, one pool", 0x10101, 6, 0x40, 0x10101, 8, 0, 0, -1},
                       W{"aligned, two pools", 0x1fff0, 32, 0x50, 0x1fff0, 32, 0, 0, 2},
                       W{"unaligned, two pools", 0x1fffd, 7, 0x60, 0x1fffd, 7, 0, 0, -1},
                       W{"from outside every pool into one", 0x37ff8, 16, 0x70, 0x38000, 8, 0x37ff8, 8, -1},
                       W{"outside every pool", 0x30010, 6, 0x80, 0, 0, 0x30010, 6, 0},
                       W{"a pool whose import fails", 0x40001, 6, 0x90, 0, 0, 0x40001, 6, -1}}) {
        CAPTURE(w.what);
        reset();
        const auto v = bytes(w.n, w.seed);
        if (w.read_n) draw_reads(w.read_at, w.read_n);
        gpu_write(kCb, w.at, v.data(), v.size());
        submit();
        if (w.read_n) CHECK(read_old(w.read_at));
        CHECK(holds(w.at, v));
        CHECK((w.cpu_n ? covers(cpu_writes, w.cpu_at, w.cpu_n) : cpu_writes.empty()));
        if (w.updates >= 0) CHECK(count(Cmd::Update) + count(Cmd::Copy) * (w.updates == 0) == w.updates);
        CHECK(broken.empty());
    }
    CHECK(binds == 1);   // (the failing pool's import not tried again)
    reset();   // (no room in the stream: an unaligned write on the CPU, as before; an aligned one an update)
    stream_full = true;
    const auto v = bytes(6, 0xa0), w = bytes(8, 0xb0);
    gpu_write(kCb, 0x10101, v.data(), v.size()), gpu_write(kCb, 0x10200, w.data(), w.size()), submit();
    CHECK((holds(0x10101, v) && holds(0x10200, w)));
    CHECK(covers(cpu_writes, 0x10101, 6));
    CHECK((count(Cmd::Update) == 1 && !count(Cmd::Copy)));
    reset();   // (an unaligned write over an earlier aligned one: the later bytes stay)
    const auto x = bytes(8, 0xc0), y = bytes(3, 0xd0);
    gpu_write(kCb, 0x10100, x.data(), x.size()), gpu_write(kCb, 0x10102, y.data(), y.size()), submit();
    auto want = x;
    std::copy(y.begin(), y.end(), want.begin() + 2);
    CHECK(holds(0x10100, want));
    reset();   // (a virtual pool's address: 2 bytes into pool 0, the next 2 into pool 2)
    const auto z = bytes(4, 0xe0);
    draw_reads(0x1fffe, 2), gpu_write(kCb, kVirt + 0xffe, z.data(), z.size()), submit();
    CHECK(read_old(0x1fffe));
    CHECK((holds(0x1fffe, {z[0], z[1]}) && holds(0x38000, {z[2], z[3]})));
    CHECK(cpu_writes.empty());
    CHECK(broken.empty());
}

TEST_CASE("NOP_CLEAR_BUF keeps command order; small clears also on the CPU, in stream order") {
    // (address, size, value; a draw reads it first; on the CPU and stamped as the GPU's: 1 yes, 0 no, -1 not asked; fills
    // (-1: not asked), and no copy with them; no room in the stream)
    struct C { uint64_t at, n; uint32_t value; bool read; int cpu, stamped, fills; bool full; };
    for (const C& c : {C{0x1ff00, 0x200, 0xdeadbeef, true, 0, 1, -1, false},    // (across two pools)
                       C{0x10202, 0x3ff, 0x11223344, true, 0, 1, -1, false},    // (unaligned)
                       C{0x1fffd, 0x107, 0xa1b2c3d4, false, -1, -1, -1, false}, // (two pools from unaligned: the value's phase kept)
                       C{0x10400, 0x400, 0x5a5a0f0f, false, -1, 1, 1, false},   // (aligned in one pool: one fill)
                       C{0x10400, 16, 0x01020304, false, 1, 0, 1, false},       // (small: the counters' clears)
                       C{0x1fff8, 16, 0x01020304, false, 1, 0, 2, false},       // (small, two pools: a fill each)
                       C{0x30100, 0x400, 0x77777777, false, 1, 0, 0, false},    // (outside every pool)
                       C{0x10202, 0x3ff, 0x11223344, false, 1, 0, 0, true}}) {  // (unaligned, no room: the whole on the CPU)
        CAPTURE(c.at);
        CAPTURE(c.n);
        reset();
        stream_full = c.full;
        if (c.read) draw_reads(c.at, c.n);
        u8_clear_writes.clear();
        clear_buf(kCb, c.at, c.n, c.value);
        if (c.n <= 256 && c.fills > 0) CHECK(covers(u8_clear_writes, c.at, c.n));
        submit();
        if (c.read) CHECK(read_old(c.at));
        CHECK(holds(c.at, cleared(c.n, c.value)));
        if (c.cpu >= 0) CHECK((c.cpu ? covers(cpu_writes, c.at, c.n) : cpu_writes.empty()));
        if (c.stamped >= 0) CHECK((c.stamped ? covers(stamps, c.at, c.n) : stamps.empty()));
        if (c.fills >= 0) CHECK(count(Cmd::Fill) == c.fills);
        if (c.fills == 0 || (c.fills == 1 && c.cpu < 0)) CHECK(count(Cmd::Copy) == 0);
        if (c.fills == 1 && c.cpu < 0) CHECK(cmds.size() == 4);   // (the reset's barrier, the clear's two, the fill)
        CHECK(broken.empty());
    }
}
