/* (longshot) The engine's callbacks at the game's hook sites (game/<build id>/sites.toml, host/game/sites.def), where the
   feature itself lives in another file: each is what the text patch it replaced (nx2/oot_patches.py) put at that place,
   with the answer the site's form reads (docs/hooks.md). */
#include "hos.h"
#include "game/sites.h"

int hos_oot_opening(Ctx *c, int mode);   /* (host/hos_main.c: Skip opening) */

/* opening.request (entry): mode 0 observes the request; the function goes on */
int hos_site_opening_request(Ctx *A64_NOESC c) {
    hos_oot_opening(c, 0);
    return 0;
}

/* opening.timeline (entry, can_return): non-zero leaves the timeline unstarted */
int hos_site_opening_timeline(Ctx *A64_NOESC c) { return hos_oot_opening(c, 1); }

/* opening.skipQuery (entry, can_return): non-zero answers the query (x0 set by hos_oot_opening) */
int hos_site_opening_skip_query(Ctx *A64_NOESC c) { return hos_oot_opening(c, 2); }

int hos_oot_trace_save(Ctx *c);   /* (host/hos_main.c) */

/* save.request (entry, can_return): non-zero drops the request, x0 = 0 set by hos_oot_trace_save */
int hos_site_save_request(Ctx *A64_NOESC c) { return hos_oot_trace_save(c); }
