/* A lifted store's mark may ask the GPU's page bitmap for its first page alone (LONGSHOT_SLIM marks,
   builder/crates/llvm/src/lib.rs `Slim::marks`): with the bits hos_gpu_pages_set sets (host/mark_bitmap.c), every mark of up
   to 4 KB that the test of both its pages finds on a GPU page, the test of its first one finds too. Random mappings, each
   with every page a mark may start on near its ends, every length, both ends of a page. The rule it rests on is the page set
   before each mapping; without it (the mutant) a store that crosses into a mapping is lost. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_DIRTY_PAGES (1ull << 12)
static uint8_t a64_gpu_pages[A64_DIRTY_PAGES / 8], mapped[A64_DIRTY_PAGES];
#define A64_GPU_PAGES a64_gpu_pages
void hos_gpu_pages_set(uint64_t guest, uint64_t size);
#include "cut/gpu_pages_set.inc"
#include "pages_exact.h"

static int bit(uint64_t a) { const uint64_t p = (a >> 12) & (A64_DIRTY_PAGES - 1); return a64_gpu_pages[p >> 3] >> (p & 7) & 1; }

int main(void) {
    uint64_t seed = 88172645463325252ull, checked = 0, crossing = 0;
    for (int round = 0; round < 400; round++) {
        memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
        memset(mapped, 0, sizeof mapped);
        for (int n = 0; n < 1 + round % 4; n++) {
            seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
            /* (a mapping need not start or end on a page; the first and the last page of the table are left out) */
            const uint64_t at = 4096 + seed % ((A64_DIRTY_PAGES - 70) << 12), size = 1 + (seed >> 40) % (64 << 12);
            hos_gpu_pages_set(at, size);
            for (uint64_t p = at >> 12; p <= (at + size - 1) >> 12; p++) mapped[p] = 1;
        }
        static const uint32_t lengths[] = {1, 2, 4, 8, 16, 32, 64, 65, 2048, 4095, 4096, 4097};
        for (uint64_t p = 0; p + 1 < A64_DIRTY_PAGES; p++) {
            if (!mapped[p] && !mapped[p + 1] && !bit(p << 12) && !bit((p + 1) << 12)) continue;
            for (unsigned l = 0; l < sizeof lengths / sizeof *lengths; l++)
                for (int o = 0; o < 4; o++) {
                    const uint64_t a = (p << 12) + (uint64_t[]){0, 1, lengths[l] < 4096 ? 4096 - lengths[l] : 0, 4095}[o], last = a + lengths[l] - 1;
                    const int needed = mapped[a >> 12] || mapped[last >> 12];
                    checked++;
                    crossing += needed && !mapped[a >> 12];
                    if (needed && !bit(a))
                        return printf("a mark of %u bytes at %#llx writes a mapped page and is left out\n", lengths[l], (unsigned long long)a), 1;
                }
        }
    }
    printf("%llu marks, %llu of them from the page before a mapping\n", (unsigned long long)checked, (unsigned long long)crossing);
    if (checked < 100000 || crossing < 1000) return 1;
    return pages_exact();
}
