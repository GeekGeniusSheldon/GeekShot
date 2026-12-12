/* host/pad_sdl.c motion_poll's loop over the pads: a gyroscope that will not turn on rolls the accelerometer back, retries
   every two seconds, and an accelerometer that will not turn off is tried again. */
#include <stdint.h>
#include "c_check.h"
#define MAX_PADS 1
static struct { void *gc; int motion, motion_on, motion_enabled; int64_t motion_retry_ns, used_ns; } pads[1];
static int enabled, fail_gyro, fail_accel_off;
static int hos_sdl_pad_sensor_enable(void *gc, int t, int on) {
    (void)gc;
    if ((t == 2 && on && fail_gyro) || (t == 1 && !on && fail_accel_off)) return 0;
    if (on) enabled |= 1 << (t - 1); else enabled &= ~(1 << (t - 1));
    return 1;
}
static const char *hos_sdl_pad_name(void *gc) { (void)gc; return "pad"; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
static void policy(int64_t now, int want) {
    int pick = -1, any = 0;
    for (int i = 0; i < MAX_PADS; i++) {
#include "cut/pads_motion_policy.inc"
    (void)pick, (void)any;
}

int main(void) {
    int pad;
    pads[0].gc = &pad, pads[0].motion = 1;
    fail_gyro = fail_accel_off = 1;
    policy(100, 1);
    CHECK(enabled == 1 && pads[0].motion_enabled == 1 && !pads[0].motion_on);
    policy(2000000200LL, 0);
    CHECK(enabled == 1 && pads[0].motion_enabled == 1);
    fail_accel_off = 0;
    policy(4000000300LL, 0);
    CHECK(!enabled && !pads[0].motion_enabled && !pads[0].motion_on);
    fail_gyro = 0;
    policy(4000000400LL, 1);
    CHECK(enabled == 3 && pads[0].motion_enabled == 3 && pads[0].motion_on);
    return LS_DONE();
}
