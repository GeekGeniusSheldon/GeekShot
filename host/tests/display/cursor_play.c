/* The cursor over the game's window (host/display.c): shown at open, hidden in play once the pads or keys are used and
   after the idle delay in front, back when the mouse is really used (a few pixels or the window moving are not); the
   menus keep their pointer; focus and the capture restart the delay. The cursor's functions and the timer's tail run. */
#include <stdint.h>
#include <stdio.h>
typedef long LONG;
typedef int64_t LONG64;
typedef unsigned long DWORD;
typedef unsigned UINT;
typedef void *HWND;
typedef intptr_t LPARAM;
typedef struct { LONG x, y; } POINT;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { DWORD cbSize, dwFlags; HWND hwndTrack; DWORD dwHoverTime; } TRACKMOUSEEVENT;
#define TME_LEAVE 2u
#define TME_CANCEL 0x80000000u
#define HOS_MOUSE_LEFT 1u
#define TRUE 1
#define FALSE 0
#define LOWORD(v) ((unsigned)(v) & 0xffff)
#define HIWORD(v) (((unsigned)(v) >> 16) & 0xffff)
static LONG64 InterlockedExchange64(volatile LONG64 *t, LONG64 v) { const LONG64 was = *t; *t = v; return was; }
static LONG InterlockedExchange(volatile LONG *t, LONG v) { const LONG was = *t; *t = v; return was; }
static LONG64 InterlockedCompareExchange64(volatile LONG64 *t, LONG64 v, LONG64 c) {
    const LONG64 was = *t;
    if (was == c) *t = v;
    return was;
}
static int64_t now_ns = 1000, input_ns;
static int64_t hos_now_ns(void) { return ++now_ns; }
int64_t hos_player_input_ns(void) { return input_ns; }
HWND hwnd = (HWND)(uintptr_t)1;
int menu_open, game_menu_open;
static int focus = 1;
HWND GetForegroundWindow(void) { return focus ? hwnd : NULL; }
volatile LONG mouse_captured, mouse_dx, mouse_dy, game_menu_mouse;
int esc_had_capture, pointer_tracking, cursor_hidden, pointer, game_pointer, captured_before_menu;
#define hos_pointer_reset(p) ((void)(p))
void hos_input_clear_toggles(void) {}
int GetCursorPos(POINT *p) { p->x = p->y = 0; return 1; }
static int shapes, offs, at_x, at_y;
static void cursor_shape_now(HWND w) { (void)w; shapes++; }
#include "host_settings.h"
int setting_value(const char *field, int otherwise) { (void)field; return otherwise; }
static int builder_clip;
static DWORD GetLastError(void) { return 0; }
static int game_builder_clip_cursor(int on) { (void)on; return -1; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
int TrackMouseEvent(TRACKMOUSEEVENT *t) { (void)t; return 1; }
int GetClientRect(HWND w, RECT *r) { (void)w; r->left = r->top = 0, r->right = 1280, r->bottom = 720; return 1; }
int MapWindowPoints(HWND from, HWND to, POINT *p, UINT n) { (void)from, (void)to, (void)p, (void)n; return 0; }
int ClipCursor(const RECT *r) { (void)r; return 1; }
int ShowCursor(int show) { return show; }
void pointer_update(HWND w, uint32_t pressed, int wheel) { (void)w, (void)pressed, (void)wheel; }
HWND SetCapture(HWND w) { return w; }
void pointer_publish_at(HWND w, POINT at, uint32_t pressed, int wheel) { (void)w, (void)at, (void)pressed, (void)wheel; }
static volatile uint32_t ui_held;
static volatile int64_t ui_press_ns;
void pointer_publish_to(HWND w, POINT at, uint32_t pressed, uint32_t released, int wheel, int to_ui) {
    (void)w, (void)at, (void)pressed, (void)released, (void)wheel, (void)to_ui;
}
static void gm_cursor_off(HWND w) { (void)w; offs++; }
static UINT dpi = 96;
static DWORD GetMessagePos(void) { return (DWORD)((at_x & 0xffff) | ((unsigned)(at_y & 0xffff) << 16)); }
static UINT window_dpi(HWND w) { (void)w; return dpi; }
static int MulDiv(int a, int b, int c) { return (int)(((int64_t)a * b + c / 2) / c); }
#include "cut/cursor_play.inc"
static int timer(HWND w) {   /* (WM_TIMER's last lines) */
#include "cut/cursor_timer.inc"
static int shown(void) { timer(hwnd); return gm_cursor_shown(); }
static void pad(void) { input_ns = ++now_ns; }
static void move(int x, int y) { at_x = x, at_y = y; gm_mouse_moved(NULL); }
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define S3 (now_ns += 3000000000LL)
#define S1 (now_ns += 1000000000LL)
#define S2 (now_ns += 2000000000LL)
#define AWAY_BACK (focus = 0, gm_focus_changed(0), focus = 1, gm_focus_changed(1))
#define AWAY_TICK (focus = 0, timer(hwnd), focus = 1)
int main(void) {
    CHECK(gm_cursor_shown());
    move(500, 400); CHECK(gm_cursor_shown());
    pad(); CHECK(!gm_cursor_shown());
    move(500, 400); CHECK(!gm_cursor_shown());      /* a repeat at rest, or the window moved under it */
    move(503, 396); CHECK(!gm_cursor_shown());      /* within 4 pixels of where it was hidden, */
    move(496, 404); CHECK(!gm_cursor_shown());      /* from that point */
    move(505, 400); CHECK(gm_cursor_shown());
    pad(); CHECK(!gm_cursor_shown());
    move(505, 395); CHECK(gm_cursor_shown());       /* either axis */
    move(506, 395); pad(); CHECK(!gm_cursor_shown());
    move(-300, 395); CHECK(gm_cursor_shown());      /* negative coordinates */
    move(-301, 395); CHECK(gm_cursor_shown());
    pad(); move(-301, 395); CHECK(!gm_cursor_shown());
    move(-302, 395); CHECK(!gm_cursor_shown());
    dpi = 192;                                      /* the slack follows the dpi: 8 pixels at 200% */
    move(-309, 395); CHECK(!gm_cursor_shown());
    move(-310, 395); CHECK(gm_cursor_shown());
    pad(); CHECK(!gm_cursor_shown());
    gm_mouse_used(); CHECK(gm_cursor_shown());      /* a button pressed in the game's menus */
    gm_mouse_used(); CHECK(shown());
    S3; offs = 0; CHECK(!shown() && offs == 1);         /* still past the delay: hidden, at once */
    shapes = 0; menus_mouse(hwnd, 1, 0); CHECK(shapes == 1);
    menus_mouse(hwnd, 0, 0); CHECK(!shown());
    move(900, 400); CHECK(shown());
    gm_mouse_used(); S1; CHECK(shown());
    menu_open = 1; S3; CHECK(shown());                  /* the Insert menu's clicks need it */
    move(901, 400); menu_open = 0; CHECK(shown());      /* a one-pixel move under it counted */
    menu_open = 1; S3; CHECK(shown());
    menu_open = 0; CHECK(!shown());                     /* closed by a key, the mouse still */
    menu_open = 1; S3; timer(hwnd);
    menu_press(hwnd, 0, HOS_MOUSE_LEFT); menu_open = 0; CHECK(shown());   /* closed by its own click */
    S1; CHECK(shown());
    S2; CHECK(!shown());
    gm_mouse_used(); game_menu_open = 1; S3; CHECK(shown());
    game_menu_open = 0; CHECK(!shown());
    gm_mouse_used(); focus = 0; S3; CHECK(shown());     /* without the focus: not hidden */
    focus = 1; CHECK(shown());                          /* back in front: the delay again */
    S1; CHECK(shown());
    S2; CHECK(!shown());
    AWAY_TICK; CHECK(shown());
    S1; CHECK(shown());
    S2; CHECK(!shown());
    AWAY_BACK; CHECK(shown());                          /* both events between ticks */
    S3; CHECK(!shown());
    gm_mouse_used(); pad(); CHECK(!shown());
    AWAY_BACK; CHECK(!shown());                         /* pad-hidden stays hidden */
    AWAY_TICK; CHECK(!shown());
    gm_mouse_used(); game_menu_open = 1; gm_shown = 0;  /* a game menu: hidden till the mouse is used there */
    AWAY_TICK; CHECK(!shown());
    game_menu_open = 0;
    gm_mouse_used(); mouse_capture(hwnd, 1); CHECK(mouse_captured);
    S3; CHECK(shown());                                 /* the captured mouse is the camera's */
    mouse_capture(hwnd, 0); CHECK(shown());             /* let go: the delay starts now */
    S1; CHECK(shown());
    S2; CHECK(!shown());
    gm_mouse_used(); mouse_capture(hwnd, 1); pad(); mouse_capture(hwnd, 0);
    CHECK(!shown());                                    /* a pad used while captured */
    CHECK(!gm_move_counts(1, 5, 5, 5, 5, 4) && gm_move_counts(1, 5, 6, 5, 5, 4));
    CHECK(!gm_move_counts(0, 9, 1, 5, 5, 4) && gm_move_counts(0, 10, 5, 5, 5, 4) && gm_move_counts(0, 5, 0, 5, 5, 4));
    puts("ok");
    return 0;
}
