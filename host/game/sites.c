/* (longshot) The hook sites' flags and callback slots, and the data rules' values and tables (host/game/sites.h has what
   they are; docs/hooks.md the whole). */
#include "sites.h"

#include <stdlib.h>
#include <string.h>

int hos_site_none(Ctx *A64_NOESC c) { (void)c; return 0; }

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
} Table;

static const Table tables[] = {
#define HOS_SITE(id, name)
#define HOS_SITE_ENGINE(id, name, fn)
#define HOS_VALUE(id, name, type, symbol)
#define HOS_TABLE(id, name, symbol) {name, &symbol},
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE
    {NULL, NULL}
};

/* (the tables replaced, kept until a quiescent point: a hook may still be reading one) */
static void *retired[256];
static int nretired;
static volatile long retire_lock;   /* (the publishers' alone: the hooks never take it) */

int hos_table_publish(const char *name, const void *table) {
    for (const Table *t = tables; name && t->name; t++) {
        if (strcmp(t->name, name)) continue;
        const void *old = __atomic_exchange_n(t->at, table, __ATOMIC_ACQ_REL);
        if (old) {
            while (__sync_lock_test_and_set(&retire_lock, 1)) {}
            if (nretired < (int)(sizeof retired / sizeof retired[0])) retired[nretired++] = (void *)old;
            /* (past 256 replacements between two quiescent points the old table stays allocated: never freed early) */
            __sync_lock_release(&retire_lock);
        }
        return 1;
    }
    return 0;
}

void hos_tables_quiesce(void) {
    while (__sync_lock_test_and_set(&retire_lock, 1)) {}
    for (int i = 0; i < nretired; i++) free(retired[i]);
    nretired = 0;
    __sync_lock_release(&retire_lock);
}
