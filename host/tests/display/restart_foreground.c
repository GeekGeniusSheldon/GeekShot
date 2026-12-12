/* Restart now (display.c's window procedure) waits for the confirming Enter's key-up, then hands the foreground to the
   builder that took the restart before hiding; a focus loss on the way finishes the restart without a handoff. */
#include <string.h>
#include "c_check.h"
typedef void *HWND;
typedef unsigned int UINT;
typedef unsigned long DWORD;
typedef unsigned long long WPARAM;
typedef long long LRESULT;
typedef int BOOL;
enum { WM_CLOSE = 0x10, WM_ACTIVATEAPP = 0x1c, WM_KEYUP = 0x101, WM_SYSKEYUP = 0x105, WM_APP = 0x8000, VK_RETURN = 0x0d, SW_HIDE = 0 };
enum { GAME_PID = 1, BUILDER_PID = 2, OTHER_PID = 3 };
static DWORD front = GAME_PID;
static int enter_down, builder_unavailable, switch_during_request;
static char calls[512];
static void call(const char *what) { strcat(calls, what); strcat(calls, " "); }
static DWORD GetCurrentProcessId(void) { return GAME_PID; }
static DWORD foreground_pid(void) { return front; }
static short GetKeyState(int key) { CHECK(key == VK_RETURN); return enter_down ? -1 : 0; }
static void hos_background_focus_changed(void) {}
static DWORD hos_restart_window(int foreground) {
    call(foreground ? "request_handoff" : "request_restart");
    if (switch_during_request) front = OTHER_PID;
    return foreground && !builder_unavailable ? BUILDER_PID : 0;
}
static void mouse_capture(HWND w, int on) { (void)w; call(on ? "capture" : "release"); }
static BOOL ShowWindow(HWND w, int how) { (void)w; call(how == SW_HIDE ? "hide" : "show"); return 1; }
static void rx_close_asked(void) { call("close_asked"); }
static void hos_window_closed_exit(void) { call("exit"); }
static BOOL AllowSetForegroundWindow(DWORD pid) { CHECK(pid == BUILDER_PID); call("allow_builder"); return 1; }
static LRESULT proc(HWND w, UINT msg, WPARAM wp) {
    static int restart_waiting_for_enter;
    switch (msg) {
#include "cut/restart_foreground.inc"
    }
    return -1;
}
#define CLOSE "release hide close_asked exit "
static int calls_were(const char *want) { const int same = !strcmp(calls, want); calls[0] = 0; return same; }
int main(void) {
    HWND w = (HWND)1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(calls_were("request_handoff allow_builder " CLOSE));
    enter_down = 1;   /* (Enter held: wait for its key-up, other keys ignored) */
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(proc(w, WM_KEYUP, 'X') == -1);
    CHECK(calls[0] == 0);
    enter_down = 0;
    CHECK(proc(w, WM_KEYUP, VK_RETURN) == 0);
    CHECK(calls_were("request_handoff allow_builder " CLOSE));
    enter_down = 1;   /* (focus lost while waiting: a restart with no handoff, and the key-up after it is nothing) */
    CHECK((proc(w, WM_APP + 9, 0) == 0 && calls[0] == 0));
    CHECK(proc(w, WM_ACTIVATEAPP, 0) == 0);
    CHECK(calls_were("request_restart " CLOSE));
    enter_down = 0;
    CHECK(proc(w, WM_KEYUP, VK_RETURN) == -1);
    builder_unavailable = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(calls_were("request_handoff " CLOSE));
    builder_unavailable = 0, switch_during_request = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(calls_were("request_handoff " CLOSE));
    switch_during_request = 0, enter_down = 1;   /* (Enter held, another window in front) */
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(calls_were("request_restart " CLOSE));
    CHECK(proc(w, WM_CLOSE, 0) == 0);
    CHECK(calls_were(CLOSE));
    return LS_DONE();
}
