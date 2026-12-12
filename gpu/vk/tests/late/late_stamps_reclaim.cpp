// The late pages' fix's stamp blocks at their budget (vk_memory.cpp, RX_VK_LATE_STAMPS_RECLAIM, cut): idle blocks let go
// oldest first in batches with room kept to come back as they were, their buffers destroyed once their recordings are done,
// the budget given back; with the switch off, nothing let go. The old check's 49 broken copies are the cuts' mutants.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#define NEED(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
using VkBuffer = uintptr_t;
using VkDevice = uintptr_t;
using VkDeviceAddress = uint64_t;
using VkBufferUsageFlags = uint32_t;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
constexpr uintptr_t VK_NULL_HANDLE = 0;
constexpr uint32_t VK_BUFFER_USAGE_TRANSFER_DST_BIT = 1, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 2,
                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 4;
constexpr int VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 0;
constexpr uint64_t kPageShift = 12;   // (vk_memory.cpp's: a stamp block's pages, StampBlock::page_since)
struct VkBufferDeviceAddressInfo {
    int sType;
    VkBuffer buffer = 0;
};
struct Dev { VkDevice device = 7; } dev;
VmaAllocationT one_alloc;
uint64_t buffers_made = 0;   // (buffers: handles from 0x1000 up, each one's device address the handle << 32)
bool no_alloc = false;       // (no memory for a new buffer: a block let go comes back in its kept one all the same)
bool create_device_buffer(uint64_t size, VkBufferUsageFlags, VkBuffer& buffer, VmaAllocation& allocation, bool = false) {
    NEED(size == 1ull << 16);
    if (no_alloc) return false;
    buffer = (VkBuffer)(0x1000 + buffers_made++);
    allocation = &one_alloc;
    return true;
}
uint64_t vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info) { return (uint64_t)info->buffer << 32; }
uint64_t buffers_destroyed = 0;
std::set<VkBuffer> destroyed;   // (each buffer destroyed once, none in use: consistent)
void destroy_buffer(VkBuffer buf, VmaAllocation) { NEED(destroyed.insert(buf).second); buffers_destroyed++; }
void logf(const char*, ...) {}
struct Pool { uint64_t lo = 0, hi = 0; VkBuffer shadow = VK_NULL_HANDLE; };   // (vk_memory.cpp's, the fields read here)
std::map<uint64_t, Pool> imported;   // (the pools alive: stamps_drop_unused's)
uint64_t mem_rec_value = 0, mem_completed = 0, mem_rec_high = 0;
#include "cut/late_mrv.inc"
#include "cut/late_decls.inc"
#include "cut/late_head.inc"
#include "cut/late_drop.inc"
#include "cut/late_make.inc"
#include "cut/late_ahead_on.inc"
#include "cut/late_around.inc"
#include "cut/late_stamps.inc"
constexpr uint64_t kBlocks = kStampMax / kStampBlock;
uint64_t key_of(uint64_t guest) { return guest >> kStampShift; }
void reset() {
    stamp_blocks.clear(), stamp_pools.clear(), stamp_unfilled.clear(), dead_stamps.clear(), late_pages.clear();
    stamp_bytes = 0, st_lf_reclaimed = 0, stamp_reclaim_next = 0, mem_rec_value = mem_completed = mem_rec_high = 0, imported.clear();
    stamp_dying = 0, stamp_short_value = 0, buffers_destroyed = 0, destroyed.clear(), stamp_let_go.clear(), stamp_let_go_n = 0;
    st_lf_back = st_lf_back_refused = st_lf_batch_max = 0, buffers_made = 0, no_alloc = false;
    stamp_taken_done = UINT64_MAX;   // (every capture taken: the cases below but (10) are of the blocks' age)
}
StampLetGo kept(VkBuffer shadow, uint64_t since, uint64_t at = 0) {   // (a block let go before, as it was)
    StampLetGo lg{};
    lg.b.shadow = shadow, lg.b.since = since, lg.b.late = since - 1, lg.at = at;
    NEED(create_device_buffer(kStampBlock, 0, lg.b.buf, lg.b.alloc));
    lg.b.address = (uint64_t)lg.b.buf << 32;
    return lg;
}
void consistent(uint64_t max = kStampMax) {   // (the budget's count and the pools' counts are the blocks'; the buffers to
                                             // destroy counted until they are; past the budget only by blocks come back)
    NEED(stamp_bytes == stamp_blocks.size() * kStampBlock && stamp_bytes + stamp_dying <= max);
    size_t n = 0;
    std::set<uint64_t> held;   // (a key let go: one pool's, no block made there meanwhile)
    std::set<VkBuffer> bufs;   // (every buffer made and not destroyed: a block's, kept for one let go, or to destroy, once)
    for (const auto& [key, b] : stamp_blocks) NEED(bufs.insert(b.buf).second);
    for (const auto& [lo, keys] : stamp_let_go) {
        NEED(!keys.empty());
        n += keys.size();
        for (const auto& [key, lg] : keys) NEED(!stamp_blocks.count(key) && held.insert(key).second && bufs.insert(lg.b.buf).second);
    }
    for (const DeadStamp& d : dead_stamps) NEED(bufs.insert(d.buf).second);
    NEED(bufs.size() == buffers_made - buffers_destroyed);
    for (const VkBuffer x : bufs) NEED(!destroyed.count(x));
    NEED(n == stamp_let_go_n && n <= kBlocks);   // (kStampMax of buffers kept at most: the stamps' within twice the budget)
    NEED(stamp_bytes + stamp_dying + n * kStampBlock <= 2 * kStampMax);
    uint64_t dying = 0;
    for (const DeadStamp& d : dead_stamps) dying += d.counted ? kStampBlock : 0;
    NEED(dying == stamp_dying);
    std::unordered_map<uint64_t, int> pools;
    for (const auto& [key, b] : stamp_blocks) pools[b.pool]++;
    NEED(pools.size() == stamp_pools.size());
    for (const auto& [lo, n] : pools) NEED(stamp_pools.count(lo) && stamp_pools.at(lo) == n);
}
void fill(const Pool& a, uint64_t at) {   // (every block of a, made at recording at and filled by late_fix_emit)
    mem_rec_value = at;
    Pool p = a;
    for (uint64_t g = a.lo; g < a.hi; g += kStampBlock) stamp_block_make(p, g);
    stamp_unfilled.clear();
    for (auto& [key, b] : stamp_blocks) b.since = at + 1;
}
void found_late(uint64_t key) { stamp_blocks.at(key).late = mem_rec_value; }   // (late_fix_build's lookup of a late page's block)
const StampLetGo* let_go_of(const Pool& p, uint64_t guest) {
    const auto pit = stamp_let_go.find(p.lo);
    if (pit == stamp_let_go.end()) return nullptr;
    const auto it = pit->second.find(key_of(guest));
    return it == pit->second.end() ? nullptr : &it->second;
}
uint64_t write_back(Pool& p, uint64_t guest) {   // (memory_end_submission's diff write-back's stamp of guest, as it is there)
    const bool back = late_stamps_reclaim_on() && stamp_let_go.count(p.lo);
    uint64_t st = stamp_address(p, guest, true);
    if (!st && back) st = stamp_come_back(p, guest);
    return st;
}
bool unfilled(uint64_t key) { return std::find(stamp_unfilled.begin(), stamp_unfilled.end(), key) != stamp_unfilled.end(); }
void done_with(uint64_t v) {   // (the recordings to v done, the next one begun: late_fix_reap's stamps_reap)
    mem_rec_value = std::max(mem_rec_value, v + 1), mem_completed = v;
    stamps_reap();
}
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    const bool on = late_stamps_reclaim_on();
    NEED(on == !std::getenv("RX_VK_LATE_STAMPS_RECLAIM"));
    NEED(kStampIdle == 1024 && kBlocks == 1024);
    Pool a{0x4000000000ull, 0x4000000000ull + kStampMax, 0x51};   // (64 MB: every block of it fills the budget)
    Pool b{0x5000000000ull, 0x5000000000ull + (16ull << 20), 0x52};
    // (1) filled to the budget: the next block refused while none is idle for kStampIdle recordings
    reset();
    fill(a, 5000);
    NEED(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax && stamp_pools.at(a.lo) == (int)kBlocks);
    consistent();
    mem_rec_value = 5001;
    stamp_block_make(b, b.lo);
    NEED(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0);
    NEED(stamp_reclaim_next == (on ? 5000 + kStampIdle : 0));   // (no look again before a block can be idle)
    mem_rec_value = 5500;   // (late pages found in every block but the first three of a)
    for (uint64_t g = a.lo + 3 * kStampBlock; g < a.hi; g += kStampBlock) found_late(key_of(g));
    mem_rec_value = 5000 + kStampIdle - 1;
    stamp_block_make(b, b.lo);
    NEED(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0);   // (made 1023 recordings ago)
    NEED(stamp_blocks.size() == kBlocks);
    // (2) once idle, the three let go by value, their buffers kept out of the budget, and the new block made at once, from
    // a buffer of its own, starting as any block
    mem_rec_value = 5000 + kStampIdle;
    const VkBuffer old[3] = {stamp_blocks.at(key_of(a.lo)).buf, stamp_blocks.at(key_of(a.lo + kStampBlock)).buf,
                             stamp_blocks.at(key_of(a.lo + 2 * kStampBlock)).buf};
    stamp_block_make(b, b.lo);
    if (!on) {   // (as before: nothing let go, the block refused, its late page's captures wait)
        NEED(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0 && stamp_unfilled.empty());
        NEED(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax);
    } else {
        const uint64_t let_go = mem_rec_value;
        NEED(st_lf_reclaimed == 3 && dead_stamps.empty() && stamp_dying == 0);
        for (int i = 0; i < 3; i++) NEED(!stamp_blocks.count(key_of(a.lo + i * kStampBlock)));
        for (int i = 0; i < 3; i++) {   // (as they were: made at 5000, read from 5001; a buffer destroyed, if it goes, once
                                        // the newest recording begun is done: a write-back recorded before may stamp it)
            const StampLetGo* lg = let_go_of(a, a.lo + i * kStampBlock);
            NEED(lg && lg->b.shadow == a.shadow && lg->b.since == 5001 && lg->b.buf == old[i] && lg->at == let_go);
            NEED(lg->b.address == (uint64_t)old[i] << 32 && lg->b.late == 5000);
        }
        NEED(stamp_let_go.size() == 1 && stamp_let_go_n == 3);
        NEED(stamp_blocks.count(key_of(a.lo + 3 * kStampBlock)));
        const StampBlock& nb = stamp_blocks.at(key_of(b.lo));
        NEED(nb.since == 0 && nb.late == mem_rec_value && nb.pool == b.lo && nb.shadow == b.shadow);
        NEED(nb.buf != old[0] && nb.buf != old[1] && nb.buf != old[2] && buffers_made == kBlocks + 1);
        NEED(stamp_unfilled.size() == 1 && stamp_unfilled[0] == key_of(b.lo));
        NEED(stamp_address(b, b.lo) == 0);   // (not filled: no write-back stamps it and no fix reads it before late_fix_emit)
        NEED(stamp_pools.at(a.lo) == (int)kBlocks - 3 && stamp_pools.at(b.lo) == 1 && stamps_in(b));
        NEED(stamp_bytes == kStampMax - 2 * kStampBlock);
        consistent();
        stamp_block_make(b, b.lo + kStampBlock), stamp_block_make(b, b.lo + 2 * kStampBlock);   // (two more fit)
        NEED(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax && buffers_destroyed == 0);
        stamp_block_make(b, b.lo + 3 * kStampBlock);   // (none idle now: refused, no look before 5500's blocks can be idle)
        NEED(!stamp_blocks.count(key_of(b.lo + 3 * kStampBlock)) && stamp_reclaim_next == 5500 + kStampIdle && st_lf_reclaimed == 3);
        consistent();
        // (a key let go made again by a late page's own block: at once, before the recording it went in is done, as it
        // was: its kept buffer and stamps, no new buffer and no room, past the budget; no fill: not in stamp_unfilled)
        no_alloc = true;
        NEED(stamp_block_make(a, a.lo) && st_lf_reclaimed == 3);
        no_alloc = false;
        const StampBlock& back = stamp_blocks.at(key_of(a.lo));
        NEED(back.since == 5001 && back.pool == a.lo && back.buf == old[0] && back.address == (uint64_t)old[0] << 32);
        NEED(back.late == let_go && !let_go_of(a, a.lo) && stamp_let_go_n == 2 && stamp_bytes == kStampMax + kStampBlock);
        NEED(!unfilled(key_of(a.lo)) && stamp_unfilled.size() == 3 && buffers_made == kBlocks + 3 && buffers_destroyed == 0);
        NEED(stamp_address(a, a.lo + 0x40) == back.address + 0x40 && dead_stamps.empty());
        consistent(2 * kStampMax);
    }
    // (3) a block that a late page's fix reads before it is done is never let go, however idle
    reset();
    fill(a, 100);
    mem_rec_value = 100 + 3 * kStampIdle, mem_completed = mem_rec_value - 10;
    for (uint64_t g = a.lo + 4 * kStampBlock; g < a.hi; g += kStampBlock) found_late(key_of(g));
    const uint64_t k0 = key_of(a.lo), k1 = key_of(a.lo + kStampBlock), k2 = key_of(a.lo + 2 * kStampBlock),
                   k3 = key_of(a.lo + 3 * kStampBlock);
    late_pages[1].stamp_key = k0;                                           // (its fix not recorded yet)
    late_pages[2].stamp_key = k1, late_pages[2].fix_value = mem_rec_value - 1;   // (recorded, not done)
    late_pages[3].stamp_key = k2, late_pages[3].fix_value = mem_completed;       // (done)
    late_pages[4].fix_value = 0;                                            // (a snapshot's fix: no stamp block)
    stamp_block_make(b, b.lo);
    if (on) {
        const uint64_t V = mem_rec_value;
        NEED(stamp_blocks.count(k0) && stamp_blocks.count(k1) && !stamp_blocks.count(k2) && !stamp_blocks.count(k3));
        NEED(st_lf_reclaimed == 2 && stamp_blocks.count(key_of(b.lo)) && stamp_dying == 0 && stamp_let_go_n == 2);
        NEED(stamp_reclaim_next == V + 1);   // (a block kept for its fix: looked at again in the next recording)
        mem_rec_value++;
        stamp_block_make(b, b.lo + kStampBlock);   // (the room of k2 and k3: full again)
        NEED(stamp_blocks.count(key_of(b.lo + kStampBlock)) && stamp_blocks.size() == kBlocks && st_lf_reclaimed == 2);
        stamp_block_make(b, b.lo + 2 * kStampBlock);   // (k0's and k1's fixes not done: none let go, refused)
        NEED(!stamp_blocks.count(key_of(b.lo + 2 * kStampBlock)) && st_lf_reclaimed == 2 && stamp_blocks.count(k1));
        done_with(V);   // (the recording that let them go done, and with it the recorded fix)
        mem_rec_value++;   // (the next recording: a look again)
        stamp_block_make(b, b.lo + 2 * kStampBlock);   // (k1's fix done: let go; k0's not recorded: kept)
        NEED(stamp_blocks.count(k0) && !stamp_blocks.count(k1) && stamp_blocks.count(key_of(b.lo + 2 * kStampBlock)));
        NEED(st_lf_reclaimed == 3 && stamp_blocks.size() == kBlocks);
        mem_rec_value++;
        stamp_block_make(b, b.lo + 3 * kStampBlock);   // (k0's fix still not recorded: nothing else idle, refused)
        NEED(stamp_blocks.count(k0) && !stamp_blocks.count(key_of(b.lo + 3 * kStampBlock)) && st_lf_reclaimed == 3);
        consistent();
    } else {
        NEED(stamp_blocks.size() == kBlocks && !stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0);
    }
    // (4) the blocks made ahead fill the budget, as before, and let none go there; a late page's own block at the full
    // budget looks (none idle yet: refused)
    reset();
    mem_rec_value = 50;
    for (int i = 0; i < 5; i++) {   // (5 pools of 16 MB, each made whole ahead: 1280 blocks wanted)
        Pool p{0x6000000000ull + (uint64_t)i * (16ull << 20), 0x6000000000ull + (uint64_t)(i + 1) * (16ull << 20), (VkBuffer)(0x60 + i)};
        stamp_blocks_around(p, p.lo + 0x123000);
    }
    NEED(stamp_bytes == kStampMax);
    consistent();
    stamp_block_make(b, b.lo);   // (a late page's own block: none idle, refused)
    NEED(!stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0);
    if (on) {   // (every block idle now: the blocks made ahead let none go, a capture may merge from them)
        mem_rec_value = 50 + kStampIdle;
        Pool c{0x7000000000ull, 0x7000000000ull + (8ull << 20), 0x70};
        stamp_blocks_around(c, c.lo);
        NEED(!stamps_in(c) && st_lf_reclaimed == 0 && dead_stamps.empty() && stamp_bytes == kStampMax);
        consistent();
    }
    // (6) at the full budget with an idle block: the blocks made ahead let none go, make none, look not; a late page's own
    // block, in the same recording, looks and lets it go; and none let go while the room of blocks let go before is coming
    if (on) {
        reset();
        mem_rec_value = 50;
        for (int i = 0; i < 3; i++) {   // (3 pools of 16 MB made whole ahead: three quarters)
            Pool p{0x6000000000ull + (uint64_t)i * (16ull << 20), 0x6000000000ull + (uint64_t)(i + 1) * (16ull << 20), (VkBuffer)(0x60 + i)};
            stamp_blocks_around(p, p.lo);
        }
        NEED(stamp_bytes == kStampMax / 4 * 3);
        mem_rec_value = 60;
        for (int i = 0; i < 256; i++) stamp_block_make(b, b.lo + (uint64_t)i * kStampBlock);   // (late pages' own: the rest)
        NEED(stamp_bytes == kStampMax);
        mem_rec_value = 50 + kStampIdle;   // (one block made ahead idle, the rest found late since)
        const uint64_t first = key_of(0x6000000000ull);
        for (const auto& [key, blk] : stamp_blocks)
            if (key != first && blk.late == 50) found_late(key);
        Pool c{0x7000000000ull, 0x7000000000ull + (8ull << 20), 0x70};
        stamp_blocks_around(c, c.lo);   // (made ahead at the full budget: none let go, none made, no look)
        NEED(stamp_blocks.count(first) && dead_stamps.empty() && st_lf_reclaimed == 0 && !stamps_in(c));
        NEED(stamp_short_value != mem_rec_value && stamp_reclaim_next <= mem_rec_value);
        stamp_block_make(c, c.lo);   // (a late page's own block at the full budget: the idle block makes room there)
        NEED(st_lf_reclaimed == 1 && !stamp_blocks.count(first) && stamp_dying == kStampBlock && !stamps_in(c));
        consistent();
        const uint64_t let_go = mem_rec_value;
        mem_rec_value = 60 + kStampIdle;   // (b's blocks idle now too, the one let go not destroyed: none let go, room coming)
        stamp_block_make(c, c.lo);
        NEED(st_lf_reclaimed == 1 && !stamps_in(c) && stamp_dying == kStampBlock && dead_stamps.size() == 1);
        done_with(let_go);
        stamp_block_make(c, c.lo);
        NEED(stamps_in(c) && stamp_bytes == kStampMax && stamp_dying == 0 && st_lf_reclaimed == 1);
        consistent();
    }
    // (7) a pool's death (stamps_drop_unused): its blocks let go by value and, with the switch, counted in the budget until
    // destroyed, as the idle ones (the buffers never past kStampMax); off, given back at once, as before
    reset();
    fill(a, 7000);
    mem_rec_value = 7001;
    Pool d{a.lo + kStampMax, a.lo + kStampMax + kStampBlock, 0x55};   // (a block of a pool gone too, let go idle before:
    if (on) stamp_let_go[d.lo][key_of(d.lo)] = kept(d.shadow, 6000, 6990), stamp_let_go_n = 1;   // dropped with its pool,
    stamps_drop_unused();   // (a not in imported: gone)                                            its buffer destroyed)
    NEED(stamp_let_go.empty() && stamp_let_go_n == 0);
    NEED(stamp_blocks.empty() && stamp_pools.empty() && stamp_bytes == 0 && dead_stamps.size() == kBlocks + on);
    NEED(stamp_dying == (on ? kStampMax + kStampBlock : 0) && dead_stamps.front().value == 7001 && dead_stamps.front().counted == on);
    NEED(dead_stamps.back().value == (on ? 6990u : 7001u));
    consistent(kStampMax + kStampBlock);
    stamp_block_make(b, b.lo);   // (on: no room until they are destroyed, and nothing more let go while it is coming)
    NEED(stamp_blocks.count(key_of(b.lo)) == (on ? 0u : 1u) && st_lf_reclaimed == 0);
    done_with(7001);
    NEED(dead_stamps.empty() && stamp_dying == 0 && buffers_destroyed == kBlocks + on);
    stamp_block_make(b, b.lo);
    NEED(stamp_blocks.count(key_of(b.lo)) == 1);
    consistent();
    imported[b.lo] = b;   // (a live pool's blocks stay, and its blocks let go stay let go)
    stamp_let_go[b.lo][key_of(b.lo + kStampBlock)] = kept(b.shadow, 7001), stamp_let_go_n = 1;
    stamps_drop_unused();
    NEED(stamp_let_go.size() == 1 && stamp_let_go_n == 1);
    NEED(stamp_blocks.count(key_of(b.lo)) == 1 && dead_stamps.empty());
    // (8) a held present's recording goes back to its older value (memory_recording_value) after parts replayed past it,
    // which may stamp a block: the blocks let go then (idle, or a pool's death) wait for the newest recording begun
    reset();
    fill(a, 8000);
    memory_recording_value(8000 + kStampIdle + 3, 0);   // (the parts past the held present)
    memory_recording_value(8000 + kStampIdle, 0);       // (the held present's own)
    NEED(mem_rec_value == 8000 + kStampIdle && mem_rec_high == 8000 + kStampIdle + 3);
    stamp_block_make(b, b.lo);
    if (on) {
        NEED(st_lf_reclaimed == (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);   // (a batch: the rest stay)
        for (const auto& [key, lg] : stamp_let_go.at(a.lo)) NEED(lg.at == 8000 + kStampIdle + 3);
        const auto k1 = stamp_let_go.at(a.lo).begin(), k2 = std::next(k1);
        const uint64_t k = k1->first;
        const VkBuffer kb = k1->second.b.buf, kkb = k2->second.b.buf;
        // (one made again before the parts past the held present are done: as it was, in its kept buffer, which they may
        // stamp as a block never let go)
        no_alloc = true;
        NEED(stamp_block_make(a, k << kStampShift) && stamp_blocks.at(k).buf == kb && stamp_blocks.at(k).since == 8001);
        NEED(!let_go_of(a, k << kStampShift) && dead_stamps.empty() && buffers_destroyed == 0);
        no_alloc = false;
        // (one dropped with its pool: its kept buffer destroyed once the newest part is done, not the held present)
        stamps_drop_unused();
        const auto kd = std::find_if(dead_stamps.begin(), dead_stamps.end(), [&](const DeadStamp& d) { return d.buf == kkb; });
        NEED(kd != dead_stamps.end() && kd->value == 8000 + kStampIdle + 3 && stamp_let_go.empty());
        done_with(8000 + kStampIdle + 2);
        NEED(!destroyed.count(kkb) && !destroyed.count(kb));
        done_with(8000 + kStampIdle + 3);
        NEED(destroyed.count(kkb) && destroyed.count(kb) && dead_stamps.empty());
        memory_recording_value(8000 + kStampIdle + 9, 0);   // (again: parts past a held present, then its own)
        memory_recording_value(8000 + kStampIdle + 5, 0);
        stamp_block_make(b, b.lo + kStampBlock);   // (made while the recording is the older one: its age the newest)
        NEED(stamp_blocks.count(key_of(b.lo + kStampBlock)) == 1 && stamp_blocks.at(key_of(b.lo + kStampBlock)).late == 8000 + kStampIdle + 9);
        consistent();
    } else {
        NEED(st_lf_reclaimed == 0 && dead_stamps.empty());
    }
    reset();
    fill(a, 8000);
    memory_recording_value(8005, 0), memory_recording_value(8001, 0);
    stamps_drop_unused();   // (a pool's death there: on, by the newest too; off, by mem_rec_value, as before)
    NEED(dead_stamps.size() == kBlocks && dead_stamps.front().value == (on ? 8005u : 8001u));
    // (9) a write-back stamping a block (stamp_address with use: memory_end_submission's call) dates it, by the newest
    // recording begun, as a late page found in it: a capture taken before that write-back is done may merge from its
    // stamps at its take. A lookup without the use, or the switch at 0, leaves its age alone
    reset();
    fill(a, 100);
    memory_recording_value(100 + kStampIdle - 1, 0), memory_recording_value(100 + kStampIdle - 2, 0);   // (a held present's: older)
    NEED(stamp_address(a, a.lo) != 0 && stamp_blocks.at(key_of(a.lo)).late == 100);
    NEED(stamp_address(a, a.lo, true) == stamp_blocks.at(key_of(a.lo)).address);
    NEED(stamp_blocks.at(key_of(a.lo)).late == (on ? 100 + kStampIdle - 1 : 100));
    NEED(stamp_address(b, b.lo, true) == 0 && stamp_blocks.at(key_of(a.lo + kStampBlock)).late == 100);   // (no block of b's)
    mem_rec_value = 100 + 2 * kStampIdle - 2;   // (idle by then: every block but the one stamped at the newest recording)
    stamp_block_make(b, b.lo);
    if (on) {
        NEED(st_lf_reclaimed == (int64_t)kStampBatch && stamp_blocks.size() == kBlocks - kStampBatch + 1 && stamp_blocks.count(key_of(a.lo)));
        NEED(stamp_blocks.count(key_of(b.lo)));   // (made at once: the buffers let go kept out of the budget)
        consistent();
    } else {
        NEED(st_lf_reclaimed == 0 && stamp_blocks.size() == kBlocks);
    }
    // (5) what it costs (printed, not checked): a look over a full budget with none idle; a refusal before the next look;
    // the worst look, every block idle and each read by one of 2000 fixes not recorded yet (one a recording, none let go)
    if (on) {
        using clk = std::chrono::steady_clock;
        reset();
        fill(a, 10);
        for (uint32_t i = 0; i < 2000; i++) late_pages[i].stamp_key = key_of(a.lo) + i % kBlocks;
        mem_rec_value = 20;
        stamp_block_make(b, b.lo);
        NEED(stamp_reclaim_next == 10 + kStampIdle);
        const auto t0 = clk::now();
        for (int i = 0; i < 1000; i++) stamp_reclaim_next = 0, stamp_block_make(b, b.lo);
        const auto t1 = clk::now();
        for (int i = 0; i < 100000; i++) stamp_block_make(b, b.lo + (uint64_t)(i % 256) * kStampBlock);
        const auto t2 = clk::now();
        mem_rec_value = 10 + kStampIdle;
        for (int i = 0; i < 1000; i++, mem_rec_value++) stamp_block_make(b, b.lo);
        const auto t3 = clk::now();
        NEED(!stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0 && stamp_short_value == mem_rec_value - 1);
        std::printf("a look over %llu blocks, none idle: %.2f us; a refusal before the next look: %.1f ns; every block idle and "
                    "read by a fix not recorded (2000 late pages): %.2f us a look\n", (unsigned long long)kBlocks,
                    std::chrono::duration<double, std::micro>(t1 - t0).count() / 1000,
                    std::chrono::duration<double, std::nano>(t2 - t1).count() / 100000,
                    std::chrono::duration<double, std::micro>(t3 - t2).count() / 1000);
    }
    // (10) a block last used after the GPU's progress at the newest capture taken (stamp_taken_done) is kept, however idle:
    // a capture not taken yet may merge from its stamps. Looked at again in the next recording, let go once one is taken
    reset();
    fill(a, 100);
    stamp_taken_done = 99;   // (the newest capture taken was made with 99 done: one made since may read the blocks)
    mem_rec_value = 100 + kStampIdle;
    stamp_block_make(b, b.lo);
    if (on) {
        NEED(st_lf_reclaimed == 0 && !stamp_blocks.count(key_of(b.lo)) && stamp_reclaim_next == mem_rec_value + 1);
        stamp_taken_done = 100, mem_rec_value++;   // (a capture made with 100 done taken)
        stamp_block_make(b, b.lo);
        NEED(st_lf_reclaimed == (int64_t)kStampBatch);
        consistent();
    } else {
        NEED(st_lf_reclaimed == 0);
    }
    // (11) the oldest idle blocks first, kStampBatch at a look; the rest stay idle, looked at again in the next recording,
    // and let go at the next full budget's look once the room of the first batch is taken
    if (on) {
        reset();
        fill(a, 100);
        mem_rec_value = 100 + 2 * kStampIdle;   // (every block found late now but the first 40, last used at 100 + i)
        for (uint64_t g = a.lo + 40 * kStampBlock; g < a.hi; g += kStampBlock) found_late(key_of(g));
        for (uint64_t i = 0; i < 40; i++) stamp_blocks.at(key_of(a.lo + i * kStampBlock)).late = 100 + (39 - i);
        mem_rec_value = 100 + 39 + kStampIdle;   // (all 40 idle)
        stamp_block_make(b, b.lo);
        NEED(st_lf_reclaimed == (int64_t)kStampBatch && st_lf_batch_max == (int64_t)kStampBatch);
        for (uint64_t i = 0; i < 40; i++)   // (the oldest 16: the last 16 of the 40)
            NEED(stamp_blocks.count(key_of(a.lo + i * kStampBlock)) == (i < 40 - kStampBatch ? 1u : 0u));
        NEED(stamp_reclaim_next == mem_rec_value + 1);   // (more idle: looked at again in the next recording)
        consistent();
        done_with(mem_rec_value);
        for (uint64_t i = 0; i < kStampBatch; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (their room)
        NEED(stamp_bytes == kStampMax && st_lf_reclaimed == (int64_t)kStampBatch);
        stamp_block_make(b, b.lo + kStampBatch * kStampBlock);   // (full: the next 16 oldest)
        NEED(st_lf_reclaimed == 2 * (int64_t)kStampBatch);
        for (uint64_t i = 0; i < 40 - kStampBatch; i++)
            NEED(stamp_blocks.count(key_of(a.lo + i * kStampBlock)) == (i < 40 - 2 * kStampBatch ? 1u : 0u));
        consistent();
    }
    // (12) a diff write-back of a page whose block was let go (memory_end_submission's stamp, write_back here): the block
    // made again before it as it was (its kept buffer, address, since and pages' since: no new one, none could be made
    // here; no fill: not in stamp_unfilled), at once, before the recording it went in is done, at the full budget and
    // past it, no idle block let go for it; the blocks past the budget let go at the next looks a batch at a time (none
    // while too few are idle for room). Not for another shadow: dropped, as a block never made, its buffer destroyed once
    // the recording it went in is done. Its 64 KB kept from another pool's block meanwhile. A block never let go: nothing
    if (on) {
        reset();
        fill(a, 100);
        stamp_blocks.at(key_of(a.lo)).late = 150;                         // (stamped at 150)
        stamp_blocks.at(key_of(a.lo + 3 * kStampBlock)).page_since[3] = 170;   // (a page read from 170)
        mem_rec_value = 200 + kStampIdle;
        for (uint64_t g = a.lo + 4 * kStampBlock; g < a.hi; g += kStampBlock) found_late(key_of(g));
        mem_rec_value = 200 + 2 * kStampIdle - 1;   // (a.lo's four first blocks idle, the rest not)
        const uint64_t let_go = mem_rec_value;
        VkBuffer held[4];
        for (int i = 0; i < 4; i++) held[i] = stamp_blocks.at(key_of(a.lo + i * kStampBlock)).buf;
        stamp_block_make(b, b.lo);
        NEED(st_lf_reclaimed == 4 && let_go_of(a, a.lo)->b.late == 150 && let_go_of(a, a.lo + 3 * kStampBlock)->b.page_since[3] == 170);
        NEED(let_go_of(a, a.lo + 2 * kStampBlock)->b.since == 101 && let_go_of(a, a.lo)->b.buf == held[0] && let_go_of(a, a.lo)->at == let_go);
        NEED(stamp_blocks.count(key_of(b.lo)) && stamp_dying == 0 && dead_stamps.empty());   // (made at once: kept out of the budget)
        NEED(write_back(b, b.lo) == 0 && st_lf_back == 0);   // (b: never let go, its block not filled yet)
        for (uint64_t i = 1; i < 4; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (the full budget: none idle to let go)
        NEED(stamp_bytes == kStampMax && st_lf_reclaimed == 4 && stamp_unfilled.size() == 4);
        mem_rec_value++;
        no_alloc = true;   // (from here no new buffer: the ones let go come back in their kept ones)
        const uint64_t st3 = write_back(a, a.lo + 3 * kStampBlock + 0x40);   // (the recording it went in not done: at once)
        NEED(st3 && !let_go_of(a, a.lo + 3 * kStampBlock) && st_lf_back == 1 && st_lf_back_refused == 0);
        const StampBlock& b3 = stamp_blocks.at(key_of(a.lo + 3 * kStampBlock));
        NEED(st3 == b3.address + 0x40 && b3.buf == held[3] && b3.since == 101 && b3.page_since[3] == 170 && b3.late == mem_rec_value);
        NEED(stamp_unfilled.size() == 4 && !unfilled(key_of(a.lo + 3 * kStampBlock)) && buffers_made == kBlocks + 4);
        NEED(dead_stamps.empty() && stamp_bytes == kStampMax + kStampBlock && st_lf_reclaimed == 4);
        consistent(2 * kStampMax);
        Pool o{a.lo + 2 * kStampBlock + 0x800, a.lo + 3 * kStampBlock, 0x53};   // (another pool over its 64 KB: kept from it,
        no_alloc = false;                                                       // with a new buffer to be had)
        NEED(!stamp_block_make(o, o.lo) && !stamp_blocks.count(key_of(o.lo)) && buffers_made == kBlocks + 4);
        no_alloc = true;
        const uint64_t st = write_back(a, a.lo + 0x1234);   // (comes back: in its kept buffer, past the budget)
        NEED(st && stamp_blocks.count(key_of(a.lo)));
        const StampBlock& nb = stamp_blocks.at(key_of(a.lo));
        NEED(st == nb.address + 0x1234 && nb.since == 101 && nb.pool == a.lo && nb.shadow == a.shadow && nb.buf == held[0]);
        NEED(!unfilled(key_of(a.lo)) && st_lf_back == 2 && !let_go_of(a, a.lo) && stamp_let_go_n == 2);
        NEED(write_back(a, a.lo + 8) == nb.address + 8 && st_lf_back == 2);   // (made: stamped as any block from now on)
        consistent(2 * kStampMax);
        a.shadow = 0x99;   // (its pool's shadow made again since: its stamps not this one's, dropped)
        NEED(write_back(a, a.lo + kStampBlock) == 0 && st_lf_back_refused == 1 && !let_go_of(a, a.lo + kStampBlock));
        NEED(dead_stamps.size() == 1 && dead_stamps[0].buf == held[1] && dead_stamps[0].value == let_go && stamp_dying == kStampBlock);
        done_with(let_go - 1);
        NEED(!destroyed.count(held[1]));   // (the recording it went in not done: the buffer may be in use)
        done_with(let_go);
        NEED(destroyed.count(held[1]) && dead_stamps.empty() && stamp_dying == 0);
        a.shadow = 0x51;
        NEED(write_back(a, a.lo + 2 * kStampBlock) != 0 && stamp_blocks.at(key_of(o.lo)).pool == a.lo);   // (its own, back)
        NEED(stamp_blocks.at(key_of(o.lo)).since == 101 && stamp_blocks.at(key_of(o.lo)).buf == held[2]);
        NEED(st_lf_back == 3 && st_lf_back_refused == 1 && stamp_let_go.empty() && buffers_made == kBlocks + 4);
        NEED(stamp_bytes == kStampMax + 3 * kStampBlock && stamp_unfilled.size() == 4);
        no_alloc = false;
        consistent(2 * kStampMax);
        // (the room kept for blocks let go to come back taken (the blocks, the ones let go not destroyed yet and the ones
        // let go before, within twice the budget): a late page's own block at the budget lets none of the idle ones go,
        // they stay as on main; and the ones let go before all come back past the budget, none refused)
        reset();
        fill(a, 100);
        mem_rec_value = 100 + kStampIdle;
        for (int i = 0; i < 3; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (16 let go at the first, kept: room at once)
        NEED(st_lf_reclaimed == (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);
        done_with(mem_rec_value);
        for (uint64_t i = 0; i < kStampBatch; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (b's take their room)
        Pool c{0x5800000000ull, 0x5800000000ull + kStampMax, 0x54};   // (let go before: with a's, the room all kept)
        for (uint64_t i = kStampBatch; i < kBlocks; i++) stamp_let_go[c.lo][key_of(c.lo + i * kStampBlock)] = kept(c.shadow, 50);
        stamp_let_go_n = kBlocks;
        consistent(2 * kStampMax);
        mem_rec_value++;   // (a's idle: kept)
        NEED(!stamp_block_make(b, b.lo + kStampBatch * kStampBlock) && st_lf_reclaimed == (int64_t)kStampBatch);
        NEED(stamp_short_value == mem_rec_value && stamp_bytes == kStampMax);
        no_alloc = true;   // (each in its kept buffer)
        uint64_t made = 0;
        for (uint64_t i = kStampBatch; i < kBlocks; i++) made += write_back(c, c.lo + i * kStampBlock) != 0;
        const auto a_let_go = stamp_let_go.at(a.lo);
        for (const auto& [key, lg] : a_let_go) made += write_back(a, key << kStampShift) != 0;
        NEED(made == kBlocks && st_lf_back == (int64_t)kBlocks && st_lf_back_refused == 0 && stamp_bytes == 2 * kStampMax);
        NEED(stamp_let_go.empty() && stamp_let_go_n == 0);
        no_alloc = false;
        consistent(2 * kStampMax);
        mem_rec_value += kStampIdle;   // (all idle: the excess past the budget let go a batch a look, kept; none made)
        NEED(!stamp_block_make(b, b.hi - kStampBlock) && st_lf_reclaimed == 2 * (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);
        NEED(stamp_bytes == 2 * kStampMax - kStampBatch * kStampBlock);
        consistent(2 * kStampMax);
        // (room kept for two more to come back: two let go, not a batch)
        reset();
        fill(a, 100);
        for (uint64_t i = 2; i < kBlocks; i++) stamp_let_go[c.lo][key_of(c.lo + i * kStampBlock)] = kept(c.shadow, 50);
        stamp_let_go_n = kBlocks - 2;
        mem_rec_value = 100 + kStampIdle;
        stamp_block_make(b, b.lo);
        NEED(st_lf_reclaimed == 2 && stamp_let_go_n == kBlocks && stamp_blocks.count(key_of(b.lo)));
        consistent(2 * kStampMax);
    }
    // (13) a block made by a late page's own block or ahead after it was let go: as it was, in its kept buffer with its
    // stamps (no fill: not in stamp_unfilled; no write-back of its pages went unstamped since it went). For another shadow
    // of its pool: the kept buffer as a new block, filled by late_fix_emit
    if (on) {
        reset();
        Pool s{0x6000000000ull, 0x6000000000ull + (4ull << 20), 0x61};
        stamp_let_go[s.lo][key_of(s.lo)] = kept(s.shadow, 333), stamp_let_go[s.lo][key_of(s.lo + kStampBlock)] = kept(0x62, 444);
        stamp_let_go[s.lo][key_of(s.lo)].b.page_since[2] = 350, stamp_let_go[s.lo][key_of(s.lo + kStampBlock)].b.page_since[1] = 460;
        const VkBuffer kb0 = stamp_let_go[s.lo][key_of(s.lo)].b.buf, kb1 = stamp_let_go[s.lo][key_of(s.lo + kStampBlock)].b.buf;
        stamp_let_go_n = 2;
        mem_rec_value = 500;
        stamp_blocks_around(s, s.lo);   // (made ahead: the first as it was, the second an earlier shadow's)
        const StampBlock &s0 = stamp_blocks.at(key_of(s.lo)), &s1 = stamp_blocks.at(key_of(s.lo + kStampBlock));
        NEED(s0.since == 333 && s0.page_since[2] == 350 && s0.buf == kb0 && s0.address == (uint64_t)kb0 << 32 && !unfilled(key_of(s.lo)));
        NEED(s1.since == 0 && s1.page_since[1] == 0 && s1.buf == kb1 && s1.shadow == s.shadow && unfilled(key_of(s.lo + kStampBlock)));
        NEED(s0.late == 500 && s0.pool == s.lo && s1.pool == s.lo && stamp_address(s, s.lo) == s0.address);
        NEED(stamp_let_go.empty() && stamp_let_go_n == 0 && stamp_unfilled.size() == 63 && buffers_made == 2 + 62);
        consistent();
    }
    std::puts(on ? "ok (on)" : "ok (RX_VK_LATE_STAMPS_RECLAIM=0)");
    return 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("the stamp blocks at their budget, the reclaim on and off") {
    ScopedEnv c_RX_VK_LATE_STAMPS_RECLAIM("RX_VK_LATE_STAMPS_RECLAIM", nullptr);
    ScopedEnv c_RX_VK_LATE_STAMPS_AHEAD("RX_VK_LATE_STAMPS_AHEAD", nullptr);
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"on", {}},
        {"off", {{"RX_VK_LATE_STAMPS_RECLAIM", "0"}}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
LS_SELF_MAIN(run_case)
