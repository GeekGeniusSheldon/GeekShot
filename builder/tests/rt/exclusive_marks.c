/* builder/rt/a64_rt.c's exclusive monitor and the soft write watch: a store must be in memory before its page's mark
   (gpu/render/rx_buffer.cpp takes the mark, then reads the page). Directed cases pin the monitor's rules; a seeded run
   compares it with its documented model (STXR succeeds when the reservation matches and memory still holds LDXR's value). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 4096, PAGES = 4 };
static _Alignas(PAGE) uint8_t window[PAGES * PAGE];
static uint8_t *guest = window;   /* (a pointer, as A64_MEM is: no alignment known beyond the guest's) */
#define A64_PTR(a) (guest + (uint32_t)(a))
typedef struct GuestContext { uint64_t excl_addr, excl_lo, excl_hi; uint32_t excl_size; int excl_valid; } GuestContext;

/* every mark: where, how long, and the bytes it covered when it was set */
typedef struct { uint64_t a; uint32_t n; uint8_t bytes[16]; } Mark;
static Mark marks[4];
static int nmarks;
static uint8_t dirty[PAGES];
static void mark(uint64_t a, uint32_t n) {
    if (nmarks == 4 || n > 16) { printf("FAIL: mark %d of %u bytes\n", nmarks, n); exit(1); }
    Mark *m = &marks[nmarks++];
    m->a = a, m->n = n, memcpy(m->bytes, A64_PTR(a), n);
    dirty[(uint32_t)a / PAGE] = 1, dirty[(uint32_t)(a + n - 1) / PAGE] = 1;
}
#define A64_MARK(a, n) mark((a), (n))
#include "cut/rt_exclusive.inc"

static int failures;
static void check(int ok, const char *what, uint64_t a, uint32_t n) {
    if (!ok && failures++ < 20) printf("FAIL: %s (address %#llx, %u bytes)\n", what, (unsigned long long)a, n);
}
static void quiet(void) { nmarks = 0; memset(dirty, 0, sizeof dirty); }
static uint64_t peek(uint64_t a, uint32_t n) { uint64_t v = 0; memcpy(&v, A64_PTR(a), n); return v; }
static void poke(uint64_t a, uint32_t n, uint64_t v) { memcpy(A64_PTR(a), &v, n); }
static uint64_t lane(uint64_t v, uint32_t n) { return n == 8 ? v : v & ((1ull << (8 * n)) - 1); }

/* a store that succeeded is published: both end pages marked, and no mark set before the bytes it covers */
static void published(uint64_t a, uint32_t n) {
    check(dirty[a / PAGE] && dirty[(a + n - 1) / PAGE], "store left its page unmarked", a, n);
    for (int i = 0; i < nmarks; i++)
        check(!memcmp(marks[i].bytes, A64_PTR(marks[i].a), marks[i].n), "page marked before the store", a, n);
}

static void directed(void) {
    for (uint32_t n = 1; n <= 8; n *= 2) {
        const uint64_t a = 2 * PAGE - n;   /* (the last slot of a page: the mark must name that page) */
        const uint64_t v = lane(0x8877665544332211ull, n), w = lane(0x0123456789ABCDEFull, n);
        GuestContext c = {0};
        poke(a, n, 0), quiet();
        check(recomp_stxr(&c, a, n, v) == 1 && peek(a, n) == 0, "STXR without LDXR stored", a, n);
        recomp_ldxr(&c, a, n), quiet();
        check(recomp_stxr(&c, a, n, v) == 0 && peek(a, n) == v, "STXR after LDXR failed", a, n);
        published(a, n);
        quiet();
        check(recomp_stxr(&c, a, n, w) == 1 && peek(a, n) == v, "second STXR on one reservation stored", a, n);
        recomp_ldxr(&c, a, n), poke(a, n, w), quiet();
        check(recomp_stxr(&c, a, n, v) == 1 && peek(a, n) == w, "STXR after another writer's store stored", a, n);
        recomp_ldxr(&c, a, n), recomp_clrex(&c), quiet();
        check(recomp_stxr(&c, a, n, v) == 1 && peek(a, n) == w, "STXR after CLREX stored", a, n);
        if (n < 8) {
            recomp_ldxr(&c, a - n, n), quiet();
            check(recomp_stxr(&c, a - n, 2 * n, v) == 1, "STXR of another size than LDXR stored", a - n, 2 * n);
        }
        recomp_ldxr(&c, a - 8, n), quiet();
        check(recomp_stxr(&c, a, n, v) == 1 && peek(a, n) == w, "STXR to another address than LDXR stored", a, n);
    }
    for (uint32_t n = 4; n <= 8; n += 4) {   /* (pairs ending the page) */
        const uint64_t a = 2 * PAGE - 2 * n, lo = lane(0x1122334455667788ull, n), hi = lane(0x99AABBCCDDEEFF00ull, n);
        GuestContext c = {0};
        uint64_t l, h;
        poke(a, n, 0), poke(a + n, n, 0);
        recomp_ldxp(&c, a, n, &l, &h), quiet();
        check(recomp_stxp(&c, a, n, lo, hi) == 0 && peek(a, n) == lo && peek(a + n, n) == hi, "STXP after LDXP failed", a, 2 * n);
        published(a, 2 * n);
        recomp_ldxp(&c, a, n, &l, &h), poke(a + n, n, lo), quiet();
        check(recomp_stxp(&c, a, n, hi, lo) == 1 && peek(a, n) == lo, "STXP after another writer changed the high half stored", a, 2 * n);
    }
}

/* the monitor against its model on one seeded stream of LDXR, STXR, CLREX and another writer's stores (half the time of
   the value already there) over the 32 bytes either side of a page boundary */
static void differential(uint32_t steps) {
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    GuestContext c = {0};
    struct { int valid; uint64_t a, v; uint32_t n; } model = {0};
    static uint8_t before[sizeof window];
    memset(guest, 0x5A, sizeof window);
    for (uint32_t i = 0; i < steps; i++) {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        const uint32_t r = (uint32_t)(rng >> 33), n = 1u << (r & 3);
        const uint64_t a = 2 * PAGE - 32 + (uint64_t)((r >> 2) % (64 / n)) * n, v = lane(rng * 0xD1B54A32D192ED03ull, n);
        quiet();
        memcpy(before, guest, sizeof window);
        switch ((r >> 8) & 3) {
        case 0:
            model.v = recomp_ldxr(&c, a, n);
            check(model.v == peek(a, n), "LDXR value", a, n);
            model.valid = 1, model.a = a, model.n = n;
            break;
        case 1: {
            const int ok = model.valid && model.a == a && model.n == n && peek(a, n) == model.v;
            model.valid = 0;
            check(recomp_stxr(&c, a, n, v) == (ok ? 0u : 1u), "STXR status differs from the model", a, n);
            if (ok) memcpy(&before[a], &v, n), published(a, n);
            check(!memcmp(before, guest, sizeof window), ok ? "STXR stored other bytes than the model" : "a failed STXR changed memory", a, n);
            break;
        }
        case 2: recomp_clrex(&c), model.valid = 0; break;
        default: poke(a, n, (r >> 10) & 1 ? v : peek(a, n));
        }
    }
}

int main(void) {
    directed();
    differential(200000);
    if (failures) printf("%d failures\n", failures);
    return failures != 0;
}
