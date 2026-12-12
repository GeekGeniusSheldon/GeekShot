/* host/nn_applet.c hos_rt_pool_size: a 512 MiB floor (305 crashed in Castle Town's guard house), 4K and ultrawide growth,
   900 MiB above 4K's pixels, HOS_RT_POOL_MB as given, and room for the sun's larger shadow map (issue 2274). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "host/shadow_res.h"
#define MIB (UINT64_C(1) << 20)
volatile uint64_t hos_wide_out;
static const char *shadow, *override;
static unsigned output_width, output_height;
static uint32_t hos_output_size(int height) { return height ? output_height : output_width; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
static const char *fixture_env(const char *name) {
    if (!strcmp(name, "HOS_SHADOW_RES")) return shadow;
    if (strcmp(name, "HOS_RT_POOL_MB")) exit(2);
    return override;
}
volatile uint32_t hos_shadow_res_granted;
/* (the Shadows mod's answers, game_shadow_res_*, whose own test checks these sizes) */
int game_shadow_res_switch(const char *t) { return !t || !*t ? 0 : !strcmp(t, "0") ? -1 : atoi(t); }
uint32_t game_shadow_res_wide(uint32_t w, uint32_t h) {
    static const uint32_t k[][3] = {{3440, 1440, 4512}, {5120, 1440, 5120}, {7680, 2160, 5120}, {5120, 2160, 4496},
                                    {7680, 1440, 5120}, {3840, 1080, 5120}};
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) if (k[i][0] == w && k[i][1] == h) return k[i][2];
    return 4096;
}
#define getenv fixture_env
#include "cut/memory_rt_pool.inc"
#define WIDE(w, h) ((uint64_t)(h) << 32 | (w))
static const struct { unsigned width, height; uint64_t wide, game_mib; const char *env; uint64_t mib; const char *shadow; uint32_t granted; } cases[] = {
    /* (output, wide picture, the game's pool, HOS_RT_POOL_MB, the pool, HOS_SHADOW_RES, the sun's size it has room for) */
    {2560, 1440, 0, 305, NULL, 512 + 84, NULL, 4096},
    {3840, 2160, 0, 305, NULL, 687 + 84, NULL, 4096},
    {2560, 1440, WIDE(3440, 1440), 305, NULL, 512 + 125, NULL, 4512},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610 + 192, NULL, 5120},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610, "0", 0},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610 + 84, "4096", 4096},
    {2560, 1440, WIDE(5120, 1440), 305, "700", 700, NULL, 0},   /* (a pool given: no room added) */
    {2560, 1440, 0, 305, "512", 512, "4096", 4096},
    {3840, 2160, WIDE(7680, 2160), 305, NULL, 1373, NULL, 0},   /* (past 900 MB already: none) */
    {3840, 2160, WIDE(5120, 2160), 305, NULL, 915, NULL, 0},
    {3840, 2160, WIDE(7680, 1440), 305, NULL, 915, NULL, 0},
    {2560, 1440, WIDE(1920, 1080), 305, NULL, 512 + 84, NULL, 4096},
    {2560, 1440, 0, 305, "256", 256, NULL, 0},
    {3840, 2160, WIDE(7680, 2160), 305, "768", 768, NULL, 0},
    {2560, 1440, 0, 305, "0x200", 512, NULL, 0},
    {2560, 1440, 0, 305, "0", 0, NULL, 0},
    {2560, 1440, 0, 768, NULL, 768 + 84, NULL, 4096},
    {3840, 2160, 0, 768, NULL, 1728, NULL, 0},
    {5120, 2880, 0, 305, NULL, 900, NULL, 0},
    {7680, 4320, 0, 305, NULL, 900, NULL, 0},
    {5120, 2880, 0, 305, "1220", 1220, NULL, 0},
    {7680, 2160, 0, 305, NULL, 900, NULL, 0},
};
int main(void) {
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        output_width = cases[i].width, output_height = cases[i].height;
        hos_wide_out = cases[i].wide, override = cases[i].env, shadow = cases[i].shadow;
        const uint64_t got = hos_rt_pool_size(cases[i].game_mib * MIB);
        if (got != cases[i].mib * MIB || hos_shadow_res_granted != cases[i].granted) {
            fprintf(stderr, "case %u: %llu bytes (room for %u)\n", i, (unsigned long long)got, hos_shadow_res_granted);
            CHECK(0);
        }
    }
    return LS_DONE();
}
