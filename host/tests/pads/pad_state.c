/* host/pad_sdl.c pads_state_take (hos_sdl_pads): the last poll's buttons, sticks, pad count and R2's pull, read as one under
   its lock and one verdict of freshness. The builder's pads, stalled past 100 ms, give none of them; SDL's own keep their
   last read, but for a touchpad's press, which lets go with any stale poll as it did on main (review F17). The pull is
   never fresher or staler than the buttons it is read with (review F15). */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
typedef int SRWLOCK;
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
static SRWLOCK state_lock;
static int64_t state_sample_ns, clock_now;
static uint64_t state_buttons;
static int32_t state_stick[4];
static int state_count, state_deck_builtin, state_r2, state_touch, remote;
static int64_t hos_now_ns(void) { return clock_now; }
static int game_builder_pads_remote(void) { return remote; }
#include "cut/pad_state.inc"

static int deck, touch;
static int32_t stick[4];
static int take(uint64_t *b, int *r2) {
    memset(stick, 0, sizeof stick);
    deck = touch = -1, *b = 0, *r2 = -1;
    return pads_state_take(b, stick, &deck, r2, &touch);
}

int main(void) {
    const int64_t ms = 1000000;
    clock_now = 10000 * ms, state_buttons = 1u << 9, state_count = 1, state_r2 = 700, state_touch = 2;
    state_deck_builtin = 1, state_stick[2] = 20000;
    uint64_t b;
    int r2;
    for (remote = 0; remote <= 1; remote++) {
        state_sample_ns = clock_now - 4 * ms;   /* (fresh: all of it) */
        CHECK(take(&b, &r2) == 1 && b == 1u << 9 && r2 == 700 && touch == 2 && deck == 1 && stick[2] == 20000);
        state_sample_ns = clock_now - 100 * ms;   /* (100 ms is not yet stale) */
        CHECK(take(&b, &r2) == 1 && b == 1u << 9 && r2 == 700 && touch == 2);
        state_sample_ns = clock_now - 101 * ms;   /* (stale: the builder's none of it, SDL's own all of it as last read, but
                                                     a touchpad's press, which lets go with any stale poll, as on main) */
        CHECK(take(&b, &r2) == (remote ? 0 : 1) && b == (remote ? 0 : 1u << 9) && r2 == (remote ? 0 : 700));
        CHECK(touch == 0 && deck == (remote ? 0 : 1) && stick[2] == (remote ? 0 : 20000));
        state_sample_ns = 0;   /* (never polled: the builder's none of it, touch press too; SDL's own as they are) */
        CHECK(take(&b, &r2) == (remote ? 0 : 1) && r2 == (remote ? 0 : 700) && touch == (remote ? 0 : 2));
    }
    /* (no pull asked: the rest as ever) */
    remote = 0, state_sample_ns = clock_now;
    {
        int32_t s[4] = {0};
        b = 0;
        CHECK(pads_state_take(&b, s, NULL, NULL, NULL) == 1 && b == 1u << 9);
    }
    return LS_DONE();
}
