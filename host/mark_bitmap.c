/* (local) The pages the GPU can read, a bit each, for the lifted code's page marks (gen/rt/a64_config.h
   A64_MARK_BITMAP; the bitmap itself, a64_gpu_pages, is the game module's, defined in builder/rt/a64_rt.c beside the
   lifted stores that read it, and set here): a store marks its pages only if its first byte is on one (the page before each mapping counts as one). The renderer reads the marks of GPU pages
   only, and the game's GPU pools lie in the heap among its CPU data; a no-marks timing build ran the game's threads 2.2-2.7 ms a
   frame faster when moving (the chain run: that time is on the frame's critical path). A page's bit is set when a GPU mapping
   covering it is made (nvdrv.c map_add, at whatever GPU address), before the mapping counts, and is never cleared: a page once GPU memory is marked
   for good, the same as without the bitmap. Writes made before the mapping need no mark: the renderer imports a new pool's
   memory as it is.
   16 MB of zeroed static data for the 512 GB window, only the heap's part ever touched (~210 KB). HOS_MARK_BITMAP_ALL=1 sets
   every bit at the start (host/game_module.c, when the module's table is taken): every store marks, as without the
   bitmap, plus the test's cost (the control of an A/B). */
#include "hos.h"
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/longshot_env.h"
#endif
#include <stdlib.h>
#include <string.h>

/* (the lifted code's marks index the table with no wrap: builder/crates/llvm/src/lib.rs `mark`) */
_Static_assert(A64_DIRTY_PAGES << 12 == HOS_GUEST_SPACE, "a bit for every page of guest memory");

void hos_gpu_pages_set(uint64_t guest, uint64_t size) {
    if (!size) return;
    /* (and the page before: the lifted code tests a store's first byte only, and a store from there may cross into this one) */
    uint64_t p = guest >> 12 ? (guest >> 12) - 1 : 0;
    /* (a mapping's size comes from the game: one the table's size or more sets the whole table, which wraps) */
    if (size >= (A64_DIRTY_PAGES << 12)) {
        for (uint64_t i = 0; i < A64_DIRTY_PAGES / 8; i++) __atomic_store_n(&A64_GPU_PAGES[i], (uint8_t)0xFF, __ATOMIC_RELEASE);
        return;
    }
    const uint64_t end = (guest + size + 0xFFF) >> 12;
    /* (a bit at a time to a byte's edge, then whole bytes: bits are only ever set, so a byte's store loses none) */
    for (; p < end && ((p & 7) || end - p < 8); p++) {
        const uint64_t i = p & (A64_DIRTY_PAGES - 1);
        __atomic_fetch_or(&A64_GPU_PAGES[i >> 3], (uint8_t)(1u << (i & 7)), __ATOMIC_RELEASE);
    }
    for (; p + 8 <= end; p += 8) __atomic_store_n(&A64_GPU_PAGES[(p & (A64_DIRTY_PAGES - 1)) >> 3], (uint8_t)0xFF, __ATOMIC_RELEASE);
    for (; p < end; p++) {
        const uint64_t i = p & (A64_DIRTY_PAGES - 1);
        __atomic_fetch_or(&A64_GPU_PAGES[i >> 3], (uint8_t)(1u << (i & 7)), __ATOMIC_RELEASE);
    }
}
