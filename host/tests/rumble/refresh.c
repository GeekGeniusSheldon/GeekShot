/* A held rumble is sent again before SDL's one-second effect ends, and a controller that just opened gets it
   (pad_sdl.c rumble_due): SDL_GameControllerRumble stops when its duration ends. */
#include "c_check.h"
#include "cut/rumble_due.inc"
#define HALF 500000000LL
int main(void) {
    CHECK(rumble_due(1000, 0, 0, 0, 1000, 0) == 1);              /* a controller not sent this yet */
    CHECK(rumble_due(1000, 0, 1000, 0, 1000, 1000) == 0);        /* the same strength, just sent */
    CHECK(rumble_due(1000, 0, 1000, 0, 1000 + HALF - 1, 1000) == 0);
    CHECK(rumble_due(1000, 0, 1000, 0, 1000 + HALF, 1000) == 1); /* still wanted, the effect about to end */
    CHECK(rumble_due(0, 0, 0, 0, 1000 + HALF, 1000) == 0);       /* silence is not sent again */
    CHECK(rumble_due(0, 0, 1000, 200, 1000, 0) == 1);            /* a stop */
    return LS_DONE();
}
