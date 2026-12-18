/* Recalibration bound to its source and serial (host/pad_sdl.c): an active calibration is interrupted on a controller
   or serial change, never transferred, and completes only on its bound source; a VR controller has no resting gyro
   drift to learn, so a request for it reports Done at once without clearing its learned state. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "c_check.h"
#include "hos_motion.h"
#define MOTION_SRC_HEADSET (-3)
typedef int LONG;
static LONG gyro_recalibrate_requested, gyro_calibration;
static LONG recalibrate_req_src = -1, recalibrate_req_serial;
static LONG motion_src_now = -1, motion_src_serial_now;
static int recalibrating, calibration_src = -1;
static uint32_t calibration_serial;
static struct { float bias[3], bias_t; int has_bias; } pads[3];
static HosMotion motion;
static int64_t motion_start_ns;
static int motion_warned, logs;
static char last_log[256];
static LONG InterlockedCompareExchange(LONG *p, LONG value, LONG expected) {
    const LONG before = *p;
    if (before == expected) *p = value;
    return before;
}
static void InterlockedExchange(LONG *p, LONG value) { *p = value; }
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    logs++;
}

#include "cut/motion_calibration.inc"

static void request(int src, uint32_t serial) {
    motion_src_now = src;
    motion_src_serial_now = (LONG)serial;
    hos_sdl_gyro_recalibrate();
}
static int consume_request(int *src, uint32_t *serial) {
    const int on = (int)InterlockedCompareExchange(&gyro_recalibrate_requested, 0, 0);
    if (!on) return 0;
    InterlockedExchange(&gyro_recalibrate_requested, 0);
    *src = (int)recalibrate_req_src;
    *serial = (uint32_t)recalibrate_req_serial;
    return 1;
}

int main(void) {
    int rq_src = -1;
    uint32_t rq_serial = 0;
    /* learned state on two controllers */
    pads[0].has_bias = 1, pads[0].bias_t = 3, pads[0].bias[0] = 0.25f;
    pads[1].has_bias = 1, pads[1].bias_t = 4, pads[1].bias[0] = 0.75f;
    motion.learned_t = 3, motion.bias[0] = 0.25f;

    /* a request binds to source A and serial 10 when it starts */
    request(0, 10);
    CHECK(consume_request(&rq_src, &rq_serial) && rq_src == 0 && rq_serial == 10);
    motion_calibration_check(1, 1, rq_src, rq_serial, 0, 10, 100, "A");
    CHECK(hos_sdl_gyro_calibration() == 1 && recalibrating == 1);
    CHECK(calibration_src == 0 && calibration_serial == 10);
    CHECK(pads[0].has_bias == 0 && motion.learned_t == 0 && motion.still_t == 0);
    CHECK(motion_start_ns == 100 && motion_warned == 0);

    /* source A changes to B mid-request: interrupted, B's learned state untouched */
    motion.learned_t = 4, motion.bias[0] = 0.75f;   /* (the source change loaded B's learned bias) */
    motion_calibration_check(1, 0, -1, 0, 1, 20, 200, "B");
    CHECK(hos_sdl_gyro_calibration() == 5 && recalibrating == 0);
    CHECK(calibration_src == 0 && calibration_serial == 10);
    CHECK(pads[1].has_bias == 1 && pads[1].bias_t == 4 && pads[1].bias[0] == 0.75f);
    CHECK(motion.learned_t == 4 && motion.bias[0] == 0.75f);

    /* reconnect (same slot, new serial) also interrupts and cannot transfer */
    pads[0].has_bias = 1, pads[0].bias_t = 3, pads[0].bias[0] = 0.25f;
    motion.learned_t = 3;
    request(0, 10);
    CHECK(consume_request(&rq_src, &rq_serial) && rq_src == 0 && rq_serial == 10);
    motion_calibration_check(1, 1, rq_src, rq_serial, 0, 11, 250, "A reconnected");
    CHECK(hos_sdl_gyro_calibration() == 5 && recalibrating == 0 && pads[0].has_bias == 1);

    /* disconnect mid-request: interrupted (status 5), distinct from request with no controller (3) */
    request(0, 10);
    CHECK(consume_request(&rq_src, &rq_serial));
    motion_calibration_check(1, 1, rq_src, rq_serial, 0, 10, 300, "A");
    CHECK(recalibrating == 1 && hos_sdl_gyro_calibration() == 1);
    motion_calibration_no_read(1, 0);
    CHECK(hos_sdl_gyro_calibration() == 5 && recalibrating == 0);
    motion_calibration_no_read(1, 1);              /* no source at all: No motion controller */
    CHECK(hos_sdl_gyro_calibration() == 3);
    motion_calibration_no_read(0, 1);              /* Motion controls off: distinct status 4 */
    CHECK(hos_sdl_gyro_calibration() == 4);
    request(0, 10);
    CHECK(consume_request(&rq_src, &rq_serial));
    motion_calibration_check(1, 1, rq_src, rq_serial, 0, 10, 350, "A");
    motion_calibration_no_read(0, 0);              /* disabled mid-request: motion off status 4 */
    CHECK(hos_sdl_gyro_calibration() == 4 && recalibrating == 0);

    /* a queued request cannot transfer to another controller: target A, poll sees B */
    calibration_src = -1, calibration_serial = 0, recalibrating = 0;
    pads[0].has_bias = 1, pads[0].bias_t = 3, pads[0].bias[0] = 0.25f;
    pads[1].has_bias = 1, pads[1].bias_t = 4, pads[1].bias[0] = 0.75f;
    motion.learned_t = 4, motion.bias[0] = 0.75f;
    request(0, 10);
    CHECK(consume_request(&rq_src, &rq_serial) && rq_src == 0 && rq_serial == 10);
    motion_calibration_check(1, 1, rq_src, rq_serial, 1, 20, 400, "B");
    CHECK(hos_sdl_gyro_calibration() == 5 && recalibrating == 0);
    CHECK(calibration_src == -1);
    CHECK(pads[0].has_bias == 1 && pads[0].bias_t == 3);
    CHECK(pads[1].has_bias == 1 && pads[1].bias_t == 4 && pads[1].bias[0] == 0.75f);
    CHECK(motion.learned_t == 4 && motion.bias[0] == 0.75f);

    /* a fresh request issued on the new controller starts on it and completes to Done */
    request(1, 20);
    CHECK(consume_request(&rq_src, &rq_serial) && rq_src == 1 && rq_serial == 20);
    motion_calibration_check(1, 1, rq_src, rq_serial, 1, 20, 500, "B");
    CHECK(hos_sdl_gyro_calibration() == 1 && recalibrating == 1);
    CHECK(calibration_src == 1 && calibration_serial == 20);
    CHECK(pads[1].has_bias == 0 && motion.learned_t == 0);
    CHECK(pads[0].has_bias == 1 && pads[0].bias_t == 3);   /* A left as it was */
    CHECK(motion_calibration_complete("B") == 0);
    motion.learned_t = 2, motion.bias[0] = 0.5f;
    const int before_logs = logs;
    CHECK(motion_calibration_complete("B") == 1);
    CHECK(hos_sdl_gyro_calibration() == 2 && recalibrating == 0 && logs > before_logs);
    CHECK(strstr(last_log, "recalibrated") != NULL);
    CHECK(motion_calibration_complete("B") == 0);

    /* a VR controller's request is answered Done at once: it has no resting drift to learn and keeps its learned state */
    motion.learned_t = 1e6f, motion.bias[0] = 0.125f;
    request(MOTION_SRC_HEADSET, 1);   /* (the left hand's serial) */
    CHECK(consume_request(&rq_src, &rq_serial) && rq_src == MOTION_SRC_HEADSET && rq_serial == 1);
    motion_calibration_check(1, 1, rq_src, rq_serial, MOTION_SRC_HEADSET, 1, 600, "the left VR controller");
    CHECK(hos_sdl_gyro_calibration() == 2 && recalibrating == 0);
    CHECK(motion.learned_t == 1e6f && motion.bias[0] == 0.125f);
    CHECK(strstr(last_log, "has no resting drift to learn") != NULL);

    /* the other VR hand does not match the request's serial: nothing done or started for it */
    request(MOTION_SRC_HEADSET, 1);
    CHECK(consume_request(&rq_src, &rq_serial));
    motion_calibration_check(1, 1, rq_src, rq_serial, MOTION_SRC_HEADSET, 2, 700, "the right VR controller");
    CHECK(hos_sdl_gyro_calibration() != 2 && recalibrating == 0);
    CHECK(motion.learned_t == 1e6f && motion.bias[0] == 0.125f);

    /* a VR request while Motion controls are off is Motion controls off, not Done */
    request(MOTION_SRC_HEADSET, 1);
    CHECK(consume_request(&rq_src, &rq_serial));
    motion_calibration_check(0, 1, rq_src, rq_serial, MOTION_SRC_HEADSET, 1, 800, "the left VR controller");
    CHECK(hos_sdl_gyro_calibration() == 4 && recalibrating == 0);
    return LS_DONE();
}
