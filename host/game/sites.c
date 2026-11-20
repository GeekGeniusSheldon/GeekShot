/* (longshot) The hook sites' flags and callback slots, and the data rules' values and tables (host/game/sites.h has what
   they are; docs/dev/reference/hooks.md the whole). */
#include "sites.h"
#include "phases.h"

#include <stdlib.h>
#include <string.h>

int hos_site_none(Ctx *A64_NOESC c) { (void)c; return 0; }

/* (a replaced bl's hook stores the function the lift calls there before the callback: sites.h) */
_Thread_local uint64_t hos_site_callee;

/* (each site's pair, named as the lifted hook names them; the engine's own sites on from the start: no start-up order.
   A value's or a table's storage is where the feature that owns it defines it: the symbol sites.def names) */
#define HOS_SITE(id, name) volatile uint8_t hos_site_on_##id; HosSiteFn volatile hos_site_fn_##id = hos_site_none;
#define HOS_SITE_ENGINE(id, name, fn) volatile uint8_t hos_site_on_##id = 1; HosSiteFn volatile hos_site_fn_##id = fn;
#define HOS_VALUE(id, name, type, symbol)
#define HOS_TABLE(id, name, symbol)
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE

typedef struct {
    const char *name;
    volatile uint8_t *on;
    HosSiteFn volatile *fn;
} Site;

static const Site sites[] = {
#define HOS_SITE(id, name) {name, &hos_site_on_##id, &hos_site_fn_##id},
#define HOS_SITE_ENGINE(id, name, fn) HOS_SITE(id, name)
#define HOS_VALUE(id, name, type, symbol)
#define HOS_TABLE(id, name, symbol)
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE
    {NULL, NULL, NULL}
};

static const Site *find(const char *name) {
    for (const Site *s = sites; name && s->name; s++)
        if (!strcmp(s->name, name)) return s;
    return NULL;
}

int hos_site_set(const char *name, HosSiteFn fn) {
    const Site *s = find(name);
    if (!s) return 0;
    if (fn) {   /* (the slot first, then the flag: a hook that sees the flag sees this callback or the one before) */
        *s->fn = fn;
        __atomic_store_n(s->on, 1, __ATOMIC_RELEASE);
    } else {    /* (the flag first; the slot then calls nothing, for a hook that read the flag just before) */
        __atomic_store_n(s->on, 0, __ATOMIC_RELEASE);
        *s->fn = hos_site_none;
    }
    return 1;
}

HosSiteFn hos_site_get(const char *name) {
    const Site *s = find(name);
    return s ? (*s->on ? *s->fn : hos_site_none) : NULL;
}

int hos_site_count(void) { return (int)(sizeof sites / sizeof sites[0]) - 1; }

const char *hos_site_name(int i) { return i >= 0 && i < hos_site_count() ? sites[i].name : NULL; }

/* ---- data rules: values and tables ---- */
typedef struct {
    const char *name;
    volatile void *at;
    unsigned size;
} Value;

static const Value values[] = {
#define HOS_SITE(id, name)
#define HOS_SITE_ENGINE(id, name, fn)
#define HOS_VALUE(id, name, type, symbol) {name, &symbol, sizeof(type)},
#define HOS_TABLE(id, name, symbol)
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE
    {NULL, NULL, 0}
};

int hos_value_set(const char *name, uint64_t v) {
    for (const Value *x = values; name && x->name; x++) {
        if (strcmp(x->name, name)) continue;
        switch (x->size) {   /* (one store, which the hook's one load sees whole) */
        case 1: __atomic_store_n((volatile uint8_t *)x->at, (uint8_t)v, __ATOMIC_RELEASE); break;
        case 2: __atomic_store_n((volatile uint16_t *)x->at, (uint16_t)v, __ATOMIC_RELEASE); break;
        case 4: __atomic_store_n((volatile uint32_t *)x->at, (uint32_t)v, __ATOMIC_RELEASE); break;
        default: __atomic_store_n((volatile uint64_t *)x->at, v, __ATOMIC_RELEASE); break;
        }
        return 1;
    }
    return 0;
}

typedef struct {
    const char *name;
    const void *volatile *at;
    volatile uint32_t *readers;
} Table;

/* (each table's readers: the hooks in it now, hos_table_enter / hos_table_leave) */
#define HOS_SITE(id, name)
#define HOS_SITE_ENGINE(id, name, fn)
#define HOS_VALUE(id, name, type, symbol)
#define HOS_TABLE(id, name, symbol) volatile uint32_t hos_table_readers_##id;
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE

static const Table tables[] = {
#define HOS_SITE(id, name)
#define HOS_SITE_ENGINE(id, name, fn)
#define HOS_VALUE(id, name, type, symbol)
#define HOS_TABLE(id, name, symbol) {name, &symbol, &hos_table_readers_##id},
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE
    {NULL, NULL, NULL}
};

/* (the tables replaced, each with its table's readers: freed once those have been seen at 0 after the replacement) */
typedef struct {
    void *table;
    volatile uint32_t *readers;
} Retired;
static Retired retired[256];
static int nretired;
static volatile long retire_lock;   /* (the publishers' and the reclaim's: the hooks never take it) */
static int reclaim_phase;           /* (the acquire phase's handle, added at the first retirement: under retire_lock) */

static void reclaim_at_phase(void *user, uint64_t frame) {
    (void)user, (void)frame;
    hos_tables_reclaim();
}

void hos_tables_reclaim(void) {
    while (__sync_lock_test_and_set(&retire_lock, 1)) {}
    int kept = 0;
    for (int i = 0; i < nretired; i++) {
        /* (seq_cst, as the readers' enter and the publisher's exchange, which this thread's lock orders before it) */
        if (__atomic_load_n(retired[i].readers, __ATOMIC_SEQ_CST)) retired[kept++] = retired[i];
        else free(retired[i].table);
    }
    nretired = kept;
    __sync_lock_release(&retire_lock);
}

int hos_table_publish(const char *name, const void *table) {
    for (const Table *t = tables; name && t->name; t++) {
        if (strcmp(t->name, name)) continue;
        const void *old = __atomic_exchange_n(t->at, table, __ATOMIC_SEQ_CST);
        if (old) {
            int add = 0;
            while (__sync_lock_test_and_set(&retire_lock, 1)) {}
            if (nretired < (int)(sizeof retired / sizeof retired[0])) retired[nretired++] = (Retired){(void *)old, t->readers};
            /* (past 256 waiting for their readers the old table stays allocated: never freed early) */
            if (!__atomic_load_n(&reclaim_phase, __ATOMIC_RELAXED)) __atomic_store_n(&reclaim_phase, -1, __ATOMIC_RELAXED), add = 1;
            __sync_lock_release(&retire_lock);
            /* (the phase table's own lock is not taken under ours. Order 20: the engine's range, host/game/phases.h) */
            if (add)   /* (0 when the phase's table is full: the next retirement tries again) */
                __atomic_store_n(&reclaim_phase, game_phase_add(GAME_PHASE_ACQUIRE, 20, reclaim_at_phase, NULL), __ATOMIC_RELAXED);
            hos_tables_reclaim();
        }
        return 1;
    }
    return 0;
}
