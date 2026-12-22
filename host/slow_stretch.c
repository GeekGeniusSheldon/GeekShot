/* (longshot, issue 4440) The slow stretches' watcher (host/slow_stretch.h): once a second, on a thread of its own off the render
   thread's core, the frames presented since and the PC's state (host/pc_state.c). In every run: what the game's threads pay
   is hos_slow_stretch_present, and a second's reading is under half a millisecond of processor time (Windows 11).
   The system's counters are opened once, before play (a fifth of a second), and read only in play. */
#include "../game/game.h"   /* (game_loading, game_menu_up, game_movie_seen_ns: any thread) */
#include "slow_stretch.h"
#include "background_pause.h"
#include "game_host.h"   /* (rx_pipeline_builds) */
#include "hos.h"
#include <windows.h>

/* (written by the presenting thread alone, read by the watcher: relaxed) */
static int presents, others;   /* (all the presents, and those not of play) */
static int cap_now, play_now;
void hos_slow_stretch_present(int cap, int play) {
    __atomic_store_n(&presents, presents + 1, __ATOMIC_RELAXED);
    if (!play) __atomic_store_n(&others, others + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&cap_now, cap, __ATOMIC_RELAXED);
    __atomic_store_n(&play_now, play, __ATOMIC_RELAXED);
}

static DWORD WINAPI watch(void *p) {
    (void)p;
    SetThreadDescription(GetCurrentThread(), L"slow stretches");
    hos_thread_pin(GetCurrentThread(), "slow stretches");   /* (off the core kept for the render thread) */
    static SlowStretch state;
    PcReader reader = {0};
    SlowSecond x;
    while (!__atomic_load_n(&presents, __ATOMIC_RELAXED)) Sleep(1000);
    pc_state_read(&reader, &x.pc);   /* (the counters opened, while the title or a load is up) */
    int reading = 0;
    int64_t built = 0;
    rx_pipeline_builds(&built);
    int64_t at = hos_now_ns(), held = hos_background_held_ns();
    int frames = __atomic_load_n(&presents, __ATOMIC_RELAXED), not_play = __atomic_load_n(&others, __ATOMIC_RELAXED);
    for (;;) {
        Sleep(1000);
        const int64_t now = hos_now_ns(), held_now = hos_background_held_ns();
        const int frames_now = __atomic_load_n(&presents, __ATOMIC_RELAXED), others_now = __atomic_load_n(&others, __ATOMIC_RELAXED);
        x.ns = now - at;
        x.frames = (int)((unsigned)frames_now - (unsigned)frames);
        x.cap = __atomic_load_n(&cap_now, __ATOMIC_RELAXED);
        /* (not play: any present of something else in the second, a load that presents nothing, the game held, and the frames
           before the title, which a load at least comes after; the menus and loads asked for here too, for a second that
           presents nothing, and the movies, as a run that records or plays input paces them as play) */
        const int play = __atomic_load_n(&play_now, __ATOMIC_RELAXED) && others_now && others_now == not_play &&
                         held_now == held && !game_loading() && !game_menu_up() && !rx_menu_open() &&
                         now - game_movie_seen_ns() > x.ns;
        if (play) pc_state_read(&reader, &x.pc);
        x.play = play && reading;   /* (back in play: that reading's rates began before the menu; it only starts the next one's) */
        reading = play;
        /* (most pipelines count when made, compiled or from a cache; until then a build is under way, on whichever thread) */
        int64_t built_now = built;
        const int under_way = rx_pipeline_builds(&built_now);
        x.building = under_way || built_now != built;
        built = built_now;
        at = now, held = held_now, frames = frames_now, not_play = others_now;
        char line[1024];
        if (slow_stretch_second(&state, &x, line, sizeof line)) hos_log("%s", line);
    }
    return 0;
}
void hos_slow_stretch_start(void) {
    HANDLE t = CreateThread(NULL, 0, watch, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
