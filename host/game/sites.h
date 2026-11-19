/* (longshot) The hook sites' host side: for each site of host/game/sites.def a flag byte and a callback slot, which the hook
   the lift emits at the site reads (nx2/hooks.py, docs/hooks.md):

       if (hos_site_on_<ident>) hos_site_fn_<ident>(c);

   A dormant site (its flag 0) costs one byte load and a predicted branch. The callback gets the guest context at the site and
   may read and write the registers the site's table entry names (its args). One slot per site for now: the engine's own
   features take theirs statically (HOS_SITE_ENGINE); dispatch to several subscribers, the mods', comes with the script
   runtime. */
#ifndef HOS_GAME_SITES_H
#define HOS_GAME_SITES_H

#include <stdint.h>
#include "a64.h"   /* (Ctx, A64Fn, A64_NOESC) */

#define HOS_SITE(id, name) extern volatile uint8_t hos_site_on_##id; extern A64Fn volatile hos_site_fn_##id;
#define HOS_SITE_ENGINE(id, name, fn) HOS_SITE(id, name) void fn(Ctx *A64_NOESC c);
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE

/* A callback that does nothing: an unsubscribed site's slot, so a hook that read the flag just before it was cleared calls
   this, never a null pointer */
void hos_site_none(Ctx *A64_NOESC c);

/* The site named name (its table name, "text.letterStep") calls fn from now on, its flag set; fn NULL turns the site off.
   Returns 0 when the host has no such site */
int hos_site_set(const char *name, A64Fn fn);

/* The callback of the site named name (hos_site_none when off), or NULL when the host has no such site */
A64Fn hos_site_get(const char *name);

/* The sites the host knows, in host/game/sites.def's order: their count, and each one's name (NULL past the end) */
int hos_site_count(void);
const char *hos_site_name(int i);

#endif
