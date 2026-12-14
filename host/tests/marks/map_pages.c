/* Every guest page a GPU mapping reads, at whatever GPU address (the renderer collects their marks: hos_gpu_guest_ranges,
   which merges them) has its bit in the GPU page bitmap, and so has the page before it: a mark of up to 4 KB that writes one of them
   is made by both tests of the lifted code, its first and its last page's and its first page's alone (LONGSHOT_SLIM marks).
   host/nvdrv.c's mappings as they are, with host/mark_bitmap.c's bits: an identity mapping (a native pool's) beside
   mappings of the same guest memory at other GPU addresses (nvmap handles mapped into the GPU's space), in random order,
   and the case of three pages A B C: B mapped at another GPU address, an identity mapping from C. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef long LONG;
#define InterlockedIncrement(p) (++*(p))
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
static int env_on(const char *name) { (void)name; return 0; }
static void hos_log(const char *fmt, ...) { (void)fmt; }

#define A64_DIRTY_PAGES (1ull << 12)
static uint8_t a64_gpu_pages[A64_DIRTY_PAGES / 8];
#define A64_GPU_PAGES a64_gpu_pages
void hos_gpu_pages_set(uint64_t guest, uint64_t size);
#include "cut/gpu_pages_set.inc"
#include "cut/map_pages_space.inc"
#include "pages_exact.h"

static int bit(uint64_t a) { const uint64_t p = (a >> 12) & (A64_DIRTY_PAGES - 1); return a64_gpu_pages[p >> 3] >> (p & 7) & 1; }

/* every mark of these lengths at each offset that writes a mapped page: its first page's bit is set */
static int check(const char *what) {
    static uint64_t r[4096][2];
    int n = 0;
    for (int i = 0; i < nmaps && n < 4096; i++) r[n][0] = maps[i].guest, r[n][1] = maps[i].guest + maps[i].size, n++;
    static const uint32_t lengths[] = {1, 2, 8, 64, 4095, 4096, 4097};
    for (int i = 0; i < n; i++)
        for (uint64_t page = (r[i][0] >> 12) - 1; page <= (r[i][1] - 1) >> 12; page++)
            for (unsigned l = 0; l < sizeof lengths / sizeof *lengths; l++)
                for (int o = 0; o < 3; o++) {
                    const uint64_t a = (page << 12) + (uint64_t[]){0, 4096 - (lengths[l] < 4096 ? lengths[l] : 1), 4095}[o];
                    const uint64_t last = a + lengths[l] - 1;
                    int mapped = 0;
                    for (int j = 0; j < n; j++)
                        mapped |= (a < r[j][1] && last >= r[j][0]);
                    if (mapped && !bit(a))
                        return printf("%s: a mark of %u bytes at %#llx writes a mapped page and is left out\n", what,
                                      lengths[l], (unsigned long long)a), 1;
                }
    return 0;
}

int main(void) {
    /* (A, B, C: pages 0x101, 0x102, 0x103; B at a GPU address of its own, an identity mapping from C) */
    map_add(0x7000000000ull, 0x1000, 0x102000);
    map_add(0x103000, 0x3000, 0x103000);
    if (check("A B C")) return 1;
    uint64_t seed = 88172645463325252ull;
    for (int round = 0; round < 200; round++) {
        memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
        nmaps = 0;
        maps_changed = 1;
        for (int k = 0; k < 1 + round % 6; k++) {
            seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
            const uint64_t guest = (2 + seed % (A64_DIRTY_PAGES - 80)) << 12, size = (1 + (seed >> 40) % 64) << 12;
            /* (half of them at a GPU address of their own, far from any guest address) */
            map_add(seed >> 63 ? 0x8000000000ull + ((uint64_t)k << 32) : guest, size, guest);
        }
        if (check("random")) return 1;
    }
    /* (a mapping the size of the table or more, as an ioctl may ask: the whole table, without a page at a time) */
    memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
    nmaps = 0;
    map_add(0x9000000000ull, 1ull << 40, 0x5000);
    for (size_t i = 0; i < sizeof a64_gpu_pages; i++)
        if (a64_gpu_pages[i] != 0xFF) return printf("a mapping of 1 TB leaves byte %zu of the table at %#x\n", i, a64_gpu_pages[i]), 1;
    printf("ok\n");
    return pages_exact();
}
