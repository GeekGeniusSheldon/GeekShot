/* host/background_pause.c's decisions: the row off never holds, a start not before the window was in front once, an
   overlay is the game's only over the game, a hold only after 200 ms out of front; a movie's clock leaves holds out. */
#include <stdint.h>
#include "c_check.h"
static int64_t wall;
static int64_t hos_now_ns(void) { return wall; }
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static SRWLOCK pause_time_lock = SRWLOCK_INIT;
static int64_t pause_total_ns, pause_from_ns;
#include "cut/pause_decide.inc"
#include "cut/pause_movie_now.inc"

int main(void) {
    CHECK(!pause_wanted(0, 1, 0, 1) && !pause_wanted(0, 1, 0, 0));   /* (option, was in front, in front, minimised) */
    CHECK(!pause_wanted(1, 0, 0, 0) && !pause_wanted(1, 0, 0, 1));
    CHECK(!pause_wanted(1, 1, 1, 0) && pause_wanted(1, 1, 0, 0) && pause_wanted(1, 1, 0, 1));
    int last = 1;
    CHECK(pause_front_decide(1, 0, &last) == 1);
    CHECK(pause_front_decide(0, 1, &last) == 1);   /* a toast over the game: the game's */
    CHECK(pause_front_decide(0, 0, &last) == 0);
    CHECK(pause_front_decide(0, 1, &last) == 0);   /* a toast over another window */
    CHECK(pause_front_decide(1, 0, &last) == 1 && last == 1);
    int64_t since = 0;
    const int64_t ms = 1000000, s = 1000000000;
    CHECK(!pause_due(1, 1000 * ms, &since) && !pause_due(1, 1199 * ms, &since) && pause_due(1, 1200 * ms, &since));
    CHECK(!pause_due(0, 1201 * ms, &since) && since == 0);
    CHECK(!pause_due(1, 1300 * ms, &since) && !pause_due(0, 1400 * ms, &since));   /* a moment in front starts again */
    CHECK(!pause_due(1, 1450 * ms, &since) && !pause_due(1, 1600 * ms, &since) && pause_due(1, 1650 * ms, &since));
    /* (host/nn_video.c dec_acquire's clock: the picture due after a hold is the one it stopped at) */
    wall = 1 * s;
    const int64_t clock_ns = movie_now();
    wall = 3 * s;
    CHECK(movie_now() - clock_ns == 2 * s);
    pause_clock(wall, 0);
    wall = 8 * s;
    CHECK(movie_now() - clock_ns == 2 * s);
    wall = 13 * s;
    pause_clock(0, wall);
    CHECK(movie_now() - clock_ns == 2 * s);
    wall = 13 * s + s / 2;
    CHECK(movie_now() - clock_ns == 2 * s + s / 2);
    pause_clock(wall, 0);
    wall += 4 * s;
    pause_clock(0, wall);
    CHECK(movie_now() - clock_ns == 2 * s + s / 2 && hos_background_held_ns() == 14 * s);
    return LS_DONE();
}
