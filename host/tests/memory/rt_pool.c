/* host/nn_applet.c hos_rt_pool_size, host/hos_mem.c hos_mem_fit_rt_pool and host/hos_main.c's start (#4278): a 512 MiB
   floor (305 crashed in Castle Town's guard house), 4K, 5K and ultrawide growth, HOS_RT_POOL_MB as given, room for the
   sun's larger shadow map within 900 MiB (issue 2274), and the console's total grown past 9809 MiB by any pool room
   past 900 MiB (rounded up to 2 MiB) when memory_mb is Auto so ModuleSystem still fits boot and save-slots (#3509). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "host/shadow_res.h"
#define MIB (UINT64_C(1) << 20)
#define HOS_SYSTEM_BASE 0x01000000ULL
#define HOS_SYSTEM_END 0x07000000ULL
#define HOS_HEAP_BASE 0x1000000000ULL
#define HOS_SPACE_END 0x8000000000ULL
#define IMAGE_BASE 0x80000000ULL
volatile uint64_t hos_wide_out;
static const char *shadow, *override;
static unsigned output_width, output_height;
static int setting_memory_mb, game_is_mkw;
static uint64_t hos_image_base = IMAGE_BASE, hos_program_size, hos_total_memory, low_hole[2][2];
static uint32_t hos_output_size(int height) { return height ? output_height : output_width; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
static int hos_commit(uint64_t addr, uint64_t size) { (void)addr, (void)size; return 1; }
static int hos_game_is_mkw(void) { return game_is_mkw; }
#define HOS_SETTING_START(field, otherwise) (strcmp(#field, "memory_mb") ? (otherwise) : setting_memory_mb)
#ifdef _WIN32
static int output_boot_enabled;
static int env_on(const char *k) { (void)k; return 0; }
static int hos_options_run_set(const char *k) { (void)k; return 0; }
static const char hos_main_build_id[] = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";
#endif
static const char *fixture_env(const char *name) {
    if (!strcmp(name, "HOS_SHADOW_RES")) return shadow;
    if (strcmp(name, "HOS_RT_POOL_MB")) exit(2);
    return override;
}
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
#include "cut/memory_hos_mem_init.inc"
static uint64_t boot_total_memory(void) {
    const size_t n = 96ULL << 20;
    float hos_aspect_ratio = 0, hos_wide_ratio = 0;
    (void)hos_aspect_ratio, (void)hos_wide_ratio, (void)hos_game_is_mkw, (void)hos_program_size, (void)low_hole;
    hos_mem_init(IMAGE_BASE + n);
    {
        {
#include "cut/memory_boot_total.inc"
    return hos_total_memory;
}
#define WIDE(w, h) ((uint64_t)(h) << 32 | (w))
static const struct {
    unsigned width, height;
    uint64_t wide, game_mib;
    const char *env;
    uint64_t mib;
    const char *shadow;
    uint32_t granted;
    uint64_t total_mib;
} cases[] = {
    /* (output, wide picture, the game's pool, HOS_RT_POOL_MB, the pool, HOS_SHADOW_RES, the sun's size, console total at 305 MiB) */
    {2560, 1440, 0, 305, NULL, 512 + 84, NULL, 4096, 9809},
    {3840, 2160, 0, 305, NULL, 687 + 84, NULL, 4096, 9809},
    {2560, 1440, WIDE(3440, 1440), 305, NULL, 512 + 125, NULL, 4512, 9809},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610 + 192, NULL, 5120, 9809},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610, "0", 0, 9809},
    {2560, 1440, WIDE(5120, 1440), 305, NULL, 610 + 84, "4096", 4096, 9809},
    {2560, 1440, WIDE(5120, 1440), 305, "700", 700, NULL, 0, 9809},   /* (a pool given: no room added) */
    {2560, 1440, 0, 305, "512", 512, "4096", 4096, 9809},
    {3840, 2160, WIDE(7680, 2160), 305, NULL, 1373, NULL, 0, 9809 + 474},   /* (past 900 MB: no sun room, +473 -> +474 MB total) */
    {3840, 2160, WIDE(5120, 2160), 305, NULL, 915, NULL, 0, 9809 + 16},
    {3840, 2160, WIDE(7680, 1440), 305, NULL, 915, NULL, 0, 9809 + 16},
    {2560, 1440, WIDE(1920, 1080), 305, NULL, 512 + 84, NULL, 4096, 9809},
    {2560, 1440, 0, 305, "256", 256, NULL, 0, 9809},
    {3840, 2160, WIDE(7680, 2160), 305, "768", 768, NULL, 0, 9809},
    {2560, 1440, 0, 305, "0x200", 512, NULL, 0, 9809},
    {2560, 1440, 0, 305, "0", 0, NULL, 0, 9809},
    {2560, 1440, 0, 768, NULL, 768 + 84, NULL, 4096, 0},
    {3840, 2160, 0, 768, NULL, 1728, NULL, 0, 0},
    {5120, 2880, 0, 305, NULL, 1220, NULL, 0, 9809 + 320},   /* (#4278: 5K scales to 1220 MB, total 10129 MB) */
    {5120, 2880, 0, 305, NULL, 1220 + 84, "4096", 4096, 9809 + 404},
    {5120, 2880, 0, 305, "900", 900, NULL, 0, 9809},
    {5120, 2880, 0, 305, "1220", 1220, NULL, 0, 9809 + 320},
    {2560, 1440, 0, 305, "1220", 1220, NULL, 0, 9809 + 320},
    {5120, 2160, 0, 305, NULL, 915, NULL, 0, 9809 + 16},
    {6144, 2560, 0, 305, NULL, 1302, NULL, 0, 9809 + 402},
    {7680, 1440, 0, 305, NULL, 915, NULL, 0, 9809 + 16},
    {7680, 2160, 0, 305, NULL, 1373, NULL, 0, 9809 + 474},
    {7680, 4320, 0, 305, NULL, 2745, NULL, 0, 9809 + 1846},   /* (raw scaling; hos_output_parse caps output_res at 7680x2160) */
};
int main(void) {
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        output_width = cases[i].width, output_height = cases[i].height;
        hos_wide_out = cases[i].wide, override = cases[i].env, shadow = cases[i].shadow;
        setting_memory_mb = 0, game_is_mkw = 0;
        const uint64_t got = hos_rt_pool_size(cases[i].game_mib * MIB);
        if (got != cases[i].mib * MIB || hos_shadow_res_granted != cases[i].granted) {
            fprintf(stderr, "case %u: %llu bytes (room for %u)\n", i, (unsigned long long)got, hos_shadow_res_granted);
            CHECK(0);
        }
        if (cases[i].total_mib) {
            const uint64_t total = boot_total_memory();
            if (total != cases[i].total_mib * MIB) {
                fprintf(stderr, "case %u: total %llu MiB (expected %llu MiB)\n", i, (unsigned long long)(total / MIB),
                        (unsigned long long)cases[i].total_mib);
                CHECK(0);
            }
        }
    }
    /* Explicit memory_mb (HOS_MEMORY_MB), MKW, and an absurd pool past the VAMM ceiling keep the base console total;
       an explicit memory_mb also caps the automatic pool to what that total accommodates over 9809 MiB unless
       HOS_RT_POOL_MB overrides it. */
    output_width = 5120, output_height = 2880, hos_wide_out = 0, override = NULL, shadow = NULL;
    setting_memory_mb = 9809, game_is_mkw = 0;
    CHECK(hos_rt_pool_size(305 * MIB) == 900 * MIB && hos_shadow_res_granted == 0);
    CHECK(boot_total_memory() == 9809 * MIB);
#ifdef _WIN32
    CHECK(!output_boot_enabled);   /* (the 1280x720 output preview stays off at 5K) */
#endif
    setting_memory_mb = 8000;
    CHECK(hos_rt_pool_size(305 * MIB) == 900 * MIB);
    CHECK(boot_total_memory() == 8000 * MIB);
    setting_memory_mb = 10000;
    CHECK(hos_rt_pool_size(305 * MIB) == (900 + 190) * MIB && hos_shadow_res_granted == 0);
    CHECK(boot_total_memory() == 10000 * MIB);
    shadow = "5120";   /* (192 MiB forced shadows > 190 MiB room: base pool stays at 900 MiB, total 1092 MiB as on main) */
    CHECK(hos_rt_pool_size(305 * MIB) == (900 + 192) * MIB && hos_shadow_res_granted == 5120);
    CHECK(boot_total_memory() == 10000 * MIB);
    shadow = "4096";   /* (84 MiB forced shadows within 190 MiB room: base pool gets 1006 MiB, total stays 1090 MiB) */
    CHECK(hos_rt_pool_size(305 * MIB) == (1006 + 84) * MIB && hos_shadow_res_granted == 4096);
    CHECK(boot_total_memory() == 10000 * MIB);
    shadow = NULL, setting_memory_mb = 10200;
    CHECK(hos_rt_pool_size(305 * MIB) == 1220 * MIB && hos_shadow_res_granted == 0);
    CHECK(boot_total_memory() == 10200 * MIB);
    setting_memory_mb = 9809, override = "1220";
    CHECK(hos_rt_pool_size(305 * MIB) == 1220 * MIB);
    CHECK(boot_total_memory() == 9809 * MIB);
    override = NULL, setting_memory_mb = 0, game_is_mkw = 1;
    CHECK(boot_total_memory() == 9809 * MIB);
    game_is_mkw = 0, override = "200000";
    CHECK(boot_total_memory() == 9809 * MIB);
    return LS_DONE();
}
