/* The host's window procedure (host/display.c wndproc, cut whole) on authored Win32 mocks: no window, screen saver,
   security or power setting is touched. */
#include <stdint.h>
static void hos_input_clear_toggles(void) {}
static void hos_fast_forward_key_down(int vk) { (void)vk; }   /* (nn_hid.c: Fast-forward toggle's presses and focus losses) */
#define HOS_SETTING(field, otherwise) (otherwise)   /* (host/game_settings.h: no snapshot, each setting's default) */
static void hos_fast_forward_focus_lost(void) {}
static void hos_gyro_aim_focus_lost(void) {}
static void hos_background_focus_changed(void) {}   /* (host/background_pause.c: Pause in background) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *HWND;
typedef void *HRAWINPUT;
typedef unsigned UINT;
typedef uint32_t DWORD;
typedef int BOOL;
typedef int32_t LONG;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
#define CALLBACK
#define TRUE 1
#define FALSE 0
#define LOWORD(v) ((unsigned)(uintptr_t)(v) & 0xffff)
#define HIWORD(v) (((unsigned)(uintptr_t)(v) >> 16) & 0xffff)
enum {
    WM_TIMER = 0x113, WM_SYSCOMMAND = 0x112, WM_INPUT = 0xff, WM_LBUTTONDOWN = 0x201,
    WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_SYSKEYDOWN = 0x104, WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106, WM_APP = 0x8000,
    WM_DPICHANGED = 0x2e0, WM_SETFOCUS = 7, WM_KILLFOCUS = 8, WM_CANCELMODE = 0x1f, WM_SETCURSOR = 0x20,
    WM_MOVE = 3, WM_SIZE = 5, WM_NCDESTROY = 0x82, WM_PAINT = 0xf, WM_ERASEBKGND = 0x14, WM_CLOSE = 0x10, WM_ACTIVATEAPP = 0x1c,
    SIZE_RESTORED = 0, SIZE_MINIMIZED = 1, SIZE_MAXIMIZED = 2,
    VK_ESCAPE = 0x1b, VK_F1 = 0x70, VK_F3 = 0x72, VK_F10 = 0x79, VK_F11 = 0x7a, VK_RETURN = 0xd, HTCLIENT = 1,
    VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12,
    SC_SCREENSAVE = 0xf140, SCF_ISSECURE = 1, SPI_GETSCREENSAVESECURE = 0x76,
    SC_KEYMENU = 0xf100, SC_CLOSE = 0xf060, SC_MONITORPOWER = 0xf170, SC_MAXIMIZE = 0xf030,
    SWP_NOZORDER = 4, SWP_NOACTIVATE = 0x10, SW_HIDE = 0, RID_INPUT = 0x10000003,
    RIM_TYPEMOUSE = 0, MOUSE_MOVE_ABSOLUTE = 1
};
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { UINT dwType; } RAWINPUTHEADER;
typedef struct {
    RAWINPUTHEADER header;
    struct { struct { unsigned short usFlags; LONG lLastX, lLastY; } mouse; } data;
} RAWINPUT;

#define CHECK(name, condition) do { if (!(condition)) { \
    fprintf(stderr, "FAIL: %s (line %d)\n", name, __LINE__); exit(1); } } while (0)
static HWND game = (HWND)(uintptr_t)1, foreground;
static int renderer, fullscreen, mouse_captured, pointer_tracking;
static int esc_had_capture __attribute__((unused));   /* (Esc's note: host/display.c sets it here) */
static volatile LONG mouse_dx, mouse_dy;
static int iconic, query_ok, query_writes, policy_secure, query_calls, forwarded, cases;
static UINT forwarded_msg;
static WPARAM forwarded_wp;
static LPARAM forwarded_lp;
static const LRESULT default_result = 1234;

HWND GetForegroundWindow(void) { return foreground; }
short GetKeyState(int vkey) { (void)vkey; return 0; }
BOOL IsIconic(HWND w) { CHECK("iconic query targets game", w == game); return iconic; }
/* (#1532: the display's idle timer reset on WM_TIMER while the game is in front) */
typedef unsigned long long ULONGLONG;
typedef unsigned EXECUTION_STATE;
#define ES_SYSTEM_REQUIRED 0x1u
#define ES_DISPLAY_REQUIRED 0x2u
static ULONGLONG tick = 100000;
static int awake_calls;
static EXECUTION_STATE awake_flags;
ULONGLONG GetTickCount64(void) { return tick; }
/* The complete window procedure also polls monitor metadata. No display or preference is accessed here. */
static DWORD __attribute__((unused)) GetTickCount(void) { return (DWORD)tick; }
static void __attribute__((unused)) hos_monitor_wanted(char out[512]) { out[0] = 0; }
static void __attribute__((unused)) refresh_monitors(void) {}
EXECUTION_STATE SetThreadExecutionState(EXECUTION_STATE s) { awake_calls++, awake_flags = s; return 0; }
BOOL SystemParametersInfoA(UINT action, UINT parameter, void *value, UINT flags) {
    CHECK("only read the secure screen saver policy", action == SPI_GETSCREENSAVESECURE);
    CHECK("no profile write/notification flags", parameter == 0 && flags == 0 && value != NULL);
    query_calls++;
    if (query_writes) *(BOOL *)value = policy_secure;
    return query_ok;
}
static LRESULT DefWindowProcA(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    CHECK("forward original window", w == game);
    forwarded++;
    forwarded_msg = msg; forwarded_wp = wp; forwarded_lp = lp;
    return default_result;
}

/* The complete procedure compiles, but these unrelated branches must never run in this fixture. */
static void unexpected(void) { fputs("FAIL: unrelated window action executed\n", stderr); abort(); }
static UINT GetRawInputData(HRAWINPUT h, UINT command, void *data, UINT *size, UINT header) {
    (void)h; (void)command; (void)data; (void)size; (void)header; unexpected(); return (UINT)-1;
}
static LONG InterlockedExchangeAdd(volatile LONG *target, LONG value) {
    (void)target; (void)value; unexpected(); return 0;
}
static int close_testing, close_seq[8], close_seq_len;
enum { EV_RESTART = 1, EV_UNCAPTURE = 2, EV_HIDE = 3, EV_RX_CLOSE = 4, EV_EXIT = 5 };
static void record_close_ev(int ev) {
    CHECK("close sequence fits", close_seq_len < (int)(sizeof(close_seq) / sizeof(close_seq[0])));
    close_seq[close_seq_len++] = ev;
}
static void mouse_capture(HWND w, int on) {
    if (!close_testing) { (void)w; (void)on; unexpected(); return; }
    CHECK("close releases capture on game window", w == game && on == 0);
    record_close_ev(EV_UNCAPTURE);
}
static void set_fullscreen(HWND w, int on) { (void)w; (void)on; unexpected(); }
static BOOL SetWindowPos(HWND w, HWND after, int x, int y, int width, int height, UINT flags) {
    (void)w; (void)after; (void)x; (void)y; (void)width; (void)height; (void)flags; unexpected(); return FALSE;
}
static void *SetCursor(void *cursor) { (void)cursor; unexpected(); return NULL; }
static LONG cursor_shape;   /* (host/display.c: the cursor's shape UI asks for) */
static void *cursor_of(LONG shape) { (void)shape; unexpected(); return NULL; }
static void cursor_shape_now(HWND w) { (void)w; unexpected(); }
static void gm_focus_changed(int focused) { (void)focused; }   /* (the focus messages: the idle cursor's rule, host/tests/display/cursor_play.c) */
static void rx_resize(unsigned width, unsigned height) { (void)width; (void)height; unexpected(); }
static BOOL ValidateRect(HWND w, const RECT *rect) { (void)w; (void)rect; unexpected(); return FALSE; }
static DWORD GetCurrentProcessId(void) { return 1; }
static DWORD foreground_pid(void) { return foreground == game ? GetCurrentProcessId() : 0; }
static uint32_t hos_restart_window(int front) {
    if (!close_testing) { unexpected(); return 0; }
    record_close_ev(EV_RESTART);
    return front ? 2 : 0;
}
static BOOL AllowSetForegroundWindow(DWORD pid) {   /* (Restart now: the next game may come to the front, host/tests/display/restart_foreground.c) */
    if (!close_testing || pid != 2) unexpected();
    return TRUE;
}
static void hos_window_closed_exit(void) {
    if (!close_testing) { unexpected(); return; }
    record_close_ev(EV_EXIT);
}
static BOOL ShowWindow(HWND w, int cmd) {
    if (!close_testing) { (void)w; (void)cmd; unexpected(); return FALSE; }
    CHECK("close hides game window", w == game && cmd == SW_HIDE);
    record_close_ev(EV_HIDE);
    return TRUE;
}
static void rx_close_asked(void) {
    if (!close_testing) { unexpected(); return; }
    record_close_ev(EV_RX_CLOSE);
}
void hos_vk_note_key_press(unsigned key) { (void)key; }   /* (host/rx_backend.c: the menu notes key presses; nothing here) */
void hos_vk_note_wheel(int delta) { (void)delta; }   /* (host/rx_backend.c: the wheel in play; nothing here) */
void hos_keyboard_note_dropped(void) {}   /* (nn_hid.c: Auto's once-a-run note; no policy here) */
/* (the Insert menu's text fields, host/rx_backend.c MkwVkHost.take_text: none has the keyboard here, nothing is typed) */
enum { WM_CHAR = 0x102, VK_BACK = 8, VK_END = 0x23, VK_HOME = 0x24, VK_LEFT = 0x25, VK_RIGHT = 0x27, VK_INSERT = 0x2d,
       VK_DELETE = 0x2e, HOS_TEXT_KEY = 0x40000000 };
typedef unsigned char BYTE;
static int hos_text_focus(void) { return 0; }
/* (#1563: the focused-key paste branch asks the keyboard policy first; no field has focus here, but the call must link) */
static int hos_keyboard_counts(int vk) { (void)vk; return 1; }
static void hos_text_put(uint32_t c) { (void)c; unexpected(); }
static void paste_clipboard(HWND w) { (void)w; unexpected(); }
static BOOL IsDBCSLeadByte(BYTE c) { (void)c; unexpected(); return FALSE; }

/* (PR 946: the Insert menu takes the mouse while it is open; these branches never run here either) */
enum {
    WM_MOUSEMOVE = 0x200, WM_MOUSELEAVE = 0x2a3, WM_MOUSEWHEEL = 0x20a, WM_LBUTTONUP = 0x202,
    WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205, WM_MBUTTONDOWN = 0x207, WM_MBUTTONUP = 0x208,
    MK_LBUTTON = 1, MK_RBUTTON = 2, MK_MBUTTON = 0x10, TME_LEAVE = 2,
    HOS_MOUSE_LEFT = 1, HOS_MOUSE_RIGHT = 2, HOS_MOUSE_MIDDLE = 4,
    WM_XBUTTONDOWN = 0x20b, WM_XBUTTONUP = 0x20c, MK_XBUTTON1 = 0x20, MK_XBUTTON2 = 0x40   /* (the side buttons: #3226) */
};
typedef struct { UINT cbSize; UINT dwFlags; HWND hwndTrack; UINT dwHoverTime; } TRACKMOUSEEVENT;
#define GET_WHEEL_DELTA_WPARAM(v) ((short)HIWORD(v))
static int pointer, game_pointer;
static void hos_pointer_reset(int *p) { (void)p; unexpected(); }
static int pointer_updates;
static void pointer_update(HWND w, uint32_t pressed, int wheel) {
    CHECK("timer refresh targets game without input edges", w == game && pressed == 0 && wheel == 0);
    pointer_updates++;
}
static int menu_open;
static BOOL TrackMouseEvent(TRACKMOUSEEVENT *t) { (void)t; unexpected(); return FALSE; }
static HWND GetCapture(void) { unexpected(); return NULL; }
static BOOL ReleaseCapture(void) { unexpected(); return FALSE; }
static void menu_press(HWND w, LPARAM lp, LONG bit) { (void)w; (void)lp; (void)bit; unexpected(); }
static uint32_t button_bit(UINT msg, WPARAM wp) { (void)msg; (void)wp; unexpected(); return 0; }
static void menu_mouse(HWND w, int open, int opened_by_escape) { (void)w; (void)open; (void)opened_by_escape; unexpected(); }
/* (the game's own menus take the mouse while one of them is shown (the game side's game_core::menus); never here either) */
typedef int64_t LONG64;
typedef struct { LONG x, y; } POINT;
static int game_menu_open;
static volatile LONG64 game_menu_seen_ns;
static volatile LONG play_wheel;
static volatile LONG64 play_wheel_ns;
static LONG64 InterlockedCompareExchange64(volatile LONG64 *target, LONG64 value, LONG64 compare) {
    const LONG64 was = *target;
    if (was == compare) *target = value;
    return was;
}
static int64_t hos_now_ns(void) { return 0; }
static void gm_mouse_moved(HWND w) { (void)w; unexpected(); }
/* (the timer asks in play too: a cursor shown is left alone, one the pads or keys hid is turned off) */
static int cursor_shown = 1, cursor_offs;
static int gm_cursor_shown(void) { return cursor_shown; }
static void __attribute__((unused)) gm_idle_tick(HWND w) { (void)w; }   /* (the idle delay's rule: host/tests/display/cursor_play.c) */
static void game_menu_press(LPARAM lp, LONG bit) { (void)lp; (void)bit; unexpected(); }
/* (where a click is the UI's, and a release that goes with its press: host/display.c; never asked here either) */
static int ui_owns(HWND w, LPARAM lp, int *due) { (void)w; (void)lp; (void)due; unexpected(); return 0; }
static int ui_owns_at(HWND w, POINT at, int *due) { (void)w; (void)at; (void)due; unexpected(); return 0; }
static void pointer_update_to(HWND w, uint32_t pressed, uint32_t released, int wheel, int to_ui) {
    (void)w; (void)pressed; (void)released; (void)wheel; (void)to_ui; unexpected();
}
static void pointer_publish_to(HWND w, POINT at, uint32_t pressed, uint32_t released, int wheel, int to_ui) {
    (void)w; (void)at; (void)pressed; (void)released; (void)wheel; (void)to_ui; unexpected();
}
static void pointer_release(HWND w, uint32_t bit) { (void)w; (void)bit; unexpected(); }
static BOOL ScreenToClient(HWND w, POINT *p) { (void)w; (void)p; unexpected(); return FALSE; }   /* (the wheel's point: never asked here) */
static void menus_mouse(HWND w, int insert_open, int game_open) { (void)w; (void)insert_open; (void)game_open; unexpected(); }
static void gm_cursor_off(HWND w) { CHECK("the cursor is turned off over the game's window", w == game); cursor_offs++; }
/* (UI's text fields: their caret's place for the input method, their copy, the composition; none of it runs here) */
enum { WM_IME_SETCONTEXT = 0x281, WM_IME_COMPOSITION = 0x10f, WM_IME_ENDCOMPOSITION = 0x10e };
#define ISC_SHOWUICOMPOSITIONWINDOW 0x80000000
static void ime_place(HWND w) { (void)w; unexpected(); }
static void clipboard_write(HWND w) { (void)w; unexpected(); }
static int ime_composition(HWND w, LPARAM lp) { (void)w; (void)lp; unexpected(); return 0; }
static void hos_text_compose(const char *utf8, int caret_chars) { (void)utf8; (void)caret_chars; unexpected(); }

/* (the launcher's startup handshake (host/display.c, host/launcher_startup.h): never asked in these cases) */
static void show_game_window(HWND w) { (void)w; unexpected(); }
static int hos_monitor_start_fullscreen(void) { unexpected(); return 0; }
static void log_managed_reveal(void) { unexpected(); }
static void launcher_game_ready(void) { unexpected(); }
/* (HOS_FULLSCREEN_FRAMED, host/fullscreen_style.h: unset here, so the window procedure's two uses of it answer nothing
   and ask nothing of the window; host/tests/display/fullscreen_ runs the rules) */
#ifndef WM_NCCALCSIZE
#define WM_NCCALCSIZE 0x0083
#endif
static int framed_fullscreen;
static int hos_fullscreen_no_frame_area(int in_fullscreen, int framed, int minimized) {
    (void)in_fullscreen; (void)framed; (void)minimized; unexpected(); return 0;
}
static int hos_fullscreen_refuses_command(int in_fullscreen, int framed, int minimized, unsigned long command) {
    (void)in_fullscreen; (void)framed; (void)minimized; (void)command; unexpected(); return 0;
}

/* (host/display.c's window icons: none here) */
static void set_window_icons(HWND w, UINT dpi) { (void)w; (void)dpi; }
static void popouts_sync(void) { unexpected(); }   /* (host/display.c: WM_APP + 17, the pop-out windows) */
#include "cut/display_wndproc.inc"

static void reset(void) {
    renderer = 1; foreground = game; iconic = 0;
    query_ok = 1; query_writes = 1; policy_secure = FALSE;
    query_calls = forwarded = 0;
}
static void call(const char *name, UINT msg, WPARAM wp, int handled, int queries) {
    const LPARAM lp = 0x5678;
    const LRESULT result = wndproc(game, msg, wp, lp);
    CHECK(name, result == (handled ? 0 : default_result));
    CHECK("forwarding count", forwarded == !handled);
    CHECK("policy query count", query_calls == queries);
    if (!handled) CHECK("forward original message and parameters",
                        forwarded_msg == msg && forwarded_wp == wp && forwarded_lp == lp);
    cases++;
}
int main(void) {
    reset(); call("foreground nonsecure saver is handled", WM_SYSCOMMAND, SC_SCREENSAVE, 1, 1);
    reset(); call("secure request is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE | SCF_ISSECURE, 0, 0);
    reset(); call("secure request flag survives other low bits", WM_SYSCOMMAND, SC_SCREENSAVE | SCF_ISSECURE | 8, 0, 0);
    reset(); policy_secure = TRUE; call("password policy is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 1);
    reset(); policy_secure = 2; call("any true policy is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 1);
    reset(); query_ok = 0; call("failed policy query is forwarded even if it wrote false", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 1);
    reset(); query_ok = 0; query_writes = 0; call("unknown policy is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 1);
    reset(); query_writes = 0; call("unwritten policy stays secure", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 1);
    reset(); renderer = 0; call("no renderer is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 0);
    reset(); foreground = (HWND)(uintptr_t)2; call("background game is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 0);
    reset(); foreground = NULL; call("unknown foreground is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 0);
    reset(); iconic = 1; call("minimized game is forwarded", WM_SYSCOMMAND, SC_SCREENSAVE, 0, 0);
    /* (#1532) the display kept on: in front, at most once in 30 s, not minimized, not in the background, no ES_CONTINUOUS */
    reset(); awake_calls = 0; pointer_updates = 0;
    CHECK("timer handled", wndproc(game, WM_TIMER, 1, 0) == 0);
    CHECK("foreground timer keeps the display on", awake_calls == 1 && awake_flags == (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED));
    wndproc(game, WM_TIMER, 1, 0);
    CHECK("at most once in 30 s", awake_calls == 1);
    tick += 30000; iconic = 1; wndproc(game, WM_TIMER, 1, 0);
    CHECK("not while minimized", awake_calls == 1);
    iconic = 0; foreground = NULL; wndproc(game, WM_TIMER, 1, 0);
    CHECK("not in the background", awake_calls == 1);
    foreground = game; wndproc(game, WM_TIMER, 1, 0);
    CHECK("again after 30 s in front", awake_calls == 2);
    CHECK("every timer still refreshes pointer state", pointer_updates == 5);
    /* the cursor in play: shown, the timer leaves it; hidden by the pads or keys, the timer turns it off, with the game
       in front and the Insert menu closed only */
    CHECK("a cursor shown is left alone", cursor_offs == 0);
    reset(); cursor_shown = 0; wndproc(game, WM_TIMER, 1, 0);
    CHECK("hidden by the pads or keys: turned off at the timer", cursor_offs == 1);
    foreground = (HWND)(uintptr_t)2; wndproc(game, WM_TIMER, 1, 0);
    CHECK("not with another window in front", cursor_offs == 1);
    foreground = game; menu_open = 1; wndproc(game, WM_TIMER, 1, 0);
    CHECK("not under the Insert menu", cursor_offs == 1);
    menu_open = 0; wndproc(game, WM_TIMER, 1, 0);
    CHECK("again once the Insert menu is closed", cursor_offs == 2);
    cursor_shown = 1; cases += 5;
    reset(); call("close command is forwarded", WM_SYSCOMMAND, SC_CLOSE, 0, 0);
    reset(); call("monitor power command is forwarded", WM_SYSCOMMAND, SC_MONITORPOWER, 0, 0);
    reset(); call("maximize command is forwarded", WM_SYSCOMMAND, SC_MAXIMIZE, 0, 0);
    reset(); call("unknown command is forwarded", WM_SYSCOMMAND, 0xf2e0, 0, 0);
    reset(); call("zero command is forwarded", WM_SYSCOMMAND, 0, 0, 0);
    reset(); call("unrelated message is forwarded", WM_APP + 99, 0xabc, 0, 0);
    /* WM_CLOSE and WM_APP + 9 (Insert menu Restart now) must release cursor capture and hide the window
       before rx_close_asked() and hos_window_closed_exit(). */
    reset(); close_testing = 1; close_seq_len = 0;
    CHECK("WM_CLOSE is handled", wndproc(game, WM_CLOSE, 0, 0) == 0);
    CHECK("WM_CLOSE releases capture and hides before renderer close and exit",
          close_seq_len == 4 && close_seq[0] == EV_UNCAPTURE && close_seq[1] == EV_HIDE &&
          close_seq[2] == EV_RX_CLOSE && close_seq[3] == EV_EXIT);
    reset(); close_seq_len = 0;
    CHECK("WM_APP + 9 restart close is handled", wndproc(game, WM_APP + 9, 0, 0) == 0);
    CHECK("WM_APP + 9 asks restart then releases capture and hides before renderer close and exit",
          close_seq_len == 5 && close_seq[0] == EV_RESTART && close_seq[1] == EV_UNCAPTURE &&
          close_seq[2] == EV_HIDE && close_seq[3] == EV_RX_CLOSE && close_seq[4] == EV_EXIT);
    close_testing = 0; cases += 2;
    printf("PASS: %d actual-wndproc screensaver/secure-policy/forwarding/close cases; all APIs mocked\n", cases);
    return 0;
}
