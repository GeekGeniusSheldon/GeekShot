/* The sticks' pure helpers, moved out of host/nn_hid.c so its checks include them (tests/README.md, "Cuts"): the dead
   zone and the larger tilt of two reads. C, also compiled by C++ checks; host/pad_sdl.c uses the dead zone too. */
#pragma once
#include <stdint.h>

static inline void stick_max(int32_t stick[4], const int32_t v[4]) {
    for (int i = 0; i < 4; i++)
        if ((v[i] < 0 ? -v[i] : v[i]) > (stick[i] < 0 ? -stick[i] : stick[i])) stick[i] = v[i];
}

/* Apply the Insert menu's Stick dead zone to each stick as a pair, for XInput and SDL: `zone` is the percent of a full
   tilt a stick stays inside of (0 to 50; anything out of range is the default, 20; 24, the old default, is XInput's own
   7849). Keep both components outside the circle so the filter does not snap toward an axis. */
static inline void hos_filter_stick(int16_t x, int16_t y, int zone, int32_t out[2]) {
    const int32_t a = x < -32767 ? -32767 : x, b = y < -32767 ? -32767 : y;
    const int percent = (unsigned)zone <= 50 ? zone : 20;
    const int32_t t = percent == 24 ? 7849 : (int32_t)(((int64_t)percent * 32767 + 50) / 100);
    const int active = a * a + b * b > t * t;   /* both components are clamped, so the sum fits in int32_t */
    out[0] = active ? a : 0;
    out[1] = active ? b : 0;
}
