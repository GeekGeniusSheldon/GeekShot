// Real occlusion counts (RX_VK_OCC_QUERIES): vk_replay.cpp's query ring and vk_draw.cpp's OccGuard, cut, over a fake pool,
// command buffer and guest memory. A count not known for sure stays "visible" (4096): a wrong 0 hides an object in view.
// Covers the ring's numbering across queues, its harvest and resets, the slot's newest report, occlusion_copy's reads.
#include "check.h"
#include "std_all.h"
#include "src_rules.h"
#include <regex>
#define EXPECT(x) CHECK_MESSAGE((x), #x)
typedef struct VkQueryPool_T* VkQueryPool;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef int VkResult;
typedef struct VkDevice_T* VkDevice;
typedef struct VkBuffer_T* VkBuffer;
typedef struct VmaAllocation_T* VmaAllocation;
#define VK_NULL_HANDLE nullptr
#define VK_SUCCESS 0
#define VK_NOT_READY 1
#define VK_QUERY_RESULT_64_BIT 1
#define VK_QUERY_RESULT_WITH_AVAILABILITY_BIT 4
#define VK_QUERY_CONTROL_PRECISE_BIT 1
#define VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS 5
#define VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU 2
void logf(const char*, ...) {}
void occ_list_log() {}
struct {
    VkDevice device = nullptr;
    bool occlusion_precise = true;
    struct { bool occ_copy = true; } policy;
} dev;
struct NvnState {
    bool render_enabled = true, raster_discard = false;
    uint64_t occ_next = 0, occ_first = 0, occ_limit = 0;
    bool occ_on = false, occ_overflow = false, occ_color = false;
    struct { uint32_t mask = 0; } chmask;   // (no colour written: the game's depth-only boxes)
};
struct DrawArgs {
    bool indirect = false;
    int groups[3] = {0, 1, 1};
    uint32_t first_task = 0;
    VkQueryPool occ_pool = VK_NULL_HANDLE;
    uint32_t occ_query = 0;
};
struct Q { uint64_t count = 0; bool avail = false; };
std::vector<Q> gpu(1 << 16);
std::map<uint64_t, uint64_t> guest;
uint64_t done_value = 0, rec_part_next = 0;
uint64_t completed() { return done_value; }
struct {
    void gpu_read(uint64_t a, void* d, size_t n) { uint64_t v = guest[a]; std::memcpy(d, &v, n); }
    uint64_t gpu_guest(uint64_t a) { return a; }
} host_obj, *host = &host_obj;
int guest_cpu_write(uint64_t a, const void* s, uint64_t n) { uint64_t v = 0; std::memcpy(&v, s, n); guest[a] = v; return 0; }
void memory_cpu_owned(uint64_t, uint64_t) {}
bool env_on(const char*) { return false; }
bool occ_queries_on() { return true; }
void occ_draw_counts(uint64_t out[3]);
int resets = 0, reads = 0;
std::vector<uint64_t> sent_in(1 << 16);   // (each query's submission value, 0: not taken since its reset)
void vkResetQueryPool(VkDevice, VkQueryPool, uint32_t first, uint32_t n) {
    resets++;
    for (uint32_t i = 0; i < n; i++) {
        if (sent_in[first + i] > done_value) {
            std::fprintf(stderr, "query %u reset while its submission %llu is not done (done %llu)\n", first + i,
                         (unsigned long long)sent_in[first + i], (unsigned long long)done_value);
            std::exit(1);
        }
        gpu[first + i] = {}, sent_in[first + i] = 0;
    }
}
VkResult vkGetQueryPoolResults(VkDevice, VkQueryPool, uint32_t first, uint32_t n, size_t, void* data, uint64_t stride, int) {
    reads++;
    VkResult r = VK_SUCCESS;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t* w = (uint64_t*)((char*)data + i * stride);
        w[1] = gpu[first + i].avail;
        if (gpu[first + i].avail) w[0] = gpu[first + i].count;
        else r = VK_NOT_READY;
    }
    return r;
}
std::set<uint32_t> open_q, begun_q;
int begins = 0, ends = 0;
bool begun_twice = false;
std::map<uint32_t, uint64_t> drawn;
void vkCmdBeginQuery(VkCommandBuffer, VkQueryPool, uint32_t q, int) {
    begins++;
    if (begun_q.count(q)) begun_twice = true;
    begun_q.insert(q), open_q.insert(q), drawn[q] = 0;
}
void vkCmdEndQuery(VkCommandBuffer, VkQueryPool, uint32_t q) { ends++; open_q.erase(q); }
#define VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 1000314000
#define VK_STRUCTURE_TYPE_DEPENDENCY_INFO 1000314003
#define VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT 0x1000ull
#define VK_PIPELINE_STAGE_2_HOST_BIT 0x4000ull
#define VK_ACCESS_2_TRANSFER_WRITE_BIT 0x1000ull
#define VK_ACCESS_2_HOST_READ_BIT 0x2000ull
struct VkMemoryBarrier2 {
    int sType;
    const void* pNext = nullptr;
    uint64_t srcStageMask = 0, srcAccessMask = 0, dstStageMask = 0, dstAccessMask = 0;
};
struct VkDependencyInfo {
    int sType;
    const void* pNext = nullptr;
    int dependencyFlags = 0;
    uint32_t memoryBarrierCount = 0;
    const VkMemoryBarrier2* pMemoryBarriers = nullptr;
};
struct Copy { uint32_t first, n; };
std::vector<Copy> copies_recorded;
int copies = 0, host_barriers = 0;
void vkCmdCopyQueryPoolResults(VkCommandBuffer, VkQueryPool, uint32_t first, uint32_t n, VkBuffer, uint64_t offset, uint64_t stride,
                               int flags) {
    EXPECT(stride == 16 && offset == (uint64_t)first * 16 && first + n <= (1u << 16));
    EXPECT(flags == (VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));   // (no WAIT: a query never begun would hang it)
    copies++, copies_recorded.push_back({first, n});
}
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* d) {
    EXPECT(d->memoryBarrierCount == 1 && d->pMemoryBarriers[0].dstStageMask == VK_PIPELINE_STAGE_2_HOST_BIT);
    host_barriers++;
}
std::vector<uint64_t> host_mem(2u << 16);
void gpu_copies() {
    for (const Copy& c : copies_recorded)
        for (uint32_t i = 0; i < c.n; i++) {
            if (gpu[c.first + i].avail) host_mem[2 * (c.first + i)] = gpu[c.first + i].count;
            host_mem[2 * (c.first + i) + 1] = gpu[c.first + i].avail;
        }
    copies_recorded.clear();
}
#include "cut/occ_ring.inc"
#include "cut/occ_guard.inc"
struct Program { bool fallback_task = false; } prog;
uint32_t task_batch = 0;
uint32_t fallback_task_groups(const Program&) { return task_batch; }
#define SKIP_HERE() return
enum Path { kDraws, kReturnsEarly, kVertexMissing } path = kDraws;
uint64_t samples_each = 0;
struct { int64_t batched = 0, batches = 0; } mesh_tally;   // (MeshCountDraws)
bool mesh_in_batch = false;
VkCommandBuffer replay_handoff_cmd(VkCommandBuffer c) { return c; }
void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {
    Program& p = prog;
    Program& plain = p;
    (void)s;
#include "cut/occ_batch.inc"
    OccGuard occ(cmd, d);
    if (path == kVertexMissing) occ.drop(kOccVertexInput);
    if (path == kReturnsEarly) return;   // (a way out after the pass began: a missing sampler, a buffer not bound...)
    occ.issue();
    for (uint32_t q : open_q) drawn[q] += samples_each;   // (the draw command)
}
VkCommandBuffer cmd = (VkCommandBuffer)1;
void gpu_runs() {
    for (uint32_t q : begun_q) gpu[q] = {drawn[q], true};
    begun_q.clear();
}
NvnState S;
uint64_t value = 10;   // (rec_cur_value)
void reset(NvnState& s = S) { occ_counter_reset(s, value); }
std::vector<uint32_t> draws(int n, NvnState& s = S) {
    std::vector<uint32_t> q;
    for (int i = 0; i < n; i++) {
        DrawArgs da;
        occ_take(s, da);
        if (da.occ_pool) q.push_back(da.occ_query), sent_in[da.occ_query] = value;
    }
    return q;
}
void report(uint64_t addr, uint64_t ts, NvnState& s = S) {
    const OccRun run = occ_close(s, true);
    guest[addr] = 4096, guest[addr + 8] = ts;   // (the replay's "visible", and its timestamp)
    occ_reported(run, addr, ts, false, value);
}
void ran(const std::vector<uint32_t>& q, std::vector<uint64_t> counts) {
    for (size_t i = 0; i < q.size(); i++) gpu[q[i]] = {counts[i], true};
}
uint64_t oldest_other(const NvnState& a, const NvnState& b) { return b.occ_on ? b.occ_first : UINT64_MAX; (void)a; }
void begin(NvnState& s, const NvnState& other) { occ_begin_buffer(s, value, oldest_other(s, other)); }

TEST_CASE("occlusion counts: summed once done, visible when not known for sure, one numbering, read from the copies") {
    occ_pool = (VkQueryPool)1;
    NvnState none;
    none.occ_on = false;
    begin(S, none);
    EXPECT(S.occ_limit == kOccBuffer);
    value = 10;
    reset();
    auto a = draws(3);
    EXPECT(a.size() == 3 && a[0] == 0 && a[2] == 2);
    report(0x100, 7);
    occ_collect();
    EXPECT(guest[0x100] == 4096 && occ_pending.size() == 1 && resets == 0);   // (not run: waits, nothing reset)
    ran({a[0], a[1]}, {0, 5});
    occ_collect();
    EXPECT(guest[0x100] == 4096 && occ_pending.size() == 1);   // (two of three ended: waits)
    ran({a[2]}, {0});
    occ_collect();
    EXPECT(guest[0x100] == 5 && occ_pending.empty());   // (written as soon as its queries are done...)
    EXPECT(gpu[0].avail && resets == 0 && occ_freeing.size() == 1);   // (... reset only once the submission is: not yet)
    occ_next_all = kOccPool - kOccBuffer + 1;   // (the ring's room counts them: a command buffer's worth past them is too much)
    EXPECT(!occ_room(UINT64_MAX));
    occ_next_all = S.occ_next;
    done_value = 10;
    occ_collect();
    EXPECT(!gpu[0].avail && !gpu[1].avail && resets == 1 && occ_freeing.empty());   // (the ring's queries reset once read and done)
    value = 11;
    reset();
    auto b = draws(2);
    report(0x200, 8);
    ran(b, {0, 0});
    done_value = 11;
    occ_collect();
    EXPECT(guest[0x200] == 0);
    value = 12;
    reset();
    auto c = draws(2);
    report(0x300, 9);
    gpu[c[0]] = {0, true};
    occ_collect();
    EXPECT(occ_pending.size() == 1);   // (the GPU not past it yet: waits)
    done_value = 12;
    occ_collect();
    EXPECT(guest[0x300] == 4096 && occ_pending.empty());
    value = 13;
    reset();
    auto d = draws(1);
    report(0x400, 20);
    guest[0x408] = 21;
    ran(d, {0});
    done_value = 13;
    occ_collect();
    EXPECT(guest[0x400] == 4096);
    value = 14;
    reset();
    auto e1 = draws(1);
    report(0x480, 30);
    reset();
    S.chmask.mask = 0xf;
    EXPECT(draws(1).empty() && S.occ_overflow);
    S.chmask.mask = 0;
    report(0x480, 30);
    ran(e1, {0});
    done_value = 14;
    occ_collect();
    EXPECT(guest[0x480] == 4096 && occ_pending.empty());
    reset();
    auto e2 = draws(1);
    report(0x4c0, 31);
    occ_slot_visible(0x4c0);
    EXPECT(guest[0x4c0] == 4096);
    guest[0x4c0] = 0;   // (even if something wrote the word since)
    occ_slot_visible(0x4c0);
    ran(e2, {0});
    occ_collect();
    EXPECT(guest[0x4c0] == 4096 && occ_pending.empty());
    {
        uint64_t other = 0x5010;
        while (&occ_slot(other) != &occ_slot(0x5000)) other += 0x10;
        reset();
        auto x1 = draws(1);
        report(0x5000, 33);
        reset();
        auto x2 = draws(1);
        report(other, 34);
        ran(x1, {0}), ran(x2, {0});
        occ_collect();
        EXPECT(guest[0x5000] == 4096 && guest[other] == 0 && occ_pending.empty());
    }
    value = 40;
    reset();
    auto v = draws(1);
    report(0x4e0, 32);
    EXPECT(occ_pending.back().value == 40);
    done_value = 39;   // (an earlier value done, as a present's)
    occ_collect();
    EXPECT(occ_pending.size() == 1 && guest[0x4e0] == 4096);
    done_value = 40;
    occ_collect();
    EXPECT(occ_pending.empty() && guest[0x4e0] == 4096);
    (void)v;
    value = 41;
    std::vector<std::vector<uint32_t>> runs;
    for (int i = 0; i < 40; i++) {
        reset();
        runs.push_back(draws(1 + i % 3));
        report(0x1000 + 16 * i, 100 + i);
        std::vector<uint64_t> k(runs.back().size(), 0);
        k[0] = i % 2;
        ran(runs.back(), k);
    }
    value = 42;
    reset();
    auto later = draws(1);
    report(0x800, 50);
    reset();
    auto after = draws(1);
    report(0x810, 51);
    ran(after, {0});
    reads = resets = 0;
    occ_collect();
    EXPECT(reads == 1 && resets == 0 && occ_pending.size() == 2 && occ_freeing.size() == 1);
    for (int i = 0; i < 40; i++) EXPECT(guest[0x1000 + 16 * i] == (uint64_t)(i % 2));
    EXPECT(guest[0x800] == 4096 && guest[0x810] == 4096);
    ran(later, {9});
    occ_collect();
    EXPECT(guest[0x800] == 9 && guest[0x810] == 0 && occ_pending.empty() && occ_freeing.size() == 2 && resets == 0);
    done_value = 41;   // (the first batch's submission done, the second's not: one reset, in order)
    occ_collect();
    EXPECT(resets == 1 && occ_freeing.size() == 1 && !gpu[runs[0][0]].avail && gpu[after[0]].avail);
    done_value = 42;
    occ_collect();
    EXPECT(resets == 2 && occ_freeing.empty() && !gpu[after[0]].avail);
    value = 43;
    reset();
    auto f = draws((int)kOccRun + 5);
    EXPECT(f.size() == kOccRun && S.occ_overflow);
    report(0x700, 40);
    std::vector<uint64_t> zeros(f.size(), 0);
    ran(f, zeros);
    done_value = 43;
    occ_collect();
    EXPECT(guest[0x700] == 4096 && occ_pending.empty() && !gpu[f[0]].avail);
    reset();
    auto box = draws(1);
    S.chmask.mask = 0xf;
    auto real = draws(1);
    S.chmask.mask = 0;
    EXPECT(box.size() == 1 && real.empty() && S.occ_overflow);
    EXPECT(draws(1).empty());   // (no more queries for a run already unknown)
    report(0x780, 41);
    ran(box, {0});
    occ_collect();
    EXPECT(guest[0x780] == 4096 && occ_pending.empty() && !gpu[box[0]].avail);
    value = 44;
    reset();
    auto g = draws(2);
    reset();
    EXPECT(occ_pending.size() == 1 && occ_pending.front().addr == 0);
    ran(g, {1, 1});
    done_value = 44;
    occ_collect();
    EXPECT(occ_pending.empty() && !gpu[g[0]].avail);
    occ_end_buffer(S);
    {
        NvnState A = S, B = S;
        occ_state_copied(B);
        std::set<uint32_t> in_use;
        auto take = [&](NvnState& s, int n) {
            auto q = draws(n, s);
            for (uint32_t x : q) { EXPECT(!in_use.count(x)); in_use.insert(x); }
            return q;
        };
        value = 50;
        begin(A, B);
        reset(A);
        auto qa = take(A, 3);
        report(0x2000, 60, A);
        occ_end_buffer(A);
        begin(B, A);
        reset(B);
        auto qb = take(B, 2);
        report(0x2010, 61, B);
        occ_end_buffer(B);
        EXPECT(qb[0] == qa[2] + 1);   // (B goes on from A's numbers: each queue counting for itself handed out A's again)
        begin(A, B);
        reset(A);
        auto qa2 = take(A, 2);
        occ_end_buffer(A);
        begin(B, A);
        EXPECT(B.occ_limit && B.occ_limit - B.occ_next == kOccBuffer);
        reset(B);
        auto qb2 = take(B, 2);
        report(0x2020, 62, B);
        occ_end_buffer(B);
        begin(A, B);
        EXPECT(A.occ_overflow && A.occ_first == A.occ_next);   // (split: its count would not be the game's)
        auto qa3 = take(A, 1);
        EXPECT(qa3.empty());
        report(0x2030, 63, A);
        occ_end_buffer(A);
        ran(qa, {0, 0, 0}), ran(qb, {0, 0}), ran(qa2, {0, 0}), ran(qb2, {4, 0});
        done_value = 50;
        for (int i = 0; i < 4; i++) occ_collect();   // (out of order: a gap ends a batch)
        EXPECT(occ_pending.empty());
        EXPECT(guest[0x2000] == 0 && guest[0x2010] == 0 && guest[0x2020] == 4 && guest[0x2030] == 4096);
        for (uint32_t x : in_use) EXPECT(!gpu[x].avail);   // (all freed)
        begin(A, B);
        reset(A);
        take(A, 1);
        NvnState C = A;
        occ_state_copied(C);
        EXPECT(!C.occ_on && C.occ_first == C.occ_next);
        occ_end_buffer(A);
        occ_pending.clear();
        occ_next_all = A.occ_first + kOccPool - kOccBuffer + 1;
        B.occ_on = false;
        begin(B, A);
        EXPECT(B.occ_limit == 0);   // (A's open run is the ring's tail: no room)
        A.occ_on = false;
        begin(B, A);
        EXPECT(B.occ_limit != 0);
        S = B;
        occ_end_buffer(S);
    }
    {
        occ_pending.clear();
        for (auto& q : gpu) q = {};
        S.occ_on = false, S.occ_overflow = false;
        begin(S, none);
        value = 60;
        auto one = [&](uint64_t addr, Path how, int groups = 0) {
            reset();
            DrawArgs da;
            da.groups[0] = groups;
            occ_take(S, da);
            EXPECT(da.occ_pool);
            sent_in[da.occ_query] = value;
            path = how;
            draw(cmd, S, da);
            report(addr, 70);
        };
        samples_each = 0;   // (every draw hidden: an empty query would read 0, as a hidden box does)
        one(0x3000, kDraws);
        one(0x3010, kReturnsEarly);
        one(0x3020, kVertexMissing);
        prog.fallback_task = true, task_batch = 2;
        one(0x3030, kDraws, 5);   // (5 task groups in batches of 2: three draws of the batch path)
        prog.fallback_task = false;
        EXPECT(!begun_twice && open_q.empty() && begins == ends && begins == 1);
        uint64_t nd[3];
        occ_draw_counts(nd);
        EXPECT(nd[0] == 1 && nd[1] == 1 && nd[2] == 1);
        gpu_runs();
        done_value = 60;
        occ_collect();
        EXPECT(occ_pending.empty());
        EXPECT(guest[0x3000] == 0);      // (drew, hidden)
        EXPECT(guest[0x3010] == 4096);   // (returned after the pass began: no query, not a 0)
        EXPECT(guest[0x3020] == 4096);   // (zero_buffer for a stream: its count means nothing)
        EXPECT(guest[0x3030] == 4096);   // (task batches: one query cannot be begun in each)
        samples_each = 3;
        one(0x3040, kDraws);
        gpu_runs();
        occ_collect();
        EXPECT(guest[0x3040] == 3);
        occ_end_buffer(S);
    }
    occ_pending.clear();
    S.occ_on = false;
    occ_next_all = kOccPool - 2;
    S.occ_next = 0;
    begin(S, none);
    EXPECT(S.occ_next == kOccPool - 2 && S.occ_limit);
    value = 61;
    reset();
    auto h = draws(4);
    EXPECT(h.size() == 4 && h[0] == kOccPool - 2 && h[3] == 1);
    report(0x900, 60);
    ran(h, {0, 0, 0, 2});
    done_value = 61;
    reads = resets = 0;
    occ_collect();
    EXPECT(guest[0x900] == 2 && reads == 2 && resets == 2 && !gpu[kOccPool - 1].avail && !gpu[1].avail);
    occ_end_buffer(S);
    begin(S, none);
    reset();
    const NvnState before = S;
    auto w = draws(4);
    EXPECT(w.size() == 4 && w[0] == before.occ_next % kOccPool);
    S = before;
    S.raster_discard = true;
    EXPECT(draws(2).empty() && S.occ_next == before.occ_next);
    S.raster_discard = false;
    S.occ_limit = 0;
    reset();
    EXPECT(!S.occ_on && draws(2).empty());
    occ_pending.clear();
    occ_pending.push_back({0, 0, 1000, 1, value, rec_part_next});
    occ_next_all = 1000 + kOccPool - kOccBuffer + 1;
    EXPECT(!occ_room(UINT64_MAX));
    occ_next_all = 1000 + kOccPool - kOccBuffer;
    EXPECT(occ_room(UINT64_MAX));
    occ_pending.clear();
    {
        for (auto& q : gpu) q = {};
        for (auto& v : sent_in) v = 0;
        occ_freeing.clear();
        S = NvnState{};
        occ_next_all = 0;
        occ_host = host_mem.data();
        occ_host_clear(0, kOccPool);
        begin(S, none);
        value = 70;
        reset();
        auto a = draws(3);
        report(0xA00, 80);
        EXPECT(occ_part_lo == a[0] && occ_part_hi == a[2] + 1u);   // (the queries the recording being made took)
        ran(a, {0, 2, 0});
        reads = 0;
        occ_collect();
        EXPECT(guest[0xA00] == 4096 && occ_pending.size() == 1 && reads == 0);   // (done, not copied yet: waits, no pool read)
        occ_copy_part(cmd);
        EXPECT(copies == 1 && host_barriers == 1 && occ_part_hi == 0 && occ_part_lo == UINT64_MAX);
        gpu_copies();
        occ_collect();
        EXPECT(guest[0xA00] == 2 && occ_pending.empty() && reads == 0);
        done_value = 70;
        occ_collect();   // (reset once the submission is done: their words read "not copied" again)
        EXPECT(!gpu[a[0]].avail && host_mem[2 * a[0]] == kOccUnread && host_mem[2 * a[0] + 1] == 0);
        value = 71;
        reset();
        auto b = draws(2);
        report(0xA10, 81);
        ran({b[0]}, {0});
        occ_copy_part(cmd);
        gpu_copies();
        ran({b[1]}, {0});
        occ_collect();
        EXPECT(guest[0xA10] == 4096 && occ_pending.size() == 1 && reads == 0);
        done_value = 71;
        occ_collect();
        EXPECT(guest[0xA10] == 0 && occ_pending.empty() && reads == 1);
        value = 72;
        reset();
        auto c = draws(1);
        report(0xA20, 82);
        occ_part_lo = UINT64_MAX, occ_part_hi = 0;
        ran(c, {7});
        reads = 0;
        occ_collect();
        EXPECT(guest[0xA20] == 4096 && occ_pending.size() == 1 && reads == 0);
        done_value = 72;
        occ_collect();
        EXPECT(guest[0xA20] == 7 && occ_pending.empty() && reads == 1);
        value = 73;
        reset();
        draws(1);
        report(0xA30, 83);
        occ_copy_part(cmd);
        gpu_copies();
        done_value = 73;
        occ_collect();
        EXPECT(guest[0xA30] == 4096 && occ_pending.empty());
        value = 74;
        reset();
        auto e = draws(1);
        report(0xA40, 84);
        ran(e, {0});
        host_mem[2 * e[0] + 1] = 1;
        reads = 0;
        occ_collect();
        EXPECT(guest[0xA40] == 4096 && occ_pending.size() == 1 && reads == 0);
        occ_copy_part(cmd);
        gpu_copies();
        occ_collect();
        EXPECT(guest[0xA40] == 0 && occ_pending.empty() && reads == 0);
        done_value = 74;
        occ_collect();
        occ_end_buffer(S);
        occ_next_all = kOccPool - 1;
        begin(S, none);
        value = 75;
        reset();
        auto w2 = draws(2);
        EXPECT(w2.size() == 2 && w2[0] == kOccPool - 1 && w2[1] == 0);
        report(0xA50, 85);
        copies = 0;
        occ_copy_part(cmd);
        EXPECT(copies == 2);
        ran(w2, {0, 3});
        gpu_copies();
        occ_collect();
        EXPECT(guest[0xA50] == 3 && occ_pending.empty() && reads == 0);
        done_value = 75;
        occ_collect();
        EXPECT(host_mem[2 * (kOccPool - 1)] == kOccUnread && host_mem[1] == 0);
        occ_host = nullptr;
        occ_end_buffer(S);
    }
}

TEST_CASE("the wiring: every draw takes its query before it is recorded; each draw command right after its query's issue") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(src_block(replay, "bool occ_copy_wanted()"), "return dev.policy.occ_copy;"));
    const std::string loop = src_block(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p");
    for (const char* c : {"case NOP_DRAW: {", "case NOP_DRAW_IDX: {", "case NOP_DRAW_INDIRECT: {", "case NOP_DRAW_MESH: {"}) {
        CAPTURE(c);
        const std::string body = src_block(loop, c);
        src_in_order(body, {"occ_take(s, da);", "if (s.render_enabled && !s.raster_discard) {"});
        CHECK(!src_has(body.substr(std::min(body.size(), body.find("occ_take(s, da);"))), "DrawArgs da;"));
    }
    src_in_order(src_block(loop, "case NOP_REPORT_COUNTER: {"),
                 {"occ_close(s, ", "occ_reported(occ_run, c.addr, rec[1], flag_written, rec_cur_value);"});
    CHECK(src_has(src_block(loop, "case NOP_RESET_COUNTER: {"), "occ_counter_reset(s, rec_cur_value);"));
    CHECK(!src_has(replay, "occ_value"));
    const std::string handle = src_block(replay, "const uint8_t* replay_handle(");
    src_in_order(handle, {"occ_begin_buffer(state, rec_cur_value, occ_open_oldest(&state));", "replay(cmd, state, h, turf_actor, focal_state);"});
    src_in_order(handle, {"~OccEnd() { occ_end_buffer(s); }", "replay(cmd, state, h, turf_actor, focal_state);"});
    CHECK(src_has(src_block(replay, "void bench_replay("), "occ_begin_buffer(*cur_state"));
    CHECK(src_has(src_block(replay, "void use_queue_state(uint64_t queue) {"), "occ_state_copied(it->second);"));
    src_in_order(src_block(replay, "bool run_submit("), {"if (value > q.ahead_upto) {", "occ_visible_ahead(handles, n, cb, stop, occ_list);"});
    src_in_order(src_block(replay, "void submit_job("), {"occ_visible_ahead(", "later.push_back("});
    CHECK(src_has(src_block(replay, "Recording& begin_recording(uint64_t value)"), "occ_collect();"));
    for (auto [marker, c] : {std::pair{"void split_part(VkCommandBuffer& cmd) {", "cmd"}, {"void finish_recording(uint64_t value) {", "r.cmd"}}) {
        CAPTURE(marker);
        src_in_order(src_block(replay, marker), {("full_barrier(" + std::string(c) + ", \"barrier (recording end)\");").c_str(),
                                                  ("occ_copy_part(" + std::string(c) + ");").c_str(), "submit_recording("});
    }
    CHECK(src_has(src_block(replay, "void submit_recording("), "occ_part_lo = UINT64_MAX, occ_part_hi = 0;"));
    const std::string fn = src_block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {");
    const size_t guard = src_at(fn, "OccGuard occ(cmd, d);");
    src_in_order(fn, {"StatsQuery stats_query(cmd, p, d);", "OccGuard occ(cmd, d);"});
    src_in_order(fn, {"begin_pass(cmd, at);", "OccGuard occ(cmd, d);"});
    std::string before = fn.substr(0, guard);
    for (size_t at; (at = before.find("batch.occ_pool")) != std::string::npos;) before.erase(at, 14);
    CHECK(!src_has(fn, "vkCmdBeginQuery"));
    CHECK(!src_has(before, "d.occ_pool"));
    CHECK(src_has(fn, "if (!vertex_complete) occ.drop(kOccVertexInput);"));
    const std::string body = fn.substr(std::min(guard, fn.size()));
    std::vector<size_t> calls, issues;
    const std::regex call(R"(\bvkCmdDraw\w*\()");
    for (auto it = std::sregex_iterator(body.begin(), body.end(), call); it != std::sregex_iterator(); ++it) calls.push_back(it->position());
    for (size_t at = body.find("occ.issue();"); at != std::string::npos; at = body.find("occ.issue();", at + 1)) issues.push_back(at);
    CHECK(calls.size() >= 12);
    const auto no_way_out = [&](size_t from, size_t to) {
        const std::string between = body.substr(from, to - from);
        return !src_has(between, "SKIP_HERE") && !src_has(between, "return");
    };
    for (size_t at : calls) {
        const size_t issue = body.rfind("occ.issue();", at);
        CHECK(issue != std::string::npos);
        if (issue != std::string::npos) CHECK(no_way_out(issue, at));
    }
    for (size_t at : issues) {   // (and each issue reaches a draw command with no way out first)
        const auto next = std::upper_bound(calls.begin(), calls.end(), at);
        CHECK(next != calls.end());
        if (next != calls.end()) CHECK(no_way_out(at, *next));
    }
    src_in_order(src_block(fn, "if (plain.fallback_task && !d.indirect) {"), {"batch.occ_pool = VK_NULL_HANDLE", "draw(cmd, s, batch);"});
}
