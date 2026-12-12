/* A gyroscope and accelerometer that stop changing get their sensors turned off and on again (host/pad_sdl.c
   motion_poll; a Steam Controller after Alt+Tab read the same values for good): not for changing readings, a still gyro
   beside a moving accelerometer, or 1.2 s of sameness; past it once, then not again within 3 s. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum { HOS_SDL_SENSOR_ACCEL = 1, HOS_SDL_SENSOR_GYRO = 2 };
static struct { void *gc; int motion_on, motion_enabled; } pads[1];
static int offs, logs;
static int hos_sdl_pad_sensor_enable(void *gc, int sensor, int on) { (void)gc; (void)sensor; if (!on) offs++; return 1; }
static const char *hos_sdl_pad_name(void *gc) { (void)gc; return "Steam Controller"; }
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void step_a(int64_t now, int read, float gx, float ay) {
    const int pick = 0;
    float a[3] = {0.0f, ay, -3.5f}, g[3] = {gx, 0.25f, -0.5f};
    (void)a;
#include "cut/input_gyro_rearm.inc"
            same_since = 0;
        }
    }

}
static void step(int64_t now, int read, float gx) { step_a(now, read, gx, -8.6f); }
#define MS 1000000LL
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    int dummy;
    pads[0].gc = &dummy, pads[0].motion_on = 1;
    int64_t t = 1000 * MS;
    /* changing readings: never */
    for (int n = 0; n < 1000; n++, t += 4 * MS) step(t, 1, (float)(n % 7) * 0.01f);
    CHECK(offs == 0 && pads[0].motion_on == 1);
    /* a gyroscope at rest reading exactly 0 for 10 s, its accelerometer moving by its last bit: never */
    for (int n = 0; n < 2500; n++, t += 4 * MS) step_a(t, 1, 0.0f, -8.6f + (float)(n % 3) * 0.0006f);
    CHECK(offs == 0 && pads[0].motion_on == 1 && logs == 0);
    /* the same reading for 1.2 s: still nothing */
    int64_t from = t;
    for (; t - from <= 1200 * MS; t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 0 && pads[0].motion_on == 1);
    /* past 1.2 s: both sensors off once, motion_on cleared, one log line */
    for (int n = 0; n < 20; n++, t += 4 * MS) step(t, 1, 3.0f);
    CHECK(offs == 2 && pads[0].motion_on == 0 && logs == 1);
    /* still frozen: not again within 3 s */
    pads[0].motion_on = 1;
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
    puts("ok");
    return 0;
}
