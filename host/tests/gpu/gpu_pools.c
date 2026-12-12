/* hos_gpu_pools lists every live pool once, in address order, whatever the game makes over what (host/nvdrv.c's GPU address
   space section and host/nvn_native.c's nvnMemoryPoolFinalize as they are): a pool made at a live pool's start, over it or
   inside it, a pool object finalized twice, a thousand pools, a random sequence. gpu_pools.cpp runs a case a process. */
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

#include "cut/nvdrv_gpu_space.inc"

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
#include "cut/nvdrv_nvn_pool.inc"
struct nvn_vmap { uint64_t gpu, size; uint64_t *page; uint32_t *run; struct nvn_vmap *next; };
static struct nvn_vmap *vmaps, *dead_vmaps;
static SRWLOCK vmap_lock;
static LONG vmap_gen;
static struct nvn_vmap *pool_vmap(const nvn_pool *o) { (void)o; return NULL; }
static void rx_nvn_vmap_changing(uint64_t gpu, uint64_t size) { (void)gpu; (void)size; }
static void game_prompts_pool_gone(uint64_t mem) { (void)mem; }

#include "cut/nvdrv_pool_finalize.inc"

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

int pools_case(const char *c) {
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
