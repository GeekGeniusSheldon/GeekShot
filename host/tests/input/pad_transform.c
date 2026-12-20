/* host/pad_mods.c's transform (input.pad.transform; whole, cut) and host/hos_motion.h's reflection: what the game reads at
   each controller read with a mod's transform set. The sticks are scaled after the mods' replacement (a filter's draft
   is the player's controller, so a mirrored world mirrors it too), rounded and held to an axis's range; none set leaves
   the read as it was; the motion's signs and the mouse camera's factors are what the other reads ask for, the parts of
   a mouse count carried; a reflection of the controller's x is a mirror's view of a reading. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t now = 1000000000LL;
int64_t hos_now_ns(void) { return now; }
int hos_mouse_take(int32_t *dx, int32_t *dy) { *dx = *dy = 0; return 0; }
double hos_mouse_sens = 1.0;
#include "cut/pad_types.inc"
#include "pad_mods.h"
#include "cut/pad_mods_c.inc"
#include "hos_motion.h"

static int failed;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failed = 1; } } while (0)

/* one read of the game's: the player's sticks in, what the game reads out */
static void read_sticks(const int32_t in[4], int32_t out[4]) {
    uint64_t buttons = 0;
    memcpy(out, in, 4 * sizeof *out);
    now += 16000000LL;
    hos_pad_hook(1, 0, &buttons, out);
}

static HosPadTransform identity(void) {
    HosPadTransform t = {{1, 1, 1, 1}, {1, 1}, 0, 0};
    return t;
}

int main(void) {
    const int32_t held[4] = {1000, -2000, -32768, 32767};
    int32_t got[4];

    /* none: as read, and the hook does nothing */
    read_sticks(held, got);
    CHECK(!memcmp(got, held, sizeof got));
    CHECK(!__atomic_load_n(&active, __ATOMIC_RELAXED));

    /* both sticks' x mirrored: their y as read, -32768 mirrored to the range's end */
    HosPadTransform t = identity();
    t.stick[0] = t.stick[2] = -1;
    hos_pad_transform(&t);
    read_sticks(held, got);
    CHECK(got[0] == -1000 && got[1] == -2000 && got[2] == 32767 && got[3] == 32767);

    /* after the mods' replacement: the filter's draft is mirrored too */
    HosPad pad = {1, 0, {500, 600, -700, 800}};
    hos_pad_set(1, &pad, 0);
    read_sticks(held, got);
    CHECK(got[0] == -500 && got[1] == 600 && got[2] == 700 && got[3] == 800);
    hos_pad_set(0, NULL, 0);

    /* a factor past 1 is held to the range; a half rounds to the nearest count */
    t = identity();
    t.stick[1] = 2, t.stick[3] = 0.5f;
    hos_pad_transform(&t);
    const int32_t odd[4] = {0, 20000, 0, 3};
    read_sticks(odd, got);
    CHECK(got[1] == 32767 && got[3] == 2);

    /* the identity given is none: the hook is one load again */
    t = identity();
    hos_pad_transform(&t);
    CHECK(!__atomic_load_n(&active, __ATOMIC_RELAXED));
    int sign[3] = {9, 9, 9};
    CHECK(!hos_pad_transform_motion(sign) && sign[0] == 9);

    /* the motion's signs, for the six-axis states and the custom gyro aim */
    t.motion = 1u;
    hos_pad_transform(&t);
    CHECK(hos_pad_transform_motion(sign) && sign[0] == -1 && sign[1] == 1 && sign[2] == 1);
    read_sticks(held, got);
    CHECK(!memcmp(got, held, sizeof got));   /* (the motion alone leaves the sticks) */

    /* the mouse camera: its factors, a count's parts carried to the next take */
    t = identity();
    t.mouse[0] = -1, t.mouse[1] = 0.5f;
    hos_pad_transform(&t);
    int32_t dx = 7, dy = 1;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == -7 && dy == 0);
    dx = 0, dy = 1;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 0 && dy == 1);
    /* a factor changed while the other axis stays scaled: the parts left at the old one are dropped, so an axis back at
       1 is as read at once */
    t = identity();
    t.mouse[0] = 0.5f, t.mouse[1] = 0.5f;
    hos_pad_transform(&t);
    dx = 1, dy = 0;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 0);   /* (half a count carried) */
    t.mouse[0] = 1;
    hos_pad_transform(&t);
    dx = -1, dy = 0;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == -1);
    /* released and set again with the same factors, the mouse still between: the parts left before are dropped too */
    t.mouse[0] = 0.5f;
    hos_pad_transform(&t);
    dx = 1, dy = 0;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 0);   /* (half a count carried) */
    hos_pad_transform(NULL);
    hos_pad_transform(&t);
    dx = 1, dy = 0;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 0 && "released and set again: from no parts");
    /* a factor past -4 to 4 (none the service hands over) is held there: the count stays a count */
    t.mouse[0] = 1e30f, t.mouse[1] = -1e30f;
    hos_pad_transform(&t);
    dx = dy = 3;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 12 && dy == -12);
    hos_pad_transform(NULL);
    dx = 3, dy = 3;
    hos_pad_transform_mouse(&dx, &dy);
    CHECK(dx == 3 && dy == 3);
    read_sticks(held, got);
    CHECK(!memcmp(got, held, sizeof got));

    /* a reading seen with the controller's x reversed: the acceleration's x, the turns about y and z, and the
       orientation's elements that mix x with another axis change sign; reversing nothing changes nothing */
    HosMotionState m = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {1, 2, 3, 4, 5, 6, 7, 8, 9}};
    const int mirror_x[3] = {-1, 1, 1}, none[3] = {1, 1, 1};
    HosMotionState same = m;
    hos_motion_reflect(&same, none);
    CHECK(!memcmp(&same, &m, sizeof m));
    hos_motion_reflect(&m, mirror_x);
    CHECK(m.accel[0] == -1 && m.accel[1] == 2 && m.accel[2] == 3);
    CHECK(m.gyro[0] == 4 && m.gyro[1] == -5 && m.gyro[2] == -6);
    CHECK(m.rotation[0] == 7 && m.rotation[1] == -8 && m.rotation[2] == -9);
    const float dir[9] = {1, -2, -3, -4, 5, 6, -7, 8, 9};
    CHECK(!memcmp(m.direction, dir, sizeof dir));
    /* twice is as it was: a mirror of a mirror */
    hos_motion_reflect(&m, mirror_x);
    CHECK(m.accel[0] == 1 && m.gyro[1] == 5 && m.direction[1] == 2);
    /* the orientation stays a rotation (its determinant 1), as the game's aim reads it */
    HosMotionState r = {{0, 0, -1}, {0, 0, 0}, {0, 0, 0}, {0.8f, -0.6f, 0, 0.6f, 0.8f, 0, 0, 0, 1}};
    hos_motion_reflect(&r, mirror_x);
    const float *d = r.direction;
    const float det = d[0] * (d[4] * d[8] - d[5] * d[7]) - d[1] * (d[3] * d[8] - d[5] * d[6]) +
                      d[2] * (d[3] * d[7] - d[4] * d[6]);
    CHECK(fabsf(det - 1) < 1e-6f);
    /* any axes reversed, a controller at rest: the orientation stays a rotation and its world up agrees with gravity
       (the acceleration the reverse of the up column), as the controller's own readings do */
    for (int axes = 0; axes < 8; axes++) {   /* (0: the reading itself, at rest as a controller's is) */
        const int sign[3] = {axes & 1 ? -1 : 1, axes & 2 ? -1 : 1, axes & 4 ? -1 : 1};
        HosMotionState s = {{0, 0.6f, 0.8f}, {0, 0, 0}, {0, 0, 0}, {0, 1, 0, 0.8f, 0, -0.6f, -0.6f, 0, -0.8f}};
        hos_motion_reflect(&s, sign);
        const float *e = s.direction;
        const float de = e[0] * (e[4] * e[8] - e[5] * e[7]) - e[1] * (e[3] * e[8] - e[5] * e[6]) +
                         e[2] * (e[3] * e[7] - e[4] * e[6]);
        CHECK(fabsf(de - 1) < 1e-6f);
        for (int i = 0; i < 3; i++) CHECK(fabsf(s.accel[i] + e[i * 3 + 2]) < 1e-6f);
    }
    return failed;
}
