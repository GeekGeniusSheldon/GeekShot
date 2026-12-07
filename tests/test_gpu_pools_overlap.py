"""A memory pool the game still uses stays in the renderer's pool table, and every address inside one finds a pool that holds
it (host/nvdrv.c hos_gpu_pools, gpu/vk/vk_memory.cpp GuestPool and the table's lookups).

The renderer imports guest memory for the GPU by the game's memory pools. memory_sync asks the host for them
(hos_gpu_pools), aligns them outwards and keeps them sorted by start; the lookups (pool_lookup, game_pool_of,
gpu_pool_piece, import_in_background, memory_note_texture_upload, prefetch_chunks) took the last pool starting at or
below an address. Two things lost a pool the game still used:

- The host listed the pools from the GPU mappings, which are keyed by their start and which a pool made over another's
  memory rewrites. A pool made at a live pool's start took over its entry, and the first pool's finalize then removed
  it: the second pool, still live, was gone from the list (and while both lived, the longer one's tail). Two pools of
  the same range: the first one's finalize removed both. A pool whose range took in a live pool's start dropped that
  entry for good, and the outer pool's finalize then left neither.
- The pools may overlap, and the lookups took the last pool starting at or below an address alone. With a short pool
  starting inside a longer one, an address in the longer one past the short one's end found the short one, and so no
  pool; so did a range from inside the short one past its end.

A binding in such a pool got no import (gpu_buffer's empty answer), and the pool table's other readers (the sparse
mirrors, mirrors_trim, the capture's pool ranges) took its memory for memory no pool holds. Also, both readers of
hos_gpu_pools asked for at most 8192 pools and left the highest ones out past that.

Since the host counts the pools by range, a pool object the game finalized twice took a second live pool of the same
range out of the list (nvnMemoryPoolFinalize untracked whatever its object still named).

The host fixture is host/nvdrv.c's GPU address-space section as it is (the mappings, hos_gpu_track, hos_gpu_pools),
and host/nvn_native.c's nvnMemoryPoolFinalize as it is, with stand-ins for the lock, the log and the virtual pools.
It runs named sequences, a thousand pools, a random sequence of up to 700 at once and a pool object finalized twice,
and after every step compares what hos_gpu_pools lists with the live pools counted by original range: each listed
once, in address order, including unaligned pools around the 64 MB capture limit.

The renderer fixture is vk_memory.cpp's GuestPool, memory_sync, game_pool_of and gpu_pool_piece as they are, fed pool
lists by a stand-in host: disjoint, adjacent, nested (one and several inside one), the same start, overlapping, a chain,
a duplicate, pools that overlap only once aligned, a staircase (each pool past the last one's start, alone and inside a
long one) and 9000 pools. For every 4 KB page around them (its first and last
byte), and for ranges from each page, the lookups must find the pool a lookup took when it held the address (the last
one starting at or below it, by start and then end), and when that one doesn't hold it, the last pool below it that
does; and none where none does. Where the source has GuestPool::holding and GuestPool::overlapping, they are run on the
ranges, and the source check holds every lookup of the table to them.

python -I -B tests/test_gpu_pools_overlap.py [--cc gcc] [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from compiler_command import parse_compiler   # noqa: E402
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

HOST_CASES = ["same-start", "same-range", "inside", "outer-first", "ioctl-map", "order", "capture-limit", "cap",
              "many", "random", "finalize-twice"]
RENDERER_CASES = ["disjoint", "adjacent", "nested", "nested-many", "same-start", "overlap", "chain", "duplicate", "aligned",
                  "staircase", "staircase-over", "cap"]

HOST_FIXTURE = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* (stand-ins for what the section calls: no lock, no log, no page bitmap) */
typedef long LONG;
#define InterlockedIncrement(p) (++*(p))
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
static int env_on(const char *name) { (void)name; return 0; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
void hos_gpu_pages_set(uint64_t guest, uint64_t size) { (void)guest; (void)size; }

/* ACTUAL */

/* (stand-ins for what nvnMemoryPoolFinalize calls: guest pointers are host pointers here, and no pool is virtual) */
typedef struct { uint64_t x[31]; } Ctx;
#define NV(name) static void n_##name(Ctx *c, void *u_)
#define P(i) ((void *)(uintptr_t)c->x[i])
#define NVN_MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define NVN_MEMORY_POOL_FLAGS_VIRTUAL 0x200u
#define VPAGE 0x10000ull
typedef int SRWLOCK;
#define AcquireSRWLockExclusive(l) ((void)(l))
#define ReleaseSRWLockExclusive(l) ((void)(l))
/* NVN_POOL */
struct nvn_vmap { uint64_t gpu, size; uint64_t *page; uint32_t *run; struct nvn_vmap *next; };
static struct nvn_vmap *vmaps, *dead_vmaps;
static SRWLOCK vmap_lock;
static LONG vmap_gen;
static struct nvn_vmap *pool_vmap(const nvn_pool *o) { (void)o; return NULL; }
static void rx_nvn_vmap_changing(uint64_t gpu, uint64_t size) { (void)gpu; (void)size; }
static void game_prompts_pool_gone(uint64_t mem) { (void)mem; }

/* FINALIZE */

/* ---- the live pools, counted by their original range, as the game made and finalized them ---- */
typedef struct { uint64_t guest, size; int n; } Live;
static Live live[4096];
static int nlive;
static int failures;
static const char *step = "";

static void count(uint64_t guest, uint64_t size, int on) {
    int i = 0;
    while (i < nlive && (live[i].guest != guest || live[i].size != size)) i++;
    if (on) {
        if (i < nlive) live[i].n++;
        else live[nlive++] = (Live){guest, size, 1};
    } else if (i < nlive && --live[i].n == 0) {
        live[i] = live[--nlive];
    }
}
static void pool(uint64_t guest, uint64_t size, int on) {
    const uint32_t before = hos_gpu_maps_generation();
    hos_gpu_track(guest, size, on);
    count(guest, size, on);
    if (hos_gpu_maps_generation() == before && failures++ < 4)   /* (the renderer asks for the pools again only then) */
        printf("FAIL %s: the generation stayed %u\n", step, before);
}
/* a pool object made as nvnMemoryPoolInitialize makes one, and finalized by the real nvnMemoryPoolFinalize */
static void made(nvn_pool *o, uint64_t guest, uint64_t size) {
    memset(o, 0, sizeof *o);
    o->magic = NVN_MAGIC('P', 'O', 'O', 'L');
    o->mem = o->gpu = guest;
    o->size = size;
    pool(guest, size, 1);
}
static void finalized(nvn_pool *o, int live_before) {   /* (live_before: the game had not finalized it yet) */
    Ctx c = {{0}};
    c.x[0] = (uint64_t)(uintptr_t)o;
    if (live_before) count(o->mem, o->size, 0);
    n_nvnMemoryPoolFinalize(&c, NULL);
}
static int by_range(const void *a, const void *b) {
    const Live *x = (const Live *)a, *y = (const Live *)b;
    if (x->guest != y->guest) return x->guest < y->guest ? -1 : 1;
    return x->size < y->size ? -1 : x->size > y->size;
}
/* hos_gpu_pools lists every live pool once, in address order, and nothing else */
static void expect(void) {
    static uint64_t out[4096][2];
    Live want[4096];
    memcpy(want, live, (size_t)nlive * sizeof *live);
    qsort(want, (size_t)nlive, sizeof *want, by_range);
    const int n = hos_gpu_pools(out, 4096);
    int ok = n == nlive;
    for (int i = 0; ok && i < n; i++)
        ok = out[i][0] == want[i].guest && out[i][1] == want[i].size;
    if (ok) return;
    if (failures++ < 4) {
        printf("FAIL %s: hos_gpu_pools listed %d pool(s), %d live\n  listed:", step, n, nlive);
        for (int i = 0; i < n && i < 8; i++)
            printf(" [%#llx, +%#llx)", (unsigned long long)out[i][0], (unsigned long long)out[i][1]);
        printf("\n  live:  ");
        for (int i = 0; i < nlive && i < 8; i++)
            printf(" [%#llx, +%#llx)", (unsigned long long)want[i].guest, (unsigned long long)want[i].size);
        printf("\n");
    }
}
#define STEP(text, call) do { step = text; call; expect(); } while (0)

static const uint64_t A = 0x1000000000ULL;   /* (64 GB: where the game's pools are) */
static const uint64_t KB = 1024, MB = 1024 * 1024;

int main(int argc, char **argv) {
    const char *c = argc > 1 ? argv[1] : "";
    if (!strcmp(c, "same-start")) {   /* (a pool made at a live pool's start: both live, then the first goes) */
        STEP("a 1 MB pool at A", pool(A, MB, 1));
        STEP("a 64 KB pool at A too", pool(A, 64 * KB, 1));
        STEP("the 1 MB pool finalized", pool(A, MB, 0));
        STEP("the 64 KB pool finalized", pool(A, 64 * KB, 0));
    } else if (!strcmp(c, "same-range")) {   /* (two pools over the same memory: one finalize leaves the other) */
        STEP("a 1 MB pool at A", pool(A, MB, 1));
        STEP("another 1 MB pool at A", pool(A, MB, 1));
        STEP("one of them finalized", pool(A, MB, 0));
        STEP("the other finalized", pool(A, MB, 0));
    } else if (!strcmp(c, "inside")) {   /* (a pool made over a live pool that starts inside it) */
        STEP("a 64 KB pool at A + 1 MB", pool(A + MB, 64 * KB, 1));
        STEP("a 4 MB pool at A, over it", pool(A, 4 * MB, 1));
        STEP("the 4 MB pool finalized", pool(A, 4 * MB, 0));
        STEP("the 64 KB pool finalized", pool(A + MB, 64 * KB, 0));
    } else if (!strcmp(c, "outer-first")) {   /* (a pool made inside a live one: the outer one's tail stays listed) */
        STEP("a 4 MB pool at A", pool(A, 4 * MB, 1));
        STEP("a 64 KB pool at A + 1 MB, inside it", pool(A + MB, 64 * KB, 1));
        STEP("the 64 KB pool finalized", pool(A + MB, 64 * KB, 0));
        STEP("a 1 MB pool at A + 3 MB, running past its end", pool(A + 3 * MB, MB, 1));
        STEP("the 4 MB pool finalized", pool(A, 4 * MB, 0));
    } else if (!strcmp(c, "ioctl-map")) {   /* (an nvdrv mapping, GPU address apart from guest address, over a pool's) */
        const uint64_t at = 0x400100000ULL;   /* (16 GB + 1 MB: where nvdrv's own address space begins) */
        STEP("a 64 KB pool at 16 GB + 1 MB", pool(at, 64 * KB, 1));
        STEP("an nvdrv mapping of 4 MB at GPU 16 GB", map_add(0x400000000ULL, 4 * MB, 0x20000000ULL));
        STEP("the mapping undone", map_remove(0x400000000ULL));
        STEP("the pool finalized", pool(at, 64 * KB, 0));
    } else if (!strcmp(c, "order")) {   /* (made from the top down, listed from the bottom up) */
        for (int i = 7; i >= 0; i--) STEP("a pool below the last", pool(A + (uint64_t)i * 2 * MB, MB + (uint64_t)i * 4 * KB, 1));
        STEP("an odd-sized pool", pool(A + 20 * MB + 0x123, 0x2345, 1));
        for (int i = 0; i < 8; i += 2) STEP("every other one finalized", pool(A + (uint64_t)i * 2 * MB, MB + (uint64_t)i * 4 * KB, 0));
    } else if (!strcmp(c, "capture-limit")) {
        /* Both pools round to the same pages, but only the 64 MB one qualifies for eager capture. */
        STEP("an unaligned pool at the limit", pool(A + 1, 64 * MB, 1));
        STEP("a pool one byte over the limit at the same start", pool(A + 1, 64 * MB + 1, 1));
        STEP("the pool over the limit finalized", pool(A + 1, 64 * MB + 1, 0));
        STEP("the pool at the limit finalized", pool(A + 1, 64 * MB, 0));
    } else if (!strcmp(c, "cap")) {   /* (at most max, the lowest ones, and their count) */
        for (int i = 5; i >= 1; i--) pool(A + (uint64_t)i * MB, 64 * KB, 1);
        uint64_t out[3][2];
        const int n = hos_gpu_pools(out, 3);
        step = "five pools, three asked for";
        if (n != 3 || out[0][0] != A + MB || out[1][0] != A + 2 * MB || out[2][0] != A + 3 * MB) {
            failures++;
            printf("FAIL %s: %d listed, first at %#llx\n", step, n, n > 0 ? (unsigned long long)out[0][0] : 0ULL);
        }
    } else if (!strcmp(c, "many")) {   /* (more pools than the list first holds: it grows, in order) */
        for (int i = 1000; i >= 1; i--) STEP("a pool below the last", pool(A + (uint64_t)i * 128 * KB, 64 * KB, 1));
        for (int i = 3; i <= 1000; i += 3) STEP("every third finalized", pool(A + (uint64_t)i * 128 * KB, 64 * KB, 0));
        for (int i = 1; i <= 1000; i++)
            if (i % 3) STEP("the rest finalized", pool(A + (uint64_t)i * 128 * KB, 64 * KB, 0));
    } else if (!strcmp(c, "random")) {   /* (nested, overlapping and repeated pools, made and finalized in any order) */
        uint64_t seed = 0x9E3779B97F4A7C15ULL;
        static const uint64_t sizes[] = {64 * 1024, 128 * 1024, 1024 * 1024, 4 * 1024 * 1024, 0x3000};
        static uint64_t made[4096][2];
        int nmade = 0;
        char text[96];
        for (int i = 0; i < 6000 && !failures; i++) {   /* (up to 700 made at once: the list grows past 256 and 512) */
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            const uint64_t r = seed >> 16;
            if (nmade < 700 && (nmade < 300 || (r >> 24) % 2)) {
                const uint64_t guest = A + (r % 2048) * 64 * KB, size = sizes[(r >> 12) % 5];
                made[nmade][0] = guest, made[nmade][1] = size, nmade++;
                snprintf(text, sizeof text, "step %d: a pool [%#llx, +%#llx) made", i, (unsigned long long)guest, (unsigned long long)size);
                STEP(text, pool(guest, size, 1));
            } else {
                const int k = (int)((r >> 8) % (uint64_t)nmade);
                const uint64_t guest = made[k][0], size = made[k][1];
                made[k][0] = made[nmade - 1][0], made[k][1] = made[nmade - 1][1], nmade--;
                snprintf(text, sizeof text, "step %d: the pool [%#llx, +%#llx) finalized", i, (unsigned long long)guest, (unsigned long long)size);
                STEP(text, pool(guest, size, 0));
            }
        }
    } else if (!strcmp(c, "finalize-twice")) {   /* (a pool object finalized again: a live pool of its range stays) */
        static nvn_pool a, b;
        STEP("a 1 MB pool object at A", made(&a, A, MB));
        STEP("another 1 MB pool object at A", made(&b, A, MB));
        STEP("the first finalized", finalized(&a, 1));
        STEP("the first finalized again", finalized(&a, 0));
        STEP("the second finalized", finalized(&b, 1));
        STEP("the second finalized again", finalized(&b, 0));
    } else {
        printf("no case %s\n", c);
        return 2;
    }
    return failures ? 1 : 0;
}
"""

RENDERER_FIXTURE = r"""
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "gpu/vk/page_table_census.h"

namespace mkwvk {
// (stand-ins: no log, a plain mutex, a host that lists the pools a case gives it)
using SrwMutex = std::mutex;
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
static void logf(const char* fmt, ...) { (void)fmt; }
static void logf_at(LogLevel level, const char* fmt, ...) { (void)level, (void)fmt; }
struct Pool { uint64_t lo = 0, hi = 0; };
struct FakeHost {
    uint32_t gen = 1;
    std::vector<std::array<uint64_t, 2>> pools;   // {start, size}
    uint32_t maps_generation() { return gen; }
    int gpu_pools(uint64_t (*out)[2], int max) {
        int n = 0;
        for (const auto& p : pools) {
            if (n == max) break;
            out[n][0] = p[0], out[n][1] = p[1], n++;
        }
        return n;
    }
    uint8_t* gpu_ptr(uint64_t, uint64_t* avail) { *avail = 0; return nullptr; }
    uint64_t gpu_guest(uint64_t gpu) { return gpu; }
};
FakeHost fake_host;
FakeHost* host = &fake_host;

/* TYPES */

std::vector<GuestPool> guest_pools;
std::atomic<uint64_t> guest_pools_gen{1};
Pool* last_pool = nullptr;
Pool* pool_cache[4096];
SrwMutex pools_mu;
uint32_t generation = ~0u;
uint64_t align = 4096;
std::mutex page_census_mu;
PageTableCensus page_census;

/* ACTUAL */
} // namespace mkwvk

using namespace mkwvk;

static constexpr uint64_t A = 0x1000000000ull, KB = 1024, MB = 1024 * 1024;
static int failures;
using Span = std::array<uint64_t, 2>;   // [lo, hi)

// The pool a lookup must find for [a, a + n): of the pools holding it, the last one in the table's order (by lo, then hi), as
// the last pool starting at or below a is what every lookup took when it held the address; -1 when none holds it
static long expected(const std::vector<Span>& want, uint64_t a, uint64_t n) {
    long best = -1;
    for (size_t i = 0; i < want.size(); i++)
        if (want[i][0] <= a && want[i][1] > a && want[i][1] - a >= n && (best < 0 || want[i] > want[(size_t)best])) best = (long)i;
    return best;
}

static void run(const char* name, std::vector<Span> pools, uint64_t pool_align = 4096) {
    align = pool_align;
    fake_host.pools = pools;
    fake_host.gen++;
    memory_sync();
    std::vector<Span> want;   // (the host's pools aligned as memory_sync aligns them)
    uint64_t low = UINT64_MAX, high = 0;
    for (const auto& p : pools) {
        const uint64_t lo = p[0] & ~(align - 1), hi = (p[0] + p[1] + align - 1) & ~(align - 1);
        want.push_back({lo, hi});
        low = std::min(low, lo), high = std::max(high, hi);
    }
    if (guest_pools.size() != want.size()) {
        failures++;
        std::printf("FAIL %s: the host listed %zu pools, the table has %zu\n", name, want.size(), guest_pools.size());
        return;
    }
    if (want.size() > 64) return;   // (a long table: its count is the check)
    // (named, two of each: an address in a pool that finds none, one in none that finds one, and one that finds another pool
    // than the last one starting at or below it that holds it)
    int named[3] = {};
    static const char* const kinds[3] = {"finds no pool", "finds a pool", "finds another pool than the last one holding it"};
    for (uint64_t a = low - 8 * KB; a < high + 8 * KB; a += 4 * KB) {
        for (const uint64_t at : {a, a + 4 * KB - 1}) {
            const long e = expected(want, at, 1);
            bool in_pool = false;
            const uint64_t piece = gpu_pool_piece(at, 1ull << 40, in_pool);
            uint64_t lo = 0, hi = 0;
            bool found;
            {
                std::lock_guard lk(pools_mu);
                found = game_pool_of(at, lo, hi);
            }
            int kind = -1;
            if (e >= 0 && (!in_pool || !found)) kind = 0;
            else if (e < 0 && (in_pool || found)) kind = 1;
            else if (e >= 0 && (lo != want[(size_t)e][0] || hi != want[(size_t)e][1] || piece != hi - at)) kind = 2;
            if (kind < 0) continue;
            failures++;
            if (named[kind]++ < 2)
                std::printf("FAIL %s: %#llx, %sin a pool, %s: gpu_pool_piece says %s (%#llx bytes on), game_pool_of %s [%#llx, %#llx)\n",
                            name, (unsigned long long)at, e >= 0 ? "" : "not ", kinds[kind], in_pool ? "in one" : "in none",
                            (unsigned long long)piece, found ? "found" : "found none", (unsigned long long)lo, (unsigned long long)hi);
        }
    }
#if HAVE_HOLDING
    // (each pool's link: the last pool before it in the table whose end is past its start, so a lookup skips every pool
    // between, all ending before that start, in one step)
    for (size_t i = 0; i < guest_pools.size(); i++) {
        uint32_t want_outer = GuestPool::kNone;
        for (size_t j = 0; j < i; j++)
            if (guest_pools[j].hi > guest_pools[i].lo) want_outer = (uint32_t)j;
        if (guest_pools[i].outer != want_outer && failures++ < 2)
            std::printf("FAIL %s: pool %zu [%#llx, %#llx) is linked to %u, not %u\n", name, i, (unsigned long long)guest_pools[i].lo,
                        (unsigned long long)guest_pools[i].hi, (unsigned)guest_pools[i].outer, (unsigned)want_outer);
        // (and its reach: the furthest end on its chain, where a lookup stops once its address is past it)
        uint64_t want_reach = 0;
        for (uint32_t j = (uint32_t)i; j != GuestPool::kNone; j = guest_pools[j].outer) want_reach = std::max(want_reach, guest_pools[j].hi);
        if (guest_pools[i].reach != want_reach && failures++ < 2)
            std::printf("FAIL %s: pool %zu reaches %#llx, not %#llx\n", name, i, (unsigned long long)guest_pools[i].reach,
                        (unsigned long long)want_reach);
    }
    // (the same rule for ranges, which pool_lookup, import_in_background and memory_note_texture_upload ask: a binding from inside
    // a short pool past its end, into the long one around it, is held by the long one)
    int ranges_named = 0;
    for (uint64_t a = low - 8 * KB; a < high + 8 * KB; a += 4 * KB) {
        for (const uint64_t n : {uint64_t{1}, 4 * KB, 60 * KB, 64 * KB, 68 * KB, MB, 3 * MB, 16 * MB}) {
            const long e = expected(want, a, n);
            long got;
            bool over;
            {
                std::lock_guard lk(pools_mu);
                got = GuestPool::holding(guest_pools, a, n);
                over = GuestPool::overlapping(guest_pools, a, a + n);
            }
            bool overlaps = false;
            for (const auto& w : want) overlaps |= w[0] < a + n && w[1] > a;
            const bool right = (e < 0) == (got < 0) && over == overlaps &&
                               (e < 0 || (guest_pools[(size_t)got].lo == want[(size_t)e][0] && guest_pools[(size_t)got].hi == want[(size_t)e][1]));
            if (right) continue;
            failures++;
            if (ranges_named++ < 3)
                std::printf("FAIL %s: [%#llx, +%#llx) is %sheld (GuestPool::holding: %ld) and %soverlapped (overlapping: %d)\n", name,
                            (unsigned long long)a, (unsigned long long)n, e >= 0 ? "" : "not ", got, overlaps ? "" : "not ", (int)over);
        }
    }
#endif
}

int main(int argc, char** argv) {
    const std::string c = argc > 1 ? argv[1] : "";
    if (c == "disjoint") run("disjoint", {{A, MB}, {A + 2 * MB, MB}, {A + 8 * MB, 64 * KB}});
    else if (c == "adjacent") run("adjacent", {{A, MB}, {A + MB, MB}});
    else if (c == "nested") run("nested", {{A, 16 * MB}, {A + 4 * MB, 64 * KB}});
    else if (c == "nested-many") run("nested-many", {{A, 16 * MB}, {A + MB, 64 * KB}, {A + 2 * MB, 64 * KB}, {A + 2 * MB + 32 * KB, 64 * KB},
                                                     {A + 3 * MB, MB}, {A + 3 * MB + 256 * KB, 64 * KB}, {A + 15 * MB, 2 * MB}});
    else if (c == "same-start") run("same-start", {{A, MB}, {A, 64 * KB}, {A + 2 * MB, MB}});   // (the longer one listed first)
    else if (c == "overlap") run("overlap", {{A + MB, 2 * MB}, {A, 2 * MB}});
    else if (c == "chain") run("chain", {{A, 2 * MB}, {A + MB, 2 * MB}, {A + 2 * MB + 512 * KB, 2 * MB}, {A + 4 * MB + 64 * KB, 64 * KB}, {A + 6 * MB, MB}});
    else if (c == "duplicate") run("duplicate", {{A, MB}, {A, MB}, {A + 512 * KB, 64 * KB}});
    else if (c == "aligned") run("aligned", {{A + 4 * KB, 8 * KB}, {A + 60 * KB, 8 * KB}, {A + 200 * KB, 4 * KB}}, 64 * KB);
    else if (c == "staircase" || c == "staircase-over") {   // (each linked to the one before: a long chain, ends rising)
        std::vector<Span> stairs;
        if (c == "staircase-over") stairs.push_back({A - 64 * KB, 8 * MB});   // (under them all, reaching past them)
        for (uint64_t i = 0; i < 40; i++) stairs.push_back({A + i * 64 * KB, 128 * KB});
        run(c.c_str(), stairs);
    } else if (c == "cap") {   // (more pools than the first list holds: the highest ones were left out)
        std::vector<Span> many;
        for (uint64_t i = 0; i < 9000; i++) many.push_back({A + i * 128 * KB, 64 * KB});
        run("cap", many);
    } else {
        std::printf("no case %s\n", c.c_str());
        return 2;
    }
    return failures ? 1 : 0;
}
"""

# The lookups of the pool table: each takes its pool by GuestPool's rule (the last pool starting at or below the address when it
# holds it, else the nearest below it that does), not by the last one alone
READERS = {
    "Pool* pool_lookup(uint64_t guest, uint64_t size) {": "GuestPool::holding(guest_pools, guest, size)",
    "bool import_in_background(": "GuestPool::holding(guest_pools, guest, size)",
    "void memory_note_texture_upload(": "GuestPool::holding(guest_pools, guest, size)",
    "void prefetch_chunks(": "GuestPool::overlapping(guest_pools, a, b)",
    "static bool game_pool_of(": "GuestPool::holding(guest_pools, gpu, 1)",
    "uint64_t gpu_pool_piece(": "GuestPool::holding(guest_pools, guest, 1)",
}
# The readers of hos_gpu_pools: each asks again with a list twice as long while the one it gave came back full
ASKERS = ["void memory_sync() {", "void refresh_pool_ranges_locked() {"]
GROWS = ["== (int)list.size())", "list.resize(list.size() * 2)"]


def host_fixture(nvdrv, native, rx_nvn):
    """host/nvdrv.c's GPU address-space section (the mappings, hos_gpu_track, hos_gpu_pools), and host/nvn_native.c's
    nvnMemoryPoolFinalize with the pool object it reads (gpu/render/rx_nvn.h), as they are, in the fixture"""
    section = between(nvdrv, "/* ---- the GPU address space", "/* The guest memory the GPU can reach")
    pool = between(rx_nvn, "typedef struct {\n    uint32_t magic, flags;\n    uint64_t mem;", "typedef struct { const nvn_pool *pool;")
    finalize = block(native, "static int no_pool(") + "\n" + block(native, "NV(nvnMemoryPoolFinalize) {") + "\n"
    return (HOST_FIXTURE.replace("/* ACTUAL */", section).replace("/* NVN_POOL */", pool)
            .replace("/* FINALIZE */", finalize))


def renderer_fixture(memory):
    """vk_memory.cpp's GuestPool, memory_sync, game_pool_of and gpu_pool_piece, as they are, in the fixture; and whether
    GuestPool has the range lookups"""
    pool = block(memory, "struct GuestPool {")
    code = between(memory, "std::atomic<int64_t> memsync_lock_wait_ns{0};", "// ---- page write generations ----")
    code += "\n" + block(memory, "static bool game_pool_of(") + "\n" + block(memory, "uint64_t gpu_pool_piece(") + "\n"
    have = "static long holding(" in pool and "static bool overlapping(" in pool
    return RENDERER_FIXTURE.replace("/* TYPES */", pool + ";").replace("/* ACTUAL */", code), have


def source_problems(memory, nvdrv):
    """A lookup of the pool table that takes the last pool starting at or below its address alone (or another range than
    its own), a reader of hos_gpu_pools that keeps a full list, and hos_gpu_pools reading the list without the lock"""
    problems = ["vk_memory.cpp: " + marker.split("(")[0].split()[-1] + " doesn't take its pool by " + rule
                for marker, rule in READERS.items() if rule not in block(memory, marker)]
    problems += ["vk_memory.cpp: " + marker.split("(")[0].split()[-1] + " doesn't ask again for a longer list (" + grow + ")"
                 for marker in ASKERS for grow in GROWS if grow not in block(memory, marker)]
    pools = block(nvdrv, "int hos_gpu_pools(")
    if not re.search(r"(?<!UN)LOCK\(\);", pools) or "UNLOCK();" not in pools:
        problems.append("nvdrv.c: hos_gpu_pools doesn't read the list under the lock")
    return problems


def build_and_run(command, exe, cases, label):
    print("COMPILE:", " ".join(command), flush=True)
    subprocess.run(command, check=True)
    failed = []
    for case in cases:   # (one that fails does not hide the others)
        print("RUN:", label, case, flush=True)
        if subprocess.run([str(exe), case], timeout=60).returncode:
            failed.append(label + " " + case)
    return failed


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=ROOT, help="the tree whose sources are run (default: this one)")
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or "cc")
    p.add_argument("--cxx", default="clang++")
    a = p.parse_args()
    nvdrv = (a.source / "host/nvdrv.c").read_text(encoding="utf-8")
    native = (a.source / "host/nvn_native.c").read_text(encoding="utf-8")
    rx_nvn = (a.source / "gpu/render/rx_nvn.h").read_text(encoding="utf-8")
    memory = (a.source / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    failed = ["source: " + problem for problem in source_problems(memory, nvdrv)]
    for problem in failed:
        print("FAIL", problem, flush=True)
    with tempfile.TemporaryDirectory(prefix="gpu-pools-") as temp:
        temp = Path(temp)
        (temp / "host.c").write_text(host_fixture(nvdrv, native, rx_nvn), encoding="utf-8")
        failed += build_and_run([*parse_compiler(a.cc), "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                                 "-Wno-unused-variable", "-Wno-unused-parameter", str(temp / "host.c"), "-o", str(temp / "host.exe")],
                                temp / "host.exe", HOST_CASES, "host")
        fixture, have = renderer_fixture(memory)
        (temp / "renderer.cpp").write_text(fixture, encoding="utf-8")
        failed += build_and_run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                                 "-Wno-unused-variable", "-Wno-unused-parameter", "-pthread", "-DHAVE_HOLDING=" + str(int(have)),
                                 "-I" + str(a.source), str(temp / "renderer.cpp"), "-o", str(temp / "renderer.exe")],
                                temp / "renderer.exe", RENDERER_CASES, "renderer")
    if failed:
        print("FAILED:", ", ".join(failed), flush=True)
        sys.exit(1)
    print("PASS: every live pool is listed once, in address order (a pool object finalized twice too), and every address and range inside one finds the last pool "
          "starting at or below it that holds it", flush=True)


if __name__ == "__main__":
    main()
