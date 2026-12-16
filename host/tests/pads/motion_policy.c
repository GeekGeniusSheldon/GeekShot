/* host/pad_sdl.c motion_poll's loop over the pads: a gyroscope that will not turn on rolls the accelerometer back, retries
   every two seconds, and an accelerometer that will not turn off is tried again. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#define MAX_PADS 2
#define MOTION_STARTUP_GRACE_NS 10000000000LL
static struct { void *gc; int motion, motion_on, motion_enabled, motion_live;
                int64_t motion_retry_ns, motion_on_ns, motion_rearm_ns, used_ns; } pads[MAX_PADS];
static int enabled[MAX_PADS], fail_gyro, fail_accel_off;
static int pad_index(void *gc) {
    for (int i = 0; i < MAX_PADS; i++) if (pads[i].gc == gc) return i;
    return -1;
}
static int hos_sdl_pad_sensor_enable(void *gc, int t, int on) {
    const int i = pad_index(gc);
    if (i < 0) return 0;
    if ((t == 2 && on && fail_gyro) || (t == 1 && !on && fail_accel_off)) return 0;
    if (on) enabled[i] |= 1 << (t - 1); else enabled[i] &= ~(1 << (t - 1));
    return 1;
}
static const char *hos_sdl_pad_name(void *gc) { (void)gc; return "pad"; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
static int64_t fake_now;
static int64_t hos_now_ns(void) { return fake_now; }
static void watchdog_step(int64_t now, int pick, const float av[3], const float gv[3]) {
    fake_now = now;
    const int read = 1;
    float a[3] = {av[0], av[1], av[2]}, g[3] = {gv[0], gv[1], gv[2]};
    (void)a; (void)g;
#include "cut/input_gyro_rearm.inc"
            same_since = 0;
        }
    }
}
static void policy(int64_t now, int want) {
    int pick = -1, any = 0;
    for (int i = 0; i < MAX_PADS; i++) {
#include "cut/pads_motion_policy.inc"
    (void)pick, (void)any;
}

int main(void) {
    int pad[2];
    pads[0].gc = &pad[0], pads[0].motion = 1;
    fail_gyro = fail_accel_off = 1;
    policy(100, 1);
    CHECK(enabled[0] == 1 && pads[0].motion_enabled == 1 && !pads[0].motion_on);
    policy(2000000200LL, 0);
    CHECK(enabled[0] == 1 && pads[0].motion_enabled == 1);
    fail_accel_off = 0;
    policy(4000000300LL, 0);
    CHECK(!enabled[0] && !pads[0].motion_enabled && !pads[0].motion_on);
    fail_gyro = 0;
    policy(4000000400LL, 1);
    CHECK(enabled[0] == 3 && pads[0].motion_enabled == 3 && pads[0].motion_on &&
          pads[0].motion_on_ns >= 4000000400LL && pads[0].motion_live == 0);
    /* a watchdog-style disable starts a cooldown, but Motion off is not made to wait for it */
    enabled[0] = 3;
    pads[0].motion_enabled = 3;
    pads[0].motion_on = 0;
    pads[0].motion_rearm_ns = 7000000000LL;
    policy(6000000000LL, 0);
    CHECK(enabled[0] == 0 && pads[0].motion_enabled == 0 && pads[0].motion_on == 0);
    /* while Motion controls stays on, the next enable waits for the pad's cooldown */
    enabled[0] = 3;
    pads[0].motion_enabled = 3;
    pads[0].motion_on = 0;
    pads[0].motion_rearm_ns = 10000000000LL;
    policy(9000000000LL, 1);
    CHECK(enabled[0] == 3 && pads[0].motion_on == 0);
    /* the watchdog's own deadline feeds the next-enable path */
    enabled[0] = 3;
    pads[0].motion_enabled = 3;
    pads[0].motion_on = 1;
    pads[0].motion_retry_ns = 0;
    pads[0].motion_on_ns = 20000000000LL;
    pads[0].motion_rearm_ns = 0;
    pads[0].motion_live = 0;
    fail_gyro = fail_accel_off = 0;
    const float frozen_a[3] = {0.0f, 3.0f, -3.5f}, frozen_g[3] = {3.0f, 0.0f, 0.0f};
    for (int n = 0; n < 310; n++) watchdog_step(20000000000LL + (int64_t)n * 4000000LL, 0, frozen_a, frozen_g);
    CHECK(enabled[0] == 0 && pads[0].motion_enabled == 0 && pads[0].motion_on == 0 &&
          pads[0].motion_rearm_ns > 20000000000LL);
    int64_t deadline = pads[0].motion_rearm_ns;
    policy(deadline - 10000000LL, 1);
    CHECK(enabled[0] == 0 && pads[0].motion_on == 0);
    policy(deadline, 1);
    CHECK(enabled[0] == 3 && pads[0].motion_enabled == 3 && pads[0].motion_on &&
          pads[0].motion_on_ns >= deadline && pads[0].motion_live == 0);
    /* one pad's cooldown does not hold another pad's enable */
    memset(pads, 0, sizeof pads);
    memset(enabled, 0, sizeof enabled);
    pads[0].gc = &pad[0], pads[0].motion = 1, pads[0].motion_rearm_ns = 12000000000LL;
    pads[1].gc = &pad[1], pads[1].motion = 1;
    policy(11000000000LL, 1);
    CHECK(enabled[0] == 0 && pads[0].motion_on == 0 && pads[0].motion_enabled == 0);
    CHECK(enabled[1] == 3 && pads[1].motion_on && pads[1].motion_enabled == 3);
    return LS_DONE();
}
