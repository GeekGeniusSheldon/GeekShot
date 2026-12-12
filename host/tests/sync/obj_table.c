/* The sync objects' table stays bounded while the game makes and finalizes objects at new addresses (about 7 MB a minute
   grew in a memory tour), and finds every live object; HOS_SYNC_TABLE_COMPACT=0 grows as before; 200,000 live grow it. */
#include "obj_harness.h"
#include "cut/oc_table.inc"
static Obj *obj_lookup_real(uint64_t key, int kind);
static Obj *counted_lookup(uint64_t key, int kind);
static int obj_cache_due;
#define obj_lookup counted_lookup
#include "cut/oc_cache.inc"
#undef obj_lookup
#include "cut/oc_real.inc"

static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void require(int ok, const char *m) { if (!ok) { fprintf(stderr, "FAIL: %s\n", m); exit(1); } }
static Obj *counted_lookup(uint64_t key, int kind) { return obj_lookup_real(key, kind); }

static int churn(int expect_growth) {
    enum { LIVE = 3000, PER_FRAME = 25 };
    const long frames = 24000;   /* (400 s of frames: many times the graves' 30 s) */
    static uint64_t live_keys[LIVE];
    static Obj *live_objs[LIVE];
    for (int i = 0; i < LIVE; i++) {
        live_keys[i] = 0x2000000000ull + (uint64_t)i * 0x40;
        live_objs[i] = obj_lookup_real(live_keys[i], K_MUTEX);
        require(live_objs[i] != NULL, "a live object is made");
    }
    uint64_t key = 0x3000000000ull, peak_cap = 0;
    long long peak_big = 0, half_big = 0;
    for (long f = 0; f < frames; f++) {
        if (f == frames / 2) half_big = peak_big;
        uint64_t keys[PER_FRAME];
        for (int i = 0; i < PER_FRAME; i++) {
            keys[i] = key, key += 0x40;   /* (an address never used before, as heap memory gives) */
            require(obj_lookup_real(keys[i], i & 1 ? K_EVENT : K_MUTEX) != NULL, "a short-lived object is made");
        }
        for (int i = 0; i < PER_FRAME; i++) drop(keys[i]);
        clock_ns += 16666667;
        if (cap > peak_cap) peak_cap = cap;
        if (big_live > peak_big) peak_big = big_live;
    }
    for (int i = 0; i < LIVE; i++)
        require(obj_lookup_real(live_keys[i], K_MUTEX) == live_objs[i], "a live object is found again as itself");
    if (expect_growth) {
        require(peak_cap > (1u << 17), "the table grows past 2^17 slots with compaction off");
    } else {
        require(peak_cap <= (1u << 17), "the table stays at 2^17 slots or fewer while few objects are alive");
        /* (the tombstones a table holds, the graves' 30 s and the spares: a size reached early and kept, not one that grows) */
        require(peak_big <= half_big + (1ll << 20), "the tables and the objects' chunks grow no more in the run's second half");
        require(peak_big < (64ll << 20), "the tables and the objects' chunks stay under 64 MB");
    }
    return 0;
}

static int growth(void) {
    enum { LIVE = 200000 };
    static Obj *objs[LIVE];
    for (int i = 0; i < LIVE; i++) objs[i] = obj_lookup_real(0x4000000000ull + (uint64_t)i * 0x40, K_EVENT);
    for (int i = 0; i < LIVE; i++)
        require(obj_lookup_real(0x4000000000ull + (uint64_t)i * 0x40, K_EVENT) == objs[i], "each live object is found again");
    require(cap >= (1u << 19) && used * 2 <= cap, "the table grows with the live objects, at most half full");
    return 0;
}

int obj_table_main(const char *mode) {
    if (!strcmp(mode, "churn")) return churn(0);
    if (!strcmp(mode, "churn-growth")) return churn(1);
    if (!strcmp(mode, "growth")) return growth();
    fprintf(stderr, "usage: churn | churn-growth | growth\n");
    return 2;
}
