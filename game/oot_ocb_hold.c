/* (longshot) The neighbouring map the OptimizeChangeBank thread preloads, kept while the game's choice only flickers: the
   lifted f_832b9880 hands its choice to hos_oot_ocb_pick before it asks for the unit and lets the others go (the hook
   site preload.choice: game/sites/sites.toml, game/oot_sites.c); game/oot_ocb_hold.h has why and the rule.
   HOS_OCB_HOLD_MS=<ms>: a new choice is taken once it has stayed the choice that long (OCB_HOLD_DEFAULT_MS with no switch);
   0, a negative number or off: the game's own choice at every frame. Another build than the one the manager's layout
   comes from (OCB_BUILD): the game's own too.
   HOS_OCB_PRELOAD unset or 0: no neighbouring map preloaded during play, an area loads when it is entered; 1: the game's
   preload with the hold (oot_ocb_preload_on, oot_ocb_none). */
#include "game_host.h"   /* (what the host gives the game: host/game_host.h) */
#include "oot_ocb_hold.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define OCB_HOLD_DEFAULT_MS 2000
#define OCB_BUILD "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   /* (main's build id: the supported build's) */

static OotOcbHold hold = OOT_OCB_HOLD_INIT;
static SRWLOCK hold_lock = SRWLOCK_INIT;   /* (one manager, updated once a frame; this does not rely on it) */
static int hold_read;                      /* (the switch and the build read, under hold_lock) */
static int64_t hold_ns;                    /* (0: the game's own choice; never below 0) */
static int no_preload;              /* (under hold_lock: HOS_OCB_PRELOAD, no neighbour preloaded) */
static long long calls;                    /* (under hold_lock: updates seen, for the log's counts) */
/* (the hold's clock: the wall's, or the game clock's while an input recording is recorded or played, so a held choice is
   taken on the same frame of a replay as of its recording: host/input_movie.c; under hold_lock) */
int64_t hos_input_movie_time(HosMovieTime *t, int64_t wall_ns);
static HosMovieTime hold_time;

static uint64_t guest_load(void *ctx, uint64_t addr, int size) {
    Ctx *c = (Ctx *)ctx;
    return size == 1 ? recomp_load8(c, addr) : size == 4 ? recomp_load32(c, addr) : recomp_load64(c, addr);
}

/* chosen: the update's unit (x21, its low 32 bits; bit 31: none); mgr: the manager (x19). The unit it goes on with */
uint64_t hos_oot_ocb_pick(Ctx *c, uint64_t mgr, uint64_t chosen) {
    const int want = (int)(uint32_t)chosen;
    AcquireSRWLockExclusive(&hold_lock);
    if (!hold_read) {
        hold_read = 1;
        hold_ns = oot_ocb_hold_ms(getenv("HOS_OCB_HOLD_MS"), OCB_HOLD_DEFAULT_MS) * 1000000;
        no_preload = !oot_ocb_preload_on(getenv("HOS_OCB_PRELOAD"));
        if (no_preload && strcmp(hos_main_build_id, OCB_BUILD) != 0) no_preload = 0;   /* (the line below says so) */
        if (no_preload)
            hos_log("ocb: no neighbouring map preloaded during play: an area loads when it is entered (HOS_OCB_PRELOAD=1: "
                    "the game's preload)");
        else if (hold_ns > 0 && strcmp(hos_main_build_id, OCB_BUILD) != 0) {
            hos_log("ocb: build %.8s is not the one the preload manager's layout comes from (%.8s): the game's own choice",
                    hos_main_build_id, OCB_BUILD);
            hold_ns = 0;
        } else if (hold_ns > 0)
            hos_log("ocb: a new neighbour to preload is taken once it stays the choice %lld ms (HOS_OCB_HOLD_MS; 0: the "
                    "game's own at every frame)", (long long)(hold_ns / 1000000));
        else
            hos_log("ocb: off (HOS_OCB_HOLD_MS): the game's own choice of a neighbour to preload at every frame");
    }
    int out = want;
    if (no_preload) out = oot_ocb_none(guest_load, c, mgr, want);
    else if (hold_ns > 0) {
        const long long refused = hold.refused;
        out = oot_ocb_step(&hold, guest_load, c, mgr, want, hold_ns, hos_input_movie_time(&hold_time, hos_now_ns()));
        if (hold.refused != refused && !refused)
            hos_log("ocb: the preload manager at 0x%llx is not laid out as game/oot_ocb_hold.h knows it: the game's own "
                    "choice at each such update", (unsigned long long)mgr);
        if (++calls % 18000 == 0)
            hos_log("ocb: %lld choices of another neighbour held back, %lld taken, %lld updates refused, in %lld updates",
                    hold.held_back, hold.taken, hold.refused, calls);
    }
    ReleaseSRWLockExclusive(&hold_lock);
    return out == want ? chosen : (uint64_t)(uint32_t)out;
}
