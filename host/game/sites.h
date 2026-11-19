/* (longshot) The hook sites' host side (nx2/hooks.py, docs/hooks.md).

   Callback sites: for each site of host/game/sites.def a flag byte and a callback slot, which the hook the lift emits at
   the site reads:

       if (hos_site_on_<ident>) hos_site_fn_<ident>(c);

   A dormant site (its flag 0) costs one byte load and a predicted branch. The callback gets the guest context at the site and
   may read and write the registers the site's table entry names (its args). It returns an int, which only some forms read:
   an entry site with can_return returns from the function when it is not 0, a branch site takes the branch. One slot per
   site for now: the engine's own features take theirs statically (HOS_SITE_ENGINE); dispatch to several subscribers, the
   mods', comes with the script runtime.

   Data rules: the lift inlines the rule's C at the site, reading a host value (HOS_VALUE: a word the C reads with one load)
   or, later, a table (HOS_TABLE: a pointer to a table nobody writes again). The host fills them without a lock on the game's
   side: a value with one atomic store (hos_value_set), a table by publishing a new one in place of the old with one atomic
   exchange of the pointer (hos_table_publish). A hook that loaded the old pointer finishes with the old table, which is
   kept until hos_tables_quiesce, called where no game thread can be in a hook (none yet: M3's frame phases). */
#ifndef HOS_GAME_SITES_H
#define HOS_GAME_SITES_H

#include <stdint.h>
#include "a64.h"   /* (Ctx, A64_NOESC) */

typedef int (*HosSiteFn)(Ctx *A64_NOESC c);

#define HOS_SITE(id, name) extern volatile uint8_t hos_site_on_##id; extern HosSiteFn volatile hos_site_fn_##id;
#define HOS_SITE_ENGINE(id, name, fn) HOS_SITE(id, name) int fn(Ctx *A64_NOESC c);
#define HOS_VALUE(id, name, type, symbol) extern volatile type symbol;
#define HOS_TABLE(id, name, symbol) extern const void *volatile symbol;
#include "sites.def"
#undef HOS_SITE
#undef HOS_SITE_ENGINE
#undef HOS_VALUE
#undef HOS_TABLE

/* A callback that does nothing and answers 0: an unsubscribed site's slot, so a hook that read the flag just before it was
   cleared calls this, never a null pointer */
int hos_site_none(Ctx *A64_NOESC c);

/* The site named name (its table name, "text.letterStep") calls fn from now on, its flag set; fn NULL turns the site off.
   Returns 0 when the host has no such site */
int hos_site_set(const char *name, HosSiteFn fn);

/* The callback of the site named name (hos_site_none when off), or NULL when the host has no such site */
HosSiteFn hos_site_get(const char *name);

/* The sites the host knows, in host/game/sites.def's order: their count, and each one's name (NULL past the end) */
int hos_site_count(void);
const char *hos_site_name(int i);

/* A rule's value set (its low bytes, as wide as the value), one atomic store: 0 when the host has no such value */
int hos_value_set(const char *name, uint64_t v);

/* A rule's table: table (the caller's, never written again, from malloc) in place of the one before, which is kept until
   hos_tables_quiesce; NULL turns the rule off. 0 when the host has no such table */
int hos_table_publish(const char *name, const void *table);

/* The tables replaced since the last call freed. Only where no game thread can be inside a hook */
void hos_tables_quiesce(void);

#endif
