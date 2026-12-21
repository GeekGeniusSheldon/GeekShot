/* The end of a run: hos_close_finish's order (the close work, the log flushed, the clean end), control.c's quit, and a
   window close asking the builder once for a pending restart, then exiting 0. */
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned UINT;
typedef long LONG;
static int64_t hos_now_ns(void) { return 0; }
static int restart_asked, order, exited, window_logs, not_taken, clean_ends, speaker_closed, vibration_closed;
static int via_builder, restart_asks, exit_code;   /* (game/game.h game_restart_via_builder: the builder's channel took it) */
int game_restart_via_builder(void) { assert(order == 1 && restart_asked); restart_asks++; return via_builder; }
static void rx_close_asked(void) { assert(order == 0); order = 1; }
static void hos_log(const char *fmt, ...) {
    if (strstr(fmt, "close work done")) { assert(order == 1); order = 2; }
    if (strstr(fmt, "display: window closed")) window_logs++;
    if (strstr(fmt, "did not take the restart")) { assert(order == 1); not_taken++; }
}
void hos_pad_speaker_shutdown(void) { assert(order == 1); speaker_closed++; }   /* (before the last log lines) */
void hos_sdl_vibration_shutdown(void) { assert(order == 1 && speaker_closed == vibration_closed + 1); vibration_closed++; }
static void hos_log_flush(void) { assert(order == 2); order = 3; }
void hos_crash_clean_end(void) { assert(order == 3); order = 4; clean_ends++; }
static int writes_waited, saves_held;
void hos_fs_wait_writes(void) { assert(order == 1); writes_waited++; }
void hos_fs_hold_saves(void) { assert(order == 1 && writes_waited == saves_held + 1); saves_held++; }   /* (after it) */
void hos_input_movie_close(void) { assert(order == 1); }   /* (an input recording's end, before the log's flush) */
void game_shutdown(void) { assert(order == 1); }   /* (game/game.h: the mods' stores written, in the close work) */
void hos_net_finish(void) { assert(order == 1); }   /* (host/net_link.c: the mods' network link closed, in the close work) */
void hos_vi_present_trace_end(void) { assert(order == 1); }   /* (host/nn_vi.c: the present trace's last rows, in the close work) */
void hos_ab_end(void) { assert(order == 2); }   /* (host/hos_ab.c: the A/B's sums after the close work, before the flush) */
static jmp_buf ended;   /* (ExitProcess does not return: back to the case's ENDS) */
static void ExitProcess(unsigned code) { assert(order == 4 && (int)code == exit_code); exited++; longjmp(ended, 1); }
#define ENDS(call) do { if (!setjmp(ended)) { call; assert(!"returned instead of exiting"); } } while (0)
#include "cut/close_chain.inc"
#include "cut/close_quit.inc"
int main(void) {
    order = 1;
    hos_close_finish();
    assert(order == 4 && clean_ends == 1 && speaker_closed == 1 && vibration_closed == 1 && exited == 0);   /* returning after flush and clean-end */
    order = 0; restart_asked = 1;
    ENDS(game_quit());
    assert(exited == 1 && window_logs == 0 && clean_ends == 2 && vibration_closed == 2 && restart_asks == 0);
    order = 1; exited = 0;
    ENDS(hos_window_closed_exit());
    assert(exited == 1 && window_logs == 1 && clean_ends == 3 && vibration_closed == 3 && restart_asks == 1 && not_taken == 1);
    order = 1; exited = window_logs = 0; restart_asked = 0;
    ENDS(hos_window_closed_exit());
    assert(exited == 1 && window_logs == 1 && clean_ends == 4 && restart_asks == 1 && not_taken == 1);
    order = 1; exited = window_logs = 0; restart_asked = 1; via_builder = 1;
    ENDS(hos_window_closed_exit());
    assert(exited == 1 && window_logs == 1 && clean_ends == 5 && restart_asks == 2 && not_taken == 1 && exit_code == 0);
    puts("PASS: window close asks the builder for a pending restart once, then flushes and exits with 0; the game never starts itself");
}
