"""memory_rb_refresh's plan (RX_VK_RB_REFRESH_PLAN, gpu/vk/vk_memory.cpp): the copies of the pages the game reads back are
planned once and the plan kept, made again only when what it was made from changed (the pages, one of them old enough to
go, the imports, a pool's range or mirror). Every recording still records the copies, the shadows' after them, in its own
uploads.

The plan's struct and functions, memory_rb_refresh, memory_note_readback, memory_rb_recording_begun and shadow_sync_copy are
cut from the source as they are; memory_rb_refresh three times, with the switch's three values (0: planned at every refresh,
as before; 1: kept; check: kept as with 1, a plan made at every refresh compared and copied by). The pools, the recorded
commands and the counters are the test's own. A joined recording that holds its pages makes a plan without copy regions
(each value), made with them at the next recording that copies.

1. Random runs (readback notes, submissions with small and large steps of mirror_epoch, so pages go; imports in and out of
   the table, mirrors and shadows made and given back, with and without pools_gen bumped, a pool's range changed, the
   shadows' sync list cleared, recordings joined to an open submission or not, RX_VK_FOLLOW_STORES unset and set): before
   each refresh the state is saved, and each of the three refreshes runs from it. Their result, the commands they record
   (barriers, copies with their regions, the span's counts) and what they leave (rb_pages, shadow_synced and its count,
   st_rb_refresh, st_rb_held) must be the same, and check must count no mismatch. Beside the comparison, what a refresh
   must do on its own: the copies after a full barrier, all into the recording's own upload command buffer (each step's
   its own), and with RX_VK_FOLLOW_STORES a recording joined to its open submission records none (each value); =0 in a
   joined recording makes no copy regions (--fixed); =0's copies into the mirrors are each readback page's, from its
   import's buffer to its mirror at the page's own offset (a model of the world, not the cut source), and made wherever
   the refresh must copy (no mirror-less skip, no joined recording), and every mirrored pool with a shadow has it synced
   from its mirror with the same regions (a sparse shadow, RX_VK_SHADOW_SPARSE, only those in its blocks with memory,
   which are bound and unbound as the runs go), after a barrier recorded after its mirror's copy, and no mirror copied into
   after a sync read it, and nothing copied into but the mirrors and the shadows, and the pages noted synced exactly those
   the syncs copied, the pages refreshed and held counted a page a page (st_rb_refresh, st_rb_held: from the model of the
   world too), the span's counts those of the copies into the mirrors recorded in it (regions and bytes); each
   refresh that plans counts one plan, kept or made with the switch on, made with =0 and check,
   and check compares wherever the switch's 1 keeps its plan (a joined recording's too), its count of the plans
   compared that copy pages the fixture's own. --fixed also runs rb_plan_same on plans unlike in one field, each it
   compares, and reads 600 pages in turn, one a submission, none let go: the plan made once all are noted is kept (its
   oldest read found again by a walk of the pages), each refresh as the one planned each time; then the same with check
   beside 1, from the same state each refresh, and page 0 no longer read: check compares exactly where 1 keeps its plan,
   through its oldest read's date passing (the walk), its plan made again once, when page 0 goes, no mismatch; and a
   joined recording's plan has no copy regions, the next recording that copies makes them, then keeps them, and a held
   one after it makes none (check: none made, none counted as copying). The random runs' pages are above 4 GB.
   rb_plan_same compares the copy regions only where both plans have them.
2. Broken variants, cut from the same source and changed here, must be caught: a kept plan that ignores a pool's change,
   a prune, an import coming into the table or leaving it, a new readback page. Each must differ from the plan made at every refresh, and
   check must count mismatches for it. And ones the comparison cannot see (the three refreshes share one source): copies
   with no barrier before them, =0 making a joined recording's copy regions, a recording never joined, copies into the
   first recording's upload command buffer, copies into the mirrors at offset 0, a return before the copies are
   recorded, check's plans counted kept, only the first pool's shadow synced, the shadows synced with no barrier when more
   than one pool copies, each pool's shadow synced before its mirror's copy, the span's count reset only in check;
   check's summary every second, once, only with pages left, or logged by =0 and 1 too, saying zeros, its first
   mismatch logged at the second or at the next refresh (the fixture marks the refresh that found it; each with a kept
   plan that ignores a new readback page), the merged copies counted as the pages refreshed, a joined recording's pages
   held counted as one, a copy into a guest buffer too, the span's bytes counted twice, rb_plan_same comparing no copy's size
   (--fixed), no comparison in a joined recording, a sparse
   shadow's pages noted synced from the regions asked, the plan made again when its oldest read's
   date passes though no page is old enough (--fixed), the plan's oldest read dated at the walk's submission, not
   the oldest read's (--fixed: caught by check's mismatch count, which only a plan check keeps can see), a joined
   recording's plan kept for the next recording that copies (--fixed), the plans compared all counted as copying pages, a summary with no mismatch
   counted (with the same), a mismatch counter stopping at one (with the same), the summary skipped with no mirror or
   logged late (its time rounded up), the plans checked counted twice, the sparse shadows skipped. Check's lines say what
   it counted when they are logged (with the plans compared that copy pages, the buffer mirrors' policy and how many), in the random runs (on a clock of their own: a summary every 5 steps, each one logged
   at the step it is due) too, and its mismatch and checked counters are the fixture's own counts of the plans that
   differed and were compared. The source checks read the code without comments: imported_take, the table's
   only way out, counts each import it takes (imports_taken), its body exactly (the count removed, after its return,
   under an if, commented out: caught), and nothing else takes an import out.
3. The switch read by value: unset and 1 on, 0/off/false/no off, check and 2 check; one log line for any number of reads.
4. A timing loop: a frame of 4 recordings over 512 readback pages in 64 imports, ns per refresh each way, and the
   refresh's own sampled timings (every 16th refresh that plans) of the plans kept and made.

The fixture is compiled with the CRT's deprecation warnings off (MSVC's CRT deprecates getenv and sscanf).

python -I -B tests/test_rb_refresh_plan.py [--cxx clang++]   (default: $CXX, else clang++)
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <tuple>
#include <unordered_map>
#include <vector>
#include "compat/longshot_env.h"   // (env_on, env_value_off: the switches' one rule)
#define CHECK(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
namespace fx {
constexpr uint64_t kPageShift = 12;
using VkBuffer = uint64_t;
using VkCommandBuffer = uint64_t;
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
struct Pool {
    uint64_t lo = 0, hi = 0;
    VkBuffer buffer = 0;
    enum : uint8_t { MIRROR_NONE, MIRROR_WANTED, MIRROR_ON, MIRROR_REFUSED } mstate = MIRROR_NONE;
    VkBuffer mirror = 0;
    VkBuffer shadow = 0;
    bool shadow_sparse = false;   // (whole shadows here: RX_VK_SHADOW_SPARSE's, shadow_sync_copy's other path, are a device's)
    struct { uint64_t alignment = 1; } shadow_req;
    std::vector<void*> shadow_blocks;
};
std::map<uint64_t, Pool> imported;
std::atomic<uint64_t> pools_gen{1};
uint64_t imports_taken = 0;   // (imported_take's count)
std::mutex pools_mu;
uint64_t mirror_epoch = 1;
bool mirror_upload = false;
int64_t st_mirrors = 1, st_mirrors_freed = 0;
bool mirrors_policy = true;   // (dev.policy.mirrors: buffer_mirrors)
bool mirror_on() { return mirrors_policy; }
std::unordered_map<uint32_t, uint64_t> rb_pages;
std::atomic<int64_t> st_rb_refresh{0}, st_rb_held{0};
thread_local uint64_t rb_joined = 0;
struct ShadowSynced { uint64_t lo, page; VkBuffer shadow; };
std::vector<ShadowSynced> shadow_synced;
struct { int64_t sync_pages = 0; } st_lfx;
int64_t fake_now_ms = -1;   // (the log case's clock; -1: the real one)
int64_t import_now_ms() {
    if (fake_now_ms >= 0) return fake_now_ms;
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// (check's counters, defined by the cut source below: what its lines must say when they are logged)
extern std::atomic<int64_t> st_rb_plan_made, st_rb_plan_checked, st_rb_plan_mismatches, st_rb_plan_copying;
int logged = 0, summaries = 0, summaries_wrong = 0, summaries_mismatched = 0, firsts = 0, firsts_late = 0;   // (summaries: check's 5-second line)
int summaries_due = 0;        // (the random runs' model of rb_plan_log: a summary due every 5 s of their clock)
int64_t summary_due_ms = 0;   // (as its logged_ms, from 0)
int64_t plan_differed = 0;    // (rb_plan_same's false answers, the fixture's own count: check's mismatches)
int64_t plan_compared = 0;    // (rb_plan_same's calls: check's plans checked)
int64_t plan_copying = 0;     // (... of them, those whose plan made now copies a page: check's count of them)
int64_t refresh_runs = 0;     // (run()'s refreshes, counted as each begins)
int64_t first_found_at = -1;  // (the refresh whose comparison found the first plan that differed)
void logf(const char* f, ...) {   // (counted and read; only check's first mismatch printed)
    logged++;
    char line[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(line, sizeof line, f, a);
    va_end(a);
    if (std::strstr(f, "kept plans checked")) {   // (its counts: the counters' now)
        summaries++;
        long long c = -1, m = -1, k = -1, n = -1, live = -1;
        char policy[4] = {};
        if (std::sscanf(line, "vk: RX_VK_RB_REFRESH_PLAN=check: %lld kept plans checked, %lld mismatches (plans made %lld: one a "
                        "refresh); %lld of the plans checked copy pages; buffer mirrors %3[^,], %lld made and not freed", &c, &m, &k,
                        &n, policy, &live) != 6 ||
            c != st_rb_plan_checked.load() || m != st_rb_plan_mismatches.load() || k != st_rb_plan_made.load() ||
            n != st_rb_plan_copying.load() || std::strcmp(policy, mirror_on() ? "on" : "off") || live != st_mirrors - st_mirrors_freed)
            summaries_wrong++;
        if (st_rb_plan_mismatches.load()) summaries_mismatched++;
    }
    if (std::strstr(line, "first mismatch")) {   // (logged at the first: the count 1 now)
        firsts++;
        if (st_rb_plan_mismatches.load() != 1 || first_found_at != refresh_runs) firsts_late++;   // (in the refresh that found it)
        std::printf("%s\n", line);
    }
}
// (what a refresh records, in order; off for the timing loop)
bool tracing = true;
std::vector<uint64_t> trace;
volatile uint64_t sink = 0;
enum : uint64_t { T_UPLOAD = 1ull << 60, T_FULL, T_TRANSFER, T_COPY, T_SPAN, T_SPAN_END };
void tok(uint64_t v) { if (tracing) trace.push_back(v); }
VkCommandBuffer upload_cb = 7;   // (the recording's own upload command buffer: random_runs gives each step its own)
VkCommandBuffer upload_command_buffer() { tok(T_UPLOAD); return upload_cb; }
void full_barrier(VkCommandBuffer cmd, const char* = nullptr) { tok(T_FULL), tok(cmd); }
void transfer_barrier(VkCommandBuffer cmd) { tok(T_TRANSFER), tok(cmd); }
void vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* r) {
    sink = sink + n + r[0].srcOffset;
    if (!tracing) return;
    tok(T_COPY), tok(cmd), tok(src), tok(dst), tok(n);
    for (uint32_t i = 0; i < n; i++) tok(r[i].srcOffset), tok(r[i].dstOffset), tok(r[i].size);
}
struct GprofSpan {
    int items = 1;   // (as vk_gprof.h's: a refresh that does not reset it counts one too many)
    uint64_t bytes = 0;
    GprofSpan(VkCommandBuffer cmd, const char*) { tok(T_SPAN), tok(cmd); }
    ~GprofSpan() { tok(T_SPAN_END), tok((uint64_t)items), tok(bytes); }
};
@SOURCE@
}
using namespace fx;

struct State {
    std::unordered_map<uint32_t, uint64_t> pages;
    std::vector<ShadowSynced> synced;
    int64_t sync_pages, refreshed, held;
};
State save() { return {rb_pages, shadow_synced, st_lfx.sync_pages, st_rb_refresh.load(), st_rb_held.load()}; }
void load(const State& s) {
    rb_pages = s.pages, shadow_synced = s.synced, st_lfx.sync_pages = s.sync_pages;
    st_rb_refresh = s.refreshed, st_rb_held = s.held;
}
bool same(const State& a, const State& b) {
    if (a.pages != b.pages || a.synced.size() != b.synced.size() || a.sync_pages != b.sync_pages || a.refreshed != b.refreshed ||
        a.held != b.held)
        return false;
    for (size_t i = 0; i < a.synced.size(); i++)
        if (a.synced[i].lo != b.synced[i].lo || a.synced[i].page != b.synced[i].page || a.synced[i].shadow != b.synced[i].shadow)
            return false;
    return true;
}
struct Out {
    bool ret;
    std::vector<uint64_t> cmds;
    State after;
};
Out run(bool (*refresh)(VkCommandBuffer)) {
    trace.clear();
    Out o;
    refresh_runs++;
    o.ret = refresh(5);
    o.cmds = trace;
    o.after = save();
    return o;
}
bool same(const Out& a, const Out& b) { return a.ret == b.ret && a.cmds == b.cmds && same(a.after, b.after); }

// ---- the random runs ----
constexpr uint64_t kBase = 0x110000000, kWindow = 512;   // (the pages the pools and the readbacks fall in: above 4 GB)
std::mt19937_64 rng;
uint64_t pick(uint64_t n) { return n ? rng() % n : 0; }
bool chance(unsigned pct) { return pick(100) < pct; }
std::deque<std::map<uint64_t, Pool>::node_type> retired;   // (a pool out of the table stays alive, as retired_pools keeps it)
uint64_t handles = 0x100;
void shadow_make(Pool& p) {   // (a shadow: whole, or sparse with some of its 16 KB blocks given memory, RX_VK_SHADOW_SPARSE)
    p.shadow = handles++;
    p.shadow_sparse = chance(40);
    p.shadow_req.alignment = p.shadow_sparse ? 4ull << kPageShift : 1;
    p.shadow_blocks.clear();
    for (uint64_t at = 0; p.shadow_sparse && at < p.hi - p.lo; at += p.shadow_req.alignment)
        p.shadow_blocks.push_back(chance(60) ? &p : nullptr);
}
Pool* any_pool() {
    if (imported.empty()) return nullptr;
    auto it = imported.begin();
    std::advance(it, (long)pick(imported.size()));
    return &it->second;
}
void step_world() {
    if (chance(30))
        for (int n = 1 + (int)pick(3); n--;) {   // (a readback: a few small ranges, now and then one too large to be noted)
            const uint64_t guest = kBase + (pick(kWindow + 64) << kPageShift) - (32ull << kPageShift) + pick(4096);
            memory_note_readback(guest, chance(5) ? 0x4001 + pick(0x4000) : 1 + pick(0x4000));
        }
    if (chance(10)) mirror_epoch += chance(8) ? 100 + pick(700) : 1, mirror_upload = true;   // (a submission begins)
    if (chance(6)) mirror_upload = false;   // (... and is over)
    if (chance(5) && imported.size() < 24) {   // (an import comes into the table: pools_gen not bumped, as imported_add)
        Pool p;
        p.lo = kBase + (pick(kWindow) << kPageShift);
        p.hi = p.lo + ((1 + pick(48)) << kPageShift) - (chance(10) ? pick(4000) : 0);
        p.buffer = handles++;
        if (chance(60)) p.mstate = Pool::MIRROR_ON, p.mirror = handles++;
        if (chance(40)) shadow_make(p);
        imported.emplace(p.lo, p);
    }
    if (chance(3) && !imported.empty()) {   // (one leaves it through imported_take: counted, and pools_gen bumped by its callers)
        auto it = imported.begin();
        std::advance(it, (long)pick(imported.size()));
        retired.push_back(imported.extract(it));
        pools_gen++, imports_taken++;
    }
    if (chance(6))
        if (Pool* p = any_pool()) {   // (its mirror: made, given back, wanted, refused; pools_gen bumped or not)
            switch (pick(5)) {
                case 0: p->mstate = Pool::MIRROR_ON, p->mirror = handles++; break;
                case 1: p->mstate = Pool::MIRROR_NONE, p->mirror = 0; break;
                case 2: p->mstate = Pool::MIRROR_WANTED; break;
                case 3: p->mstate = Pool::MIRROR_REFUSED; break;
                default: p->mirror = p->mirror ? 0 : handles++; break;
            }
            if (chance(50)) pools_gen++;
        }
    if (chance(3))
        if (Pool* p = any_pool()) {   // (its shadow made or freed)
            if (p->shadow) p->shadow = 0, p->shadow_sparse = false, p->shadow_blocks.clear();
            else shadow_make(*p);
        }
    if (chance(3))
        if (Pool* p = any_pool(); p && p->shadow_sparse && !p->shadow_blocks.empty()) {   // (a sparse shadow's block bound or not)
            void*& b = p->shadow_blocks[pick(p->shadow_blocks.size())];
            b = b ? nullptr : p;
        }
    if (chance(2))
        if (Pool* p = any_pool()) p->buffer = handles++;   // (its import's buffer)
    if (chance(1))
        if (Pool* p = any_pool()) p->hi = p->lo + ((1 + pick(48)) << kPageShift);   // (its range, in place)
    if (chance(2)) st_mirrors_freed = st_mirrors_freed == st_mirrors ? 0 : st_mirrors;   // (no mirror anywhere, or some)
    if (chance(4)) shadow_synced.clear();   // (the write-back's forget: shadow_synced_known)
    if (chance(1)) mirror_upload = !mirror_upload;
}
bool follow_stores_on() { static const bool v = env_on("RX_VK_FOLLOW_STORES"); return v; }
// (absolute, not from the cut source: the copies into the mirrors as the world says they must be, each mirrored pool's
// readback pages not pruned, from its import's buffer to its mirror at the page's own offset; [lo, hi) runs merged)
using Runs = std::map<std::pair<uint64_t, uint64_t>, std::vector<std::pair<uint64_t, uint64_t>>>;   // ((buffer, mirror): runs)
void merge_runs(Runs& r) {
    for (auto& [k, v] : r) {
        std::sort(v.begin(), v.end());
        size_t n = 0;
        for (size_t i = 1; i < v.size(); i++)
            if (v[n].second == v[i].first) v[n].second = v[i].second;
            else v[++n] = v[i];
        v.resize(v.empty() ? 0 : n + 1);
    }
}
Runs mirror_copies_wanted() {
    Runs w;
    for (const auto& [pg, epoch] : rb_pages) {
        if (epoch + 600 < mirror_epoch) continue;
        const uint64_t g = (uint64_t)pg << kPageShift;
        auto it = imported.upper_bound(g);
        if (it == imported.begin()) continue;
        const Pool& p = std::prev(it)->second;
        if (g >= p.hi || p.mstate != Pool::MIRROR_ON || !p.mirror) continue;
        w[{p.buffer, p.mirror}].push_back({g - p.lo, std::min(g + 4096, p.hi) - p.lo});
    }
    merge_runs(w);
    return w;
}
// (the pages in runs: each a page from its start, the pools' pages aligned, a pool's last one cut at its end)
int64_t pages_of(const Runs& r) {
    int64_t n = 0;
    for (const auto& [k, v] : r)
        for (const auto& [from, to] : v) n += (int64_t)((to - from + 4095) >> kPageShift);
    return n;
}
// (each mirrored pool with a shadow: its mirror's runs, from its mirror into its shadow; a sparse one's only into its
// blocks with memory)
Runs shadow_syncs_wanted(const Runs& mirrored) {
    Runs w;
    for (const auto& [lo, p] : imported)
        if (const auto it = p.shadow ? mirrored.find({p.buffer, p.mirror}) : mirrored.end(); it != mirrored.end()) {
            std::vector<std::pair<uint64_t, uint64_t>> in;
            const uint64_t b = p.shadow_req.alignment;
            for (const auto& [from, to] : it->second)
                for (uint64_t at = from; at < to;) {
                    const uint64_t end = p.shadow_sparse ? std::min(to, (at / b + 1) * b) : to;
                    if (!p.shadow_sparse || (at / b < p.shadow_blocks.size() && p.shadow_blocks[at / b])) in.push_back({at, end});
                    at = end;
                }
            if (!in.empty()) w[{p.mirror, p.shadow}] = in;
        }
    merge_runs(w);
    return w;
}
Runs mirror_copies_made(const std::vector<uint64_t>& cmds, bool shadows = false) {   // (shadows: the shadows' syncs instead)
    std::vector<uint64_t> mirrors;   // (the copies' targets)
    for (const auto& [lo, p] : imported)
        if (shadows ? p.shadow : p.mirror) mirrors.push_back(shadows ? p.shadow : p.mirror);
    Runs got;
    for (size_t i = 0; i + 5 <= cmds.size(); i++) {
        if (cmds[i] != T_COPY) continue;
        const uint64_t src = cmds[i + 2], dst = cmds[i + 3], n = cmds[i + 4];
        CHECK(i + 5 + 3 * n <= cmds.size());
        if (std::find(mirrors.begin(), mirrors.end(), dst) != mirrors.end())
            for (uint64_t k = 0; k < n; k++) {
                const uint64_t so = cmds[i + 5 + 3 * k], dO = cmds[i + 6 + 3 * k], size = cmds[i + 7 + 3 * k];
                CHECK(so == dO && size > 0);   // (the page's own offset in both)
                got[{src, dst}].push_back({so, so + size});
            }
        i += 4 + 3 * n;
    }
    merge_runs(got);
    return got;
}
// (every copy into a mirror or a shadow, none elsewhere; the shadows' syncs, copies into no mirror, each after a barrier
// recorded after every copy into its own mirror, and no copy into a mirror after a sync read it: the mirror's words in
// before they are read)
bool shadows_after_barrier(const std::vector<uint64_t>& cmds) {
    std::vector<uint64_t> mirrors, shadows;
    for (const auto& [lo, p] : imported) {
        if (p.mirror) mirrors.push_back(p.mirror);
        if (p.shadow) shadows.push_back(p.shadow);
    }
    std::vector<uint64_t> unbarriered, read;   // (mirrors copied into since the last barrier; mirrors a sync has read)
    const auto has = [](const std::vector<uint64_t>& v, uint64_t x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    for (size_t i = 0; i < cmds.size();) {
        const uint64_t t = cmds[i];
        if (t == T_COPY) {
            CHECK(i + 5 <= cmds.size());
            const uint64_t src = cmds[i + 2], dst = cmds[i + 3], n = cmds[i + 4];
            if (has(mirrors, dst)) {
                if (has(read, dst)) return false;   // (a sync read this mirror before its copy)
                unbarriered.push_back(dst);
            } else {
                if (!has(shadows, dst)) return false;      // (a copy into neither a mirror nor a shadow)
                if (has(unbarriered, src)) return false;   // (its mirror's copy not behind a barrier yet)
                read.push_back(src);
            }
            i += 5 + 3 * n;
        } else if (t == T_TRANSFER || t == T_FULL) {
            unbarriered.clear(), i += 2;
        } else if (t == T_SPAN) {
            i += 2;
        } else if (t == T_SPAN_END) {
            i += 3;
        } else {
            CHECK(t == T_UPLOAD);
            i += 1;
        }
    }
    return true;
}
// (the refresh span's counts as its end says them: the regions and bytes of the copies into the mirrors recorded in it)
bool span_counts_copies(const std::vector<uint64_t>& cmds) {
    std::vector<uint64_t> mirrors;
    for (const auto& [lo, p] : imported)
        if (p.mirror) mirrors.push_back(p.mirror);
    uint64_t items = 0, bytes = 0;
    bool open = false;
    for (size_t i = 0; i < cmds.size();) {
        const uint64_t t = cmds[i];
        if (t == T_SPAN) {
            CHECK(!open);
            open = true, items = bytes = 0, i += 2;
        } else if (t == T_SPAN_END) {
            CHECK(open && i + 3 <= cmds.size());
            if (cmds[i + 1] != items || cmds[i + 2] != bytes) return false;
            open = false, i += 3;
        } else if (t == T_COPY) {
            CHECK(i + 5 <= cmds.size());
            const uint64_t dst = cmds[i + 3], n = cmds[i + 4];
            CHECK(i + 5 + 3 * n <= cmds.size());
            if (std::find(mirrors.begin(), mirrors.end(), dst) != mirrors.end()) {
                CHECK(open);
                items += n;
                for (uint64_t k = 0; k < n; k++) bytes += cmds[i + 7 + 3 * k];
            }
            i += 5 + 3 * n;
        } else {
            i += t == T_UPLOAD ? 1 : 2;
        }
    }
    return !open;
}
// (the pages the shadows' syncs copied, as shadow_synced must note them: from the recorded copies into the shadows)
std::vector<ShadowSynced> synced_by_copies(const std::vector<uint64_t>& cmds) {
    std::vector<ShadowSynced> v;
    for (size_t i = 0; i < cmds.size();) {
        const uint64_t t = cmds[i];
        if (t != T_COPY) {
            i += t == T_UPLOAD ? 1 : t == T_SPAN_END ? 3 : 2;
            continue;
        }
        const uint64_t dst = cmds[i + 3], n = cmds[i + 4];
        for (const auto& [lo, p] : imported)
            if (p.shadow && p.shadow == dst)
                for (uint64_t k = 0; k < n; k++) {
                    const uint64_t at = cmds[i + 6 + 3 * k], size = cmds[i + 7 + 3 * k];
                    for (uint64_t pg = at >> kPageShift; size && pg <= (at + size - 1) >> kPageShift; pg++) v.push_back({lo, pg, dst});
                }
        i += 5 + 3 * n;
    }
    return v;
}
// (a refresh's notes of the pages synced: those before it kept, then exactly the pages its syncs copied, no other)
bool synced_as_copied(const std::vector<ShadowSynced>& before, const Out& o) {
    const auto key = [](const ShadowSynced& s) { return std::tuple(s.lo, s.page, s.shadow); };
    const auto eq = [&](const ShadowSynced& x, const ShadowSynced& y) { return key(x) == key(y); };
    const auto by = [&](const ShadowSynced& x, const ShadowSynced& y) { return key(x) < key(y); };
    if (o.after.synced.size() < before.size() || !std::equal(before.begin(), before.end(), o.after.synced.begin(), eq))
        return false;
    std::vector<ShadowSynced> added(o.after.synced.begin() + (long)before.size(), o.after.synced.end()), want = synced_by_copies(o.cmds);
    std::sort(added.begin(), added.end(), by), std::sort(want.begin(), want.end(), by);
    return std::equal(added.begin(), added.end(), want.begin(), want.end(), eq);
}
uint64_t unmirrored_seen = 0;   // (the fixture's own count of the refreshes with no mirror anywhere, as each copy's is)
int random_runs(uint64_t seed, int steps, bool broken) {
    rng.seed(seed);
    int64_t differed = 0, refreshes = 0, kept = 0;
    for (int s = 0; s < steps; s++) {
        fake_now_ms = (fake_now_ms < 0 ? 1000000 : fake_now_ms) + 1000;   // (a second a step: check's summary every 5)
        step_world();
        upload_cb = 7 + 2 * (VkCommandBuffer)s;
        memory_rb_recording_begun();
        const State before = save();
        const int64_t k0 = st_rb_plan_kept.load(), m0 = st_rb_plan_made.load();
        const Out on = run(refresh_on);
        const int64_t kept_now = st_rb_plan_kept.load() - k0;   // (1: the plan kept, so check compares this refresh)
        kept += kept_now;
        const int64_t plans = st_rb_plan_kept.load() - k0 + st_rb_plan_made.load() - m0;   // (a refresh that plans: one)
        // (the refresh's guard, modelled on its own: with no page, nothing; with no mirror anywhere, a plan only every 64th time,
        // the pages not read for a while let go then; otherwise a plan at every refresh)
        if (!before.pages.empty() && st_mirrors == st_mirrors_freed) unmirrored_seen++;
        const bool must_plan = !before.pages.empty() && (st_mirrors != st_mirrors_freed || (unmirrored_seen & 63) == 0);
        CHECK(plans == (must_plan ? 1 : 0));
        load(before);
        const Runs want = mirror_copies_wanted();
        const bool must = st_mirrors != st_mirrors_freed && !(follow_stores_on() && mirror_upload);   // (no skip, no join)
        const int64_t k1 = st_rb_plan_kept.load(), m1 = st_rb_plan_made.load();
        const Out off = run(refresh_off);
        CHECK(st_rb_plan_kept.load() == k1 && st_rb_plan_made.load() - m1 == plans);   // (=0: its plan made at every refresh)
        if (must_plan) {   // (=0's plan made: the pages not read for a while gone, every other kept)
            auto left = before.pages;
            std::erase_if(left, [](const auto& kv) { return kv.second + 600 < mirror_epoch; });
            CHECK(off.after.pages == left);
        } else {
            CHECK(off.after.pages == before.pages && !off.ret && off.cmds.empty());
        }
        if (off.ret || must) CHECK(off.ret == !want.empty() && mirror_copies_made(off.cmds) == want);
        // (the counters a page a page, not by the merged copies or the pools: refreshed when copied, held when joined)
        CHECK(off.after.refreshed - before.refreshed == (off.ret ? pages_of(want) : 0));
        CHECK(off.after.held - before.held == (must_plan && follow_stores_on() && mirror_upload ? pages_of(want) : 0));
        if ((off.ret || must) && before.synced.size() <= (1u << 20))   // (every shadow synced as its mirror: none skipped)
            CHECK(mirror_copies_made(off.cmds, true) == shadow_syncs_wanted(want));
        if (before.synced.size() <= (1u << 20)) {   // (the pages noted synced: those the syncs copied, a sparse shadow's bound ones)
            CHECK(synced_as_copied(before.synced, off));
            CHECK(off.after.sync_pages - before.sync_pages == (int64_t)(off.after.synced.size() - before.synced.size()));
        }
        if (follow_stores_on() && mirror_upload)   // (a recording joined to its open submission: its pages held, no copies)
            CHECK(!on.ret && on.cmds.empty() && !off.ret && off.cmds.empty());
        if (off.ret)   // (the copies after a full barrier: the older submissions' write-backs into guest memory first)
            CHECK(off.cmds.size() > 3 && off.cmds[0] == T_UPLOAD && off.cmds[1] == T_FULL && off.cmds[2] == upload_cb);
        CHECK(shadows_after_barrier(off.cmds));   // (the mirrors' copies in before the shadows' syncs read them)
        CHECK(span_counts_copies(off.cmds));      // (the span's regions and bytes: the mirrors' copies recorded)
        for (size_t i = 0; i + 1 < off.cmds.size(); i++)   // (every copy and barrier into this recording's own)
            if (off.cmds[i] == T_COPY || off.cmds[i] == T_FULL || off.cmds[i] == T_TRANSFER) CHECK(off.cmds[i + 1] == upload_cb);
        load(before);
        const int64_t k2 = st_rb_plan_kept.load(), m2 = st_rb_plan_made.load(), c2 = st_rb_plan_checked.load();
        if (fake_now_ms - summary_due_ms >= 5000) summary_due_ms = fake_now_ms, summaries_due++;   // (rb_plan_log's 5 s)
        const Out check = run(refresh_check);
        if (summaries != summaries_due) {   // (each one at the step it is due: none late, early or missing)
            std::fprintf(stderr, "step %d: check's summaries: %d logged, %d due\n", s, summaries, summaries_due);
            return 1;
        }
        CHECK(st_rb_plan_kept.load() == k2 && st_rb_plan_made.load() - m2 == plans);   // (check: the plan it makes, counted made)
        if (!broken) CHECK(st_rb_plan_checked.load() - c2 == kept_now);   // (compared wherever 1 keeps its plan: a joined one too)
        if (follow_stores_on() && mirror_upload) CHECK(!check.ret && check.cmds.empty());
        load(off.after);
        refreshes++;
        if (!same(check, off)) {
            std::fprintf(stderr, "step %d: check's refresh differs from the one planned at every refresh\n", s);
            return 1;
        }
        if (!same(on, off)) {
            differed++;
            if (!broken) {
                std::fprintf(stderr, "step %d (seed %llu): the kept plan's refresh differs from the one planned at every refresh: "
                             "returned %d/%d, %zu/%zu command words, %zu/%zu pages left, %zu/%zu synced\n", s,
                             (unsigned long long)seed, on.ret, off.ret, on.cmds.size(), off.cmds.size(), on.after.pages.size(),
                             off.after.pages.size(), on.after.synced.size(), off.after.synced.size());
                return 1;
            }
        }
    }
    const int64_t mismatches = st_rb_plan_mismatches.load();
    std::printf("seed %llu: %lld refreshes, the plan kept at %lld (%.0f %%), %lld differed, check: %lld checked, %lld mismatches; "
                "%zu pages, %zu pools at the end\n", (unsigned long long)seed, (long long)refreshes, (long long)kept,
                100.0 * (double)kept / (double)refreshes, (long long)differed, (long long)st_rb_plan_checked.load(),
                (long long)mismatches, rb_pages.size(), imported.size());
    if (mismatches != plan_differed || st_rb_plan_checked.load() != plan_compared ||
        st_rb_plan_copying.load() != plan_copying) {   // (each comparison and mismatch once; the plans that copy pages)
        std::fprintf(stderr, "check's counters: %lld mismatches for %lld plans that differed, %lld checked for %lld compared, "
                     "%lld copying for %lld\n", (long long)mismatches, (long long)plan_differed, (long long)st_rb_plan_checked.load(),
                     (long long)plan_compared, (long long)st_rb_plan_copying.load(), (long long)plan_copying);
        return 1;
    }
    if (broken) {
        if (!differed || !mismatches) {
            std::fprintf(stderr, "the broken plan went unseen: %lld refreshes differed, %lld check mismatches\n", (long long)differed,
                         (long long)mismatches);
            return 1;
        }
        if (firsts != 1 || firsts_late) {
            std::fprintf(stderr, "check's first mismatch logged %d times, %d of them not at the first\n", firsts, firsts_late);
            return 1;
        }
        if (summaries_wrong || !summaries_mismatched) {   // (its summaries after a mismatch say it, as all say the counts)
            std::fprintf(stderr, "check's summaries: %d not the counters', %d after a mismatch\n", summaries_wrong,
                         summaries_mismatched);
            return 1;
        }
        std::puts("BROKEN CAUGHT");
        return 0;
    }
    CHECK(mismatches == 0 && firsts == 0 && summaries_wrong == 0 && summaries > 1);
    CHECK(kept > refreshes / 10);   // (the runs reach the kept plan, or they test nothing)
    CHECK(plan_copying > 0 && plan_copying < plan_compared);   // (plans compared that copy pages and some that do not)
    return 0;
}

// ---- the timing loop: 512 pages in 64 imports of 16 MB, a frame a submission of 4 recordings ----
int timing(bool shadows) {
    tracing = false;
    imported.clear(), rb_pages.clear(), shadow_synced.clear();
    pools_gen++, imports_taken++;   // (the table replaced: the kept plans are made again)
    st_mirrors = 1, st_mirrors_freed = 0;
    constexpr uint64_t kLo = 0x80000000, kPool = 16ull << 20;
    for (uint64_t i = 0; i < 64; i++) {
        Pool p;
        p.lo = kLo + i * kPool, p.hi = p.lo + kPool, p.buffer = 0x1000 + i;
        if (i % 4) p.mstate = Pool::MIRROR_ON, p.mirror = 0x2000 + i;
        if (shadows && i % 2) p.shadow = 0x3000 + i;
        imported.emplace(p.lo, p);
    }
    std::vector<std::pair<uint64_t, uint64_t>> reads;   // (8 runs of 48 pages, and 128 pages on their own)
    for (uint64_t r = 0; r < 8; r++) reads.push_back({kLo + (r * 7 + 1) * kPool + (r << 20), 48ull << kPageShift});
    for (uint64_t i = 0; i < 128; i++) reads.push_back({kLo + (i % 64) * kPool + ((i * 37) % 4000) * 4096 + 64, 256});
    double ns[3] = {};
    const char* names[3] = {"0 (planned at every refresh)", "1 (kept)", "check"};
    bool (*refresh[3])(VkCommandBuffer) = {refresh_off, refresh_on, refresh_check};
    constexpr int kFrames = 4000, kParts = 4;
    for (int m = 0; m < 3; m++) {
        int64_t total = 0;
        for (int f = 0; f < kFrames; f++) {
            mirror_epoch++, mirror_upload = true;
            for (const auto& [g, n] : reads)
                for (uint64_t a = g; a < g + n; a += 0x4000) memory_note_readback(a, std::min<uint64_t>(0x4000, g + n - a));
            for (int part = 0; part < kParts; part++) {
                memory_rb_recording_begun();
                shadow_synced.clear();
                const auto t0 = std::chrono::steady_clock::now();
                refresh[m](5);
                total += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            }
            mirror_upload = false;
        }
        ns[m] = (double)total / (kFrames * kParts);
    }
    std::printf("timing (%zu readback pages, 64 imports%s): ns per refresh: %s %.0f, %s %.0f, %s %.0f\n", rb_pages.size(),
                shadows ? ", every other one with a shadow" : "", names[0], ns[0], names[1], ns[1], names[2], ns[2]);
    // (the refresh's own: about a 16th of the refreshes that plan, kept with 1, made with 0 and check)
    CHECK(st_rb_plan_timed[0] > 0 && st_rb_plan_timed[1] > 0);
    std::printf("  the refreshes' own timings (about a 16th of those that plan): kept %lld, %.2f us each; made %lld, %.2f us each\n",
                (long long)st_rb_plan_timed[0], st_rb_plan_ns[0] / 1e3 / st_rb_plan_timed[0], (long long)st_rb_plan_timed[1],
                st_rb_plan_ns[1] / 1e3 / st_rb_plan_timed[1]);
    if (!shadows) {   // (4 recordings a frame, the first making the plan again with 1: those plans made timed too)
        const int64_t made0 = st_rb_plan_timed[1];
        for (int f = 0; f < 1600; f++) {
            imports_taken++;
            for (int part = 0; part < 4; part++) memory_rb_recording_begun(), refresh_on(5);
        }
        CHECK(st_rb_plan_timed[1] > made0);
    }
    return 0;
}

// (=0 in a joined recording, RX_VK_FOLLOW_STORES: the pages counted, held, and no copy regions made, as before the plan)
int fixed_cases() {
    imported.clear(), rb_pages.clear();
    Pool p;
    p.lo = 0x20000000, p.hi = p.lo + (64ull << kPageShift), p.mstate = Pool::MIRROR_ON, p.mirror = 0x77, p.buffer = 0x78;
    imported.emplace(p.lo, p);
    for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
    RbPlan x;
    rb_plan_make(x, false, false);
    CHECK(x.eligible == 8 && x.runs.empty() && x.seen.empty());
    rb_plan_make(x, false, true);
    CHECK(x.eligible == 8 && x.runs.size() == 1 && x.runs[0].pages == 8 && x.runs[0].rs.size() == 1 && x.seen.empty());
    std::puts("PASS fixed: =0 in a joined recording makes no copy regions; with copies, one run of the 8 pages");
    // (rb_plan_same, as cut: two plans alike the same; unlike in one field, each one it compares, not, either way round)
    RbPlan a;
    a.eligible = 3, a.pages = 5, a.copies = true;
    a.runs.push_back({&p, 3, {{0x1000, 0x1000, 0x2000}, {0x8000, 0x8000, 0x1000}}});
    CHECK(rb_plan_same_cut(a, a));
    for (int f = 0; f < 9; f++) {
        RbPlan b = a;
        RbPlan::Run& r = b.runs[0];
        switch (f) {
        case 0: b.eligible++; break;
        case 1: b.pages++; break;
        case 2: b.runs.push_back(RbPlan::Run(r)); break;
        case 3: r.p = nullptr; break;
        case 4: r.pages++; break;
        case 5: r.rs.pop_back(); break;
        case 6: r.rs[1].srcOffset += 0x1000; break;
        case 7: r.rs[1].dstOffset += 0x1000; break;
        default: r.rs[1].size += 0x1000; break;
        }
        CHECK(!rb_plan_same_cut(a, b) && !rb_plan_same_cut(b, a));
        if (f >= 2) {   // (a plan without copy regions, a joined recording's: its runs not compared)
            b.copies = false;
            CHECK(rb_plan_same_cut(a, b) && rb_plan_same_cut(b, a));
        }
    }
    std::puts("PASS fixed: rb_plan_same: two plans alike the same, unlike in any one field it compares not (a copy's size too); "
              "a plan without copy regions compared by its pages alone");
    // (600 pages read in turn, one a submission, the pool as it is: none goes unread for 600 submissions, so once all are
    // noted the plan made then is kept, its oldest read found again by a walk of the pages when that one's date passes; the
    // kept plan's refreshes record and leave what one planned each time does)
    imported.clear(), rb_pages.clear(), shadow_synced.clear();
    p.hi = p.lo + (600ull << kPageShift);
    imported.emplace(p.lo, p);
    st_mirrors = 1, st_mirrors_freed = 0, mirror_upload = false;
    int64_t made_after = 0;
    for (int s = 0; s < 1800; s++) {
        mirror_epoch++;
        memory_note_readback(p.lo + ((uint64_t)(s % 600) << kPageShift), 1);
        memory_rb_recording_begun();
        const State before = save();
        const int64_t m0 = st_rb_plan_made.load();
        const Out on = run(refresh_on);
        if (s >= 600) made_after += st_rb_plan_made.load() - m0;
        load(before);
        CHECK(same(on, run(refresh_off)) && on.ret && on.after.pages.size() == (size_t)std::min(s + 1, 600));
    }
    CHECK(made_after == 0);
    std::puts("PASS fixed: 600 pages read in turn, none let go: the plan made once all are noted is kept (its oldest read "
              "found again by a walk), its refreshes as the ones planned each time");
    // (the same with check beside 1, each from the same state, then page 0 no longer read: check keeps its plan as 1 does,
    // compared at each refresh where 1 keeps its own, through its oldest read's date passing (the walk); made again once,
    // when page 0 goes; and no mismatch, which a plan dated wrongly at the walk would show)
    imported.clear(), rb_pages.clear(), shadow_synced.clear();
    imported.emplace(p.lo, p);
    imports_taken++;   // (a new table: the kept plans made again)
    const int64_t mismatched = st_rb_plan_mismatches.load();
    int64_t made_again = 0;
    for (int s = 0; s < 2400; s++) {
        mirror_epoch++;
        if (s < 1800 || s % 600) memory_note_readback(p.lo + ((uint64_t)(s % 600) << kPageShift), 1);
        memory_rb_recording_begun();
        const State before = save();
        const int64_t k0 = st_rb_plan_kept.load(), c0 = st_rb_plan_checked.load();
        const Out on = run(refresh_on);
        const bool on_kept = st_rb_plan_kept.load() != k0;
        load(before);
        const Out ch = run(refresh_check);
        CHECK(st_rb_plan_mismatches.load() == mismatched);
        CHECK((st_rb_plan_checked.load() != c0) == on_kept && same(on, ch));
        if (s >= 600) made_again += !on_kept;
    }
    CHECK(made_again == 1 && rb_pages.size() == 599);
    std::puts("PASS fixed: check keeps its plan as 1 does (compared where 1 keeps its own, through the walk), made again once "
              "when a page goes, no mismatch");
    // (a joined recording that holds its pages, RX_VK_FOLLOW_STORES: its plan without copy regions, each value; the next
    // recording that copies makes them, and keeps them for the next)
    if (follow_stores_on()) {
        imported.clear(), rb_pages.clear(), shadow_synced.clear();
        imported.emplace(p.lo, p);
        imports_taken++;
        for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
        bool (*refresh[3])(VkCommandBuffer) = {refresh_off, refresh_on, refresh_check};
        for (int m = 0; m < 3; m++) {
            mirror_epoch++, mirror_upload = true;
            memory_rb_recording_begun();
            const int64_t held = st_rb_held.load(), k0 = st_rb_plan_kept.load(), m0 = st_rb_plan_made.load();
            CHECK(!refresh[m](5) && st_rb_held.load() - held == 8 && st_rb_plan_made.load() - m0 == 1);
            mirror_upload = false;
            memory_rb_recording_begun();
            trace.clear();
            CHECK(refresh[m](5) && st_rb_plan_made.load() - m0 == 2 && st_rb_plan_kept.load() == k0);   // (its regions made)
            CHECK(refresh[m](5) && st_rb_plan_kept.load() - k0 == (m == 1 ? 1 : 0));   // (kept with 1, regions and all)
            // (then a held recording again: its plan, fresh, kept (1) or compared (check) with no copy regions made, none
            // counted as copying)
            const int64_t c0 = st_rb_plan_checked.load(), y0 = st_rb_plan_copying.load();
            mirror_epoch++, mirror_upload = true;
            memory_rb_recording_begun();
            CHECK(!refresh[m](5) && st_rb_plan_copying.load() == y0 && st_rb_plan_checked.load() - c0 == (m == 2 ? 1 : 0));
            mirror_upload = false;
        }
        std::puts("PASS fixed: a joined recording's plan has no copy regions; the next recording that copies makes them, "
                  "then keeps them, and a held one after it makes none (RX_VK_FOLLOW_STORES=1)");
    }
    return 0;
}

// (check's summary every 5 s, at every refresh: while plans are made and after the last page went; not sooner; =0 and 1
// log none, with pages to copy or none)
int log_cases() {
    imported.clear(), rb_pages.clear();
    Pool p;
    p.lo = 0x20000000, p.hi = p.lo + (64ull << kPageShift), p.mstate = Pool::MIRROR_ON, p.mirror = 0x77, p.buffer = 0x78;
    imported.emplace(p.lo, p);
    st_mirrors = 1, st_mirrors_freed = 0;
    for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
    fake_now_ms = 1000000;
    const int64_t made = st_rb_plan_made.load();
    CHECK(refresh_check(5) && st_rb_plan_made.load() == made + 1 && summaries == 1);   // (a plan made, its copies: the first)
    fake_now_ms += 4999;
    CHECK(refresh_check(5) && summaries == 1);   // (not within 5 s)
    fake_now_ms += 1;
    CHECK(refresh_check(5) && st_rb_plan_made.load() == made + 3 && summaries == 2);   // (5 s on: again, after plans)
    rb_pages.clear();   // (the last page gone)
    fake_now_ms += 4999;
    CHECK(!refresh_check(5) && summaries == 2);
    fake_now_ms += 1;
    CHECK(!refresh_check(5) && summaries == 3);   // (no page left to copy: logged all the same)
    fake_now_ms += 5000;
    refresh_off(5), refresh_on(5);
    CHECK(summaries == 3);
    for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;   // (pages again)
    fake_now_ms += 5000;
    CHECK(refresh_off(5) && summaries == 3);   // (=0 with pages to copy, 5 s on: no summary)
    fake_now_ms += 5000;
    CHECK(refresh_on(5) && summaries == 3);    // (1: the same)
    mirrors_policy = false, st_mirrors_freed = st_mirrors;   // (buffer_mirrors=Off: said so; the guard's 64th refresh plans)
    fake_now_ms += 5000;
    refresh_check(5);
    CHECK(summaries == 4);
    mirrors_policy = true, st_mirrors_freed = 0;
    CHECK(summaries_wrong == 0 && st_rb_plan_checked.load() > 0);   // (each summary's counts as counted then, not all 0)
    std::puts("PASS log: check's summary every 5 s, not sooner, while plans are made and with no page left to copy, its "
              "counts the counters' then; =0 and 1 log none, with pages to copy or none");
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--fixed")) return fixed_cases();
    if (argc > 1 && !std::strcmp(argv[1], "--log")) return log_cases();
    if (argc > 1 && !std::strcmp(argv[1], "--mode")) {   // (the switch, read twice: one value, one line)
        const int a = rb_plan_mode(), b = rb_plan_mode();
        CHECK(a == b && logged == 1);
        std::printf("MODE %d\n", a);
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--time")) return timing(false) || timing(true);
    const bool broken = argc > 1 && !std::strcmp(argv[1], "--broken");
    for (uint64_t seed = 1; seed <= 4; seed++) {
        imported.clear(), rb_pages.clear(), shadow_synced.clear(), retired.clear();
        pools_gen++, imports_taken++, mirror_epoch += 1000, mirror_upload = false, st_mirrors = 1, st_mirrors_freed = 0;
        if (const int r = random_runs(seed, 4000, broken)) return r;
        if (broken) return 0;
    }
    std::puts("PASS: the kept plan's refreshes record what the plan made at every refresh records");
    return 0;
}
'''

# (the broken plans: each a change to the cut source that must be caught)
BROKEN = {
    "ignores a pool's change": (
        "if (s.p->lo != s.lo || s.p->hi != s.hi || (s.p->mstate == Pool::MIRROR_ON && s.p->mirror) != s.mirrored) return false;",
        "(void)s;"),
    "ignores a prune": ("|| plan.oldest + 600 < mirror_epoch)", ")"),
    "ignores an import coming in": ("plan.pools != imported.size() ||", ""),
    "ignores an import leaving": ("plan.taken != imports_taken ||", ""),
    "ignores a new readback page": ("plan.pages != rb_pages.size() ||", ""),
}
# (broken copies the comparison cannot see, the three refreshes being cut from one source: what, the change, the fixture's
# arguments and environment; each must fail)
ABSOLUTE_BROKEN = {
    "copies with no barrier before them": ("    full_barrier(up);   // (after the older submissions' write-backs", "    // (", [], {}),
    "makes a joined recording's copy regions with =0": ("copied && runs", "copied", ["--fixed"], {}),
    "keeps a joined recording's plan for the next recording that copies": ("rb_plan_fresh(kept) && (kept.copies || hold)",
                                                                          "rb_plan_fresh(kept)", ["--fixed"],
                                                                          {"RX_VK_FOLLOW_STORES": "1"}),
    "dates its oldest read at the walk's submission (seen by check alone)": (
        "        if (oldest + 600 >= mirror_epoch) plan.oldest = oldest;",
        "        if (oldest + 600 >= mirror_epoch) plan.oldest = mirror_epoch;", ["--fixed"], {}),
    "counts every plan check compares as copying pages": ("st_rb_plan_copying += !now.runs.empty();", "st_rb_plan_copying++;", [], {}),
    "makes copy regions for a held recording in check": ("rb_plan_check(kept, fresh, !hold)", "rb_plan_check(kept, fresh, true)",
                                                         ["--fixed"], {"RX_VK_FOLLOW_STORES": "1"}),
    "times only every 16th refresh (one of a frame's four always)": ("(++planned * 0x9E3779B9u) >> 28 == 0",
                                                                    "(++planned & 15) == 0", ["--time"], {}),
    "copies into the first recording's upload command buffer": ("    up = upload_command_buffer();\n",
                                                                "    static const VkCommandBuffer first_up = upload_command_buffer();\n"
                                                                "    up = first_up;\n", [], {}),
    "copies into the mirrors at offset 0": ("rs.push_back({a, a, b - a});", "rs.push_back({a, 0, b - a});", [], {}),
    "returns before recording its copies": ("    if (use.runs.empty()) return false;\n",
                                            "    if (use.runs.empty() || use.eligible) return false;\n", [], {}),
    "logs check's summary only with pages left": (
        "    if (plan_mode == 2) rb_plan_log();   // (before the returns below: what was counted before the last page went is logged)\n"
        "    const bool joined = rb_joined && rb_joined == mirror_epoch;\n    if (rb_pages.empty() || !up) return false;\n",
        "    const bool joined = rb_joined && rb_joined == mirror_epoch;\n    if (rb_pages.empty() || !up) return false;\n"
        "    if (plan_mode == 2) rb_plan_log();\n", ["--log"], {}),
    "logs check's summary every second": ("ms - logged_ms >= 5000", "ms - logged_ms >= 1000", ["--log"], {}),
    "logs check's summary once": ("ms - logged_ms >= 5000) {", "ms - logged_ms >= 5000 && !logged_ms) {", ["--log"], {}),
    "syncs the shadows with no barrier when more than one pool copies": (
        "        if (!shadowed) transfer_barrier(up);", "        if (!shadowed && use.runs.size() == 1) transfer_barrier(up);",
        [], {}),
    "syncs only the first pool's shadow": ("        shadow_sync_copy(up, pp->mirror, *pp, rs);\n    }",
                                           "        shadow_sync_copy(up, pp->mirror, *pp, rs);\n        break;\n    }", [], {}),
    "logs a summary with =0 and 1 too": (
        "    const bool joined = rb_joined && rb_joined == mirror_epoch;\n    if (rb_pages.empty() || !up) return false;\n",
        "    const bool joined = rb_joined && rb_joined == mirror_epoch;\n    if (rb_pages.empty() || !up) return false;\n"
        "    rb_plan_log();\n", ["--log"], {}),
    "syncs each pool's shadow before its mirror's copy": (
        ("        shadow_sync_copy(up, pp->mirror, *pp, rs);\n    }",
         "        vkCmdCopyBuffer(up, pp->buffer, pp->mirror, (uint32_t)rs.size(), rs.data());\n"),
        ("    }",
         "        if (pp->shadow) transfer_barrier(up), shadow_sync_copy(up, pp->mirror, *pp, rs);\n"
         "        vkCmdCopyBuffer(up, pp->buffer, pp->mirror, (uint32_t)rs.size(), rs.data());\n"), [], {}),
    "resets the span's count only in check": ("    gp.items = 0;\n", "    if (plan_mode == 2) gp.items = 0;\n", [], {}),
    "skips the sparse shadows": ("        if (!pp->shadow) continue;\n", "        if (!pp->shadow || pp->shadow_sparse) continue;\n",
                                 [], {}),
    "logs check's summary with no mismatch counted": (
        ("(long long)st_rb_plan_mismatches.load(), (long long)st_rb_plan_made.load(),\n", "plan.pages != rb_pages.size() ||"),
        ("0LL, (long long)st_rb_plan_made.load(),\n", ""), ["--broken"], {}),
    "logs zeros in check's summary": (
        "(long long)st_rb_plan_checked.load(), (long long)st_rb_plan_mismatches.load(), (long long)st_rb_plan_made.load(),\n",
        "0LL, 0LL, 0LL,\n", ["--log"], {}),
    "logs check's first mismatch at the second": (("st_rb_plan_mismatches++ == 0)", "plan.pages != rb_pages.size() ||"),
                                                  ("st_rb_plan_mismatches++ == 1)", ""), ["--broken"], {}),
    "counts check's mismatches up to one": (
        ("st_rb_plan_mismatches++ == 0)", "plan.pages != rb_pages.size() ||"),
        ("(st_rb_plan_mismatches.load() ? st_rb_plan_mismatches.load() : st_rb_plan_mismatches++) == 0)", ""), ["--broken"], {}),
    "logs check's summary late (its time rounded up)": ("logged_ms = ms;", "logged_ms = (ms + 4999) / 5000 * 5000;", [], {}),
    "counts check's plans checked twice": ("st_rb_plan_checked++;", "st_rb_plan_checked += 2;", [], {}),
    "skips check's summary with no mirror": ("    if (plan_mode == 2) rb_plan_log();",
                                             "    if (plan_mode == 2 && st_mirrors != st_mirrors_freed) rb_plan_log();", [], {}),
    "skips the prune with no mirror anywhere": ("if (st_mirrors == st_mirrors_freed && (++unmirrored & 63)) return false;",
                                                "if (st_mirrors == st_mirrors_freed && ++unmirrored != 0) return false;", [], {}),
    "counts check's plans kept": ("(fresh && plan_mode == 1 ? st_rb_plan_kept : st_rb_plan_made)++;",
                                  "(fresh ? st_rb_plan_kept : st_rb_plan_made)++;", [], {}),
    "compares no plan in a joined recording": ("plan_mode == 2 ? rb_plan_check(kept, fresh, !hold) : plan;",
                                                "plan_mode == 2 && !hold ? rb_plan_check(kept, fresh, !hold) : plan;",
                                                [], {"RX_VK_FOLLOW_STORES": "1"}),
    "notes a sparse shadow's pages synced from the regions asked, not those copied": (
        "    for (const VkBufferCopy& r : *use)\n        for (uint64_t pg", "    for (const VkBufferCopy& r : rs)\n        for (uint64_t pg",
        [], {}),
    "counts the merged copies as the pages refreshed": ("        st_rb_refresh += pages;",
                                                        "        st_rb_refresh += (int64_t)rs.size();", [], {}),
    "counts a joined recording's pages held as one": ("        st_rb_held += use.eligible;",
                                                      "        st_rb_held += use.eligible > 0;", [], {"RX_VK_FOLLOW_STORES": "1"}),
    "counts each copy's bytes twice in the span": ("for (const VkBufferCopy& r : rs) gp.bytes += r.size;",
                                                   "for (const VkBufferCopy& r : rs) gp.bytes += 2 * r.size;", [], {}),
    "compares no copy's size": (" || a.rs[k].size != b.rs[k].size", "", ["--fixed"], {}),
    "counts no page synced (st_lfx.sync_pages)": ("shadow_synced.push_back({p.lo, pg, p.shadow}), st_lfx.sync_pages++;",
                                                  "shadow_synced.push_back({p.lo, pg, p.shadow});", [], {}),
    "copies into a guest buffer too": ("        gp.items += (int)rs.size();\n",
                                        "        gp.items += (int)rs.size();\n"
                                        "        vkCmdCopyBuffer(up, pp->buffer, imported.begin()->second.buffer, (uint32_t)rs.size(), "
                                        "rs.data());\n", [], {}),
    "logs check's first mismatch at the next refresh": (
        ("st_rb_plan_mismatches++ == 0)\n        logf(", "    if (!fresh) return kept;\n", "plan.pages != rb_pages.size() ||"),
        ("st_rb_plan_mismatches++ == 0)\n        first_late = true;\n    if (false) logf(",
         "    static bool first_late = false;\n"
         "    if (first_late) first_late = false, logf(\"vk: RX_VK_RB_REFRESH_PLAN=check: the first mismatch, submission %llu\", "
         "(unsigned long long)mirror_epoch);\n    if (!fresh) return kept;\n", ""), ["--broken"], {}),
    "makes its plan again when its oldest read's date passes, none old enough": (
        "        if (oldest + 600 >= mirror_epoch) plan.oldest = oldest;", "        (void)oldest;", ["--fixed"], {}),
    "copies a joined recording's pages (never joined)": ("rb_joined = mirror_upload ? mirror_epoch : 0;", "rb_joined = 0;", [],
                                                         {"RX_VK_FOLLOW_STORES": "1"}),
}


# (rb_plan_same as cut, renamed: the fixture's own wraps it, counting its calls and false answers for check's counters to be
# compared with)
SAME_COUNTED = """bool rb_plan_same(const RbPlan& x, const RbPlan& y) {
    const bool same = rb_plan_same_cut(x, y);
    plan_compared++, plan_differed += !same, plan_copying += !y.runs.empty();   // (y: the plan made now)
    if (!same && plan_differed == 1) first_found_at = refresh_runs;
    return same;
}
"""


def source_of(text):
    """The cut functions, memory_rb_refresh three times (refresh_off, refresh_on, refresh_check: the switch's values)"""
    plan = "\n".join([block(text, "struct RbPlan {") + ";", between(text, "std::atomic<int64_t> st_rb_plan_made", "\n"),
                      between(text, "int64_t st_rb_plan_ns", "\n")] + [
        block(text, marker) for marker in (
            "int rb_plan_mode() {", "void rb_plan_make(RbPlan& plan, bool keep, bool runs = true) {", "bool rb_plan_fresh(RbPlan& plan) {",
            "bool rb_plan_same(const RbPlan& x, const RbPlan& y) {", "const RbPlan& rb_plan_check(const RbPlan& kept, bool fresh, bool runs) {",
            "void rb_plan_log() {")])
    same_head, check_head = "bool rb_plan_same(const RbPlan& x, const RbPlan& y) {", "const RbPlan& rb_plan_check(const RbPlan& kept, bool fresh, bool runs) {"
    if plan.count(same_head) != 1 or plan.count(check_head) != 1:
        raise SystemExit("rb_plan_same or rb_plan_check no longer cut as `%s`, `%s`: update this check" % (same_head, check_head))
    plan = plan.replace(same_head, same_head.replace("rb_plan_same", "rb_plan_same_cut")).replace(check_head, SAME_COUNTED + check_head)
    helpers = "\n".join(block(text, marker) for marker in (
        "void memory_note_readback(uint64_t guest, uint64_t size) {", "void memory_rb_recording_begun() {",
        "void shadow_sync_copy(VkCommandBuffer up, VkBuffer src, Pool& p, const std::vector<VkBufferCopy>& rs) {"))
    refresh = block(text, "bool memory_rb_refresh(VkCommandBuffer up) {")
    head, mode = "bool memory_rb_refresh(VkCommandBuffer up) {", "static const int plan_mode = rb_plan_mode();"
    if refresh.count(head) != 1 or refresh.count(mode) != 1:
        raise SystemExit("memory_rb_refresh no longer reads its plan's switch as `%s`: update this check" % mode)
    copies = [refresh.replace(head, "bool refresh_%s(VkCommandBuffer up) {" % name).replace(mode, "static const int plan_mode = %d;" % m)
              for name, m in (("off", 0), ("on", 1), ("check", 2))]
    return "\n".join([plan, helpers] + copies)


def build(cxx, source, exe):
    src = exe.with_suffix(".cpp")
    src.write_text(FIXTURE.replace("@SOURCE@", source), encoding="utf-8")
    # (_CRT_SECURE_NO_WARNINGS: MSVC's CRT deprecates getenv and sscanf, as the game's own Windows build passes)
    subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-D_CRT_SECURE_NO_WARNINGS", "-I", str(ROOT / "gpu/vk"),
                    "-o", str(exe), str(src)], check=True)


def top_level_statement(body, at):
    """whether the statement at `at` in a function's text (from the previous function's end) is at the function's top level
    (one brace deep) and starts a statement (not the body of an if or a loop without braces)"""
    depth = body[:at].count("{") - body[:at].count("}")
    before = body[:at].rstrip()
    return depth == 1 and (not before or before[-1] in ";{}")


TAKE_BODY = "{ live_reach.remove(it->second.hi - it->second.lo); imports_taken++; return imported.extract(it); }"
# (the table's calls that take nothing out; extract only in imported_take, above)
TABLE_CALLS = ("extract", "emplace", "insert", "try_emplace", "find", "upper_bound", "lower_bound", "begin", "end", "size",
               "count", "empty")


def strip_comments(text):
    """the code with each comment a space (return/**/x stays two words), its string and character literals kept whole,
    prefixed (L'"') or escaped (a // or /* in one is not a comment; the sources hold no raw string literals)"""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|(?<!\w)(?:u8|[uUL])?\'(?:\\.|[^\'\\\n])+\'|/\*.*?\*/|//[^\n]*',
                  lambda m: " " if m.group(0)[0] == "/" else m.group(0), text, flags=re.S)   # (a comment: a space)


def wiring_problems(text):
    """what the fixture cannot see in vk_memory.cpp as the game builds it: an import leaving the table uncounted (the kept
    plan, which compares imports_taken, would read its Pool*: imported_take counts each, at its top level; pools_gen, which
    the plan does not read, is its callers' as on main), the refresh span's count not reset, and a plan making the copies a
    joined recording holds"""
    p = []
    text = strip_comments(text)   # (the code: a bump commented out is none, a // in a string literal no comment)
    # (imported_take: the table's only way out, test_import_reach; it counts each import it takes, before its return)
    take = block(text, "std::map<uint64_t, Pool>::node_type imported_take(")
    if re.sub(r"\s+", "", take[take.find("{"):]) != re.sub(r"\s+", "", TAKE_BODY):
        p.append("imported_take: not exactly %s (each import taken out counted, imports_taken)" % TAKE_BODY)
    if len(re.findall(r"\bimported\s*\.\s*(?:extract|erase)\s*\(", text)) != 1 or "imported.extract(" not in take:
        p.append("an import taken out of the table elsewhere than imported_take")
    # (every other use of the table finds, walks, counts or adds, however spelled: none takes an import out, as erase_if,
    # clear or a swap would without imported_take's count)
    plain = re.sub(r'"(?:\\.|[^"\\\n])*"', '""', re.sub(r"'(?:\\.|[^'\\\n])'", "''", text, flags=re.S),
                   flags=re.S)   # (a log's words aside, a string continued on the next line too)
    for m in re.finditer(r"\bimported\b", plain):
        call = re.match(r"imported\s*\.\s*(\w+)\s*\(", plain[m.start():])
        if call and call.group(1) in TABLE_CALLS:
            continue
        if re.search(r"\bfor\s*\(\s*(?:const\s+)?auto\s*&{0,2}\s*(?:\[[^\]]*\]|\w+)\s*:\s*$", plain[:m.start()]) and \
                re.match(r"imported\s*\)", plain[m.start():]):
            continue   # (a range for: walked)
        if re.search(r"std::map<uint64_t,\s*Pool>\s*$", plain[:m.start()]) and re.match(r"imported\s*;", plain[m.start():]):
            continue   # (its declaration)
        p.append("the table used otherwise than to find, walk, count or add (an import taken out uncounted?): %r"
                 % plain[max(0, m.start() - 40):m.start() + 40])
        break
    refresh = block(text, "bool memory_rb_refresh(VkCommandBuffer up) {")
    for need in ("gp.items = 0;", "rb_plan_make(plan, plan_mode != 0, !hold);"):
        if need not in refresh:
            p.append("memory_rb_refresh: %s missing" % need)
    if "x.pages != y.pages" not in block(text, "bool rb_plan_same(const RbPlan& x, const RbPlan& y) {"):
        p.append("rb_plan_same: the pages left after the prune not compared (check mode would miss a missed prune)")
    return p


def test_wiring(text):
    problems = wiring_problems(text)
    if problems:
        raise SystemExit("vk_memory.cpp:\n  " + "\n  ".join(problems))
    take = block(text, "std::map<uint64_t, Pool>::node_type imported_take(")
    refresh = block(text, "bool memory_rb_refresh(VkCommandBuffer up) {")
    bump = "    imports_taken++;\n"
    controls = (("imported_take without its count", text.replace(take, take.replace(bump, "", 1), 1)),
                ("imported_take's count after its return", text.replace(take, take.replace(bump, "", 1).replace(
                    "    return imported.extract(it);\n", "    return imported.extract(it);\n    imports_taken++;\n", 1), 1)),
                ("the span's count not reset", text.replace(refresh, refresh.replace("gp.items = 0;", "", 1), 1)),
                ("imported_take's count under an if", text.replace(take, take.replace(bump, "    if (it->second.hi > it->second.lo) "
                                                                                            "imports_taken++;\n", 1), 1)),
                ("imported_take's count commented out", text.replace(take, take.replace(bump, "    // imports_taken++;\n", 1), 1)),
                ("an import taken out elsewhere", text + "\nvoid drop_first() { imported.erase(imported.begin()); }\n"),
                ("imports taken out by erase_if", text + "\nvoid drop_all() { std::erase_if(imported, [](auto&) { return true; }); }\n"),
                ("the table cleared", text + "\nvoid drop_all() { imported.clear(); }\n"),
                ("the table swapped out", text + "\nvoid drop_all() { std::map<uint64_t, Pool> o; std::swap(imported, o); }\n"),
                ("the table assigned", text + "\nvoid drop_all() { imported = {}; }\n"),
                ("the table cleared through a ternary's reference",
                 text + "\nvoid drop_all(bool s) { auto& table = (s ? spare : imported); table.clear(); }\n"),
                ("the table aliased after a // in a string literal",
                 text + '\nvoid drop_all() { logf("vk: see https://example"); auto& table = imported; table.clear(); }\n'),
                ("the table aliased after a wide character literal holding a quote and a // in a string literal",
                 text + "\nvoid drop_all(wchar_t c) { if (c == L'\"') { logf(\"https://example.com\"); } auto& table = imported; "
                        "table.clear(); }\n"),
                ("the table returned by reference with a comment joining return to its name",
                 text + "\nstd::unordered_map<uint64_t, Pool>& table_of() { return/**/imported; }\n"
                        "void drop_all() { table_of().clear(); }\n"),
                ("the table aliased between two log strings, the first continued on the next line",
                 text + '\nvoid drop_all() { logf("vk: one \\\n line"); auto& table = imported; table.clear(); '
                        'logf("vk: done"); }\n'),
                ("the table aliased between a /* and a */ in string literals",
                 text + '\nvoid drop_all() { logf("vk: /*"); auto& table = imported; table.clear(); logf("*/"); }\n'),
                ("check comparing no pages", text.replace(" || x.pages != y.pages", "", 1)))
    for what, t in controls:
        if t == text or not wiring_problems(t):
            raise SystemExit("the wiring check passed a source with %s" % what)
    print("PASS wiring: imported_take, the only way out, counts each import it takes (exactly); the span's count reset; no plan "
          "makes a joined recording's held copies; check compares the pages after the prune")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    parser.add_argument("--source", type=Path, default=ROOT / "gpu/vk/vk_memory.cpp")
    args = parser.parse_args()
    text = args.source.read_text(encoding="utf-8")
    test_wiring(text)
    source = source_of(text)
    base_env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_RB_REFRESH_PLAN", "RX_VK_FOLLOW_STORES")}
    with tempfile.TemporaryDirectory(prefix="rb-plan-") as d:
        exe = Path(d) / "rb_plan.exe"
        build(args.cxx, source, exe)
        for follow in ("", "1"):   # (RX_VK_FOLLOW_STORES: a joined recording's pages held instead)
            env = dict(base_env, **({"RX_VK_FOLLOW_STORES": follow} if follow else {}))
            print("RX_VK_FOLLOW_STORES=%s:" % (follow or "(unset)"))
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=300, env=env)
            print(r.stdout, end="")
            if r.returncode:
                print(r.stderr, end="", file=sys.stderr)
                raise SystemExit("the kept plan's refreshes differ (RX_VK_FOLLOW_STORES=%s)" % follow)
        for value, want in ((None, 1), ("", 1), ("1", 1), ("on", 1), ("yes", 1), ("0", 0), ("off", 0), ("FALSE", 0), ("no", 0),
                            ("check", 2), ("2", 2)):
            env = dict(base_env, **({"RX_VK_RB_REFRESH_PLAN": value} if value is not None else {}))
            r = subprocess.run([str(exe), "--mode"], capture_output=True, text=True, timeout=60, env=env)
            if r.returncode or ("MODE %d" % want) not in r.stdout:
                print(r.stdout + r.stderr, file=sys.stderr)
                raise SystemExit("RX_VK_RB_REFRESH_PLAN=%r is not read as %d, once" % (value, want))
        print("RX_VK_RB_REFRESH_PLAN: unset and 1 on, 0/off/false/no off, check and 2 check, read once")
        for follow in ("", "1"):   # (RX_VK_FOLLOW_STORES=1: a joined recording's plan too)
            r = subprocess.run([str(exe), "--fixed"], capture_output=True, text=True, timeout=60,
                               env=dict(base_env, **({"RX_VK_FOLLOW_STORES": follow} if follow else {})))
            print(r.stdout, end="")
            if r.returncode:
                print(r.stderr, end="", file=sys.stderr)
                raise SystemExit("the fixed cases failed (RX_VK_FOLLOW_STORES=%s)" % (follow or "unset"))
        r = subprocess.run([str(exe), "--log"], capture_output=True, text=True, timeout=60, env=base_env)
        print(r.stdout, end="")
        if r.returncode:
            print(r.stderr, end="", file=sys.stderr)
            raise SystemExit("the log case failed")
        for name, (old, new, arg, env_add) in ABSOLUTE_BROKEN.items():   # (caught by what a refresh must do, not by the comparison)
            broken = source
            for o, n in zip(*((old, new) if isinstance(old, tuple) else ((old,), (new,)))):   # (one change or several)
                if not broken.count(o):
                    raise SystemExit("the broken copy '%s' cannot be made: `%s` is not in the cut source" % (name, o))
                broken = broken.replace(o, n)
            bad = Path(d) / ("absolute_%d.exe" % list(ABSOLUTE_BROKEN).index(name))
            build(args.cxx, broken, bad)
            r = subprocess.run([str(bad)] + arg, capture_output=True, text=True, timeout=300, env=dict(base_env, **env_add))
            if not r.returncode:
                raise SystemExit("a refresh that %s was not caught" % name)
            print("broken: a refresh that %s: caught (%s)" % (name, (r.stderr.strip().splitlines() or ["?"])[-1]))
        for name, (old, new) in BROKEN.items():
            if source.count(old) != 1:
                raise SystemExit("the broken plan '%s' cannot be made: `%s` is not in the cut source once" % (name, old))
            bad = Path(d) / ("broken_%d.exe" % list(BROKEN).index(name))
            build(args.cxx, source.replace(old, new), bad)
            r = subprocess.run([str(bad), "--broken"], capture_output=True, text=True, timeout=300, env=base_env)
            if r.returncode or "BROKEN CAUGHT" not in r.stdout:
                print(r.stdout + r.stderr, file=sys.stderr)
                raise SystemExit("a kept plan that %s was not caught" % name)
            seed = next(line for line in r.stdout.splitlines() if line.startswith("seed "))
            print("broken: a kept plan that %s: caught (%s)" % (name, seed))
        r = subprocess.run([str(exe), "--time"], capture_output=True, text=True, timeout=300, env=base_env)
        print(r.stdout, end="")
        if r.returncode:
            print(r.stderr, end="", file=sys.stderr)
            raise SystemExit("the timing loop failed")
    print("PASS: memory_rb_refresh's kept plan records the same copies as the plan made at every refresh")


if __name__ == "__main__":
    main()
