/* host/hos_motion.h's readings from a VR controller (host/pad_sdl.c motion_poll's Aim hand): each new pose is a reading of
   its own, the same values or not, over its own time, so a hold followed by a turn turns by the turn alone; and the time a
   published reading covers is the pose's, not the poll's. */
#include <math.h>
#include "c_check.h"
#include "cut/motion_filter.inc"

/* rotation[2] after one more pose turning at 1 turn a second about the room's up (SDL's +Y on a pad held flat), dt after
   the last */
static float turn_by(HosMotion *m, float dt) {
    const float a[3] = {0, HOS_MOTION_G, 0}, g1[3] = {0, HOS_MOTION_TAU, 0};
    const float r0 = m->out.rotation[2];
    CHECK(hos_motion_update_at(m, a, g1, dt, 1, 1, 0, 0, 1) == 1);
    return m->out.rotation[2] - r0;
}
/* n poses held still (the same values each), dt apart: each one a reading */
static void hold(HosMotion *m, int n, float dt) {
    const float a[3] = {0, HOS_MOTION_G, 0}, g0[3] = {0, 0, 0};
    for (int i = 0; i < n; i++) CHECK(hos_motion_update_at(m, a, g0, dt, 1, 1, 0, 0, 1) == 1);
}

int main(void) {
    const float dt = 1.0f / 72;   /* (a Quest's frame) */
    HosMotion m;
    /* a hold past 0.1 s, then a turn: the turn's one pose covers its own time, not the hold's (once dropped as a stall) */
    hos_motion_reset(&m);
    hold(&m, 15, dt);
    CHECK(fabsf(turn_by(&m, dt) - dt) < 1e-3f);
    /* a shorter hold, then a turn: not made bigger by the hold's time */
    hos_motion_reset(&m);
    hold(&m, 3, dt);
    CHECK(fabsf(turn_by(&m, dt) - dt) < 1e-3f);
    /* a repeat the poll read before the pose (a source's first poll): its time is not added to the next pose's, which is
       the whole time since the pose before */
    hos_motion_reset(&m);
    hold(&m, 3, dt);
    {
        const float a[3] = {0, HOS_MOTION_G, 0}, g0[3] = {0, 0, 0};
        CHECK(hos_motion_update_at(&m, a, g0, 0.05f, 1, 1, 0, 0, 0) == 0);
    }
    CHECK(fabsf(turn_by(&m, dt) - dt) < 1e-3f);
    /* a pad's readings as before: the very same values are a repeat */
    {
        const float a[3] = {0, HOS_MOTION_G, 0}, g0[3] = {0, 0, 0};
        CHECK(hos_motion_update(&m, a, g0, 0.004f, 1, 1, 0, 0) == 1);
        CHECK(hos_motion_update(&m, a, g0, 0.004f, 1, 1, 0, 0) == 0);
    }
    /* the time a published reading covers: the pose's when there is one, else the poll's; a first one 5 ms; capped */
    CHECK(hos_motion_sample_ns(0, 4000000, dt) == (int64_t)(dt * 1e9 + 0.5));
    CHECK(hos_motion_sample_ns(0, 4000000, 0) == 4000000);
    CHECK(hos_motion_sample_ns(1, 4000000, dt) == 5000000);
    CHECK(hos_motion_sample_ns(0, 4000000, 0.5f) == (int64_t)(HOS_MOTION_DT_MAX * 1e9));
    CHECK(hos_motion_sample_ns(0, 500000000, 0) == (int64_t)(HOS_MOTION_DT_MAX * 1e9));
    return LS_DONE();
}
