/* (longshot) The hook sites' flags and callback slots (host/game/sites.h has what they are; docs/hooks.md the whole). */
#include "sites.h"

#include <string.h>

void hos_site_none(Ctx *A64_NOESC c) { (void)c; }

/* (each site's pair, named as the lifted hook names them; the engine's own sites on from the start: no start-up order) */
#define HOS_SITE(id, name) volatile uint8_t hos_site_on_##id; A64Fn volatile hos_site_fn_##id = hos_site_none;
#define HOS_SITE_ENGINE(id, name, fn) volatile uint8_t hos_site_on_##id = 1; A64Fn volatile hos_site_fn_##id = fn;
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE

typedef struct {
    const char *name;
    volatile uint8_t *on;
    A64Fn volatile *fn;
} Site;

static const Site sites[] = {
#define HOS_SITE(id, name) {name, &hos_site_on_##id, &hos_site_fn_##id},
#define HOS_SITE_ENGINE(id, name, fn) HOS_SITE(id, name)
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
    {NULL, NULL, NULL}
};

static const Site *find(const char *name) {
    for (const Site *s = sites; name && s->name; s++)
        if (!strcmp(s->name, name)) return s;
    return NULL;
}

int hos_site_set(const char *name, A64Fn fn) {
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

A64Fn hos_site_get(const char *name) {
    const Site *s = find(name);
    return s ? (*s->on ? *s->fn : hos_site_none) : NULL;
}

int hos_site_count(void) { return (int)(sizeof sites / sizeof sites[0]) - 1; }

const char *hos_site_name(int i) { return i >= 0 && i < hos_site_count() ? sites[i].name : NULL; }
