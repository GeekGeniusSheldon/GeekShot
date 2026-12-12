/* A close ends a hold (host/background_pause.c, host/rx_backend.c rx_close_asked): the minimised, held game goes on, woken
   before the renderer's close waits for its frames (DLSS 5 let go), and is never held again while it closes. */
#include <stdint.h>
#include <stdlib.h>
#include "c_check.h"
typedef void *HANDLE;
typedef void *HWND;
typedef void *HMODULE;
typedef long LONG;
typedef intptr_t LONG_PTR;
typedef unsigned long DWORD;
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
#define TRUE 1
#define FALSE 0
#define GWL_EXSTYLE (-20)
#define WS_EX_TOOLWINDOW 0x00000080L
#define WS_EX_NOACTIVATE 0x08000000L
enum { HOS_OPT_BACKGROUND_PAUSED = 2 };
#define HOS_SETTING(setting, otherwise) 1   /* (Pause in background on) */
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static int64_t wall;
static int64_t hos_now_ns(void) { return wall += 50000000; }   /* (50 ms on at each look) */
static void hos_log(const char *fmt, ...) { (void)fmt; }
static void hos_log_flush(void) {}
static int env_on(const char *name) { (void)name; return 0; }
static int minimised, holds_ended, game_window, event_slots[8], events, wake_signalled, looks, act_at;
static void rx_option_set(int id, int value) { if (id == HOS_OPT_BACKGROUND_PAUSED && value) holds_ended++; }
int hos_window_minimized(void) { return minimised; }
static HWND GetForegroundWindow(void) { return &game_window; }
static DWORD GetWindowThreadProcessId(HWND w, DWORD *pid) { (void)w; *pid = 7; return 1; }
static DWORD GetCurrentProcessId(void) { return 7; }
static LONG_PTR GetWindowLongPtrA(HWND w, int i) { (void)w, (void)i; return 0; }
static HANDLE CreateEventA(void *a, int manual, int initial, const char *name) {
    (void)a, (void)manual, (void)initial, (void)name;
    return events < 8 ? &event_slots[events++] : NULL;
}
static int CloseHandle(HANDLE h) { (void)h; return 1; }
static DWORD GetLastError(void) { return 0; }
static int is_wake(HANDLE h) { return h == &event_slots[1]; }   /* (made second: pause_wake) */
static int SetEvent(HANDLE h) { if (is_wake(h)) wake_signalled = 1; return 1; }
static int ResetEvent(HANDLE h) { (void)h; return 1; }
static void Sleep(DWORD ms) { (void)ms; }
static void (*act)(void);
static DWORD WaitForSingleObject(HANDLE h, DWORD ms) {   /* (the window thread's act comes at a chosen look) */
    (void)ms;
    if (++looks == act_at) act();
    if (is_wake(h)) wake_signalled = 0;
    if (looks > act_at + 100) { fprintf(stderr, "FAIL: still held 100 looks after the act\n"); exit(1); }
    return 0;
}
static int renderer_closes, renderer_saw_wake;
static void mkwvk_close_asked(void) { renderer_closes++, renderer_saw_wake = wake_signalled; }
static void *GetProcAddress(HMODULE m, const char *name) { (void)m, (void)name; return (void *)mkwvk_close_asked; }
static HMODULE vk_module = &game_window;
#ifndef _WIN32
static int rx_end_claim;
#endif
void hos_crash_quit_asked(void) {}
#include "cut/pause_hold.inc"
#include "cut/pause_rx_close.inc"
static void restored(void) { minimised = 0; hos_background_focus_changed(); }
static void closed(void) { rx_close_asked(); }   /* (still minimised) */

int main(void) {
    for (int i = 0; i < 3; i++) hos_background_pause_point();   /* (in front once: a start never holds) */
    CHECK(looks == 0 && holds_ended == 0);
    minimised = 1, act = restored, act_at = 3;
    for (int i = 0; i < 20 && holds_ended < 1; i++) hos_background_pause_point();
    CHECK(holds_ended == 1 && looks == 3 && !hos_background_paused());
    minimised = 1, act = closed, act_at = looks + 3;
    for (int i = 0; i < 20 && holds_ended < 2; i++) hos_background_pause_point();
    CHECK(holds_ended == 2 && !hos_background_paused() && renderer_closes == 1 && renderer_saw_wake);
    const int at = looks;
    for (int i = 0; i < 20; i++) hos_background_pause_point();
    CHECK(looks == at && holds_ended == 2 && !hos_background_paused());
    return LS_DONE();
}
