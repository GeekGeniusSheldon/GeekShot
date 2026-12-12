/* The game's HD rumble on a controller's two motors (host/nn_hid.c rumble_map): each band split by frequency, all heavy
   to 160 Hz, all light from 200 Hz, constant power between, the game's usual bands where they were; then the menu's
   Vibration strength (host/pad_sdl.c rumble_strength), above 100% both scaled alike when the stronger would clip. */
#include <math.h>
#include <stdint.h>
#include "c_check.h"
#include "cut/rumble_map.inc"
#include "cut/rumble_strength.inc"
static float doc_share(float f) {
    return f <= 160.0f ? 1.0f : f >= 200.0f ? 0.0f : 1.0f - logf(f / 160.0f) / logf(200.0f / 160.0f);
}
static unsigned st(unsigned heavy, unsigned light, int percent, int which) {
    uint16_t out[2];
    rumble_strength(heavy, light, percent, out);
    return out[which];
}
/* (the mapping before the split: each band its own motor, (a + a^0.35) / 2, less above a start frequency) */
static float old_band(float amp, float freq, float start, float width) {
    if (amp <= 0.0f) return 0.0f;
    const float scale = freq > start ? fmaxf(1.0f - (freq - start) / width, 0.3f) : 1.0f;
    return fminf((amp + powf(amp, 0.35f)) * 0.5f * scale, 1.0f);
}
static int near(float a, float b, float e) { return fabsf(a - b) <= e; }
static void map(float a0, float f0, float a1, float f1, float m[2]) {
    const float v[4] = {a0, f0, a1, f1};
    rumble_map(v, m);
}

int main(void) {
    static const float amps[] = {0.0f, 0.005f, 0.01f, 0.02f, 0.06f, 0.3f, 1.0f};
    static const float lows[] = {40.0f, 102.0f, 116.0f, 126.0f, 140.0f, 160.0f};
    static const float highs[] = {200.0f, 220.0f, 240.0f, 252.0f, 287.0f, 300.0f, 320.0f, 600.0f, 1250.0f};
    float m[2];
    for (int a = 0; a < 7; a++)
        for (int b = 0; b < 7; b++)
            for (int l = 0; l < 6; l++)
                for (int h = 0; h < 9; h++) {
                    map(amps[a], lows[l], amps[b], highs[h], m);
                    CHECK(near(m[0], old_band(amps[a], lows[l], 140.0f, 400.0f), 1e-5f));
                    CHECK(near(m[1], old_band(amps[b], highs[h], 200.0f, 700.0f), 1e-5f));
                    const unsigned lo = (unsigned)(m[0] * 65535), hi = (unsigned)(m[1] * 65535);
                    CHECK(st(lo, hi, 100, 0) == lo && st(lo, hi, 100, 1) == hi);
                }
    map(0.0f, 160.0f, 0.0f, 320.0f, m);   /* the idle value is silence */
    CHECK(m[0] == 0.0f && m[1] == 0.0f);

    CHECK(rumble_heavy_share(40.0f) == 1.0f && rumble_heavy_share(160.0f) == 1.0f);
    CHECK(rumble_heavy_share(200.0f) == 0.0f && rumble_heavy_share(240.0f) == 0.0f && rumble_heavy_share(1250.0f) == 0.0f);
    CHECK(rumble_heavy_share(0.0f) == 1.0f && rumble_heavy_share(NAN) == 1.0f);
    CHECK(near(rumble_heavy_share(sqrtf(160.0f * 200.0f)), 0.5f, 1e-5f));
    for (float f = 150.0f; f <= 260.0f; f += 0.5f) CHECK(near(rumble_heavy_share(f), doc_share(f), 1e-5f));
    float last = 1.0f;
    for (float f = 160.0f; f <= 200.0f; f += 0.5f) {
        const float s = rumble_heavy_share(f);
        CHECK(s >= 0.0f && s <= 1.0f && s <= last);
        last = s;
    }
    map(0.0f, 160.0f, 0.3f, 100.0f, m);   /* a high band played low: the heavy motor */
    CHECK(m[0] == rumble_motor(0.3f, 100.0f, 200.0f, 700.0f) && m[0] > 0.0f && m[1] == 0.0f);
    map(0.3f, 320.0f, 0.0f, 320.0f, m);   /* a low band played high: the light one */
    CHECK(m[0] == 0.0f && m[1] == rumble_motor(0.3f, 320.0f, 140.0f, 400.0f) && m[1] > 0.0f);
    for (float f = 170.0f; f < 200.0f; f += 3.0f)
        for (int high = 0; high < 2; high++) {
            if (high) map(0.0f, 160.0f, 0.3f, f, m);
            else map(0.3f, f, 0.0f, 320.0f, m);
            const float band = high ? rumble_motor(0.3f, f, 200.0f, 700.0f) : rumble_motor(0.3f, f, 140.0f, 400.0f);
            CHECK(m[0] > 0.0f && m[1] > 0.0f && m[0] <= band && m[1] <= band);
            CHECK(near(m[0] * m[0] + m[1] * m[1], band * band, 1e-5f));
            CHECK(near(m[0] * m[0] / (band * band), doc_share(f), 1e-4f));
            CHECK(near(m[1] * m[1] / (band * band), 1.0f - doc_share(f), 1e-4f));
        }
    for (float f = 200.0f; f <= 320.0f; f += 1.0f) {   /* the game's high band, clear of the crossfade */
        map(0.0f, 160.0f, 0.3f, f, m);
        CHECK(m[0] == 0.0f && m[1] == rumble_motor(0.3f, f, 200.0f, 700.0f));
    }

    static const int percents[] = {0, 25, 50, 75, 100, 125, 150};
    static const unsigned values[] = {0, 1, 300, 6880, 20000, 43690, 50000, 65535};
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) {
            const unsigned h = values[i], l = values[j];
            CHECK(st(h, l, 0, 0) == 0 && st(h, l, 0, 1) == 0 && st(h, l, -5, 0) == 0);
            for (int p = 1; p < 7; p++)
                CHECK(st(h, l, percents[p], 0) >= st(h, l, percents[p - 1], 0) && st(h, l, percents[p], 1) >= st(h, l, percents[p - 1], 1));
            for (int p = 0; p < 5; p++)   /* up to 100%: each motor on its own */
                CHECK(st(h, l, percents[p], 0) == h * (unsigned)percents[p] / 100u && st(h, l, percents[p], 1) == l * (unsigned)percents[p] / 100u);
            for (int p = 5; p < 7; p++) {   /* above: the balance kept, the stronger at the top when it would pass */
                const unsigned long long sh = (unsigned long long)h * (unsigned)percents[p] / 100u, sl = (unsigned long long)l * (unsigned)percents[p] / 100u;
                const unsigned oh = st(h, l, percents[p], 0), ol = st(h, l, percents[p], 1), top = oh > ol ? oh : ol;
                if (sh > 0xFFFF || sl > 0xFFFF) CHECK(top == 0xFFFF);
                else CHECK(oh == sh && ol == sl);
                if (h && l) CHECK(fabs((double)oh / ol - (double)h / l) <= (double)h / l * 2.0 / (double)(ol < oh ? ol : oh) + 1e-9);
            }
        }
    CHECK(st(20000, 10000, 50, 0) == 10000 && st(20000, 10000, 150, 0) == 30000 && st(20000, 10000, 150, 1) == 15000);
    CHECK(st(50000, 30000, 150, 0) == 0xFFFF && st(50000, 30000, 150, 1) == 39321);   /* 5:3, not 65535:45000 */
    CHECK(st(30000, 50000, 150, 0) == 39321 && st(30000, 50000, 150, 1) == 0xFFFF);
    CHECK(st(65535, 65535, 150, 0) == 0xFFFF && st(65535, 65535, 150, 1) == 0xFFFF);
    CHECK(st(43690, 0, 150, 0) == 65535 && st(43690, 0, 150, 1) == 0);
    return LS_DONE();
}
