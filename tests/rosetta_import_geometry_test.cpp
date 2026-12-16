// The macOS import and free geometry under a simulated 4 KiB process page (Rosetta 2: 4 KiB process pages on 16 KiB
// hardware pages), against the native 16 KiB route. No VM, no GPU: the arithmetic memory_init (darwin_import::alignment)
// and darwin_mem_discard (darwin_mem_whole_pages) use. reports/2026-11-14-rosetta-import.md
#include "darwin_import.h"
#include "darwin_mem.h"
#include <cstdio>

static int checks, failures;
static void check(bool ok, const char* what) {
    checks++;
    if (!ok) failures++, std::fprintf(stderr, "FAIL: %s\n", what);
}

int main() {
    using mkwvk::darwin_import::alignment;
    using mkwvk::darwin_import::Range;
    using mkwvk::darwin_import::rounded;
    // The routes: (MoltenVK's minImportedHostPointerAlignment, the process's page, vm_kernel_page_size)
    check(alignment(16384, 16384, 16384) == 16384, "native arm64: 16 KiB, as before");
    check(alignment(4096, 4096, 16384) == 16384, "Rosetta: MoltenVK and the process say 4 KiB, the hardware 16 KiB");
    check(alignment(4096, 4096, 4096) == 4096, "a 4 KiB machine stays 4 KiB");
    check(alignment(0, 0, 0) == 4096, "no driver figure: at least 4 KiB");
    check(alignment(65536, 4096, 16384) == 65536, "a larger driver alignment wins");
    check(alignment(4096, 4096, 24576) == 0, "not a power of two: refused");

    // Run #29's first refused pool (0x7fd3e70f00+0x4c6a0) and a 16 MiB chunk, rounded at each route's alignment
    const uint64_t end = 1ull << 39;
    Range r4, r16;
    check(rounded(0x7fd3e70f00ull, 0x7fd3e70f00ull + 0x4c6a0, 4096, end, r4) && r4.lo == 0x7fd3e70000ull && r4.hi == 0x7fd3ebe000ull,
          "the 4 KiB rounding of run #29 (its end inside a hardware page)");
    check(rounded(0x7fd3e70f00ull, 0x7fd3e70f00ull + 0x4c6a0, alignment(4096, 4096, 16384), end, r16) &&
              r16.lo == 0x7fd3e70000ull && r16.hi == 0x7fd3ec0000ull,
          "the Rosetta rounding now: both edges on hardware pages");
    check(rounded(0x7fbd000000ull, 0x7fbe000000ull, 16384, end, r16) && r16.lo == 0x7fbd000000ull && r16.hi == 0x7fbe000000ull,
          "a 16 MiB chunk is unchanged");
    // Every 4 KiB-aligned range, rounded at the Rosetta alignment, starts and ends on a hardware page and holds the range
    int bad = 0;
    for (uint64_t lo = 0; lo < 0x40000; lo += 4096)
        for (uint64_t n = 4096; n <= 0x20000; n += 4096) {
            Range out;
            if (!rounded(0x100000 + lo, 0x100000 + lo + n, alignment(4096, 4096, 16384), end, out) || out.lo % 16384 ||
                out.hi % 16384 || out.lo > 0x100000 + lo || out.hi < 0x100000 + lo + n)
                bad++;
        }
    check(bad == 0, "every 4 KiB range rounds out to whole hardware pages");

    // darwin_mem_discard's split: what it replaces is whole pages of darwin_mem_hardware_page(), the rest is zeroed in place
    uintptr_t lo, hi;
    darwin_mem_whole_pages(0x1000, 0x2000, 16384, &lo, &hi);
    check(lo == hi, "a 4 KiB free inside a hardware page replaces nothing (Rosetta used to replace it)");
    darwin_mem_whole_pages(0x1000, 0x2000, 4096, &lo, &hi);
    check(lo == 0x1000 && hi == 0x2000, "the old split at the 4 KiB process page: the replacement run #29 met");
    darwin_mem_whole_pages(0x3000, 0x12000, 16384, &lo, &hi);
    check(lo == 0x4000 && hi == 0x10000, "the whole hardware pages inside, the edges left to memset");
    darwin_mem_whole_pages(0x4000, 0x8000, 16384, &lo, &hi);
    check(lo == 0x4000 && hi == 0x8000, "one whole hardware page");
    darwin_mem_whole_pages(0x4000, 0x4000, 16384, &lo, &hi);
    check(lo == hi, "empty");
    darwin_mem_whole_pages(UINTPTR_MAX - 0x2fff, UINTPTR_MAX, 16384, &lo, &hi);
    check(lo == hi, "at the top of the address space: no wrap");
    // The native route (16 KiB process pages) gives the split it always gave; the simulated Rosetta route never leaves a
    // replacement edge inside a hardware page, and every whole hardware page inside a free is still given back
    int split = 0, lost = 0;
    for (uintptr_t a = 0x100000; a < 0x140000; a += 4096)
        for (uintptr_t n = 4096; n <= 0x30000; n += 4096) {
            darwin_mem_whole_pages(a, a + n, 16384, &lo, &hi);
            if (lo != hi && (lo % 16384 || hi % 16384 || lo < a || hi > a + n)) split++;
            const uintptr_t first = (a + 16383) & ~(uintptr_t)16383, last = (a + n) & ~(uintptr_t)16383;
            if (first < last && (lo != first || hi != last)) lost++;
        }
    check(split == 0, "no replacement edge inside a hardware page");
    check(lost == 0, "every whole hardware page inside a free is replaced");
    std::printf("rosetta import geometry: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
