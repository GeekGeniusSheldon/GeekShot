/* (longshot) The game's close: the window's (host/display.c's WM_CLOSE, host/posix/display_sdl.c's quit), the control
   bridge's quit and relaunch (host/control.c) and the game's own quit (hos_quit) end here. The Insert menu's Restart now
   has the options and the pipeline cache saved, then asks the window to close for a restart (hos_window_restart).
   Windows asks the builder before hiding the window. Linux asks at the end of the close. Both use the channel's
   restart op, then exit normally. Only the builder starts the game (docs/dev/reference/build.md). */
#include "hos.h"
#include "../game/game.h"
#include <windows.h>

/* (1: the menu asked for a restart, the builder is asked at the window's close; 2: the builder took it already;
   3: the Windows window asked before closing and the builder did not take it) */
static volatile LONG restart_asked;

void hos_restart_ask(void) { InterlockedCompareExchange(&restart_asked, 1, 0); }

int hos_restart_now(void) {
    if (!game_restart_via_builder()) return 0;
    InterlockedExchange(&restart_asked, 2);
    return 1;
}

#ifdef _WIN32
uint32_t hos_restart_window(int foreground) {
    if (InterlockedCompareExchange(&restart_asked, 0, 0) == 2) return 0;
    const int64_t builder = game_restart_window(foreground);
    if (builder < 0) InterlockedCompareExchange(&restart_asked, 3, 0);
    else InterlockedExchange(&restart_asked, 2);
    return builder > 0 ? (uint32_t)builder : 0;
}
#endif

/* Shared tail after rx_close_asked returned. No process exit or restart here: the Windows stop worker must
   keep its watchdog alive until all explicit close work and the log flush have returned. */
void hos_close_finish(void) {
    /* Track elapsed host close tail time so slow shutdown phases are visible in longshot_log.txt. */
    const int64_t t0 = hos_now_ns();
    void hos_input_movie_close(void);   /* (input_movie.c: an input recording's last run, and a playback's count) */
    hos_input_movie_close();
    void hos_pad_speaker_shutdown(void);   /* (longshot) host/pad_speaker.c: the DualSense's sound goes back to its jack */
    hos_pad_speaker_shutdown();
    void hos_fs_wait_writes(void);   /* (nn_fs.c: a file the game is writing, up to 3 s) */
    hos_fs_wait_writes();
    void hos_fs_hold_saves(void);   /* (nn_fs.c: then a save being committed, up to 3 s; none starts after) */
    hos_fs_hold_saves();
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    void game_shutdown(void);   /* (longshot) game/game.h: the mods' stores written */
    game_shutdown();
    void hos_net_finish(void);   /* (longshot) host/net_link.c: the mods' network link closed, its engine waited for (2 s) */
    hos_net_finish();
    void hos_vi_present_trace_end(void);   /* (nn_vi.c, HOS_PRESENT_TRACE: its last rows written, its file closed; ExitProcess runs no atexit) */
    hos_vi_present_trace_end();
    hos_log("stop: close work done (host tail %.0f ms; a file being written and a save being committed waited for, at most 3 s each)",
            (double)(hos_now_ns() - t0) / 1e6);
    hos_ab_end();   /* (longshot) HOS_AB: the sides' sums in the log (host/hos_ab.c) */
    hos_log_flush();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
}

/* (longshot) The game quits with an exit code (game_host.h's hos_quit: the game's test mode's end, game/crates/longshot-game/
   src/mod_tests.rs): as the control bridge's quit, on a thread of its own, since the close waits for work of the main
   thread's, from which the game side asks. Once */
static volatile LONG quit_asked;
static int quit_code;
void rx_close_asked(void);   /* (rx_backend.c) */
static DWORD WINAPI quit_thread(LPVOID unused) {
    (void)unused;
    rx_close_asked();
    hos_log("quit: the game exits with %d", quit_code);
    hos_close_finish();
    ExitProcess((UINT)quit_code);
    return 0;
}
void hos_quit(int code) {
    if (InterlockedExchange(&quit_asked, 1)) return;
    quit_code = code;
    HANDLE t = CreateThread(NULL, 0, quit_thread, NULL, 0, NULL);
    if (t) {
        CloseHandle(t);
        return;
    }
    hos_close_finish();   /* (no thread: the close from here, the window's work not waited for) */
    ExitProcess((UINT)code);
}

/* The window was closed (host/display.c's WM_CLOSE, host/posix/display_sdl.c's quit): the game exits, and when the
   menu asked for a restart, the builder is asked once to start it again (to build it first when a mod's code waits for
   that). The close flushes the outcome. */
void hos_window_closed_exit(void) {
    const LONG again = restart_asked;
    hos_log(again ? "display: window closed for a restart (the Insert menu's Restart now)" : "display: window closed, exiting");
    if (again == 3 || (again == 1 && !game_restart_via_builder()))
        hos_log("restart: the builder did not take the restart: the game only exits");
    hos_close_finish();
    ExitProcess(0);
}
