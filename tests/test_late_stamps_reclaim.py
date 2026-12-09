"""The late pages' fix's stamp blocks at their budget (gpu/vk/vk_memory.cpp, RX_VK_LATE_STAMPS_RECLAIM): only a pool's death
let a block go, so the 64 MB filled within an area or two (with the blocks made ahead) and stayed full, and every late page
in a block not made by then made its capture wait, for the rest of the session. With the switch, at the budget the oldest
blocks no capture found a late page in for kStampIdle recordings, and that no fix not done yet reads, are let go by value
(as stamps_drop_unused lets them go), kStampBatch at a look, for a late page's own block; the blocks made ahead fill it as
before and let none go. A block let go is kept as it was, its buffer out of the budget (kStampMax of them at most: the
stamps' buffers within twice the budget) with its stamps in it (stamp_let_go), and comes back so at its pages' next diff
write-back (stamp_come_back), at once, with no fill and no new buffer, past the budget if need be.

The stamps' declarations, stamp_room, stamp_block_make, stamp_blocks_around, late_stamps_ahead_on, stamp_blocks_reclaim and
stamp_come_back (with LatePage and late_pages) are taken from the source as they are and run with stand-ins for the buffers:
  - filled to the budget, the next block is refused while no block is idle for kStampIdle recordings (made, or a late page
    found in it since);
  - once some are idle they are let go by value (the newest recording begun), their buffers kept out of the budget, and
    the new block is made at once from a buffer of its own and starts as any block (since 0, in stamp_unfilled, no stamp
    address: its first capture waits); kept as they were (buffer, address, since, pages' since); a key let go made
    again at once as it was, in its kept buffer, no new one, no fill, before the recording it went in is done; one let
    go with no stamps (never filled) destroyed instead, counted in the budget until stamps_reap destroys it once its
    recording is done (the new block waits for that); every buffer made is a block's, kept for one let go or to
    destroy, once;
  - too few idle to make room within the budget: none let go; and none while the room of blocks let go before is
    coming;
  - (11) the oldest idle ones first, kStampBatch at a look; the rest stay, looked at again in the next recording;
  - no look again before a block can be idle (stamp_reclaim_next), and one each recording while an idle block is kept for
    a fix;
  - a block a late page's fix reads before it is done (not recorded, or recorded and not done) is never let go;
  - the blocks made ahead fill the budget as before (stamp_block_make's StampMake::ahead) and never look, idle blocks or
    not, while a late page's own block at the full budget, in the same recording, does (an idle block a capture could
    still merge from is not let go for a block made ahead, nor before the budget is full);
  - a pool's death (stamps_drop_unused) lets its blocks go by value, counted in the budget until destroyed as the idle
    ones (off: given back at once, as before), and drops its blocks let go; a live pool's blocks stay;
  - a held present's recording, older than the parts replayed past it (memory_recording_value, cut too): the blocks
    let go then, if destroyed, wait for the newest recording begun (a pool's death's too, with the switch; off: as
    before); made again before then, as they were, in their kept buffers;
  - a write-back stamping a block (stamp_address's use, memory_end_submission's call) dates it as a late page found in it,
    by the newest recording begun: not idle for kStampIdle recordings from then (a capture taken before that write-back
    is done may merge from its stamps); a lookup without the use, or the switch at 0, leaves its age alone;
  - a block last used after the GPU's progress at the newest capture taken (stamp_taken_done, late_fix_build's) is kept
    however idle, looked at again in the next recording;
  - (12) a diff write-back of a page whose block was let go (memory_end_submission's lines, write_back here): the block
    made again before it as it was (its kept buffer, address, since and pages' since: no new buffer, the stand-in makes
    none; no fill, not in stamp_unfilled), before the recording it went in is done, at the full budget and past it, no
    idle block let go for it; not for another shadow (dropped, its buffer destroyed once that recording is done); every
    buffer destroyed once, none in use; its 64 KB kept from another pool's block meanwhile; none let go while kStampMax
    of buffers are kept for blocks to come back: they stay, as on main, and the ones let go before all come back, none
    refused; past the budget, the excess let go a batch a look, kept; with room kept for fewer than a batch, only that
    many let go;
  - (13) a block made ahead or as a late page's own after it was let go: as it was, in its kept buffer (no fill); for
    another shadow of its pool, the kept buffer as a new block (since 0, in stamp_unfilled: filled by late_fix_emit);
  - RX_VK_LATE_STAMPS_RECLAIM=0: nothing let go, the blocks ahead fill the budget, the block after is refused (as before).
Then broken copies of the same source that must fail (BROKEN below, each named for what it breaks). A timing of the looks
is printed, not checked.

late_fix_build, late_fix_pipe_ready, late_fix_emit and memory_end_submission are read as text: each late page's block is
marked in use before any block is made, the switch's line is logged with the fix's own at the start, the summary line
counts the blocks let go, the batches, the ones come back and refused, the ones kept and their buffers past the budget,
and the bytes to destroy, not destroyed yet; a block let go whose shadow is freed is dropped with its buffer destroyed;
and the diff write-back makes a block let go come back with its stamp, no fill. The end to end cases (a late page at
the budget, a capture's bytes with a block come back, through late_fix_build) are tests/test_late_fix_build.py's (aa)
to (ai).

The fixture is compiled as tests/test_late_by_part.py compiles its own (cl and clang-cl with MSVC's options), with the
CRT's deprecation warnings off on Windows.

python -I -B tests/test_late_stamps_reclaim.py [--cxx g++] [--no-broken]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include "gpu/vk/compat/longshot_env.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>
#define CHECK(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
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
    CHECK(size == 1ull << 16);
    if (no_alloc) return false;
    buffer = (VkBuffer)(0x1000 + buffers_made++);
    allocation = &one_alloc;
    return true;
}
uint64_t vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info) { return (uint64_t)info->buffer << 32; }
uint64_t buffers_destroyed = 0;
std::set<VkBuffer> destroyed;   // (each buffer destroyed once, none in use: consistent)
void destroy_buffer(VkBuffer buf, VmaAllocation) { CHECK(destroyed.insert(buf).second); buffers_destroyed++; }
void logf(const char*, ...) {}
struct Pool { uint64_t lo = 0, hi = 0; VkBuffer shadow = VK_NULL_HANDLE; };   // (vk_memory.cpp's, the fields read here)
std::map<uint64_t, Pool> imported;   // (the pools alive: stamps_drop_unused's)
uint64_t mem_rec_value = 0, mem_completed = 0, mem_rec_high = 0;
@MRV@
@DECLS@
@HEAD@
@DROP@
@MAKE@
@AHEAD_ON@
@AROUND@
@LATE@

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
    CHECK(create_device_buffer(kStampBlock, 0, lg.b.buf, lg.b.alloc));
    lg.b.address = (uint64_t)lg.b.buf << 32;
    return lg;
}
void consistent(uint64_t max = kStampMax) {   // (the budget's count and the pools' counts are the blocks'; the buffers to
                                             // destroy counted until they are; past the budget only by blocks come back)
    CHECK(stamp_bytes == stamp_blocks.size() * kStampBlock && stamp_bytes + stamp_dying <= max);
    size_t n = 0;
    std::set<uint64_t> held;   // (a key let go: one pool's, no block made there meanwhile)
    std::set<VkBuffer> bufs;   // (every buffer made and not destroyed: a block's, kept for one let go, or to destroy, once)
    for (const auto& [key, b] : stamp_blocks) CHECK(bufs.insert(b.buf).second);
    for (const auto& [lo, keys] : stamp_let_go) {
        CHECK(!keys.empty());
        n += keys.size();
        for (const auto& [key, lg] : keys) CHECK(!stamp_blocks.count(key) && held.insert(key).second && bufs.insert(lg.b.buf).second);
    }
    for (const DeadStamp& d : dead_stamps) CHECK(bufs.insert(d.buf).second);
    CHECK(bufs.size() == buffers_made - buffers_destroyed);
    for (const VkBuffer x : bufs) CHECK(!destroyed.count(x));
    CHECK(n == stamp_let_go_n && n <= kBlocks);   // (kStampMax of buffers kept at most: the stamps' within twice the budget)
    CHECK(stamp_bytes + stamp_dying + n * kStampBlock <= 2 * kStampMax);
    uint64_t dying = 0;
    for (const DeadStamp& d : dead_stamps) dying += d.counted ? kStampBlock : 0;
    CHECK(dying == stamp_dying);
    std::unordered_map<uint64_t, int> pools;
    for (const auto& [key, b] : stamp_blocks) pools[b.pool]++;
    CHECK(pools.size() == stamp_pools.size());
    for (const auto& [lo, n] : pools) CHECK(stamp_pools.count(lo) && stamp_pools.at(lo) == n);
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

int main() {
    const bool on = late_stamps_reclaim_on();
    CHECK(on == !std::getenv("RX_VK_LATE_STAMPS_RECLAIM"));
    CHECK(kStampIdle == 1024 && kBlocks == 1024);
    Pool a{0x4000000000ull, 0x4000000000ull + kStampMax, 0x51};   // (64 MB: every block of it fills the budget)
    Pool b{0x5000000000ull, 0x5000000000ull + (16ull << 20), 0x52};
    // (1) filled to the budget: the next block refused while none is idle for kStampIdle recordings
    reset();
    fill(a, 5000);
    CHECK(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax && stamp_pools.at(a.lo) == (int)kBlocks);
    consistent();
    mem_rec_value = 5001;
    stamp_block_make(b, b.lo);
    CHECK(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0);
    CHECK(stamp_reclaim_next == (on ? 5000 + kStampIdle : 0));   // (no look again before a block can be idle)
    mem_rec_value = 5500;   // (late pages found in every block but the first three of a)
    for (uint64_t g = a.lo + 3 * kStampBlock; g < a.hi; g += kStampBlock) found_late(key_of(g));
    mem_rec_value = 5000 + kStampIdle - 1;
    stamp_block_make(b, b.lo);
    CHECK(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0);   // (made 1023 recordings ago)
    CHECK(stamp_blocks.size() == kBlocks);
    // (2) once idle, the three let go by value, their buffers kept out of the budget, and the new block made at once, from
    // a buffer of its own, starting as any block
    mem_rec_value = 5000 + kStampIdle;
    const VkBuffer old[3] = {stamp_blocks.at(key_of(a.lo)).buf, stamp_blocks.at(key_of(a.lo + kStampBlock)).buf,
                             stamp_blocks.at(key_of(a.lo + 2 * kStampBlock)).buf};
    stamp_block_make(b, b.lo);
    if (!on) {   // (as before: nothing let go, the block refused, its late page's captures wait)
        CHECK(!stamp_blocks.count(key_of(b.lo)) && dead_stamps.empty() && st_lf_reclaimed == 0 && stamp_unfilled.empty());
        CHECK(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax);
    } else {
        const uint64_t let_go = mem_rec_value;
        CHECK(st_lf_reclaimed == 3 && dead_stamps.empty() && stamp_dying == 0);
        for (int i = 0; i < 3; i++) CHECK(!stamp_blocks.count(key_of(a.lo + i * kStampBlock)));
        for (int i = 0; i < 3; i++) {   // (as they were: made at 5000, read from 5001; a buffer destroyed, if it goes, once
                                        // the newest recording begun is done: a write-back recorded before may stamp it)
            const StampLetGo* lg = let_go_of(a, a.lo + i * kStampBlock);
            CHECK(lg && lg->b.shadow == a.shadow && lg->b.since == 5001 && lg->b.buf == old[i] && lg->at == let_go);
            CHECK(lg->b.address == (uint64_t)old[i] << 32 && lg->b.late == 5000);
        }
        CHECK(stamp_let_go.size() == 1 && stamp_let_go_n == 3);
        CHECK(stamp_blocks.count(key_of(a.lo + 3 * kStampBlock)));
        const StampBlock& nb = stamp_blocks.at(key_of(b.lo));
        CHECK(nb.since == 0 && nb.late == mem_rec_value && nb.pool == b.lo && nb.shadow == b.shadow);
        CHECK(nb.buf != old[0] && nb.buf != old[1] && nb.buf != old[2] && buffers_made == kBlocks + 1);
        CHECK(stamp_unfilled.size() == 1 && stamp_unfilled[0] == key_of(b.lo));
        CHECK(stamp_address(b, b.lo) == 0);   // (not filled: no write-back stamps it and no fix reads it before late_fix_emit)
        CHECK(stamp_pools.at(a.lo) == (int)kBlocks - 3 && stamp_pools.at(b.lo) == 1 && stamps_in(b));
        CHECK(stamp_bytes == kStampMax - 2 * kStampBlock);
        consistent();
        stamp_block_make(b, b.lo + kStampBlock), stamp_block_make(b, b.lo + 2 * kStampBlock);   // (two more fit)
        CHECK(stamp_blocks.size() == kBlocks && stamp_bytes == kStampMax && buffers_destroyed == 0);
        stamp_block_make(b, b.lo + 3 * kStampBlock);   // (none idle now: refused, no look before 5500's blocks can be idle)
        CHECK(!stamp_blocks.count(key_of(b.lo + 3 * kStampBlock)) && stamp_reclaim_next == 5500 + kStampIdle && st_lf_reclaimed == 3);
        consistent();
        // (a key let go made again by a late page's own block: at once, before the recording it went in is done, as it
        // was: its kept buffer and stamps, no new buffer and no room, past the budget; no fill: not in stamp_unfilled)
        no_alloc = true;
        CHECK(stamp_block_make(a, a.lo) && st_lf_reclaimed == 3);
        no_alloc = false;
        const StampBlock& back = stamp_blocks.at(key_of(a.lo));
        CHECK(back.since == 5001 && back.pool == a.lo && back.buf == old[0] && back.address == (uint64_t)old[0] << 32);
        CHECK(back.late == let_go && !let_go_of(a, a.lo) && stamp_let_go_n == 2 && stamp_bytes == kStampMax + kStampBlock);
        CHECK(!unfilled(key_of(a.lo)) && stamp_unfilled.size() == 3 && buffers_made == kBlocks + 3 && buffers_destroyed == 0);
        CHECK(stamp_address(a, a.lo + 0x40) == back.address + 0x40 && dead_stamps.empty());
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
        CHECK(stamp_blocks.count(k0) && stamp_blocks.count(k1) && !stamp_blocks.count(k2) && !stamp_blocks.count(k3));
        CHECK(st_lf_reclaimed == 2 && stamp_blocks.count(key_of(b.lo)) && stamp_dying == 0 && stamp_let_go_n == 2);
        CHECK(stamp_reclaim_next == V + 1);   // (a block kept for its fix: looked at again in the next recording)
        mem_rec_value++;
        stamp_block_make(b, b.lo + kStampBlock);   // (the room of k2 and k3: full again)
        CHECK(stamp_blocks.count(key_of(b.lo + kStampBlock)) && stamp_blocks.size() == kBlocks && st_lf_reclaimed == 2);
        stamp_block_make(b, b.lo + 2 * kStampBlock);   // (k0's and k1's fixes not done: none let go, refused)
        CHECK(!stamp_blocks.count(key_of(b.lo + 2 * kStampBlock)) && st_lf_reclaimed == 2 && stamp_blocks.count(k1));
        done_with(V);   // (the recording that let them go done, and with it the recorded fix)
        mem_rec_value++;   // (the next recording: a look again)
        stamp_block_make(b, b.lo + 2 * kStampBlock);   // (k1's fix done: let go; k0's not recorded: kept)
        CHECK(stamp_blocks.count(k0) && !stamp_blocks.count(k1) && stamp_blocks.count(key_of(b.lo + 2 * kStampBlock)));
        CHECK(st_lf_reclaimed == 3 && stamp_blocks.size() == kBlocks);
        mem_rec_value++;
        stamp_block_make(b, b.lo + 3 * kStampBlock);   // (k0's fix still not recorded: nothing else idle, refused)
        CHECK(stamp_blocks.count(k0) && !stamp_blocks.count(key_of(b.lo + 3 * kStampBlock)) && st_lf_reclaimed == 3);
        consistent();
    } else {
        CHECK(stamp_blocks.size() == kBlocks && !stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0);
    }
    // (4) the blocks made ahead fill the budget, as before, and let none go there; a late page's own block at the full
    // budget looks (none idle yet: refused)
    reset();
    mem_rec_value = 50;
    for (int i = 0; i < 5; i++) {   // (5 pools of 16 MB, each made whole ahead: 1280 blocks wanted)
        Pool p{0x6000000000ull + (uint64_t)i * (16ull << 20), 0x6000000000ull + (uint64_t)(i + 1) * (16ull << 20), (VkBuffer)(0x60 + i)};
        stamp_blocks_around(p, p.lo + 0x123000);
    }
    CHECK(stamp_bytes == kStampMax);
    consistent();
    stamp_block_make(b, b.lo);   // (a late page's own block: none idle, refused)
    CHECK(!stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0);
    if (on) {   // (every block idle now: the blocks made ahead let none go, a capture may merge from them)
        mem_rec_value = 50 + kStampIdle;
        Pool c{0x7000000000ull, 0x7000000000ull + (8ull << 20), 0x70};
        stamp_blocks_around(c, c.lo);
        CHECK(!stamps_in(c) && st_lf_reclaimed == 0 && dead_stamps.empty() && stamp_bytes == kStampMax);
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
        CHECK(stamp_bytes == kStampMax / 4 * 3);
        mem_rec_value = 60;
        for (int i = 0; i < 256; i++) stamp_block_make(b, b.lo + (uint64_t)i * kStampBlock);   // (late pages' own: the rest)
        CHECK(stamp_bytes == kStampMax);
        mem_rec_value = 50 + kStampIdle;   // (one block made ahead idle, the rest found late since)
        const uint64_t first = key_of(0x6000000000ull);
        for (const auto& [key, blk] : stamp_blocks)
            if (key != first && blk.late == 50) found_late(key);
        Pool c{0x7000000000ull, 0x7000000000ull + (8ull << 20), 0x70};
        stamp_blocks_around(c, c.lo);   // (made ahead at the full budget: none let go, none made, no look)
        CHECK(stamp_blocks.count(first) && dead_stamps.empty() && st_lf_reclaimed == 0 && !stamps_in(c));
        CHECK(stamp_short_value != mem_rec_value && stamp_reclaim_next <= mem_rec_value);
        stamp_block_make(c, c.lo);   // (a late page's own block at the full budget: the idle block makes room there)
        CHECK(st_lf_reclaimed == 1 && !stamp_blocks.count(first) && stamp_dying == kStampBlock && !stamps_in(c));
        consistent();
        const uint64_t let_go = mem_rec_value;
        mem_rec_value = 60 + kStampIdle;   // (b's blocks idle now too, the one let go not destroyed: none let go, room coming)
        stamp_block_make(c, c.lo);
        CHECK(st_lf_reclaimed == 1 && !stamps_in(c) && stamp_dying == kStampBlock && dead_stamps.size() == 1);
        done_with(let_go);
        stamp_block_make(c, c.lo);
        CHECK(stamps_in(c) && stamp_bytes == kStampMax && stamp_dying == 0 && st_lf_reclaimed == 1);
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
    CHECK(stamp_let_go.empty() && stamp_let_go_n == 0);
    CHECK(stamp_blocks.empty() && stamp_pools.empty() && stamp_bytes == 0 && dead_stamps.size() == kBlocks + on);
    CHECK(stamp_dying == (on ? kStampMax + kStampBlock : 0) && dead_stamps.front().value == 7001 && dead_stamps.front().counted == on);
    CHECK(dead_stamps.back().value == (on ? 6990u : 7001u));
    consistent(kStampMax + kStampBlock);
    stamp_block_make(b, b.lo);   // (on: no room until they are destroyed, and nothing more let go while it is coming)
    CHECK(stamp_blocks.count(key_of(b.lo)) == (on ? 0u : 1u) && st_lf_reclaimed == 0);
    done_with(7001);
    CHECK(dead_stamps.empty() && stamp_dying == 0 && buffers_destroyed == kBlocks + on);
    stamp_block_make(b, b.lo);
    CHECK(stamp_blocks.count(key_of(b.lo)) == 1);
    consistent();
    imported[b.lo] = b;   // (a live pool's blocks stay, and its blocks let go stay let go)
    stamp_let_go[b.lo][key_of(b.lo + kStampBlock)] = kept(b.shadow, 7001), stamp_let_go_n = 1;
    stamps_drop_unused();
    CHECK(stamp_let_go.size() == 1 && stamp_let_go_n == 1);
    CHECK(stamp_blocks.count(key_of(b.lo)) == 1 && dead_stamps.empty());
    // (8) a held present's recording goes back to its older value (memory_recording_value) after parts replayed past it,
    // which may stamp a block: the blocks let go then (idle, or a pool's death) wait for the newest recording begun
    reset();
    fill(a, 8000);
    memory_recording_value(8000 + kStampIdle + 3, 0);   // (the parts past the held present)
    memory_recording_value(8000 + kStampIdle, 0);       // (the held present's own)
    CHECK(mem_rec_value == 8000 + kStampIdle && mem_rec_high == 8000 + kStampIdle + 3);
    stamp_block_make(b, b.lo);
    if (on) {
        CHECK(st_lf_reclaimed == (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);   // (a batch: the rest stay)
        for (const auto& [key, lg] : stamp_let_go.at(a.lo)) CHECK(lg.at == 8000 + kStampIdle + 3);
        const auto k1 = stamp_let_go.at(a.lo).begin(), k2 = std::next(k1);
        const uint64_t k = k1->first;
        const VkBuffer kb = k1->second.b.buf, kkb = k2->second.b.buf;
        // (one made again before the parts past the held present are done: as it was, in its kept buffer, which they may
        // stamp as a block never let go)
        no_alloc = true;
        CHECK(stamp_block_make(a, k << kStampShift) && stamp_blocks.at(k).buf == kb && stamp_blocks.at(k).since == 8001);
        CHECK(!let_go_of(a, k << kStampShift) && dead_stamps.empty() && buffers_destroyed == 0);
        no_alloc = false;
        // (one dropped with its pool: its kept buffer destroyed once the newest part is done, not the held present)
        stamps_drop_unused();
        const auto kd = std::find_if(dead_stamps.begin(), dead_stamps.end(), [&](const DeadStamp& d) { return d.buf == kkb; });
        CHECK(kd != dead_stamps.end() && kd->value == 8000 + kStampIdle + 3 && stamp_let_go.empty());
        done_with(8000 + kStampIdle + 2);
        CHECK(!destroyed.count(kkb) && !destroyed.count(kb));
        done_with(8000 + kStampIdle + 3);
        CHECK(destroyed.count(kkb) && destroyed.count(kb) && dead_stamps.empty());
        memory_recording_value(8000 + kStampIdle + 9, 0);   // (again: parts past a held present, then its own)
        memory_recording_value(8000 + kStampIdle + 5, 0);
        stamp_block_make(b, b.lo + kStampBlock);   // (made while the recording is the older one: its age the newest)
        CHECK(stamp_blocks.count(key_of(b.lo + kStampBlock)) == 1 && stamp_blocks.at(key_of(b.lo + kStampBlock)).late == 8000 + kStampIdle + 9);
        consistent();
    } else {
        CHECK(st_lf_reclaimed == 0 && dead_stamps.empty());
    }
    reset();
    fill(a, 8000);
    memory_recording_value(8005, 0), memory_recording_value(8001, 0);
    stamps_drop_unused();   // (a pool's death there: on, by the newest too; off, by mem_rec_value, as before)
    CHECK(dead_stamps.size() == kBlocks && dead_stamps.front().value == (on ? 8005u : 8001u));
    // (9) a write-back stamping a block (stamp_address with use: memory_end_submission's call) dates it, by the newest
    // recording begun, as a late page found in it: a capture taken before that write-back is done may merge from its
    // stamps at its take. A lookup without the use, or the switch at 0, leaves its age alone
    reset();
    fill(a, 100);
    memory_recording_value(100 + kStampIdle - 1, 0), memory_recording_value(100 + kStampIdle - 2, 0);   // (a held present's: older)
    CHECK(stamp_address(a, a.lo) != 0 && stamp_blocks.at(key_of(a.lo)).late == 100);
    CHECK(stamp_address(a, a.lo, true) == stamp_blocks.at(key_of(a.lo)).address);
    CHECK(stamp_blocks.at(key_of(a.lo)).late == (on ? 100 + kStampIdle - 1 : 100));
    CHECK(stamp_address(b, b.lo, true) == 0 && stamp_blocks.at(key_of(a.lo + kStampBlock)).late == 100);   // (no block of b's)
    mem_rec_value = 100 + 2 * kStampIdle - 2;   // (idle by then: every block but the one stamped at the newest recording)
    stamp_block_make(b, b.lo);
    if (on) {
        CHECK(st_lf_reclaimed == (int64_t)kStampBatch && stamp_blocks.size() == kBlocks - kStampBatch + 1 && stamp_blocks.count(key_of(a.lo)));
        CHECK(stamp_blocks.count(key_of(b.lo)));   // (made at once: the buffers let go kept out of the budget)
        consistent();
    } else {
        CHECK(st_lf_reclaimed == 0 && stamp_blocks.size() == kBlocks);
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
        CHECK(stamp_reclaim_next == 10 + kStampIdle);
        const auto t0 = clk::now();
        for (int i = 0; i < 1000; i++) stamp_reclaim_next = 0, stamp_block_make(b, b.lo);
        const auto t1 = clk::now();
        for (int i = 0; i < 100000; i++) stamp_block_make(b, b.lo + (uint64_t)(i % 256) * kStampBlock);
        const auto t2 = clk::now();
        mem_rec_value = 10 + kStampIdle;
        for (int i = 0; i < 1000; i++, mem_rec_value++) stamp_block_make(b, b.lo);
        const auto t3 = clk::now();
        CHECK(!stamp_blocks.count(key_of(b.lo)) && st_lf_reclaimed == 0 && stamp_short_value == mem_rec_value - 1);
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
        CHECK(st_lf_reclaimed == 0 && !stamp_blocks.count(key_of(b.lo)) && stamp_reclaim_next == mem_rec_value + 1);
        stamp_taken_done = 100, mem_rec_value++;   // (a capture made with 100 done taken)
        stamp_block_make(b, b.lo);
        CHECK(st_lf_reclaimed == (int64_t)kStampBatch);
        consistent();
    } else {
        CHECK(st_lf_reclaimed == 0);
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
        CHECK(st_lf_reclaimed == (int64_t)kStampBatch && st_lf_batch_max == (int64_t)kStampBatch);
        for (uint64_t i = 0; i < 40; i++)   // (the oldest 16: the last 16 of the 40)
            CHECK(stamp_blocks.count(key_of(a.lo + i * kStampBlock)) == (i < 40 - kStampBatch ? 1u : 0u));
        CHECK(stamp_reclaim_next == mem_rec_value + 1);   // (more idle: looked at again in the next recording)
        consistent();
        done_with(mem_rec_value);
        for (uint64_t i = 0; i < kStampBatch; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (their room)
        CHECK(stamp_bytes == kStampMax && st_lf_reclaimed == (int64_t)kStampBatch);
        stamp_block_make(b, b.lo + kStampBatch * kStampBlock);   // (full: the next 16 oldest)
        CHECK(st_lf_reclaimed == 2 * (int64_t)kStampBatch);
        for (uint64_t i = 0; i < 40 - kStampBatch; i++)
            CHECK(stamp_blocks.count(key_of(a.lo + i * kStampBlock)) == (i < 40 - 2 * kStampBatch ? 1u : 0u));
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
        CHECK(st_lf_reclaimed == 4 && let_go_of(a, a.lo)->b.late == 150 && let_go_of(a, a.lo + 3 * kStampBlock)->b.page_since[3] == 170);
        CHECK(let_go_of(a, a.lo + 2 * kStampBlock)->b.since == 101 && let_go_of(a, a.lo)->b.buf == held[0] && let_go_of(a, a.lo)->at == let_go);
        CHECK(stamp_blocks.count(key_of(b.lo)) && stamp_dying == 0 && dead_stamps.empty());   // (made at once: kept out of the budget)
        CHECK(write_back(b, b.lo) == 0 && st_lf_back == 0);   // (b: never let go, its block not filled yet)
        for (uint64_t i = 1; i < 4; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (the full budget: none idle to let go)
        CHECK(stamp_bytes == kStampMax && st_lf_reclaimed == 4 && stamp_unfilled.size() == 4);
        mem_rec_value++;
        no_alloc = true;   // (from here no new buffer: the ones let go come back in their kept ones)
        const uint64_t st3 = write_back(a, a.lo + 3 * kStampBlock + 0x40);   // (the recording it went in not done: at once)
        CHECK(st3 && !let_go_of(a, a.lo + 3 * kStampBlock) && st_lf_back == 1 && st_lf_back_refused == 0);
        const StampBlock& b3 = stamp_blocks.at(key_of(a.lo + 3 * kStampBlock));
        CHECK(st3 == b3.address + 0x40 && b3.buf == held[3] && b3.since == 101 && b3.page_since[3] == 170 && b3.late == mem_rec_value);
        CHECK(stamp_unfilled.size() == 4 && !unfilled(key_of(a.lo + 3 * kStampBlock)) && buffers_made == kBlocks + 4);
        CHECK(dead_stamps.empty() && stamp_bytes == kStampMax + kStampBlock && st_lf_reclaimed == 4);
        consistent(2 * kStampMax);
        Pool o{a.lo + 2 * kStampBlock + 0x800, a.lo + 3 * kStampBlock, 0x53};   // (another pool over its 64 KB: kept from it,
        no_alloc = false;                                                       // with a new buffer to be had)
        CHECK(!stamp_block_make(o, o.lo) && !stamp_blocks.count(key_of(o.lo)) && buffers_made == kBlocks + 4);
        no_alloc = true;
        const uint64_t st = write_back(a, a.lo + 0x1234);   // (comes back: in its kept buffer, past the budget)
        CHECK(st && stamp_blocks.count(key_of(a.lo)));
        const StampBlock& nb = stamp_blocks.at(key_of(a.lo));
        CHECK(st == nb.address + 0x1234 && nb.since == 101 && nb.pool == a.lo && nb.shadow == a.shadow && nb.buf == held[0]);
        CHECK(!unfilled(key_of(a.lo)) && st_lf_back == 2 && !let_go_of(a, a.lo) && stamp_let_go_n == 2);
        CHECK(write_back(a, a.lo + 8) == nb.address + 8 && st_lf_back == 2);   // (made: stamped as any block from now on)
        consistent(2 * kStampMax);
        a.shadow = 0x99;   // (its pool's shadow made again since: its stamps not this one's, dropped)
        CHECK(write_back(a, a.lo + kStampBlock) == 0 && st_lf_back_refused == 1 && !let_go_of(a, a.lo + kStampBlock));
        CHECK(dead_stamps.size() == 1 && dead_stamps[0].buf == held[1] && dead_stamps[0].value == let_go && stamp_dying == kStampBlock);
        done_with(let_go - 1);
        CHECK(!destroyed.count(held[1]));   // (the recording it went in not done: the buffer may be in use)
        done_with(let_go);
        CHECK(destroyed.count(held[1]) && dead_stamps.empty() && stamp_dying == 0);
        a.shadow = 0x51;
        CHECK(write_back(a, a.lo + 2 * kStampBlock) != 0 && stamp_blocks.at(key_of(o.lo)).pool == a.lo);   // (its own, back)
        CHECK(stamp_blocks.at(key_of(o.lo)).since == 101 && stamp_blocks.at(key_of(o.lo)).buf == held[2]);
        CHECK(st_lf_back == 3 && st_lf_back_refused == 1 && stamp_let_go.empty() && buffers_made == kBlocks + 4);
        CHECK(stamp_bytes == kStampMax + 3 * kStampBlock && stamp_unfilled.size() == 4);
        no_alloc = false;
        consistent(2 * kStampMax);
        // (the room kept for blocks let go to come back taken (the blocks, the ones let go not destroyed yet and the ones
        // let go before, within twice the budget): a late page's own block at the budget lets none of the idle ones go,
        // they stay as on main; and the ones let go before all come back past the budget, none refused)
        reset();
        fill(a, 100);
        mem_rec_value = 100 + kStampIdle;
        for (int i = 0; i < 3; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (16 let go at the first, kept: room at once)
        CHECK(st_lf_reclaimed == (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);
        done_with(mem_rec_value);
        for (uint64_t i = 0; i < kStampBatch; i++) stamp_block_make(b, b.lo + i * kStampBlock);   // (b's take their room)
        Pool c{0x5800000000ull, 0x5800000000ull + kStampMax, 0x54};   // (let go before: with a's, the room all kept)
        for (uint64_t i = kStampBatch; i < kBlocks; i++) stamp_let_go[c.lo][key_of(c.lo + i * kStampBlock)] = kept(c.shadow, 50);
        stamp_let_go_n = kBlocks;
        consistent(2 * kStampMax);
        mem_rec_value++;   // (a's idle: kept)
        CHECK(!stamp_block_make(b, b.lo + kStampBatch * kStampBlock) && st_lf_reclaimed == (int64_t)kStampBatch);
        CHECK(stamp_short_value == mem_rec_value && stamp_bytes == kStampMax);
        no_alloc = true;   // (each in its kept buffer)
        uint64_t made = 0;
        for (uint64_t i = kStampBatch; i < kBlocks; i++) made += write_back(c, c.lo + i * kStampBlock) != 0;
        const auto a_let_go = stamp_let_go.at(a.lo);
        for (const auto& [key, lg] : a_let_go) made += write_back(a, key << kStampShift) != 0;
        CHECK(made == kBlocks && st_lf_back == (int64_t)kBlocks && st_lf_back_refused == 0 && stamp_bytes == 2 * kStampMax);
        CHECK(stamp_let_go.empty() && stamp_let_go_n == 0);
        no_alloc = false;
        consistent(2 * kStampMax);
        mem_rec_value += kStampIdle;   // (all idle: the excess past the budget let go a batch a look, kept; none made)
        CHECK(!stamp_block_make(b, b.hi - kStampBlock) && st_lf_reclaimed == 2 * (int64_t)kStampBatch && stamp_let_go_n == kStampBatch);
        CHECK(stamp_bytes == 2 * kStampMax - kStampBatch * kStampBlock);
        consistent(2 * kStampMax);
        // (room kept for two more to come back: two let go, not a batch)
        reset();
        fill(a, 100);
        for (uint64_t i = 2; i < kBlocks; i++) stamp_let_go[c.lo][key_of(c.lo + i * kStampBlock)] = kept(c.shadow, 50);
        stamp_let_go_n = kBlocks - 2;
        mem_rec_value = 100 + kStampIdle;
        stamp_block_make(b, b.lo);
        CHECK(st_lf_reclaimed == 2 && stamp_let_go_n == kBlocks && stamp_blocks.count(key_of(b.lo)));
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
        CHECK(s0.since == 333 && s0.page_since[2] == 350 && s0.buf == kb0 && s0.address == (uint64_t)kb0 << 32 && !unfilled(key_of(s.lo)));
        CHECK(s1.since == 0 && s1.page_since[1] == 0 && s1.buf == kb1 && s1.shadow == s.shadow && unfilled(key_of(s.lo + kStampBlock)));
        CHECK(s0.late == 500 && s0.pool == s.lo && s1.pool == s.lo && stamp_address(s, s.lo) == s0.address);
        CHECK(stamp_let_go.empty() && stamp_let_go_n == 0 && stamp_unfilled.size() == 63 && buffers_made == 2 + 62);
        consistent();
    }
    std::puts(on ? "ok (on)" : "ok (RX_VK_LATE_STAMPS_RECLAIM=0)");
    return 0;
}
'''

# (broken copies: each must fail with the switch on or off)
BROKEN = [
    ("a block come back in a new buffer, its kept one destroyed",
     [("    if (as_was) b = lg->b;\n",
       "    if (as_was) {\n        b = lg->b;\n        stamp_dead(b.buf, b.alloc, lg->at);\n"
       "        if (!create_device_buffer(kStampBlock, 0, b.buf, b.alloc)) return false;\n    }\n")]),
    ("a block come back within the budget only",
     [("    if (as_was) b = lg->b;\n", "    if (lg && !stamp_room(kind)) return false;\n    if (as_was) b = lg->b;\n")]),
    ("a block come back without its since", [("    if (as_was) b = lg->b;\n", "    if (as_was) b = lg->b, b.since = 0;\n")]),
    ("a block come back without its pages' since",
     [("    if (as_was) b = lg->b;\n", "    if (as_was) b = lg->b, std::fill(std::begin(b.page_since), std::end(b.page_since), 0);\n")]),
    ("a block come back as a new one, filled again", [("const bool as_was = lg && lg->b.shadow == p.shadow;", "const bool as_was = false;")]),
    ("a block come back left for late_fix_emit to fill as well",
     [("    if (!as_was) stamp_unfilled.push_back(key);\n", "    stamp_unfilled.push_back(key);\n")]),
    ("another shadow's block made again as it was", [("const bool as_was = lg && lg->b.shadow == p.shadow;", "const bool as_was = lg != nullptr;")]),
    ("another shadow's block made again with an earlier shadow's pages' since",
     [("    else if (lg) b.buf = lg->b.buf, b.alloc = lg->b.alloc;\n",
       "    else if (lg) b.buf = lg->b.buf, b.alloc = lg->b.alloc, std::copy(std::begin(lg->b.page_since), std::end(lg->b.page_since), b.page_since);\n")]),
    ("a block let go kept in the budget, its room not there at once",
     [("kind == StampMake::own && stamp_bytes + kStampBlock > kStampMax && stamp_blocks_reclaim())\n        return stamp_bytes + stamp_dying + kStampBlock <= kStampMax;",
       "kind == StampMake::own && stamp_bytes + kStampBlock > kStampMax)\n        stamp_blocks_reclaim();")]),
    ("a block let go with no stamps kept", [("if (b.since && stamp_let_go[b.pool].try_emplace", "if (stamp_let_go[b.pool].try_emplace")]),
    ("a refused block's kept buffer lost", [("    if (dead) stamp_dead(it->second.b.buf, it->second.b.alloc, it->second.at);\n", "    (void)dead;\n")]),
    ("a refused block's kept buffer destroyed before the recording it went in is done",
     [("    if (dead) stamp_dead(it->second.b.buf, it->second.b.alloc, it->second.at);\n",
       "    if (dead) stamp_dead(it->second.b.buf, it->second.b.alloc, 0);\n")]),
    ("a dead pool's kept buffers lost",
     [("        for (const auto& [key, lg] : kv.second) stamp_dead(lg.b.buf, lg.b.alloc, lg.at);\n", "")]),
    ("a block whose fix is pending let go",
     [("{ return std::binary_search(fixing.begin(), fixing.end(), e.second); }", "{ (void)e; return false; }")]),
    ("a block kept for its fix not looked at again before a whole idle time",
     [("stamp_reclaim_next = kept || idle.size() > n ? mem_rec_value + 1 : next;",
       "(void)kept, stamp_reclaim_next = idle.size() > n ? mem_rec_value + 1 : next;")]),
    ("the idle blocks left by a batch not looked at again before a whole idle time",
     [("stamp_reclaim_next = kept || idle.size() > n ? mem_rec_value + 1 : next;", "stamp_reclaim_next = kept ? mem_rec_value + 1 : next;")]),
    ("every idle block let go at once",
     [("const size_t n = std::min({idle.size(), kStampBatch, room});", "const size_t n = std::min(idle.size(), room);")]),
    ("the newest idle blocks let go first",
     [("std::nth_element(idle.begin(), idle.begin() + (ptrdiff_t)(n - 1), idle.end());",
       "std::nth_element(idle.begin(), idle.begin() + (ptrdiff_t)(n - 1), idle.end(), std::greater<>());")]),
    ("the next look put off past the oldest block's idle time",
     [("else next = std::min(next, b.late + kStampIdle);", "else (void)0;")]),
    ("the switch ignored at the budget",
     [("if (late_stamps_reclaim_on() && kind == StampMake::own && stamp_bytes",
       "if (kind == StampMake::own && stamp_bytes")]),
    ("the blocks made ahead letting idle blocks go at the full budget",
     [("bool stamp_room(StampMake kind) {", "bool stamp_room(StampMake kind) {\n    if (kind == StampMake::ahead) kind = StampMake::own;")]),
    ("the blocks made ahead made as a late page's own",
     [("stamp_block_make(p, b, StampMake::ahead);", "stamp_block_make(p, b);")]),
    ("a late page's own block taken as made ahead",
     [("StampMake kind = StampMake::own) {", "StampMake kind = StampMake::ahead) {")]),
    ("blocks let go one recording after their last use",
     [("if (b.late + kStampIdle <= mem_rec_value && b.late <= stamp_taken_done)",
       "if (b.late < mem_rec_value && b.late <= stamp_taken_done)")]),
    ("blocks let go while a capture made before their last use is not taken",
     [(" && b.late <= stamp_taken_done) idle", ") idle")]),
    ("a block kept for a capture not taken not looked at again before a whole idle time",
     [("next = std::min(next, mem_rec_value + 1);", "next = std::min(next, b.late + 2 * kStampIdle);")]),
    ("the budget not given back",
     [("        stamp_bytes -= kStampBlock;\n        if (--stamp_pools", "        if (--stamp_pools")]),
    ("blocks let go though too few to make room",
     [("if (idle.size() < need || !room) {", "if ((void)need, !room) {")]),
    ("buffers to destroy out of the budget before they are",
     [("    dead_stamps.push_back({buf, alloc, value, true});\n    stamp_dying += kStampBlock;\n",
       "    dead_stamps.push_back({buf, alloc, value, false});\n")]),
    ("their room not given back when they are destroyed",
     [("        if (dead_stamps.front().counted) stamp_dying -= kStampBlock;\n", "")]),
    ("idle blocks let go dated by a held present's older recording",
     [("const uint64_t at = std::max(mem_rec_value, mem_rec_high);", "const uint64_t at = mem_rec_value;")]),
    ("a dead pool's blocks dated by a held present's older recording",
     [("counted ? std::max(mem_rec_value, mem_rec_high) : mem_rec_value", "mem_rec_value")]),
    ("a block made dated by a held present's older recording",
     [("b.late = std::max(mem_rec_value, mem_rec_high);", "b.late = mem_rec_value;")]),
    ("the newest recording not kept",
     [("    if (value > mem_rec_high) mem_rec_high = value;\n", "")]),
    ("a dead pool's blocks out of the budget before they are destroyed",
     [("        stamp_dying += counted ? kStampBlock : 0;\n", "")]),

    ("a block a write-back stamps not dated by it",
     [("std::max({it->second.late, mem_rec_value, mem_rec_high})", "it->second.late")]),
    ("a block a write-back stamps dated by a held present's older recording",
     [("std::max({it->second.late, mem_rec_value, mem_rec_high})", "std::max(it->second.late, mem_rec_value)")]),
    ("the switch ignored for a write-back's stamp",
     [("if (use && late_stamps_reclaim_on()) it->second.late", "if (use) it->second.late")]),
    ("a block let go not kept as let go",
     [("        if (b.since && stamp_let_go[b.pool].try_emplace(it->first, StampLetGo{b, at}).second)\n"
       "            stamp_let_go_n++;\n        else\n            stamp_dead(b.buf, b.alloc, at);\n",
       "        stamp_dead(b.buf, b.alloc, at);\n")]),
    ("a block let go kept without its shadow", [("StampLetGo{b, at}", "StampLetGo{[&] { StampBlock k = b; k.shadow = VK_NULL_HANDLE; return k; }(), at}")]),
    ("a block let go kept without its pages' since",
     [("StampLetGo{b, at}", "StampLetGo{[&] { StampBlock k = b; std::fill(std::begin(k.page_since), std::end(k.page_since), 0); return k; }(), at}")]),
    ("a dead pool's blocks let go kept as let go",
     [("        if (pi != imported.end() && pi->second.shadow) return false;\n", "        if ((void)pi, true) return false;\n")]),
    ("more let go while room is coming",
     [("kind == StampMake::own && stamp_bytes + kStampBlock > kStampMax && stamp_blocks_reclaim())",
       "kind == StampMake::own && stamp_blocks_reclaim())")]),
    ("a block let go with no room kept for it to come back",
     [("if (idle.size() < need || !room) {", "if (idle.size() < need || !(room || true)) {"),
      ("const size_t n = std::min({idle.size(), kStampBatch, room});", "const size_t n = std::min({idle.size(), kStampBatch});")]),
    ("more let go than room is kept for",
     [("const size_t n = std::min({idle.size(), kStampBatch, room});", "const size_t n = std::min({idle.size(), kStampBatch});")]),
    ("a key let go taken by another pool's block",
     [("if (lo != p.lo) return false;", "if (lo != p.lo) continue;")]),
    ("a block come back for another shadow", [("if (lg->second.b.shadow != p.shadow || !stamp_block_make(", "if (!stamp_block_make(")]),
    ("a buffer to destroy destroyed twice, another left",
     [("destroy_buffer(dead_stamps.front().buf, dead_stamps.front().alloc);", "destroy_buffer(dead_stamps.back().buf, dead_stamps.back().alloc);")]),
    ("a refused block kept let go",
     [("        st_lf_back_refused++;\n        stamp_let_go_erase(p.lo, key, true);\n", "        st_lf_back_refused++;\n")]),
]


def need(text, what, needles):
    for n in needles:
        if n not in text:
            raise SystemExit("%s no longer has: %s" % (what, n))


def fixture(src):
    late = between(src, "struct LateFix {", "wb_cpu_words_fast::Stats st_cw_fast;")
    need(late, "the late pages' declarations", ["bool stamp_blocks_reclaim() {", "void stamps_reap() {",
                                                 "uint64_t stamp_come_back(Pool& p, uint64_t guest) {"])
    return (FIXTURE
            .replace("@MRV@", block(src, "void memory_recording_value(uint64_t value, uint64_t completed) {"))
            .replace("@DECLS@", between(src, "constexpr unsigned kStampShift = 16;", "void stamps_drop_unused() {"))
            .replace("@HEAD@", between(src, "constexpr uint64_t kStampIdle = 1024;", "bool stamp_block_make("))
            .replace("@DROP@", block(src, "void stamps_drop_unused() {"))
            .replace("@MAKE@", block(src, "bool stamp_block_make(Pool& p, uint64_t guest, StampMake kind = StampMake::own) {"))
            .replace("@AHEAD_ON@", block(src, "bool late_stamps_ahead_on() {"))
            .replace("@AROUND@", block(src, "void stamp_blocks_around(Pool& p, uint64_t guest) {"))
            .replace("@LATE@", late))


def compile_command(cxx, src, exe, d, name):
    """The fixture's compile with cxx: MSVC's command line for cl and clang-cl, GCC's for the others (as
    tests/test_late_by_part.py's); on Windows with the CRT's deprecation warnings off (std::getenv), which -Werror would fail"""
    crt = os.name == "nt"
    if Path(cxx).name.lower() in ("cl", "cl.exe", "clang-cl", "clang-cl.exe"):
        return ([cxx, "/nologo", "/std:c++20", "/EHsc", "/O1", "/W3"] + (["/D_CRT_SECURE_NO_WARNINGS"] if crt else []) +
                ["/I", str(ROOT), src, "/Fo" + os.path.join(d, name + ".obj"), "/Fe" + exe])
    return ([cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror"] + (["-D_CRT_SECURE_NO_WARNINGS"] if crt else []) +
            ["-I", str(ROOT), src, "-o", exe])


def build(cxx, code, d, name):
    c = os.path.join(d, name + ".cpp")
    exe = os.path.join(d, name + (".exe" if os.name == "nt" else ""))
    with open(c, "w", encoding="utf-8") as f:
        f.write(code)
    r = subprocess.run(compile_command(cxx, c, exe, d, name), capture_output=True, text=True)
    return exe, r


def run(exe, off):
    env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_LATE_STAMPS_RECLAIM", "RX_VK_LATE_STAMPS_AHEAD")}
    if off:
        env["RX_VK_LATE_STAMPS_RECLAIM"] = "0"
    return subprocess.run([exe], capture_output=True, text=True, env=env, timeout=120)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    ap.add_argument("--no-broken", action="store_true", help="skip the broken copies")
    a = ap.parse_args()
    src = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    on = block(src, "bool late_stamps_reclaim_on() {")
    need(on, "late_stamps_reclaim_on", ['env_on_or("RX_VK_LATE_STAMPS_RECLAIM", 1)', "RX_VK_LATE_STAMPS_RECLAIM=0"])
    lfb = block(src, "bool late_fix_build(Capture& c) {")
    need(lfb, "late_fix_build", [   # (each late page's block in use before any is made)
                                 "if (late_stamps_reclaim_on())\n            for (uint32_t i : c.late)\n"
                                 "                if (const auto sb = stamp_blocks.find(((uint64_t)c.pages[i] << kPageShift) >> "
                                 "kStampShift); sb != stamp_blocks.end())\n                    sb->second.late = std::max(mem_rec_value, mem_rec_high);\n"
                                 "        for (uint32_t i : c.late) {",
                                 # (the capture taken: stamp_blocks_reclaim keeps no block one not taken may read)
                                 "    st_lf_takes++;\n    stamp_taken_done = std::max(stamp_taken_done, c.late_done);"])
    need(block(src, "bool late_fix_pipe_ready() {"), "late_fix_pipe_ready", ["if (ok) late_stamps_reclaim_on();"])
    emit = block(src, "void late_fix_emit() {")
    need(emit, "late_fix_emit's summary line", ["stamps %zu blocks (%llu KB, and %llu KB to destroy, not destroyed yet: of the %llu MB budget), "
                                                "%lld let go idle (at most %lld at a look), %lld ",
                                                "made again at a write-back (%lld not: another shadow's), "
                                                "%zu let go kept to come back ",
                                                "(%llu KB of buffers past the budget, %zu KB to know them)",
                                                "(unsigned long long)(stamp_dying >> 10), (unsigned long long)(kStampMax >> 20),",
                                                "(long long)st_lf_reclaimed, (long long)st_lf_batch_max, (long long)st_lf_back, (long long)st_lf_back_refused, stamp_let_go_n,",
                                                "(unsigned long long)((stamp_let_go_n * kStampBlock) >> 10),",
                                                "st_lf_part_fell = st_lf_reclaimed = 0;",
                                                "st_lf_batch_max = st_lf_back = st_lf_back_refused = 0;",
                                                # (late_fix_emit fills the blocks in stamp_unfilled alone, as main: a block
                                                # made again as it was is not there)
                                                "vkCmdFillBuffer(up, it->second.buf, 0, VK_WHOLE_SIZE, (uint32_t)(mem_rec_value - 1));\n"
                                                "        it->second.since = mem_rec_value + 1;"])
    reclaim = block(src, "bool stamp_blocks_reclaim() {")
    need(reclaim, "stamp_blocks_reclaim", ["const uint64_t at = std::max(mem_rec_value, mem_rec_high);",
                                           "            stamp_dead(b.buf, b.alloc, at);"])
    # (a block let go whose shadow was freed: dropped with its kept buffer destroyed; tests/test_late_fix_build.py's (ai))
    need(block(src, "void late_fix_shadows_freed() {"), "late_fix_shadows_freed",
         ["if (d.buffer == kv.second.b.shadow) return stamp_dead(kv.second.b.buf, kv.second.b.alloc, kv.second.at), stamp_let_go_n--, true;"])
    need(block(src, "void late_fix_reap() {"), "late_fix_reap", ["    stamps_reap();\n"])   # (the room given back)
    # (the diff write-back's stamp dates its block: its one call, with the use; stamp_address named nowhere else)
    # (and a block let go comes back there, as it was: write_back's lines, no fill)
    mes = block(src, "void memory_end_submission(VkCommandBuffer cmd, uint64_t part) {")
    need(mes, "memory_end_submission",
         ["const bool back = late_stamps_reclaim_on() && stamp_let_go.count(p->lo);\n                const bool stamped = back || stamps_in(*p);",
          "st = stamp_address(*p, g, true);   // (dates the block: stamp_blocks_reclaim)\n"
          "                                if (!st && back) st = stamp_come_back(*p, g);",
          # (the stamps' address handed to the pass with its chunk: the shader stamps through it)
          "(vecs ? 1u : 0u) | (st ? 2u : 0u)});\n"
          "                            chunk_src.push_back({p, at, piece});\n"
          "                            chunk_stamps.push_back(st);\n",
          "memcpy(t->map + chunks.size() * sizeof(WbdChunk), chunk_stamps.data(), chunks.size() * sizeof(uint64_t));"])
    if len(re.findall(r"\bstamp_address\s*\(", src)) != 2:
        raise SystemExit("stamp_address: its definition and memory_end_submission's call only (a lookup without the use "
                         "would leave a stamped block's age alone)")
    sw = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    need(sw, "switches.def", ["SW(RX_VK_LATE_STAMPS_RECLAIM, kill, bool,"])
    code = fixture(src)
    failed = False
    with tempfile.TemporaryDirectory(prefix="late-stamps-reclaim-") as d:
        exe, r = build(a.cxx, code, d, "t")
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("compile failed")
        for off in (False, True):
            r = run(exe, off)
            print((r.stdout + r.stderr).strip())
            if r.returncode:
                raise SystemExit("FAIL" + (" (RX_VK_LATE_STAMPS_RECLAIM=0)" if off else ""))
        if not a.no_broken:
            for i, (what, edits) in enumerate(BROKEN):
                bad = code
                for old, new in edits:
                    if bad.count(old) != 1:
                        raise SystemExit("broken copy %r: %r is not in the fixture once" % (what, old))
                    bad = bad.replace(old, new)
                exe, r = build(a.cxx, bad, d, "broken%d" % i)
                if r.returncode:
                    print("broken copy %r did not compile:\n%s" % (what, r.stdout + r.stderr))
                    failed = True
                    continue
                res = [run(exe, off) for off in (False, True)]
                caught = [x for x in res if x.returncode]
                line = caught[0].stderr.strip().splitlines()[-1] if caught and caught[0].stderr.strip() else ""
                print("broken copy %r: %s%s" % (what, "caught" if caught else "NOT CAUGHT", (" (" + line + ")") if line else ""))
                failed |= not caught
    if failed:
        raise SystemExit("FAIL: a broken copy passed")
    print("ok: test_late_stamps_reclaim")


if __name__ == "__main__":
    main()
