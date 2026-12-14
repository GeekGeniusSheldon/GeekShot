/* (first_page.c and map_pages.c: both build with the gpu_pages_set cut, so both must catch its mutants) */
/* hos_gpu_pages_set's bits exactly: the range's pages and the one before, the table's index wrapping, no others */
static int pages_exact(void) {
    static const uint64_t firsts[] = {0, 1, 7, 8, 9, 15, 16, 100, A64_DIRTY_PAGES - 9, A64_DIRTY_PAGES - 8, A64_DIRTY_PAGES - 1,
                                      A64_DIRTY_PAGES, 3 * A64_DIRTY_PAGES + 5};
    for (unsigned f = 0; f < sizeof firsts / sizeof *firsts; f++)
        for (uint64_t pages = 1; pages <= 40; pages++)
            for (int o = 0; o < 4; o++) {
                /* (a range may start and end anywhere in a page) */
                const uint64_t off = o & 1 ? 0xFFF : 0, tail = o & 2 ? 0xFFF : 0;
                if ((pages << 12) <= off + tail) continue;
                memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
                const uint64_t guest = (firsts[f] << 12) + off, size = (pages << 12) - off - tail;
                hos_gpu_pages_set(guest, size);
                const uint64_t lo = firsts[f] ? firsts[f] - 1 : 0, hi = (guest + size + 0xFFF) >> 12;
                for (uint64_t q = 0; q < A64_DIRTY_PAGES; q++) {
                    const int want = ((q - lo) & (A64_DIRTY_PAGES - 1)) < hi - lo;
                    if ((a64_gpu_pages[q >> 3] >> (q & 7) & 1) != want)
                        return printf("pages %#llx..%#llx: the bit of table page %#llx is %d\n", (unsigned long long)lo,
                                      (unsigned long long)hi, (unsigned long long)q, !want), 1;
                }
            }
    /* (a range the table's size: every bit, through the whole-table branch) */
    memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
    hos_gpu_pages_set(5 << 12, A64_DIRTY_PAGES << 12);
    for (size_t i = 0; i < sizeof a64_gpu_pages; i++)
        if (a64_gpu_pages[i] != 0xFF)
            return printf("a range the table's size: the bit of table page %#zx is 0\n", 8 * i + __builtin_ctz(~a64_gpu_pages[i] & 0xFF)), 1;
    return 0;
}
