
// The mirror syncs' pages from the captures by the write-back diff's pass (vk_memory.cpp, RX_VK_MSYNC_PASS; cut): the chunks
// give the mirror what the copy regions gave it, byte for byte; the tables' flushes never touch a table a dispatch may still
// read; a sync goes as its copies where the pass can't take it; and the source's wiring of it.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "compat/longshot_env.h"

typedef uint64_t VkDeviceAddress;
typedef struct VkBuffer_T* VkBuffer;
typedef struct VkDevice_T* VkDevice;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkPipeline_T* VkPipeline;
typedef struct VkPipelineLayout_T* VkPipelineLayout;
typedef struct VmaAllocation_T* VmaAllocation;
typedef uint32_t VkBufferUsageFlags;
#define VK_NULL_HANDLE nullptr
enum { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 1000244001 };
enum { VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 0x20, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 0x20000 };
enum { VK_PIPELINE_BIND_POINT_COMPUTE = 1, VK_SHADER_STAGE_COMPUTE_BIT = 0x20 };
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
struct VkBufferDeviceAddressInfo { int sType; const void* pNext; VkBuffer buffer; };

#define EXPECT(ok, ...) do { if (!(ok)) { char b_[512]; std::snprintf(b_, sizeof b_, __VA_ARGS__); FAIL_CHECK((std::string(#ok) + ": " + b_)); } } while (0)

namespace mkwvk {
static void logf(const char*, ...) {}
struct { VkDevice device; struct { struct { uint64_t nonCoherentAtomSize; } limits; } props; } dev{};
std::map<VkBuffer, VkDeviceAddress> addresses;   // (a buffer's device address; 0 for one without)
VkDeviceAddress vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* i) {
    auto it = addresses.find(i->buffer);
    return it == addresses.end() ? 0 : it->second;
}
bool pipe_ready = true;
bool wbd_pipe_ready() { return pipe_ready; }
struct Pool { VkBuffer mirror = VK_NULL_HANDLE; };

// (the tables' fakes: a block is host memory with guard bytes after it, at a device address of its own; the commands are
// recorded, a dispatch with the push constants before it)
uint64_t mem_rec_value = 0, mem_completed = 0;
int64_t st_msync_dispatches = 0, st_msync_chunks = 0, st_msync_fallbacks = 0;
constexpr uint64_t kGuard = 4096;
struct FakeBlock {
    std::vector<uint8_t> mem;
    uint64_t size = 0;
    VkDeviceAddress address = 0;
};
std::map<VmaAllocation, FakeBlock> made;
uintptr_t made_serial = 0;
enum { MAKE_OK, MAKE_FAILS, MAKE_UNMAPPED, MAKE_NO_ADDRESS } make_next = MAKE_OK;   // (the next block made: once)
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible, VkBuffer& buffer, VmaAllocation& allocation,
                   void** mapped, bool = false) {
    EXPECT(host_visible && (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
          (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
          "a table's block made without host access, storage or an address (usage %#x)", usage);
    const auto how = make_next;
    make_next = MAKE_OK;
    if (how == MAKE_FAILS) return false;   // (as vmaCreateBuffer: nothing made, the handles left null)
    made_serial++;
    buffer = (VkBuffer)(0x100000 + made_serial);
    allocation = (VmaAllocation)(0x200000 + made_serial);
    FakeBlock& b = made[allocation];
    b.mem.assign(size + kGuard, 0xa5);
    b.size = size;
    b.address = 0x600000000000ull + (uint64_t)made_serial * (4ull << 20);
    if (how != MAKE_NO_ADDRESS) addresses[buffer] = b.address;
    *mapped = how == MAKE_UNMAPPED ? nullptr : b.mem.data();
    return true;
}
void destroy_buffer(VkBuffer buffer, VmaAllocation allocation) {
    addresses.erase(buffer);
    made.erase(allocation);
}
struct Flush {   // (the bytes as they were when flushed: what the GPU may see of a non-coherent block)
    VmaAllocation alloc;
    uint64_t offset, size;
    std::vector<uint8_t> seen;
};
std::vector<Flush> flushes;
void flush_mapped_range(VmaAllocation allocation, uint64_t offset, uint64_t size) {
    const auto it = made.find(allocation);
    std::vector<uint8_t> seen;
    if (it != made.end() && offset <= it->second.size && size <= it->second.size - offset)
        seen.assign(it->second.mem.data() + offset, it->second.mem.data() + offset + size);
    flushes.push_back({allocation, offset, size, std::move(seen)});
}
VkCommandBuffer upload_command_buffer() { return (VkCommandBuffer)(uintptr_t)0xc0; }
struct GprofSpan {
    int items = 1;
    uint64_t bytes = 0;
    GprofSpan(VkCommandBuffer, const char*) {}
};
struct { VkPipeline pipe; VkPipelineLayout layout; } wbd_pipe{(VkPipeline)(uintptr_t)0xd0,
                                                            (VkPipelineLayout)(uintptr_t)0xd1};
struct Recorded { VkDeviceAddress table; uint32_t count, x, y; };
std::vector<Recorded> dispatches;
Recorded pushed{};
struct CopyCmd { VkBuffer src, dst; std::vector<VkBufferCopy> rs; };
std::vector<CopyCmd> copy_cmds;
void vkCmdBindPipeline(VkCommandBuffer, int, VkPipeline) {}
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, uint32_t, uint32_t offset, uint32_t size, const void* data) {
    EXPECT(offset == 0 && size == 24, "push constants of %u bytes at %u, not the write-back diff's 24 at 0", size, offset);
    std::memcpy(&pushed.table, data, 8);
    std::memcpy(&pushed.count, (const uint8_t*)data + 8, 4);
    if (size == 24) {   // (no stamp, no observations: with an address the shader writes a word a chunk there)
        const uint8_t* rest = (const uint8_t*)data + 12;
        EXPECT(std::all_of(rest, rest + 12, [](uint8_t v) { return v == 0; }), "push constants with a stamp or an "
              "observations address");
    }
}
void vkCmdDispatch(VkCommandBuffer, uint32_t x, uint32_t y, uint32_t) {
    Recorded r = pushed;
    r.x = x, r.y = y;
    dispatches.push_back(r);
}
void vkCmdCopyBuffer(VkCommandBuffer, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* rs) {
    copy_cmds.push_back({src, dst, std::vector<VkBufferCopy>(rs, rs + n)});
}
struct Mark { VkCommandBuffer cmd; uint64_t key; char kind; size_t dispatches_before; };
std::vector<Mark> marks;   // (the checkpoints, each with the number of dispatches recorded before it)
void checkpoint_mark(VkCommandBuffer cmd, uint64_t key, char kind) { marks.push_back({cmd, key, kind, dispatches.size()}); }

#include "cut/msync_switch.inc"
#include "cut/msync_wbd_split.inc"
#include "cut/msync_chunk.inc"
;
std::vector<WbdChunk> msync_chunks;
#include "cut/msync_copy.inc"
;
std::vector<MsyncCopy> msync_copies;
#include "cut/msync_pass_add.inc"
#include "cut/msync_blocks.inc"
}  // namespace mkwvk
using namespace mkwvk;

// (the fake memory: a capture buffer and a mirror, each at a device address; a buffer's bytes by its address)
constexpr uint64_t kSrcBytes = 1u << 20, kDstBytes = 1u << 20;
static std::vector<uint8_t> src_mem(kSrcBytes), dst_mem(kDstBytes);
static VkDeviceAddress src_addr, dst_addr;

static void fill(std::vector<uint8_t>& m, uint32_t seed) {
    for (size_t i = 0; i < m.size(); i++) m[i] = (uint8_t)((i * 2654435761u + seed) >> 13);
}

/// The chunks applied as shaders/wb_diff.comp does: the source's words or vectors to the destination (where they differ,
/// which leaves it the same as writing them all), the shadow being the destination
static bool apply(const std::vector<WbdChunk>& chunks, std::vector<uint8_t>& dst, const char* what) {
    bool ok = true;
    for (const WbdChunk& c : chunks) {
        const uint64_t unit = c.vecs ? 16 : 4, bytes = (uint64_t)c.count * unit;
        EXPECT(c.vecs <= 1 && c.count > 0 && bytes <= (64u << 10), "%s: a chunk of %u %s", what, c.count, c.vecs ? "vectors" : "words");
        EXPECT(c.shadow == c.guest, "%s: a chunk's shadow is not its destination", what);
        if (c.vecs) EXPECT(c.mirror % 16 == 0 && c.shadow % 16 == 0 && c.guest % 16 == 0, "%s: a vector chunk not 16-byte aligned", what);
        EXPECT(c.mirror % 4 == 0 && c.guest % 4 == 0, "%s: a chunk not in words", what);
        const bool in_src = c.mirror >= src_addr && c.mirror + bytes <= src_addr + kSrcBytes;
        const bool in_dst = c.guest >= dst_addr && c.guest + bytes <= dst_addr + kDstBytes;
        EXPECT(in_src && in_dst, "%s: a chunk outside its buffers", what);
        if (!in_src || !in_dst || bytes > (64u << 10)) { ok = false; continue; }
        std::memcpy(dst.data() + (c.guest - dst_addr), src_mem.data() + (c.mirror - src_addr), bytes);
    }
    return ok;
}

static void check_runs(const std::vector<VkBufferCopy>& rs, const char* what) {
    Pool p;
    p.mirror = (VkBuffer)(uintptr_t)0x2000;
    const VkBuffer cap = (VkBuffer)(uintptr_t)0x1000;
    msync_chunks.clear(), msync_copies.clear();
    fill(dst_mem, 7);
    std::vector<uint8_t> want = dst_mem;
    for (const VkBufferCopy& r : rs) std::memcpy(want.data() + r.dstOffset, src_mem.data() + r.srcOffset, r.size);
    const bool taken = msync_pass_add(p, cap, rs);
    EXPECT(taken, "%s: not taken", what);
    if (!taken) return;
    EXPECT(msync_copies.size() == 1 && msync_copies[0].src == cap && msync_copies[0].dst == p.mirror &&
          msync_copies[0].rs.size() == rs.size(), "%s: its copies not kept for a sync with no table room", what);
    std::vector<uint8_t> got = dst_mem;
    if (!apply(msync_chunks, got, what)) return;
    size_t first = got.size();
    for (size_t i = 0; i < got.size(); i++)
        if (got[i] != want[i]) { first = i; break; }
    EXPECT(first == got.size(), "%s: the mirror differs from the copies' at offset %#zx", what, first);
}

static void check_refused(const std::vector<VkBufferCopy>& rs, const char* what) {
    Pool p;
    p.mirror = (VkBuffer)(uintptr_t)0x2000;
    msync_chunks.clear(), msync_copies.clear();
    msync_chunks.push_back({1, 2, 2, 1, 0});   // (an earlier sync's, still to go: left as it is)
    const bool taken = msync_pass_add(p, (VkBuffer)(uintptr_t)0x1000, rs);
    EXPECT(!taken && msync_chunks.size() == 1 && msync_copies.empty(), "%s: taken (%zu chunks), not left to the copies", what,
          msync_chunks.size());
}

// ---- the tables: msync_block_get and msync_pass_flush as they are ----
struct Table {   // (a table a dispatch was recorded with: the GPU may read it until its submission is done)
    VmaAllocation alloc;
    uint64_t at, bytes, value;
    std::vector<uint8_t> want;
};
static std::vector<Table> tables;
static uint64_t chunk_serial;
static char scene[64];

static void tables_reset(uint64_t atom) {
    for (MsyncBlock& b : msync_blocks) {
        if (b.buf) destroy_buffer(b.buf, b.alloc);
        b = {};
    }
    msync_block_cur = -1;
    tables.clear(), flushes.clear(), dispatches.clear(), copy_cmds.clear(), marks.clear();
    dev.props.limits.nonCoherentAtomSize = atom;
    mem_rec_value = 1, mem_completed = 0;
}

static const FakeBlock* block_at(VkDeviceAddress a, VmaAllocation* alloc) {
    for (const auto& kv : made)
        if (a >= kv.second.address && a < kv.second.address + kv.second.size) {
            *alloc = kv.first;
            return &kv.second;
        }
    return nullptr;
}

/// A sync of n chunks (made up: a word each) through msync_pass_flush, a table taking it or (dispatch false) its copies;
/// then what it published, against every table a dispatch recorded before it may still be reading
static void publish(uint32_t n, bool dispatch, const char* what) {
    msync_chunks.clear(), msync_copies.clear();
    for (uint32_t i = 0; i < n; i++, chunk_serial++) {
        const uint64_t d = 0x10000000ull + 4 * chunk_serial;
        msync_chunks.push_back({0x7f0000000000ull + 4 * chunk_serial, d, d, 1u, 0u});
    }
    msync_copies.push_back({(VkBuffer)(uintptr_t)0x1000, (VkBuffer)(uintptr_t)0x2000, {{0, 0, 4ull * n}}});
    const std::vector<WbdChunk> chunks = msync_chunks;
    const size_t f0 = flushes.size(), d0 = dispatches.size(), c0 = copy_cmds.size(), m0 = marks.size();
    msync_pass_flush();
    EXPECT(msync_chunks.empty() && msync_copies.empty(), "%s, %s: the sync's chunks or copies kept after it", scene, what);
    const uint64_t atom = std::max<uint64_t>(1, dev.props.limits.nonCoherentAtomSize), bytes = n * sizeof(WbdChunk);
    const size_t nd = dispatches.size() - d0, nf = flushes.size() - f0, nc = copy_cmds.size() - c0;
    if (!dispatch) {
        EXPECT(nd == 0 && nf == 0 && nc == 1 && copy_cmds.back().rs.size() == 1 &&
              copy_cmds.back().rs[0].size == 4ull * n,
              "%s, %s: not as its copies (%zu dispatches, %zu flushes, %zu copy commands)", scene, what, nd, nf, nc);
    } else if (nd != 1 || nf != 1 || nc != 0) {
        EXPECT(nd == 1 && nf == 1 && nc == 0, "%s, %s: not one dispatch with one flush (%zu dispatches, %zu flushes, %zu "
              "copy commands)", scene, what, nd, nf, nc);
    } else {
        const size_t nm = marks.size() - m0;
        EXPECT(nm == 1 && marks.back().cmd == upload_command_buffer() && marks.back().kind == 's' && marks.back().key == n &&
              marks.back().dispatches_before == d0, "%s, %s: not one checkpoint of its own ('s', its %u chunks) in the "
              "upload command buffer right before its dispatch (%zu checkpoints)", scene, what, n, nm);
        const Recorded& d = dispatches.back();
        const Flush& f = flushes.back();
        VmaAllocation alloc = nullptr;
        const FakeBlock* b = block_at(d.table, &alloc);
        EXPECT(b && alloc == f.alloc, "%s, %s: the table at %#llx is not in the block flushed", scene, what,
              (unsigned long long)d.table);
        const uint64_t at = b ? d.table - b->address : 0;
        if (b && alloc == f.alloc && at + bytes > b->size) {
            EXPECT(at + bytes <= b->size, "%s, %s: the table [%llu, %llu) runs past its block's %llu bytes", scene, what,
                  (unsigned long long)at, (unsigned long long)(at + bytes), (unsigned long long)b->size);
        } else if (b && alloc == f.alloc) {
            EXPECT(f.offset == at && f.size == bytes && d.count == n, "%s, %s: the flush [%llu, +%llu) and the count %u, not "
                  "the table's [%llu, +%llu) and its %u chunks", scene, what, (unsigned long long)f.offset,
                  (unsigned long long)f.size, d.count, (unsigned long long)at, (unsigned long long)bytes, n);
            EXPECT(d.table % 8 == 0, "%s, %s: the table at %#llx, not 8-byte aligned (the shader's Table)", scene, what,
                  (unsigned long long)d.table);
            // (the shader's chunk is gl_WorkGroupID.x + gl_WorkGroupID.y * 65535: rows of 65535 but the last)
            EXPECT(d.x >= 1 && d.y >= 1 && d.y <= 65535 && (d.y == 1 ? d.x >= n : d.x == 65535 && 65535ull * d.y >= n),
                  "%s, %s: a dispatch of %u x %u workgroups for %u chunks", scene, what, d.x, d.y, n);
            EXPECT(!std::memcmp(b->mem.data() + at, chunks.data(), bytes), "%s, %s: the table is not the sync's chunks",
                  scene, what);
            EXPECT(f.seen.size() == bytes && !std::memcmp(f.seen.data(), chunks.data(), bytes), "%s, %s: the bytes flushed "
                  "are not the sync's chunks (the table written after its flush?)", scene, what);
            // (Vulkan flushes whole atoms: the first and the last the flush touches are written whole)
            const uint64_t lo = f.offset / atom * atom;
            const uint64_t hi = std::min(b->size, (f.offset + f.size + atom - 1) / atom * atom);
            for (const Table& t : tables)
                EXPECT(t.alloc != alloc || t.value <= mem_completed || t.at + t.bytes <= lo || t.at >= hi,
                      "%s, %s: its flush of bytes [%llu, %llu) is one of atoms [%llu, %llu), with bytes [%llu, %llu) of a "
                      "table submission %llu may still be reading", scene, what, (unsigned long long)f.offset,
                      (unsigned long long)(f.offset + f.size), (unsigned long long)lo, (unsigned long long)hi,
                      (unsigned long long)t.at, (unsigned long long)(t.at + t.bytes), (unsigned long long)t.value);
            tables.push_back({alloc, at, bytes, mem_rec_value, std::vector<uint8_t>(chunks.size() * sizeof(WbdChunk))});
            std::memcpy(tables.back().want.data(), chunks.data(), bytes);
        }
    }
    for (const Table& t : tables) {   // (nothing written over a table the GPU may still read, nor past a block)
        if (t.value <= mem_completed) continue;
        const auto it = made.find(t.alloc);
        EXPECT(it != made.end() && !std::memcmp(it->second.mem.data() + t.at, t.want.data(), t.bytes),
              "%s, %s: a table submission %llu may still be reading, at [%llu, %llu), written over", scene, what,
              (unsigned long long)t.value, (unsigned long long)t.at, (unsigned long long)(t.at + t.bytes));
    }
    for (const auto& kv : made) {
        const uint8_t* end = kv.second.mem.data() + kv.second.size;
        EXPECT(std::all_of(end, end + kGuard, [](uint8_t v) { return v == 0xa5; }), "%s, %s: written past the end of a block",
              scene, what);
    }
}

TEST_CASE("the tables: flushes clear of tables still read, nothing written over or past them") {
    const uint32_t whole = (uint32_t)(kMsyncBlockBytes / sizeof(WbdChunk));
    for (uint64_t atom : {64ull, 128ull, 256ull, 1ull, 32ull}) {
        std::snprintf(scene, sizeof scene, "nonCoherentAtomSize %llu", (unsigned long long)atom);
        const uint64_t align = std::max<uint64_t>(atom, sizeof(WbdChunk));
        // (an earlier table still read: the next submission's sync, then more of that submission's)
        tables_reset(atom);
        publish(1, true, "a sync of one chunk");
        mem_rec_value = 2;
        publish(1, true, "the next submission's sync of one chunk, the first's table still read");
        for (uint32_t n : {3u, 5u, 8u, 9u, 1u, 2u}) publish(n, true, "more syncs of that submission");
        mem_completed = 1, mem_rec_value = 3;
        publish(4, true, "a sync once the first submission is done");
        // (tables of one chunk each share a block)
        tables_reset(atom);
        for (int i = 0; i < 64; i++) publish(1, true, "one of 64 syncs of a chunk");
        EXPECT(made.size() == 1, "%s: 64 tables of a chunk took %zu blocks, not one", scene, made.size());
        // (the room: a table that fits the block's rest only unaligned goes to the next block; one that fits it aligned
        // stays)
        tables_reset(atom);
        publish(1, true, "a sync of one chunk");
        publish((uint32_t)((kMsyncBlockBytes - align) / sizeof(WbdChunk)), true,
                "a table that fills the block's rest, aligned");
        EXPECT(made.size() == 1, "%s: a table that fits the block's rest aligned went to a block of its own", scene);
        tables_reset(atom);
        publish(1, true, "a sync of one chunk");
        publish(whole - 1, true, "a table that fits the block's rest only unaligned");
        publish(1, true, "a sync after it");
        // (the ring: every block still read, then the first one's submission done; a table bigger than a block)
        tables_reset(atom);
        for (int i = 0; i < kMsyncBlocks; i++, mem_rec_value++) publish(whole, true, "a table of a whole block");
        publish(1, false, "a sync with every block still read");
        mem_completed = 1;
        publish(1, true, "a sync once the first block's submission is done");
        EXPECT(!dispatches.empty() && dispatches.back().table == msync_blocks[0].address, "%s: a block whose submission is "
              "done not taken again from its start", scene);
        publish(whole + 1, false, "a table bigger than a block");
        // (a block a later submission's table went into after an earlier one's: not taken again until the later is done)
        tables_reset(atom);
        publish(1, true, "a sync of one chunk");
        mem_rec_value = 2;
        publish(1, true, "the next submission's sync, in the same block");
        for (int i = 1; i < kMsyncBlocks; i++, mem_rec_value++) publish(whole, true, "a table of a whole block");
        mem_completed = 1;
        publish(1, false, "a sync with the first block's second submission still read");
        mem_completed = mem_rec_value - 1;
        publish(1, true, "a sync once that submission is done");
        EXPECT(!dispatches.empty() && dispatches.back().table == msync_blocks[0].address, "%s: a block whose submissions are "
              "done not taken again from its start", scene);
        // (a table bigger than a block with the next block free; a block that could not be made, kept from nothing)
        tables_reset(atom);
        publish(whole + 1, false, "a table bigger than a block, the next block free");
        EXPECT(made.empty(), "%s: a block made for a table bigger than a block", scene);
        for (auto how : {MAKE_FAILS, MAKE_UNMAPPED, MAKE_NO_ADDRESS}) {
            make_next = how;
            publish(1, false, "a sync whose block could not be made");
            EXPECT(made.empty() && msync_block_cur == -1, "%s: a block that could not be made (%d) kept", scene, (int)how);
        }
        publish(1, true, "a sync once a block can be made");
    }
    tables_reset(64);
}

TEST_CASE("the chunks give the mirror the copies' bytes; what the pass can't take is left to the copies") {
    fill(src_mem, 3);
    for (uint64_t src_base : {0x7f0000000000ull, 0x7f0000000004ull, 0x7f0000000008ull, 0x7f000000000cull}) {
        src_addr = src_base, dst_addr = 0x10000000ull;   // (a mirror's address; the source's alike within 16 bytes or not)
        addresses = {{(VkBuffer)(uintptr_t)0x1000, src_addr}, {(VkBuffer)(uintptr_t)0x2000, dst_addr}};
        char what[96];
        // (a sync's runs: whole pages from capture slots, joined where contiguous, as append_capture_copy leaves them)
        std::snprintf(what, sizeof what, "pages (source at +%llu)", (unsigned long long)(src_base & 15));
        check_runs({{0, 0x3000, 0x1000}, {0x5000, 0x8000, 0x3000}, {0x2000, 0x20000, 0x1000}}, what);
        // (a pool that starts or ends inside a page: the first and last runs are part of a page)
        for (uint64_t lead : {4ull, 8ull, 12ull, 20ull, 0xffcull}) {
            std::snprintf(what, sizeof what, "partial pages (source at +%llu, %llu into the page)", (unsigned long long)(src_base & 15),
                          (unsigned long long)lead);
            check_runs({{lead, 0, 0x1000 - lead}, {0x1000, 0x1000 - lead, 0x1000}, {0x9000, 0x40000, lead}}, what);
        }
        // (long contiguous runs: past 64 KB, several of its chunks; odd words at both ends)
        std::snprintf(what, sizeof what, "long runs (source at +%llu)", (unsigned long long)(src_base & 15));
        check_runs({{4, 0x10004, (64u << 10) + 8}, {0x40000, 0x80000, 3 * (64u << 10)}, {0x90008, 0xf0000, 0x7ff8}}, what);
        for (uint64_t size = 4; size <= 80; size += 4)
            for (uint64_t at = 0; at < 32; at += 4) {
                std::snprintf(what, sizeof what, "%llu bytes at %llu (source at +%llu)", (unsigned long long)size,
                              (unsigned long long)at, (unsigned long long)(src_base & 15));
                check_runs({{0x100 + at, 0x300 + at, size}, {0x700, 0x704 + at, size}}, what);
            }
    }
    src_addr = 0x7f0000000000ull, dst_addr = 0x10000000ull;
    addresses = {{(VkBuffer)(uintptr_t)0x1000, src_addr}, {(VkBuffer)(uintptr_t)0x2000, dst_addr}};
    check_refused({{0, 0, 0x1000}, {0x1000, 0x1002, 0x100}}, "a run not at a whole word");
    check_refused({{0, 0, 0x1000}, {0x1000, 0x1000, 0x102}}, "a run of no whole words");
    check_refused({{0, 0, 0x1000}, {0x1000, 0x1000, 0}}, "a run of no size");
    check_refused({}, "no runs");
    pipe_ready = false;
    check_refused({{0, 0, 0x1000}}, "the pass's pipeline not made");
    pipe_ready = true;
    addresses.erase((VkBuffer)(uintptr_t)0x1000);
    check_refused({{0, 0, 0x1000}}, "a capture buffer without an address");
}

static int run_case(const std::string&) { return msync_pass_on() ? 1 : 0; }

TEST_CASE("RX_VK_MSYNC_PASS: on unless an off word") {
    for (const auto& [value, want] : {std::pair<const char*, int>{nullptr, 1}, {"0", 0}, {"false", 0}, {" OFF ", 0}, {"No", 0},
                                      {"1", 1}, {"yes", 1}, {"2", 1}}) {
        ScopedEnv e("RX_VK_MSYNC_PASS", value);
        CHECK_MESSAGE(run_self("switch").status == want, (value ? value : "(unset)"));
    }
}

TEST_CASE("the pass's wiring in the source") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    for (const char* fn : {"void cap_spare_make(", "bool cap_buf_get("}) {   // (capture buffers read by address)
        const std::string body = src_block(mem, fn);
        CHECK_MESSAGE(src_has(body, "create_buffer_cached("), fn);
        for (size_t at = body.find("create_buffer_cached("); at != std::string::npos; at = body.find("create_buffer_cached(", at + 1)) {
            const size_t a = body.find(',', at) + 1, b = body.find(',', a);
            std::string usage = body.substr(a, b - a);
            usage.erase(0, usage.find_first_not_of(" \n"));
            CHECK_MESSAGE(usage == "cap_usage()", fn, " makes a capture buffer with ", usage);
        }
    }
    const std::string usage = src_block(mem, "VkBufferUsageFlags cap_usage()");
    const size_t on = src_at(usage, "msync_pass_on()");
    CHECK(on < usage.find("STORAGE_BUFFER_BIT", on));
    CHECK(usage.find("STORAGE_BUFFER_BIT", on) < usage.find("SHADER_DEVICE_ADDRESS_BIT", on));
    // (the runs the pass takes go into the write-back shadow too, and their chunks are flushed right after the loop)
    const std::string sync = src_block(mem, "void mirror_sync(Pool& p)");
    const std::string loop = src_block(sync, "for (const auto& [buf, rs] : cap_runs) {");
    const size_t taken = src_at(loop, "if (msync_pass_on() && msync_pass_add(");
    CHECK(loop.find("shadow_sync_copy(", taken) < loop.find("continue;", taken));
    CHECK(!src_has(loop, "return"));
    const std::string after = sync.substr(sync.find(loop) + loop.size());
    CHECK(after.substr(after.find_first_not_of(" \n"), 19) == "msync_pass_flush();");
    // (a sparse mirror's fill ends with a full barrier when the pass is on: its dispatch reads and writes those bytes)
    const std::string grow = src_block(mem, "void sparse_grow_all(const std::vector<Pool*>& pools) {");
    const std::string gots = src_block(grow, "for (Got& g : gots) {"), fill = src_block(gots, "if (!fill.empty()) {");
    CHECK(grow.find("bool filled = false;") < grow.find(gots));
    CHECK(fill.find("filled = true;") < fill.find(";"));
    CHECK(src_count(gots, "vkCmdCopyBuffer") == src_count(fill, "vkCmdCopyBuffer"));
    CHECK((src_count(grow, "filled = ") == 2 && !src_has(gots, "return")));
    const std::string past = grow.substr(grow.find(gots) + gots.size());
    size_t at = past.find_first_not_of(" \n");
    while (past.compare(at, 2, "//") == 0) at = past.find_first_not_of(" \n", past.find('\n', at));   // (its comment)
    CHECK(past.substr(at, 47) == "if (filled && msync_pass_on()) full_barrier(up,");
    // (one shader, one layout: the pass's push constants are the write-back diff's)
    const auto pc = [](const std::string& body) {
        const size_t a = src_at(body, "const struct {");
        return body.substr(a, body.find("}", a) + 1 - a);   // (the struct, to its })
    };
    CHECK(pc(src_block(mem, "void msync_pass_flush() {")) == pc(src_block(mem, "void memory_end_submission(")));
    // (the shader's Chunk has WbdChunk's fields in its order)
    const std::string shader = src_block(read_repo_file("gpu/vk/shaders/wb_diff.comp"), "struct Chunk");
    const std::string ours = src_block(mem, "struct WbdChunk");
    size_t s = 0, o = 0;
    for (const char* f : {"mirror;", "shadow;", "guest;", "count;", "vecs;"}) {
        s = shader.find(f, s), o = ours.find(std::string(f, std::strlen(f) - 1), o);
        CHECK_MESSAGE((s != std::string::npos && o != std::string::npos), f);
    }
}

LS_SELF_MAIN(run_case)
