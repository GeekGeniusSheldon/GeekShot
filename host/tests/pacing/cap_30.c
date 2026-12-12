/* The host's Game frame rate cap (host/nn_vi.c fps_refresh, fps_max, hos_vi_native_interval) run on its own: a 30 FPS
   cap is one host period (the display's, #1585), HOS_FPS_MAX over the row read once, a movie raises the limiter to 240
   under any cap and expires. cap_30.cpp runs it once a process (cap, HOS_FPS_MAX, expected, HOS_MOVIE_PACE). */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef void Ctx;
static int chosen, env_reads, movie_reads, ini_reads, per_frame = 1;
static int64_t now = 1000000000LL;
int64_t hos_now_ns(void) { return now; }
static const char *override, *movie_override;
static char *fake_getenv(const char *name) {
    if (!strcmp(name, "HOS_FPS_MAX")) { ++env_reads; return (char *)override; }
    if (!strcmp(name, "HOS_MOVIE_PACE")) { ++movie_reads; return (char *)movie_override; }
    return NULL;
}
#define getenv fake_getenv
#include "gpu/vk/compat/longshot_env.h"   /* (env_on_or, the switches' rule, reading through the fake) */
#define hos_log(...) ((void)0)
int setting_value(const char *field, int other) {
    return !strcmp(field, "frame_rate_cap") ? chosen : !strcmp(field, "game_speed") ? !per_frame : other;
}
#include "game/settings_abi.h"
#include <string.h>
#define HOS_SETTING(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), setting_value(#field, (otherwise)))
#undef HOS_SETTING_START
#define HOS_SETTING_START(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), (otherwise))
int setting_value(const char *field, int otherwise);
int hos_input_held(void) { return setting_value("input_held", 0); }
const LsSettings *game_settings(void) { return 0; }
uint32_t hos_hold_toggles(const LsSettings *s) { (void)s; return (uint32_t)setting_value("hold_toggles", 0); }
#undef HOS_SETTING_START   /* (the start's Game frame rate cap: the chosen one, each read counted) */
static int start_read(const char *key, int other) { ++ini_reads; return !strcmp(key, "frame_rate_cap") ? chosen : other; }
#define HOS_SETTING_START(field, otherwise) start_read(#field, otherwise)
static int64_t movie_seen;   /* (game/game.h game_movie_seen_ns: a movie player's last update, the game side's) */
int64_t game_movie_seen_ns(void) { return movie_seen; }
/* (no menu, no load, no refresh known: host/tests/pacing/pacing_policy.cpp's) */
int game_menu_up(void) { return 0; }
int game_title_up(void) { return 0; }
int game_loading(void) { return 0; }
int rx_menu_open(void) { return 0; }
int rx_display_refresh_mhz(void) { return 0; }
#include "cut/host_fps_selection.inc"
static int present_interval;
#include "cut/host_vi_interval.inc"
int cap30_main(int argc, char **argv) {
    assert(argc == 5);
    movie_override = strcmp(argv[4], "unset") ? argv[4] : NULL;
    chosen = atoi(argv[1]);
    override = strcmp(argv[2], "unset") ? argv[2] : NULL;
    const int expected = atoi(argv[3]);
    for (int i = 0; i < 10000; ++i) fps_refresh();
    assert(fps_max() == expected && env_reads == 1 && ini_reads == 2);
    assert(hos_vi_native_interval(NULL, 2) == 2);
    assert(present_interval == (expected < 60 ? 1 : 2));   /* (30 and 45: their own display period, #1585) */
    if (expected == 30) assert(1000000000LL / fps_max() * present_interval == 33333333LL);
    if (!override) {
        chosen = 0; fps_refresh(); assert(fps_max() == 60);
        chosen = -1; fps_refresh(); assert(fps_max() == 30);
    } else {
        chosen = 6; fps_refresh(); assert(fps_max() == expected);
    }
    /* A movie under any cap, 30 and Uncapped included, raises the game's limiter to 240 and expires, with no extra
       environment/ini reads. */
    movie_seen = now;
    if (!override) chosen = -1;
    fps_refresh();
    const int row = override ? expected : 30;
    assert(fps_max() == (!movie_override ? FPS_MOVIE : row));
    assert(movie_raised == !movie_override);
    if (!override) {
        chosen = 0; fps_refresh(); assert(fps_max() == (!movie_override ? FPS_MOVIE : 60));
        chosen = -1; fps_refresh(); assert(fps_max() == (!movie_override ? FPS_MOVIE : 30));
        assert(hos_vi_native_interval(NULL, 2) == 2 && present_interval == (!movie_override ? 2 : 1));
        chosen = 0; now += MOVIE_STALE_NS + 1; fps_refresh(); assert(fps_max() == 60);
        chosen = -1; fps_refresh(); assert(fps_max() == 30);
    }
    assert(env_reads == 1 && ini_reads == 2 && movie_reads == 1);
    return 0;
}
