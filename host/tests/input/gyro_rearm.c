/* A gyroscope and accelerometer that stop changing get their sensors turned off and on again (host/pad_sdl.c
   motion_poll; a Steam Controller after Alt+Tab read the same values for good): not for changing readings, a still gyro
   beside a moving accelerometer, 1.2 s of sameness, or all-zero placeholder readings while a fresh pad's first sensor
   report is still on its way; past the threshold once, then not again within 3 s. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum { HOS_SDL_SENSOR_ACCEL = 1, HOS_SDL_SENSOR_GYRO = 2 };
#define MOTION_STARTUP_GRACE_NS 10000000000LL
static struct { void *gc; int motion_on, motion_enabled, motion_live;
                int64_t motion_on_ns, motion_rearm_ns; } pads[2];
static int offs, logs, enable_off_fail;
static int64_t fake_now;
static int64_t hos_now_ns(void) { return fake_now; }
static int hos_sdl_pad_sensor_enable(void *gc, int sensor, int on) {
    (void)gc;
    if (!on && enable_off_fail && sensor == 1) return 0;
    if (!on) offs++;
    return 1;
}
static const char *hos_sdl_pad_name(void *gc) { (void)gc; return "Steam Controller"; }
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void step_vals(int64_t now, int pick, int read, const float av[3], const float gv[3]) {
    float a[3] = {av[0], av[1], av[2]}, g[3] = {gv[0], gv[1], gv[2]};
    fake_now = now + 1000000000LL;   /* (the sensor disable calls finish a second after this poll's timestamp) */
    (void)a; (void)g;
#include "cut/input_gyro_rearm.inc"
            same_since = 0;
        }
    }

}
static void step_a(int64_t now, int read, float gx, float ay) {
    const float a[3] = {0.0f, ay, -3.5f}, g[3] = {gx, 0.25f, -0.5f};
    step_vals(now, 0, read, a, g);
}
static void step_rest_gyro(int64_t now, int read, float ay) {
    const float a[3] = {0.0f, ay, -3.5f}, g[3] = {0.0f, 0.0f, 0.0f};
    step_vals(now, 0, read, a, g);
}
static void step_zero(int64_t now, int read) {
    const float a[3] = {0.0f, 0.0f, 0.0f}, g[3] = {0.0f, 0.0f, 0.0f};
    step_vals(now, 0, read, a, g);
}
static void step(int64_t now, int read, float gx) { step_a(now, read, gx, -8.6f); }
#define MS 1000000LL
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    int dummy;
    pads[0].gc = &dummy, pads[0].motion_on = 1;
    int64_t t = 1000 * MS;
    pads[0].motion_on_ns = t;
    /* a fresh pad whose first sensor report is still on its way: SDL answers the read with all zeros for 5 s */
    for (int n = 0; n < 1250; n++, t += 4 * MS) step_zero(t, 1);
    CHECK(offs == 0 && pads[0].motion_on == 1 && logs == 0);
    /* changing readings: never */
    for (int n = 0; n < 1000; n++, t += 4 * MS) step(t, 1, (float)(n % 7) * 0.01f);
    CHECK(offs == 0 && pads[0].motion_on == 1);
    /* a gyroscope at rest reading exactly 0 for 10 s, its accelerometer moving by its last bit: never */
    for (int n = 0; n < 2500; n++, t += 4 * MS) step_rest_gyro(t, 1, -8.6f + (float)(n % 3) * 0.0006f);
    CHECK(offs == 0 && pads[0].motion_on == 1 && logs == 0);
    /* the same reading for 1.2 s: still nothing */
    int64_t from = t;
    for (; t - from <= 1200 * MS; t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 0 && pads[0].motion_on == 1);
    /* past 1.2 s: both sensors off once, motion_on cleared, one log line, and this pad's own 3 s cooldown set */
    for (int n = 0; n < 20; n++, t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 2 && pads[0].motion_on == 0 && logs == 1 &&
          pads[0].motion_rearm_ns > fake_now &&
          pads[0].motion_rearm_ns > t + 3004000000LL &&
          pads[0].motion_rearm_ns <= fake_now + 3004000000LL);
    /* still frozen: the next session starts without clearing the pad's cooldown */
    pads[0].motion_on = 1, pads[0].motion_on_ns = t, pads[0].motion_live = 0;
    from = t;
    for (; t - from < 2500 * MS; t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 2 && pads[0].motion_on == 1);
    /* frozen on past the 3 s wait: once more */
    for (int n = 0; n < 500; n++, t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 4 && logs == 2);
    /* no reading: nothing, however long */
    pads[0].motion_on = 1;
    for (int n = 0; n < 2000; n++, t += 4 * MS) step(t, 0, 3.0f);
    CHECK(offs == 4 && pads[0].motion_on == 1);
    /* all zeros: the 10 s startup grace ends, then the 1.2 s frozen-sensor timer can re-arm */
    pads[0].motion_on = 1;
    pads[0].motion_on_ns = t;
    pads[0].motion_live = 0;
    for (int n = 0; n < 2250; n++, t += 4 * MS) step_zero(t, 1);   /* 9.0 s */
    CHECK(offs == 4 && pads[0].motion_on == 1 && logs == 2);
    for (int n = 0; n < 250; n++, t += 4 * MS) step_zero(t, 1);    /* 10.0 s */
    CHECK(offs == 4 && pads[0].motion_on == 1 && logs == 2);
    for (int n = 0; n < 291; n++, t += 4 * MS) step_zero(t, 1);    /* 11.16 s: before the 1.2 s threshold */
    CHECK(offs == 4 && pads[0].motion_on == 1 && logs == 2);
    for (int n = 0; n < 11; n++, t += 4 * MS) step_zero(t, 1);     /* 11.204 s */
    CHECK(offs == 6 && pads[0].motion_on == 0 && logs == 3);
    /* live then zero in the same enable session: the startup grace is over once any nonzero sample arrives */
    pads[0].motion_on = 1;
    pads[0].motion_on_ns = t;
    pads[0].motion_live = 0;
    for (int n = 0; n < 1250; n++, t += 4 * MS) step_zero(t, 1);   /* 5 s: still waiting for the first report */
    CHECK(offs == 6 && pads[0].motion_on == 1 && pads[0].motion_live == 0);
    for (int n = 0; n < 250; n++, t += 4 * MS) step(t, 1, 1.0f);   /* 1 s: a real sample */
    CHECK(offs == 6 && pads[0].motion_on == 1 && pads[0].motion_live == 1);
    for (int n = 0; n < 500; n++, t += 4 * MS) step_zero(t, 1);    /* 2 s: zeros after it: frozen, not startup */
    CHECK(offs == 8 && pads[0].motion_on == 0 && logs == 4);
    /* changing the picked pad resets the frozen-sensor timer */
    const float frozen_a[3] = {0.0f, 3.0f, -3.5f}, frozen_g[3] = {3.0f, 0.0f, 0.0f};
    int dummy2;
    pads[1].gc = &dummy2;
    pads[0].motion_on = 1, pads[0].motion_on_ns = 5000000000LL, pads[0].motion_live = 1, pads[0].motion_rearm_ns = 0;
    pads[1].motion_on = 1, pads[1].motion_on_ns = 5000000000LL, pads[1].motion_live = 1, pads[1].motion_rearm_ns = 0;
    step_vals(5000000000LL, 0, 1, frozen_a, frozen_g);
    step_vals(6000000000LL, 0, 1, frozen_a, frozen_g);
    step_vals(7000000000LL, 1, 1, frozen_a, frozen_g);
    step_vals(7300000000LL, 1, 1, frozen_a, frozen_g);
    CHECK(offs == 8 && pads[1].motion_on == 1 && logs == 4);
    /* a new enable session resets the frozen-sensor timer on the same pad */
    pads[0].motion_on = 1, pads[0].motion_on_ns = 5000000000LL, pads[0].motion_live = 1, pads[0].motion_rearm_ns = 0;
    step_vals(5000000000LL, 0, 1, frozen_a, frozen_g);
    step_vals(6000000000LL, 0, 1, frozen_a, frozen_g);
    pads[0].motion_on_ns = 7000000000LL;
    step_vals(7000000000LL, 0, 1, frozen_a, frozen_g);
    step_vals(7300000000LL, 0, 1, frozen_a, frozen_g);
    CHECK(offs == 8 && pads[0].motion_on == 1 && logs == 4);
    puts("ok");
    return 0;
}
