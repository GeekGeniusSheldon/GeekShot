// The shadow follows the mirror's sync (vk_memory.cpp shadow_sync_copy, shadow_synced_known, shadow_synced_freed): the
// sync's regions go into the shadow too and its pages are known after the next forget, only while the pool keeps the
// shadow that had the copy; a freed shadow's notes go first, as a new shadow may get its handle.
#include "check.h"
#include "std_all.h"
constexpr uint64_t kPageShift = 12;
using VkBuffer = uintptr_t;
using VkCommandBuffer = uintptr_t;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
constexpr uintptr_t VK_NULL_HANDLE = 0;
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
struct Copy { VkBuffer src, dst; std::vector<VkBufferCopy> rs; };
std::vector<Copy> cmd_copies;
void vkCmdCopyBuffer(VkCommandBuffer, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* r) {
    cmd_copies.push_back({src, dst, std::vector<VkBufferCopy>(r, r + n)});
}
struct Pool {
    uint64_t lo = 0, hi = 0;
    VkBuffer shadow = VK_NULL_HANDLE;
    std::vector<uint64_t> shadow_known;
    bool shadow_sparse = false;
    struct { uint64_t alignment = 1; } shadow_req;
    std::vector<void*> shadow_blocks;
};
std::map<uint64_t, Pool> imported;
struct DeadShadow { VkBuffer buffer; VmaAllocation alloc; uint64_t value; };
std::deque<DeadShadow> dead_shadows;
#include "cut/wb_shadow_follows.inc"

constexpr uint64_t kA = 0x10000000, kB = 0x20000000;   // (two pools of 128 pages)
constexpr VkBuffer kShadowA = 0x51, kShadowB = 0x52, kNewShadow = 0x53, kStage = 0x99;
static void reset() {
    imported.clear(), dead_shadows.clear(), cmd_copies.clear(), shadow_synced.clear();
    for (auto [lo, s] : {std::pair{kA, kShadowA}, std::pair{kB, kShadowB}}) {
        Pool& p = imported[lo];
        p.lo = lo, p.hi = lo + 128 * 4096, p.shadow = s, p.shadow_known.assign(2, 0);
    }
}
static bool known(uint64_t lo, uint64_t page) { return imported[lo].shadow_known[page >> 6] >> (page & 63) & 1; }
static int count_known(uint64_t lo) {
    int n = 0;
    for (uint64_t pg = 0; pg < 128; pg++) n += known(lo, pg);
    return n;
}

TEST_CASE("the shadow follows the mirror's sync, for the shadow that had the copy only") {
    const std::vector<VkBufferCopy> rs = {{0, 0x1000, 0x2000}, {0x3000, 0x5ffc, 8}, {0x4000, 0x7000, 0}};   // (pages 1-2, 5-6)
    reset();
    shadow_sync_copy(1, kStage, imported[kA], rs);
    REQUIRE(cmd_copies.size() == 1);
    CHECK((cmd_copies[0].src == kStage && cmd_copies[0].dst == kShadowA && cmd_copies[0].rs.size() == 3));
    CHECK((cmd_copies[0].rs[1].dstOffset == 0x5ffc && cmd_copies[0].rs[1].size == 8));
    REQUIRE(shadow_synced.size() == 4);
    const uint64_t want[4] = {1, 2, 5, 6};
    for (int i = 0; i < 4; i++) CHECK((shadow_synced[i].lo == kA && shadow_synced[i].page == want[i] && shadow_synced[i].shadow == kShadowA));
    shadow_synced_known();
    CHECK((shadow_synced.empty() && count_known(kA) == 4 && known(kA, 1) && known(kA, 2) && known(kA, 5) && known(kA, 6)));
    CHECK(count_known(kB) == 0);
    reset();   // (no shadow, or nothing to copy: nothing)
    imported[kA].shadow = VK_NULL_HANDLE;
    shadow_sync_copy(1, kStage, imported[kA], rs);
    shadow_sync_copy(1, kStage, imported[kB], {});
    CHECK((cmd_copies.empty() && shadow_synced.empty()));
    reset();   // (the shadow made again since the sync: its pages stay unknown)
    shadow_sync_copy(1, kStage, imported[kA], rs);
    shadow_sync_copy(1, kStage, imported[kB], {{0, 0, 4096}});
    imported[kA].shadow = kNewShadow;
    shadow_synced_known();
    CHECK((shadow_synced.empty() && count_known(kA) == 0 && count_known(kB) == 1 && known(kB, 0)));
    reset();   // (the pool gone)
    shadow_sync_copy(1, kStage, imported[kA], rs);
    imported.erase(kA);
    shadow_synced_known();
    CHECK(shadow_synced.empty());
    reset();   // (a shadow freed: its notes dropped before a new shadow takes its handle)
    shadow_sync_copy(1, kStage, imported[kA], rs);
    shadow_sync_copy(1, kStage, imported[kB], {{0, 0x2000, 4096}});
    shadow_synced_freed();
    CHECK(shadow_synced.size() == 5);
    dead_shadows.push_back({kShadowA, nullptr, 7});
    shadow_synced_freed();
    REQUIRE(shadow_synced.size() == 1);
    CHECK((shadow_synced[0].lo == kB && shadow_synced[0].shadow == kShadowB));
    imported[kA].shadow = kShadowA;
    shadow_synced_known();
    CHECK((count_known(kA) == 0 && count_known(kB) == 1 && known(kB, 2)));
}
