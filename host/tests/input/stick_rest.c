/* pad_sdl.c's stick axes (#1673, #1661, #2273): an axis steers only once seen at rest (a phantom held from the start never
   does, a worn stick once pushed the other way), and camera inversion changes the output, never whether an axis rested. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "c_check.h"
enum { AX_LX, AX_LY, AX_RX, AX_RY };
static const int PERCENT[6] = {24, 5, 10, 15, 20, 30};   /* (the six old choices' percents, their cuts at the same index) */
static struct { unsigned rested; signed char held[4]; } pads[2];
static struct { int stick_dead_zone_percent, invert_camera_x, invert_camera_y; } options;
int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "stick_dead_zone_percent") ? options.stick_dead_zone_percent : !strcmp(field, "invert_camera_x") ? options.invert_camera_x
         : !strcmp(field, "invert_camera_y") ? options.invert_camera_y : !strcmp(field, "stick_range") ? 100 : otherwise;
}
#include "host_settings.h"
static int16_t hos_sdl_pad_axis(void *gc, int axis) { return ((int16_t *)gc)[axis]; }
static volatile long pad_left_raw[2];   /* (the filter keeps the left stick's raw axes for the mouse) */
#define InterlockedExchange(p, v) (*(p) = (v))
#include "host/stick_filter.h"
#include "cut/stick_rest_filter.inc"
static void step(int i, int32_t v[4]) {   /* (the rest loop alone, at the Default dead zone) */
    const int z = 20;
#include "cut/stick_rest_loop.inc"
}
static void pad_used(int i, uint64_t buttons, const int32_t v[4], const int pull[2], int64_t now) {
    (void)i, (void)buttons, (void)v, (void)pull, (void)now;   /* (which pad was used last: paddle_names) */
}
static void poll(int i, int16_t raw[4], int32_t output[4]) {   /* (the whole axis pipeline) */
    void *gc = raw;
    const uint64_t sig = 0;
    const int64_t now = 0;
    static const int pull[2];
#include "cut/stick_axes.inc"
    memcpy(output, v, sizeof v);
}
static int expected(int raw, int axis) {
    int value = raw < -32767 ? -32767 : raw;
    if (axis == AX_LY || axis == AX_RY) value = -value;
    if ((axis == AX_RX && options.invert_camera_x) || (axis == AX_RY && options.invert_camera_y)) value = -value;
    return value;
}
static void rest_alone(void) {
    memset(pads, 0, sizeof pads);
    for (int n = 0; n < 100; n++) { int32_t w[4] = {0, 0, -32767, 0}; step(0, w); CHECK(w[2] == 0); }   /* (a phantom) */
    { int32_t w[4] = {20000, 0, -32767, 0}; step(0, w); CHECK(w[0] == 20000 && w[2] == 0); }   /* (per axis) */
    memset(pads, 0, sizeof pads);
    { int32_t w[4] = {0, 0, 0, 0}; step(0, w); }
    { int32_t w[4] = {-30000, 12000, 0, 0}; step(0, w); CHECK(w[0] == -30000 && w[1] == 12000); }
    memset(pads, 0, sizeof pads);   /* (a worn stick resting at +9000: not until pushed the other way) */
    for (int n = 0; n < 10; n++) { int32_t w[4] = {9000, 0, 0, 0}; step(0, w); CHECK(w[0] == 0); }
    { int32_t w[4] = {-25000, 0, 0, 0}; step(0, w); CHECK(w[0] == -25000); }
    { int32_t w[4] = {9000, 0, 0, 0}; step(0, w); CHECK(w[0] == 9000); }
}
int main(void) {
    rest_alone();
    const int cuts[6] = {7849, 1638, 3277, 4915, 6553, 9830};
    int16_t raw[4], neutral[4] = {0};
    int32_t output[4];
    for (int zone = 0; zone < 6; zone++) for (int axis = AX_RX; axis <= AX_RY; axis++) {
        const int levels[4] = {32767, -32768, cuts[zone] + 1, -cuts[zone] - 1};
        for (unsigned level = 0; level < 4; level++) {
            memset(raw, 0, sizeof raw), memset(pads, 0, sizeof pads), memset(&options, 0, sizeof options);
            options.stick_dead_zone_percent = PERCENT[zone], raw[axis] = (int16_t)levels[level];
            poll(1, neutral, output);   /* (device 0 stuck from connection; device 1 rested) */
            for (int n = 0; n < 12; n++) {
                options.invert_camera_x = n & 1, options.invert_camera_y = (n >> 1) & 1;
                poll(0, raw, output);
                CHECK(output[axis] == 0);
                poll(1, raw, output);
                CHECK(output[axis] == expected(raw[axis], axis));
            }
            raw[axis] = raw[axis] < 0 ? 25000 : -25000;   /* (the toggles did not use up the real crossing) */
            poll(0, raw, output);
            CHECK(output[axis] == expected(raw[axis], axis));
            raw[axis] = (int16_t)levels[level];
            poll(0, raw, output);
            CHECK(output[axis] == expected(raw[axis], axis));
            memset(pads, 0, sizeof pads);   /* (neutral still admits an axis after any inversion) */
            poll(0, raw, output); CHECK(output[axis] == 0);
            *(axis == AX_RX ? &options.invert_camera_x : &options.invert_camera_y) ^= 1;
            poll(0, raw, output); CHECK(output[axis] == 0);
            raw[axis] = (int16_t)cuts[zone];
            poll(0, raw, output); CHECK(output[axis] == 0);
            raw[axis] = (int16_t)levels[level];
            poll(0, raw, output); CHECK(output[axis] == expected(raw[axis], axis));
        }
        memset(pads, 0, sizeof pads), memset(raw, 0, sizeof raw);   /* (both right axes invert on their own) */
        poll(0, raw, output);
        raw[0] = 22000, raw[1] = -24000, raw[2] = -28000, raw[3] = 30000;
        for (int s = 0; s < 4; s++) {
            options.invert_camera_x = s & 1, options.invert_camera_y = (s >> 1) & 1;
            poll(0, raw, output);
            for (int k = 0; k < 4; k++) CHECK(output[k] == expected(raw[k], k));
        }
    }
    for (int zone = 0; zone < 6; zone++) {
        for (int phantom = 0; phantom < 4; phantom++) {   /* (a phantom keeps its partner's drift inside, #1600) */
            const int partner = phantom ^ 1;
            memset(raw, 0, sizeof raw), memset(pads, 0, sizeof pads), memset(&options, 0, sizeof options);
            options.stick_dead_zone_percent = PERCENT[zone];
            raw[phantom] = 32767, raw[partner] = (int16_t)(cuts[zone] / 2);
            poll(0, raw, output);
            CHECK(output[phantom] == 0 && output[partner] == 0);
            raw[partner] = (int16_t)(cuts[zone] + 1);
            poll(0, raw, output);
            CHECK(output[phantom] == 0 && output[partner] == expected(raw[partner], partner));
            raw[partner] = (int16_t)(-cuts[zone] / 2);
            poll(0, raw, output);
            CHECK(output[partner] == 0);
        }
        const int16_t tilts[3] = {23170, 32767, (int16_t)(3 * cuts[zone] / 4)};   /* (diagonals keep both whole) */
        for (int n = 0; n < 3; n++) for (int q = 0; q < 4; q++) {
            memset(raw, 0, sizeof raw), memset(pads, 0, sizeof pads), memset(&options, 0, sizeof options);
            options.stick_dead_zone_percent = PERCENT[zone];
            poll(0, raw, output);
            for (int k = 0; k < 4; k++) raw[k] = (int16_t)(((k & 1) ? q >> 1 : q) & 1 ? -tilts[n] : tilts[n]);
            poll(0, raw, output);
            for (int k = 0; k < 4; k++) CHECK(output[k] == expected(raw[k], k));
        }
    }
    return LS_DONE();
}
