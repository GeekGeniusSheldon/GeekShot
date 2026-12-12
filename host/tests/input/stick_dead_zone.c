/* The sticks' dead zone is the player's (issue 752): host/stick_filter.h hos_filter_stick, a circular cut-off that keeps a
   diagonal's direction (#1480) at each of the six presets' thresholds, an axis as before; any percent from 0 to 50 cuts at
   that percent of a full tilt (24, the old default, is XInput's own 7849); out-of-range percents are the default, 20. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#if LS_MUTANT == 1   /* (a square dead zone: a diagonal inside the corner dropped) */
#define hos_filter_stick hos_filter_stick_circle
#endif
#include "host/stick_filter.h"
#if LS_MUTANT == 1
#undef hos_filter_stick
static void hos_filter_stick(int16_t x, int16_t y, int zone, int32_t out[2]) {
    const int32_t a = x < -32767 ? -32767 : x, b = y < -32767 ? -32767 : y;
    const int percent = (unsigned)zone <= 50 ? zone : 20;
    const int32_t t = percent == 24 ? 7849 : (int32_t)(((int64_t)percent * 32767 + 50) / 100);
    const int active = a > t || a < -t || b > t || b < -t;
    out[0] = active ? a : 0;
    out[1] = active ? b : 0;
}
#endif

static void expect(int16_t x, int16_t y, int zone, int32_t want_x, int32_t want_y) {
    int32_t stick[2];
    hos_filter_stick(x, y, zone, stick);
    if (stick[0] != want_x || stick[1] != want_y) {
        fprintf(stderr, "zone %d: (%d, %d) became (%ld, %ld), wanted (%ld, %ld)\n",
                zone, x, y, (long)stick[0], (long)stick[1], (long)want_x, (long)want_y);
        exit(1);
    }
}

int main(void) {
    static const int32_t t[6] = {7849, 1638, 3277, 4915, 6553, 9830};   /* (Default, then 5% ... 30% of 32767) */
    static const int P[6] = {24, 5, 10, 15, 20, 30};
    for (int z = 0; z < 6; z++) {
        /* On an axis, every input has the same threshold and output as before. */
        for (int32_t i = -32768; i <= 32767; i++) {
            const int32_t a = i < -32767 ? -32767 : i;
            const int32_t want = (a > t[z] || a < -t[z]) ? a : 0;
            expect((int16_t)i, 0, P[z], want, 0);
            expect(0, (int16_t)i, P[z], 0, want);
        }
        const int16_t inside = t[z] / 2, diagonal = 3 * t[z] / 4;
        expect(inside, -inside, P[z], 0, 0);
        expect(diagonal, diagonal, P[z], diagonal, diagonal);
        expect(-diagonal, diagonal, P[z], -diagonal, diagonal);
        expect(diagonal, -diagonal, P[z], diagonal, -diagonal);
        expect(-diagonal, -diagonal, P[z], -diagonal, -diagonal);
        expect(-32768, -32768, P[z], -32767, -32767);
        expect(23170, -23170, P[z], 23170, -23170);   /* (full tilt on a diagonal keeps its whole magnitude) */
        expect(-32767, 32767, P[z], -32767, 32767);
    }
    expect(12000, 4000, 24, 12000, 4000);   /* (the smaller component used to be zeroed) */
    expect(2949, 3932, 15, 0, 0);           /* (3-4-5 triangle exactly on the radius 4915) */
    expect(2949, 3933, 15, 2949, 3933);
    const int bad[] = {-1, 51, 99, -2147483647 - 1};   /* (out of 0 to 50: the default's, 20%: 6553) */
    for (int k = 0; k < 4; k++) {
        expect(6553, 0, bad[k], 0, 0);
        expect(6554, 0, bad[k], 6554, 0);
    }
    /* Custom: any whole percent from 0 to 50 cuts at that percent of a full tilt (24 is XInput's own 7849). */
    for (int pc = 0; pc <= 50; pc++) {
        const int32_t cut = pc == 24 ? 7849 : (int32_t)(((int64_t)pc * 32767 + 50) / 100);
        expect((int16_t)cut, 0, pc, 0, 0);
        expect((int16_t)(cut + 1), 0, pc, cut + 1, 0);
        expect(0, (int16_t)-(cut + 1), pc, 0, -(cut + 1));
    }
    return 0;
}
