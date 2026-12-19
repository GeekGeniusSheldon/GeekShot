// The real pointer mailbox and both hosts' sampling and consumers (host/display.c, host/posix/display_sdl.c) with no SDL,
// window or game: no SDL call on the renderer thread, whole samples under resizes, clicks and wheel motion consumed once,
// and a click where a mod's UI window is drawn (MkwVkHost.ui_hits) the UI's alone, its owner chosen once.
#define _Static_assert static_assert
#include <windows.h>
#include <functional>
// (the host's locks as the code under test takes them: a test can run a click at each point of a transition where that
//  code holds none of them (fx_gap), as another thread's click could come there; never inside one, where it would wait)
static thread_local int fx_locks;
static std::function<void()> fx_gap;
static int fx_gaps, fx_gap_at = -1;   // (the gaps met so far; the one to click at, -1 every one)
static void fx_at_gap() {
    if (fx_locks || !fx_gap) return;
    const int at = fx_gaps++;
    if (fx_gap_at >= 0 && at != fx_gap_at) return;
    std::function<void()> g = std::move(fx_gap);   // (not again inside the click's own locks)
    fx_gap = nullptr;
    g();
    fx_gap = std::move(g);
}
// (a transition probed at each of its gaps in turn, every run from the same start and with one click alone, so no earlier
//  probe's press stands in for the state a real click would meet there: the number of gaps)
static int fx_each_gap(const std::function<void()>& start, const std::function<void()>& step,
                       const std::function<void()>& click, const std::function<void(int)>& check) {
    start();
    fx_gaps = 0, fx_gap_at = 1 << 30, fx_gap = click;   // (counted, none clicked at)
    step();
    const int n = fx_gaps;
    for (int k = 0; k < n; k++) {
        start();
        fx_gaps = 0, fx_gap_at = k, fx_gap = click;
        step();
        fx_gap = nullptr, fx_gap_at = -1;
        check(k);
    }
    fx_gap = nullptr, fx_gap_at = -1;
    return n;
}
static void fx_acquire_ex(SRWLOCK* l) { fx_at_gap(); (AcquireSRWLockExclusive)(l); fx_locks++; }
static void fx_release_ex(SRWLOCK* l) { (ReleaseSRWLockExclusive)(l); fx_locks--; fx_at_gap(); }
static void fx_acquire_sh(SRWLOCK* l) { fx_at_gap(); (AcquireSRWLockShared)(l); fx_locks++; }
static void fx_release_sh(SRWLOCK* l) { (ReleaseSRWLockShared)(l); fx_locks--; fx_at_gap(); }
#define AcquireSRWLockExclusive(l) fx_acquire_ex(l)
#define ReleaseSRWLockExclusive(l) fx_release_ex(l)
#define AcquireSRWLockShared(l) fx_acquire_sh(l)
#define ReleaseSRWLockShared(l) fx_release_sh(l)
#include "host/display_pointer.h"
#include "host/hos_sdl.h"
#include "game/settings_abi.h"
#include "gpu/vk/ui_draw.h"   // (MkwUiOutput: the renderer's tell_hits reads its hits)
#include <vector>
#define UI_HITS_ARGS(r, n, w, h, wait) r, n, w, h, wait
#define WHEEL_X(o) (o).wheel_x
#define WHEEL_Y(o) (o).wheel_y
#define TELL_HITS(o, w, h, wait) vkui::tell_hits(o, w, h, wait)
// (#2434: host/game_settings.h's HOS_SETTING as the cut code reads it: the field must be the game's snapshot's, the value
// the fixture's setting_value stub's for the field's name)
#define HOS_SETTING(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), setting_value(#field, (otherwise)))
static int toggle_clears;
static void hos_input_clear_toggles(void) { ++toggle_clears; }
[[maybe_unused]] static void hos_fast_forward_key_down(int) {}   // (nn_hid.c: Fast-forward toggle's presses and focus losses)
[[maybe_unused]] static void hos_fast_forward_focus_lost(void) {}
[[maybe_unused]] static void hos_gyro_aim_focus_lost(void) {}
#include <atomic>
#include <cmath>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <initializer_list>
#ifndef WM_MOUSEMOVE
#define WM_MOUSEMOVE 0x0200
#define WM_MOUSELEAVE 0x02a3
#define WM_MOUSEWHEEL 0x020a
#endif
#ifndef MAKELPARAM
#define MAKELPARAM(lo, hi) ((LPARAM)((uint16_t)(lo) | ((uint32_t)(uint16_t)(hi) << 16)))
#define MAKEWPARAM(lo, hi) ((WPARAM)MAKELPARAM(lo, hi))
#endif
#ifndef GET_WHEEL_DELTA_WPARAM
#define GET_WHEEL_DELTA_WPARAM(wp) ((short)HIWORD(wp))
#endif
#ifndef WM_RBUTTONDOWN   // (the buttons' messages, the side buttons' too: #3226)
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#endif
#ifndef WM_XBUTTONDOWN
#define WM_XBUTTONDOWN 0x020b
#define WM_XBUTTONUP 0x020c
#endif
#ifndef MK_LBUTTON
#define MK_LBUTTON 0x0001
#define MK_RBUTTON 0x0002
#define MK_MBUTTON 0x0010
#endif
#ifndef MK_XBUTTON1
#define MK_XBUTTON1 0x0020
#define MK_XBUTTON2 0x0040
#endif
#ifndef XBUTTON1
#define XBUTTON1 0x0001
#define XBUTTON2 0x0002
#endif
#ifndef GET_XBUTTON_WPARAM
#define GET_XBUTTON_WPARAM(wp) (HIWORD(wp))
#endif
#ifndef VK_XBUTTON1
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#endif
#ifndef TRUE
#define TRUE 1
#endif
using std::floor;
using std::isfinite;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
[[maybe_unused]] static const auto ui_thread = std::this_thread::get_id();
[[maybe_unused]] static void ui_only() { CHECK(std::this_thread::get_id() == ui_thread); }

namespace win {
[[maybe_unused]] static HosPointer pointer = HOS_POINTER_INIT;
[[maybe_unused]] static int mouse_captured, pointer_tracking, cursor_hidden;
static HosPointer game_pointer = HOS_POINTER_INIT;
static int menu_open = 1, game_menu_open;
[[maybe_unused]] static int renderer = 1;   // (the renderer presents into the window: a click in play takes the mouse)
static LONG game_menu_mouse;   // (a game menu has the mouse, the Insert menu closed: the side buttons' rule, nn_hid.c)
[[maybe_unused]] static LONG gm_mx, gm_my, gm_shown;
[[maybe_unused]] static LONG64 gm_mouse_ns;   // (the idle delay restarts when the capture is let go, host/display.c)
static LONG play_wheel;
static LONG64 play_wheel_ns;
int wheel_notes;void hos_vk_note_wheel(int d){wheel_notes+=d;}   // (host/rx_backend.c: the wheel in play, a press of a mod's action)
static int captured_before_menu, esc_had_capture;   // (Esc's note: host/display.c)
// (the builder's clip_cursor, asked when the window's own ClipCursor is refused: clip() here never is; host/display.c)
[[maybe_unused]] static int builder_clip;
[[maybe_unused]] static int game_builder_clip_cursor(int) { return -1; }
[[maybe_unused]] static void hos_log(const char*, ...) {}
static int64_t now_ns = 100000000;   // (the host's clock: the UI's answer to a press is due for a while)
static int64_t hos_now_ns() { return now_ns; }
static void gm_cursor_off(HWND) {}
[[maybe_unused]] static void cursor_shape_now(HWND) {}   // (UI's cursor shape, set as a menu opens)

static bool shown = true;
static void gm_mouse_used() { shown = true; }
[[maybe_unused]] static void gm_mouse_moved(HWND) { gm_mouse_used(); }   // (the move's own rule: host/tests/display/cursor_play.c)
static int gm_cursor_shown() { return shown; }
static LONG mouse_dx, mouse_dy;
static unsigned queries, tracks, cancels;
static bool fail_tracking;
[[maybe_unused]] static HWND hwnd = (HWND)(uintptr_t)1;
[[maybe_unused]] static LONG ptr_x, ptr_y, ptr_w = 1280, ptr_h = 720, ptr_in = 1, ptr_pressed, ptr_wheel;
[[maybe_unused]] static int origin_x, origin_y, cursor_x = 100, cursor_y = 200, width = 1280, height = 720;
[[maybe_unused]] static bool focus = true, iconic = false;
[[maybe_unused]] static HWND foreground() { return focus ? hwnd : nullptr; }
static int key_down = -1;   // (the one key or button GetAsyncKeyState says is down, -1 none)
[[maybe_unused]] static short key(int vk) { queries++; return vk == key_down ? (short)0x8000 : 0; }
[[maybe_unused]] static BOOL client(HWND, RECT* r) { queries++; ui_only(); *r = {0, 0, width, height}; return TRUE; }
[[maybe_unused]] static BOOL cursor(POINT* p) { queries++; ui_only(); p->x = cursor_x, p->y = cursor_y; return TRUE; }
[[maybe_unused]] static BOOL to_client(HWND, POINT* p) { ui_only(); p->x -= origin_x, p->y -= origin_y; return TRUE; }
static BOOL to_screen(HWND, POINT* p) { ui_only(); p->x += origin_x, p->y += origin_y; return TRUE; }
static HWND set_capture(HWND w) { return w; }
[[maybe_unused]] static BOOL minimized(HWND) { ui_only(); return iconic; }
static bool window_has_capture;   // (GetCapture: the window only where a check says so)
[[maybe_unused]] static HWND capture() { return window_has_capture ? hwnd : nullptr; }
static unsigned releases;
[[maybe_unused]] static BOOL release_capture() { releases++; return TRUE; }
[[maybe_unused]] static bool covered = false;
[[maybe_unused]] static HWND under_cursor(POINT) { queries++; ui_only(); return covered ? nullptr : hwnd; }
struct Tracking { unsigned size, flags; HWND window; unsigned hover; };
static BOOL track(Tracking* t) { if(t->flags & 0x80000000u)cancels++;else tracks++;return !fail_tracking; }
static int map_points(HWND,HWND,POINT*,unsigned){return 0;}
static BOOL clip(const RECT*){return TRUE;}
static int show(BOOL){return 0;}
#define TRACKMOUSEEVENT Tracking
#ifndef TME_LEAVE
#define TME_LEAVE 2
#endif
#ifndef TME_CANCEL
#define TME_CANCEL 0x80000000u
#endif
#define TrackMouseEvent track
#define MapWindowPoints map_points
#define ClipCursor clip
#define ShowCursor show
#define GetForegroundWindow foreground
#define GetAsyncKeyState key
#define GetClientRect client
#define GetCursorPos cursor
#define ScreenToClient to_client
#define ClientToScreen to_screen
#define SetCapture set_capture
#define IsIconic minimized
#define GetCapture capture
#define ReleaseCapture release_capture
#define WindowFromPoint under_cursor
int setting_value(const char*, int otherwise) { return otherwise; }   // (the game's settings: defaults; mouse_capture asks mouse_camera)
#include "cut/dp_win.inc"
LRESULT move_event(HWND w, UINT msg, LPARAM lp = 0) { (void)lp; switch(msg) {
#include "cut/dp_move.inc"
} return 0; }
LRESULT wheel_event_at(HWND w, WPARAM wp, LPARAM lp) { (void)lp; switch((int)WM_MOUSEWHEEL) {
#include "cut/dp_wheel.inc"
} return 0; }
LRESULT wheel_event(HWND w, WPARAM wp) { return wheel_event_at(w, wp, MAKELPARAM(cursor_x, cursor_y)); }
LRESULT button_event(HWND w, UINT msg, WPARAM wp, LPARAM lp) { switch(msg) {
#include "cut/dp_buttons.inc"
} return 0; }
LRESULT left_event(HWND w, LPARAM lp) { switch((int)WM_LBUTTONDOWN) {
#include "cut/dp_left.inc"
} return 0; }
#undef GetForegroundWindow
#undef GetAsyncKeyState
#undef GetClientRect
#undef GetCursorPos
#undef ScreenToClient
#undef ClientToScreen
#undef SetCapture
#undef IsIconic
#undef GetCapture
#undef ReleaseCapture
#undef WindowFromPoint
#undef TRACKMOUSEEVENT
#undef TrackMouseEvent
#undef MapWindowPoints
#undef ClipCursor
#undef ShowCursor
}

namespace sdl {
int wheel_notes;void hos_vk_note_wheel(int d){wheel_notes+=d;}   // (host/rx_backend.c: the wheel in play, a press of a mod's action)
[[maybe_unused]] static HosPointer pointer = HOS_POINTER_INIT;
[[maybe_unused]] static int mouse_captured, ptr_in = 1, hos_posix_window[4] = {1, 0, 0, 0};
[[maybe_unused]] static uint32_t ptr_held;
// (the control bridge's pointer, display_sdl.c's bridge_ptr_*: off, so the window's pointer is read)
[[maybe_unused]] static volatile int bridge_ptr_on;
[[maybe_unused]] static volatile int32_t bridge_ptr_x, bridge_ptr_y;
[[maybe_unused]] static volatile uint32_t bridge_ptr_held;
static int menu_open=1, renderer;
[[maybe_unused]] static int focus_reported = 1;   // (display_sdl.c's: SDL has said the window has the focus; Fast-forward toggle)
[[maybe_unused]] static float ptr_ev_x, ptr_ev_y;   // (the point the window's events last gave: display_sdl.c's, for the wheel)
// (a game screen in front, display_sdl.c's: its state, the cursor's, the game thread's word)
[[maybe_unused]] static int gm_shown = 1, game_menu_open;
[[maybe_unused]] static uint32_t screen_down;
[[maybe_unused]] static volatile uint32_t screen_buttons;
[[maybe_unused]] static volatile int game_menu_asked = -1;
[[maybe_unused]] static volatile int game_screen_in_front;
[[maybe_unused]] static volatile int64_t game_menu_seen_ns;   // (an earlier head's: its time, not read)
static void mouse_capture(int on){mouse_captured=on;}
[[maybe_unused]] static void gm_mouse_used() {}   // (a click shows the cursor: host/tests/display/cursor_linux.c)
[[maybe_unused]] static int64_t now_ns = 100000000;
[[maybe_unused]] static int64_t hos_now_ns() { return now_ns; }
[[maybe_unused]] static LONG ptr_x, ptr_y, ptr_pressed, ptr_wheel;
[[maybe_unused]] static void* window = (void*)(uintptr_t)1;
[[maybe_unused]] static int ww = 1280, wh = 720, pw = 1280, ph = 720;
[[maybe_unused]] static float x = 100, y = 200;
[[maybe_unused]] static void hos_sdl_window_size(void*, int* w, int* h) { ui_only(); *w = ww, *h = wh; }
[[maybe_unused]] static void hos_sdl_pixel_size(void*, int* w, int* h) { ui_only(); *w = pw, *h = ph; }
[[maybe_unused]] static void hos_sdl_mouse_position(float* a, float* b) { ui_only(); *a = x, *b = y; }
static int esc_had_capture, captured_before_menu;
static int fullscreen_asked=-1, menu_asked=-1, restart_asked, close_asked;
#ifndef WM_APP
constexpr uint32_t WM_APP=0x8000;
#endif
#ifndef WM_CLOSE
constexpr uint32_t WM_CLOSE=0x0010;
#endif
int setting_value(const char*, int otherwise) { return otherwise; }   // (the game's settings: defaults; mouse_capture asks mouse_camera)
#include "cut/dp_sdl.inc"
static void request_menu(bool open, bool escape) {
    hos_posix_post_message(WM_APP+8,open,escape);
    const int request=__atomic_exchange_n(&menu_asked,-1,__ATOMIC_ACQ_REL);
    if (request>=0) menu_mouse(request);
}
void down(float x, float y, int button = 1) { HosSdlEvent e{};e.x=x;e.y=y;e.button=button; switch((int)HOS_SDL_EV_MOUSE_DOWN) {
#include "cut/dp_sdl_down.inc"
} pointer_update(0,0); }
void up(float x, float y, int button = 1) { HosSdlEvent e{};e.x=x;e.y=y;e.button=button; switch((int)HOS_SDL_EV_MOUSE_UP) {
#include "cut/dp_sdl_up.inc"
} }
void wheel_ev_with(HosSdlEvent e) { switch((int)HOS_SDL_EV_MOUSE_WHEEL) {
#include "cut/dp_sdl_wheel.inc"
} }
void wheel_ev(float notches) { HosSdlEvent e{};e.wheel=notches;wheel_ev_with(e); }
[[maybe_unused]] void wheel_ev_at(float notches, float x, float y) { HosSdlEvent e{};e.wheel=notches;e.x=x;e.y=y;e.at=1;wheel_ev_with(e); }
[[maybe_unused]] static volatile LONG mouse_dx, mouse_dy;   // (display_sdl.c's: the camera's motion, the motion case's)
[[maybe_unused]] static void gm_mouse_moved(float, float) {}
void motion(float x, float y, float dx, float dy) { HosSdlEvent e{};e.x=x;e.y=y;e.dx=dx;e.dy=dy; switch((int)HOS_SDL_EV_MOUSE_MOTION) {
#include "cut/dp_sdl_motion.inc"
} }
[[maybe_unused]] static void gm_focus_changed(int) {}
[[maybe_unused]] static void hos_background_focus_changed() {}
void focus_lost() { switch((int)HOS_SDL_EV_FOCUS_LOST) {
#include "cut/dp_sdl_focus.inc"
} }
}

namespace vkui {   // (the renderer's side, gpu/vk/vk_ui.cpp: where a click is the UI's, handed to the host)
static MkwVkHost table{};
static const MkwVkHost* host = &table;
#include "cut/dp_tell_hits.inc"
}

namespace adapter {
static int version;
static struct { void* GetMouseState; } f;
[[maybe_unused]] static uint32_t floats(float* x, float* y) { *x = 101.75f, *y = -0.25f; return 1; }
[[maybe_unused]] static uint32_t integers(int* x, int* y) { *x = 101, *y = -1; return 1; }
#define CALL(type, name) ((type)f.name)
#include "cut/dp_sdl_adapter.inc"
#undef CALL
}

int main() {
    float x, y;
    adapter::version = 3; adapter::f.GetMouseState = (void*)adapter::floats;
    adapter::hos_sdl_mouse_position(&x, &y); CHECK(x == 101.75f && y == -0.25f);
    adapter::version = 2; adapter::f.GetMouseState = (void*)adapter::integers;
    adapter::hos_sdl_mouse_position(&x, &y); CHECK(x == 101 && y == -1);
    // No foreign-thread SDL calls, including the Vulkan window-size callback.
    sdl::pointer_update(HOS_MOUSE_LEFT, 60);
    MkwVkPointer out{};
    std::thread first([&] {
        CHECK(sdl::hos_mouse_pointer(&out));
        CHECK(out.x == 100 && out.y == 200 && out.width == 1280 && out.height == 720);
        CHECK(out.pressed == HOS_MOUSE_LEFT && out.wheel == 0);
        int w, h; sdl::drawable_size(sdl::window, &w, &h); CHECK(w == 1280 && h == 720);
    });
    first.join();
    sdl::pointer_update(HOS_MOUSE_RIGHT, 60);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed == HOS_MOUSE_RIGHT && out.wheel == 1);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed == 0 && out.wheel == 0);
    // Fractional SDL3 coordinates: scale before quantizing, including just outside the top/left.
    for (int dpi : {96, 120, 144, 192}) {
        sdl::pw = 1280 * dpi / 96, sdl::ph = 720 * dpi / 96;
        sdl::x = 101.75f, sdl::y = 203.75f;
        sdl::pointer_update(0, 0);
        CHECK(sdl::hos_mouse_pointer(&out));
        CHECK(out.x == (int)std::floor(101.75 * dpi / 96) && out.y == (int)std::floor(203.75 * dpi / 96));
    }
    sdl::x = -0.25f, sdl::y = -0.25f;
    sdl::pointer_update(0, 0); CHECK(sdl::hos_mouse_pointer(&out) && out.x == -1 && out.y == -1);
    sdl::x = NAN; sdl::pointer_update(HOS_MOUSE_LEFT, 120); CHECK(!sdl::hos_mouse_pointer(&out));
    sdl::x = 0; sdl::wh = 0; sdl::pointer_update(0, 0); CHECK(!sdl::hos_mouse_pointer(&out));
    sdl::wh = 720; sdl::pointer_update(0, 0); CHECK(sdl::hos_mouse_pointer(&out) && !out.pressed && !out.wheel);
    // A stationary screen cursor must follow the new client origin and dimensions.
    win::pointer_update(win::hwnd, HOS_MOUSE_LEFT, -60);
    CHECK(win::hos_mouse_pointer(&out) && out.x == 100 && out.y == 200);
    win::origin_x = 50, win::origin_y = 80, win::width = 1720, win::height = 720;
    win::pointer_update(win::hwnd, HOS_MOUSE_RIGHT, -60);
    CHECK(win::hos_mouse_pointer(&out) && out.x == 50 && out.y == 120 && out.width == 1720);
    CHECK(out.pressed == HOS_MOUSE_RIGHT && out.wheel == -1);
    win::focus = false; win::pointer_update(win::hwnd, HOS_MOUSE_LEFT, 120); CHECK(!win::hos_mouse_pointer(&out));
    win::focus = true; win::pointer_update(win::hwnd, 0, 0); CHECK(win::hos_mouse_pointer(&out) && !out.pressed && !out.wheel);
    win::mouse_capture(win::hwnd, 1); win::pointer_update(win::hwnd, HOS_MOUSE_LEFT, 60); CHECK(!win::hos_mouse_pointer(&out));
    win::mouse_capture(win::hwnd, 0); win::pointer_update(win::hwnd, 0, 60); CHECK(win::hos_mouse_pointer(&out) && !out.pressed && !out.wheel);
    win::iconic = true; win::pointer_update(win::hwnd, 0, 120); CHECK(!win::hos_mouse_pointer(&out));
    win::iconic = false; win::pointer_update(win::hwnd, 0, 0); CHECK(win::hos_mouse_pointer(&out) && !out.wheel);
    win::covered = true; win::pointer_update(win::hwnd, HOS_MOUSE_LEFT, 120); CHECK(!win::hos_mouse_pointer(&out));
    win::covered = false; win::pointer_update(win::hwnd, 0, 0); CHECK(win::hos_mouse_pointer(&out) && !out.pressed && !out.wheel);
    // Tracking is armed once, rearmed on leave, retried after failure, and cancelled on capture.
    win::move_event(win::hwnd, WM_MOUSEMOVE);win::move_event(win::hwnd, WM_MOUSEMOVE);
    CHECK(win::tracks==1);
    win::move_event(win::hwnd, WM_MOUSELEAVE);win::move_event(win::hwnd, WM_MOUSEMOVE);CHECK(win::tracks==2);
    win::mouse_capture(win::hwnd,1);CHECK(win::cancels==1);
    const auto before=win::queries;
    for(int i=0;i<100;i++){win::move_event(win::hwnd,WM_MOUSEMOVE);win::pointer_update(win::hwnd,0,0);}
    CHECK(win::queries==before && win::tracks==2 && !win::hos_mouse_pointer(&out));
    win::mouse_capture(win::hwnd,0);CHECK(win::hos_mouse_pointer(&out) && !out.pressed && !out.wheel);
    win::fail_tracking=true;win::move_event(win::hwnd,WM_MOUSEMOVE);CHECK(!win::pointer_tracking);
    win::fail_tracking=false;win::move_event(win::hwnd,WM_MOUSEMOVE);CHECK(win::pointer_tracking);
    // Windows button messages retain their signed client coordinates and event geometry too.
    hos_pointer_reset(&win::pointer);win::origin_x=win::origin_y=0;win::width=1280;win::height=720;
    win::menu_press(win::hwnd, MAKELPARAM(21,32), HOS_MOUSE_LEFT);
    win::cursor_x=900;win::cursor_y=600;win::width=1720;win::pointer_update(win::hwnd,0,0);
    CHECK(win::hos_mouse_pointer(&out) && out.x==21 && out.y==32 && out.width==1280 && out.pressed==HOS_MOUSE_LEFT);
    CHECK(win::hos_mouse_pointer(&out) && out.x==900 && out.width==1720 && !out.pressed);
    // The window moved or resized under a still cursor (fullscreen on or off) changes its place in the window, not `moves`.
    win::pointer_update(win::hwnd,0,0);CHECK(win::hos_mouse_pointer(&out));
    const uint32_t moves=out.moves;const int was_x=out.x;
    win::origin_x=-50;win::origin_y=-30;win::width=1920;win::pointer_update(win::hwnd,0,0);
    CHECK(win::hos_mouse_pointer(&out) && moves && out.x==was_x+50 && out.moves==moves);
    win::width=640;win::pointer_update(win::hwnd,0,0);   // (no longer over the cursor: not active, its count still told)
    CHECK(!win::hos_mouse_pointer(&out) && out.moves==moves);
    win::width=1920;win::pointer_update(win::hwnd,0,0);CHECK(win::hos_mouse_pointer(&out) && out.moves==moves);
    win::cursor_x+=1;win::pointer_update(win::hwnd,0,0);CHECK(win::hos_mouse_pointer(&out) && out.moves==moves+1);
    win::cursor_x-=1;win::origin_x=win::origin_y=0;win::width=1720;win::pointer_update(win::hwnd,0,0);
    // The game thread consumes its own coherent latch, without a window query or stealing Insert input.
    win::menu_open=0;win::game_menu_open=1;win::width=1280;
    win::game_menu_press(MAKELPARAM(41,52),HOS_MOUSE_RIGHT);
    win::width=1720;win::pointer_update(win::hwnd,0,60);win::pointer_update(win::hwnd,0,60);
    MkwVkPointer insert{};insert.width=640;insert.height=480;insert.pressed=HOS_MOUSE_LEFT;insert.wheel=120;
    hos_pointer_publish(&win::pointer,insert,1);
    int gx,gy,gw,gh,wheel;uint32_t pressed;
    std::thread game([&] {
        CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1);
        CHECK(gx==41 && gy==52 && gw==1280 && gh==720 && pressed==HOS_MOUSE_RIGHT && wheel==1);
    });game.join();
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.wheel==1);
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1 && gx==900 && gw==1720 && !pressed && !wheel);
    win::shown=false;win::pointer_update(win::hwnd,HOS_MOUSE_LEFT,120);
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==2 && !pressed && wheel==1);
    win::menu_open=1;win::pointer_update(win::hwnd,HOS_MOUSE_RIGHT,120);
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !pressed && !wheel);
    win::menu_open=0;win::game_menu_press(MAKELPARAM(10,20),HOS_MOUSE_LEFT);
    win::focus=false;win::pointer_update(win::hwnd,0,0);
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !pressed && !wheel);
    win::focus=true;
    hos_pointer_reset(&win::pointer);win::width=1280;win::height=720;
    win::pointer_publish_at(win::hwnd,POINT{50,60},HOS_MOUSE_LEFT,0);   // (a click with no menu open: not the renderer's)
    CHECK(win::hos_mouse_pointer(&out) && !out.pressed);
    win::menu_open=1;win::game_menu_open=0;
    // Real wheel-message routing and menu transitions preserve priority and discard stale input.
    win::pointer_update(win::hwnd,0,0);win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1);
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !wheel);
    win::menus_mouse(win::hwnd,0,1);win::wheel_event(win::hwnd,MAKEWPARAM(0,60));
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1 && !wheel);
    win::wheel_event(win::hwnd,MAKEWPARAM(0,60));
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1 && wheel==1);
    CHECK(win::hos_mouse_pointer(&out) && !out.wheel);
    win::game_menu_press(MAKELPARAM(30,40),HOS_MOUSE_LEFT);
    CHECK(win::game_menu_mouse == 1);
    toggle_clears = 0;
    win::menus_mouse(win::hwnd,1,1);
    CHECK(win::game_menu_mouse == 0);   // the Insert menu over it: the mouse is that one's
    CHECK(toggle_clears == 1);   // Insert opens over a game menu too, with no HID poll needed
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !pressed);
    win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1);
    CHECK(win::wheel_notes==0);   // (over the UI: the menu's wheel, no key's)
    win::menus_mouse(win::hwnd,0,0);win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(win::play_wheel==120 && win::wheel_notes==0);   // (the item carousel reads it: its notch alone, no action's)
    win::play_wheel_ns=-1000000000;win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(win::play_wheel==120 && win::wheel_notes==120);   // (in play, no screen reading it: a mod's action's)
    win::menus_mouse(win::hwnd,0,1);win::game_menu_press(MAKELPARAM(10,20),HOS_MOUSE_LEFT);
    win::mouse_capture(win::hwnd,1);
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !pressed && !wheel);
    win::mouse_capture(win::hwnd,0);win::menus_mouse(win::hwnd,1,0);

    // Escape can release capture without opening the menu. A later F1 must not restore it.
    win::menu_mouse(win::hwnd,0,0);
    win::esc_had_capture=1;
    win::menu_mouse(win::hwnd,1,0);
    win::menu_mouse(win::hwnd,0,0);
    CHECK(!win::mouse_captured);
    // The opt-in Escape shortcut restores the capture released by that key.
    win::esc_had_capture=1;
    win::menu_mouse(win::hwnd,1,1);
    CHECK(!win::mouse_captured);
    win::menu_mouse(win::hwnd,0,0);
    CHECK(win::mouse_captured);
    // F1 also restores ordinary capture when it was active on entry.
    win::menu_mouse(win::hwnd,1,0);
    CHECK(!win::mouse_captured);
    win::menu_mouse(win::hwnd,0,0);
    CHECK(win::mouse_captured);

    // #3226: the side buttons (Mouse 4, Mouse 5) are the Insert menu's buttons X1 and X2, pressed and held, as the other
    // buttons, so a Keybind can take them; with only a game menu open, or none, they stay their controls' (nn_hid.c)
    hos_pointer_reset(&win::pointer);win::origin_x=win::origin_y=0;win::width=1280;win::height=720;win::covered=false;
    win::menu_open=1;win::game_menu_open=0;win::mouse_captured=0;
    win::button_event(win::hwnd,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON1),MAKELPARAM(21,32));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_X1 && out.x==21 && out.y==32);
    win::button_event(win::hwnd,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON2),MAKELPARAM(21,32));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_X2);
    for (int vk : {VK_XBUTTON1, VK_XBUTTON2}) {
        win::key_down=vk;win::pointer_update(win::hwnd,0,0);
        CHECK(win::hos_mouse_pointer(&out) && out.held==(vk==VK_XBUTTON1 ? HOS_MOUSE_X1 : HOS_MOUSE_X2) && !out.pressed);
    }
    win::key_down=-1;
    win::window_has_capture=true;win::releases=0;   // (the menu's press took the capture: an up lets it go, once no button is down)
    win::button_event(win::hwnd,WM_XBUTTONUP,MAKEWPARAM(MK_XBUTTON2,XBUTTON1),MAKELPARAM(21,32));
    win::button_event(win::hwnd,WM_XBUTTONUP,MAKEWPARAM(MK_XBUTTON1,XBUTTON2),MAKELPARAM(21,32));
    CHECK(win::releases==0);
    win::button_event(win::hwnd,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON1),MAKELPARAM(21,32));
    CHECK(win::releases==1);
    win::window_has_capture=false;
    CHECK(win::hos_mouse_pointer(&out) && !out.pressed && !out.held);
    win::menu_open=0;win::game_menu_open=1;hos_pointer_reset(&win::game_pointer);
    win::button_event(win::hwnd,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON1),MAKELPARAM(21,32));
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) || !pressed);
    win::game_menu_open=0;
    win::button_event(win::hwnd,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON2),MAKELPARAM(21,32));
    CHECK(!win::hos_mouse_pointer(&out) || !out.pressed);
    win::menu_open=1;
    // (Linux: SDL's buttons 4 and 5 are the side buttons)
    hos_pointer_reset(&sdl::pointer);sdl::ww=sdl::pw=1280;sdl::wh=sdl::ph=720;sdl::ptr_held=0;
    sdl::down(10,20,4);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_X1 && out.held==HOS_MOUSE_X1);
    sdl::ptr_held=0;sdl::down(10,20,5);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_X2);
    sdl::ptr_held=0;
    // A click keeps its event position even if SDL's current cursor and geometry advance before a take.
    hos_pointer_reset(&sdl::pointer);sdl::ww=1280;sdl::wh=720;sdl::pw=2560;sdl::ph=1440;
    sdl::x=900;sdl::y=600;sdl::down(101.75f,203.75f);
    sdl::pw=3440;sdl::ph=1440;sdl::pointer_update(0,0);
    int current_w,current_h;sdl::drawable_size(sdl::window,&current_w,&current_h);CHECK(current_w==3440);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    CHECK(out.x==203 && out.y==407 && out.width==2560 && out.height==1440);
    CHECK(sdl::hos_mouse_pointer(&out) && !out.pressed && out.width==3440 && out.x==2418 && out.y==1200);
    sdl::down(10,20);sdl::hos_posix_window[0]=0;sdl::pointer_update(0,0);
    CHECK(!sdl::hos_mouse_pointer(&out) && !out.pressed);sdl::hos_posix_window[0]=1;
    sdl::down(10,20);sdl::pointer_publish_at(30,40,HOS_MOUSE_RIGHT,60);sdl::pointer_update(0,60);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==(HOS_MOUSE_LEFT|HOS_MOUSE_RIGHT) && out.wheel==1);
    CHECK(out.x==26 && out.y==40 && out.width==3440);
    CHECK(sdl::hos_mouse_pointer(&out) && !out.pressed && !out.wheel && out.x==2418);
    sdl::request_menu(false,false);
    sdl::esc_had_capture=1;
    toggle_clears = 0;
    sdl::request_menu(true,false);
    sdl::request_menu(false,false);
    CHECK(toggle_clears == 1);   // open and close between HID polls still clears the latch
    CHECK(!sdl::mouse_captured);
    sdl::esc_had_capture=1;
    sdl::request_menu(true,true);
    CHECK(!sdl::mouse_captured);
    sdl::request_menu(false,false);
    CHECK(sdl::mouse_captured);
    sdl::request_menu(true,false);
    CHECK(!sdl::mouse_captured);
    sdl::request_menu(false,false);
    CHECK(sdl::mouse_captured);
    // A click or the wheel is the UI's alone where one of its windows is drawn: the renderer's tell_hits hands the host the
    // rectangles (MkwVkHost.ui_hits), and each event is tested at its own point as it comes, with no hover first (a move
    // onto a window and a click in one batch). With a game menu open, and in play while the mouse is free; elsewhere the
    // game menu's or the camera's; once the camera has the mouse, the camera's. The owner is chosen once, at the event,
    // and a press's release goes with it, latched: a tap between two reads is both edges.
    const float drawn[4] = {20, 30, 220, 130};   // (a window, in the picture's pixels: 1280 x 720 as the client area)
    MkwUiOutput told{};told.hits = drawn;told.nhits = 1;
    // (the window with the input's focus: its frame and the whole picture, Core::hits_now's)
    const float focus_rects[8] = {20, 30, 220, 130, -3.4e38f, -3.4e38f, 3.4e38f, 3.4e38f};
    MkwUiOutput focused{};focused.hits = focus_rects;focused.nhits = 2;
    vkui::table.version = 100;vkui::table.ui_hits = win::hos_display_ui_hits;
    TELL_HITS(told, 1280, 720, false);
    hos_pointer_reset(&win::pointer);hos_pointer_reset(&win::game_pointer);
    win::origin_x=win::origin_y=0;win::width=1280;win::height=720;win::covered=false;win::focus=true;win::shown=true;
    win::cursor_x=40;win::cursor_y=50;win::key_down=-1;win::window_has_capture=false;
    win::menu_open=0;win::game_menu_open=1;win::mouse_captured=0;
    win::left_event(win::hwnd,MAKELPARAM(40,50));
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));   // (let go before the renderer reads: a tap)
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.released==HOS_MOUSE_LEFT && out.x==40 && out.y==50);
    pressed=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!pressed);   // (never both)
    win::button_event(win::hwnd,WM_RBUTTONDOWN,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_RIGHT && !out.released);
    win::button_event(win::hwnd,WM_RBUTTONUP,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.released==HOS_MOUSE_RIGHT);
    pressed=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!pressed);
    // An uncovered point still belongs to the native menu.
    win::button_event(win::hwnd,WM_RBUTTONDOWN,0,MAKELPARAM(400,300));
    win::button_event(win::hwnd,WM_RBUTTONUP,0,MAKELPARAM(400,300));
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1 && pressed==HOS_MOUSE_RIGHT);
    CHECK(!win::hos_mouse_pointer(&out) || (!out.pressed && !out.released));
    CHECK(win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel)==1 && !pressed);
    win::menu_open = 1;
    win::button_event(win::hwnd,WM_RBUTTONDOWN,0,MAKELPARAM(40,50));
    win::button_event(win::hwnd,WM_RBUTTONUP,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_RIGHT && out.released==HOS_MOUSE_RIGHT);
    CHECK(!win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel) && !pressed);
    win::menu_open = 0;
    win::wheel_event(win::hwnd,MAKEWPARAM(0,120));   // (at the cursor's point, over the window)
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1);
    wheel=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!wheel);
    // (a wheel message queued over the window, the cursor moved on to the game since: the message's point, the UI's)
    win::cursor_x=400;win::cursor_y=300;
    win::wheel_event_at(win::hwnd,MAKEWPARAM(0,120),MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1);
    wheel=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!wheel);
    // (a move published before the read: the notch keeps the point it turned at, where the UI scrolls; the next read the
    //  pointer's own)
    win::wheel_event_at(win::hwnd,MAKEWPARAM(0,120),MAKELPARAM(40,50));win::pointer_update(win::hwnd,0,0);
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1 && WHEEL_X(out)==40 && WHEEL_Y(out)==50);
    CHECK(out.x==400 && out.y==300);   // (and the pointer the live one, for the game menu's hover and drag)
    win::pointer_update(win::hwnd,0,0);CHECK(win::hos_mouse_pointer(&out) && !out.wheel && out.x==400 && out.y==300);
    // (a press and a notch in one read: the press at its point, the wheel at its own)
    win::wheel_event_at(win::hwnd,MAKEWPARAM(0,120),MAKELPARAM(40,50));
    win::menu_open=1;win::left_event(win::hwnd,MAKELPARAM(60,70));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(60,70));win::menu_open=0;
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.x==60 && out.y==70);
    CHECK(out.wheel==1 && WHEEL_X(out)==40 && WHEEL_Y(out)==50);
    win::cursor_x=40;win::cursor_y=50;   // (and the other way: turned over the game, the cursor on the window now)
    win::wheel_event_at(win::hwnd,MAKEWPARAM(0,120),MAKELPARAM(400,300));
    CHECK(!win::hos_mouse_pointer(&out) || !out.wheel);
    wheel=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(wheel==1);
    win::cursor_x=400;win::cursor_y=300;   // (off the window: the game menu's click, wheel and release, as before)
    win::left_event(win::hwnd,MAKELPARAM(400,300));
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));
    CHECK(!win::hos_mouse_pointer(&out) || (!out.pressed && !out.released));
    pressed=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(pressed==HOS_MOUSE_LEFT);
    win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(!win::hos_mouse_pointer(&out) || !out.wheel);
    wheel=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(wheel==1);
    // (the owner chosen once: the UI's press goes on to its mailbox even if the window is gone from the next frame
    //  before it is published, and its release follows it)
    const MkwUiOutput none{};   // (the next frame draws no window: what the renderer hands over then, through tell_hits)
    TELL_HITS(none, 1280, 720, false);
    win::menu_press(win::hwnd,MAKELPARAM(40,50),HOS_MOUSE_LEFT);
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    pressed=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!pressed);
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.released==HOS_MOUSE_LEFT);
    TELL_HITS(told, 1280, 720, false);
    win::game_menu_open=0;win::play_wheel=0;win::play_wheel_ns=0;   // (in play, the mouse free)
    win::cursor_x=40;win::cursor_y=50;
    win::left_event(win::hwnd,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && !win::mouse_captured);
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));
    win::wheel_event(win::hwnd,MAKEWPARAM(0,120));
    CHECK(win::hos_mouse_pointer(&out) && out.wheel==1 && win::play_wheel==0);
    win::button_event(win::hwnd,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON1),MAKELPARAM(40,50));   // (the side buttons: their controls')
    CHECK(!win::hos_mouse_pointer(&out) || !out.pressed);
    TELL_HITS(told, 1280, 720, true);TELL_HITS(told, 1280, 720, false);   // (the UI answered the click on its window)
    win::left_event(win::hwnd,MAKELPARAM(400,300));   // (off any window: the camera takes the mouse)
    CHECK(win::mouse_captured);
    win::left_event(win::hwnd,MAKELPARAM(40,50));   // (the camera has it: a click is its, whatever is under the hidden cursor)
    CHECK(!win::hos_mouse_pointer(&out) || !out.pressed);
    // (every rectangle the UI gives is kept, however many windows are open: the 70th, a dropdown's list, takes its click)
    win::mouse_capture(win::hwnd,0);win::game_menu_open=1;
    static float many[70][4];
    for (int i = 0; i < 69; i++) many[i][0] = 1200, many[i][1] = (float)i, many[i][2] = 1201, many[i][3] = (float)i + 1;
    many[69][0] = 600, many[69][1] = 400, many[69][2] = 700, many[69][3] = 500;
    MkwUiOutput crowd{};crowd.hits = &many[0][0];crowd.nhits = 70;
    TELL_HITS(crowd, 1280, 720, false);
    win::left_event(win::hwnd,MAKELPARAM(650,450));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    pressed=0;win::hos_mouse_game_pointer(&gx,&gy,&gw,&gh,&pressed,&wheel);CHECK(!pressed);
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(650,450));win::game_menu_open=0;
    // (L13: a click on a window, read (the renderer tells it waiting), then one on the scene before the UI answered it:
    //  the UI's still, never the camera's; once it answered, the camera's; and a UI that does not answer in a while
    //  leaves the clicks as they were)
    TELL_HITS(told, 1280, 720, false);
    win::left_event(win::hwnd,MAKELPARAM(40,50));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    TELL_HITS(told, 1280, 720, true);
    win::left_event(win::hwnd,MAKELPARAM(400,300));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));
    CHECK(!win::mouse_captured && win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.x==400);
    // (the answer that gives the window the focus, its whole-picture rectangle told with it in one step: the next click
    //  on the scene is the UI's by that rectangle, nothing waiting; once the focus went, the camera's)
    TELL_HITS(focused, 1280, 720, false);
    win::left_event(win::hwnd,MAKELPARAM(400,300));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));
    CHECK(!win::mouse_captured && win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.x==400);
    TELL_HITS(focused, 1280, 720, true);
    TELL_HITS(told, 1280, 720, false);   // (answered)
    win::left_event(win::hwnd,MAKELPARAM(400,300));CHECK(win::mouse_captured);
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));win::mouse_capture(win::hwnd,0);
    win::left_event(win::hwnd,MAKELPARAM(40,50));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));
    CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    TELL_HITS(told, 1280, 720, true);
    win::now_ns+=300000000;   // (no answer in 0.3 s: a stalled UI)
    win::left_event(win::hwnd,MAKELPARAM(400,300));CHECK(win::mouse_captured);
    win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));win::mouse_capture(win::hwnd,0);
    // (one click on the scene at one point of a transition where the host holds no lock of its own, each run from the
    //  same start: the read that marks a press waiting, and the answer that clears it bringing the focus's whole
    //  picture. Each is the UI's: a click never sees the press neither unread nor waiting, nor the answer without the
    //  rectangles it brings)
    int win_took = 0, win_clicks = 0;
    const auto win_scene = [&] {
        win_clicks++;
        win::left_event(win::hwnd,MAKELPARAM(400,300));
        win_took |= win::mouse_captured;
        win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(400,300));
        if (win::mouse_captured) win::mouse_capture(win::hwnd,0);
    };
    // (the start: the window's rectangle alone, nothing waiting, an empty mailbox, the mouse free; a click on the window,
    //  not read yet)
    const auto win_unread = [&] {
        // (told twice: the renderer tells the host only a change, and a run's read left it waiting)
        TELL_HITS(told, 1280, 720, true);TELL_HITS(told, 1280, 720, false);hos_pointer_reset(&win::pointer);win::mouse_capture(win::hwnd,0);
        win::left_event(win::hwnd,MAKELPARAM(40,50));win::button_event(win::hwnd,WM_LBUTTONUP,0,MAKELPARAM(40,50));
        win_took = win_clicks = 0;
    };
    // (... and read: one press waiting, the mailbox empty, the window's rectangle alone)
    const auto win_waiting = [&] {
        win_unread();win::hos_mouse_pointer(&out);TELL_HITS(told, 1280, 720, true);
        win_took = win_clicks = 0;
    };
    const auto win_one = [&](const char* what) {
        return [&, what](int k) {
            if (win_clicks != 1 || win_took) printf("FAIL: Windows, %s, gap %d: %d click(s), the camera %s\n", what, k, win_clicks, win_took ? "took it" : "did not");
            CHECK(win_clicks == 1 && !win_took);
        };
    };
    CHECK(fx_each_gap(win_unread, [&] { CHECK(win::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT); },
                      win_scene, win_one("the read")) >= 2);
    CHECK(fx_each_gap(win_waiting, [&] { TELL_HITS(focused, 1280, 720, false); }, win_scene, win_one("the answer")) >= 2);
    win::hos_mouse_pointer(&out);TELL_HITS(told, 1280, 720, false);hos_pointer_reset(&win::pointer);
    TELL_HITS(none, 1280, 720, false);win::menu_open=1;
    hos_pointer_reset(&sdl::pointer);sdl::ww=sdl::pw=1280;sdl::wh=sdl::ph=720;sdl::ptr_held=0;
    sdl::menu_open=0;sdl::renderer=1;sdl::mouse_captured=0;
    sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));
    sdl::down(40,50);sdl::up(40,50);   // (a tap over the window, both edges before a read)
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.released==HOS_MOUSE_LEFT && !sdl::mouse_captured);
    // (the wheel at the point the window's events had reached as it turned, not the cursor's now: SDL2's wheel event
    //  carries none)
    sdl::ptr_ev_x=40;sdl::ptr_ev_y=50;sdl::x=400;sdl::y=300;sdl::wheel_ev(1);
    CHECK(sdl::hos_mouse_pointer(&out) && out.wheel==1 && sdl::wheel_notes==0);
    sdl::ptr_ev_x=400;sdl::ptr_ev_y=300;sdl::x=40;sdl::y=50;sdl::wheel_ev(1);   // (turned off the window: not the UI's)
    CHECK((!sdl::hos_mouse_pointer(&out) || !out.wheel) && sdl::wheel_notes==120);   // (in play: a notch for a mod's action)
    // (a game menu open, the pointer off the UI: never a mod's action; SDL3's fractions of a notch add up to one)
    sdl::game_menu_open=1;sdl::wheel_ev(1);
    CHECK(sdl::wheel_notes==120);
    sdl::game_menu_open=0;for(int i=0;i<7;i++) sdl::wheel_ev(0.143f);
    CHECK(sdl::wheel_notes==240);
    // (a turn back drops the rest: 119.5 units up gives 119 and keeps a half, a whole notch down after it is -120)
    sdl::wheel_notes=0;sdl::wheel_ev(119.5f/120);
    CHECK(sdl::wheel_notes==119);
    sdl::wheel_ev(-1);
    CHECK(sdl::wheel_notes==119-120);
    // (an event with its own point (SDL3, SDL2 2.26+): that point, the events' one before it and the cursor's now
    //  elsewhere; and a move published before the read: the notch keeps it)
    sdl::x=400;sdl::y=300;sdl::wheel_ev_at(1,40,50);
    CHECK(sdl::ptr_ev_x==40 && sdl::ptr_ev_y==50);
    sdl::pointer_update(0,0);
    CHECK(sdl::hos_mouse_pointer(&out) && out.wheel==1 && WHEEL_X(out)==40 && WHEEL_Y(out)==50 && out.x==400 && out.y==300);
    // (L13: a click on a window, then one on the scene before the UI answered it (the frame with its new rectangles):
    //  the UI's still, never the camera's; once it answered, the camera's; and not for ever: a UI that does not answer
    //  leaves the clicks as they were)
    sdl::down(40,50);sdl::up(40,50);
    CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    sdl::down(400,300);sdl::up(400,300);
    CHECK(!sdl::mouse_captured && sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.x==400);
    sdl::hos_display_ui_hits(UI_HITS_ARGS(focus_rects,2,1280,720,0));   // (the answer bringing the focus' whole picture)
    sdl::down(400,300);sdl::up(400,300);
    CHECK(!sdl::mouse_captured && sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && out.x==400);
    sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));   // (answered: the focus gone)
    sdl::down(400,300);sdl::up(400,300);CHECK(sdl::mouse_captured);
    sdl::mouse_capture(0);sdl::ptr_held=0;
    sdl::down(40,50);sdl::up(40,50);CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
    sdl::now_ns+=300000000;   // (no answer in 0.3 s: a stalled UI)
    sdl::down(400,300);sdl::up(400,300);CHECK(sdl::mouse_captured);
    sdl::mouse_capture(0);sdl::ptr_held=0;sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));
    hos_pointer_reset(&sdl::pointer);
    // (the same two transitions on Linux, one click at one gap a run, each run from the same start)
    int sdl_took = 0, sdl_clicks = 0;
    const auto sdl_scene = [&] {
        sdl_clicks++;
        sdl::down(400,300);
        sdl_took |= sdl::mouse_captured;
        sdl::up(400,300);
        if (sdl::mouse_captured) sdl::mouse_capture(0);
        sdl::ptr_held = 0;
    };
    const auto sdl_unread = [&] {
        sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));hos_pointer_reset(&sdl::pointer);
        sdl::mouse_capture(0);sdl::ptr_held=0;
        sdl::down(40,50);sdl::up(40,50);
        sdl_took = sdl_clicks = 0;
    };
    const auto sdl_waiting = [&] { sdl_unread();sdl::hos_mouse_pointer(&out);sdl_took = sdl_clicks = 0; };
    const auto sdl_one = [&](const char* what) {
        return [&, what](int k) {
            if (sdl_clicks != 1 || sdl_took) printf("FAIL: Linux, %s, gap %d: %d click(s), the camera %s\n", what, k, sdl_clicks, sdl_took ? "took it" : "did not");
            CHECK(sdl_clicks == 1 && !sdl_took);
        };
    };
    CHECK(fx_each_gap(sdl_unread, [&] { CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT); },
                      sdl_scene, sdl_one("the read")) >= 2);
    CHECK(fx_each_gap(sdl_waiting, [&] { sdl::hos_display_ui_hits(UI_HITS_ARGS(focus_rects,2,1280,720,0)); },
                      sdl_scene, sdl_one("the answer")) >= 2);
    sdl::hos_mouse_pointer(&out);sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));hos_pointer_reset(&sdl::pointer);
    sdl::down(40,50,4);sdl::up(40,50,4);   // (a side button: its controls', and the camera takes the mouse, as before)
    CHECK(!sdl::hos_mouse_pointer(&out) || !out.pressed);
    CHECK(sdl::mouse_captured);
    sdl::mouse_capture(0);sdl::ptr_held=0;
    sdl::down(400,300);   // (off the window: the camera's)
    CHECK(sdl::mouse_captured);
    sdl::ptr_held=0;sdl::down(40,50);   // (the camera has it: the camera's)
    CHECK(!sdl::hos_mouse_pointer(&out) || !out.pressed);
    {   // (Linux's game screens (pause, items): no pointing of the game's, but a mouse the camera holds is let go as one
        //  opens, so a mod window there takes its clicks, and given back as the screens close; a click elsewhere on one
        //  is its control (hos_mouse_screen_buttons), never the camera's capture)
        uint32_t sdown = 99;
        sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));hos_pointer_reset(&sdl::pointer);
        sdl::menu_open=0;sdl::ptr_held=0;sdl::mouse_capture(1);   // (in play: the camera has the mouse)
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::hos_mouse_game_menu();sdl::game_menu_take();   // (the game's thread: a screen ran; the window's turn)
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown) && sdown==0 && sdl::gm_shown==0);
        sdl::hos_mouse_game_menu();sdl::game_menu_take();   // (each frame it runs: no change)
        CHECK(!sdl::mouse_captured);
        // (steady frames: nothing more told the window's thread, as before; and the flag only read: a value put in it
        //  stays, where a write each frame, as the time's exchange was, would replace it)
        sdl::hos_mouse_game_menu();sdl::hos_mouse_game_menu();
        CHECK(sdl::game_menu_asked == -1);
        sdl::game_screen_in_front = 7;sdl::hos_mouse_game_menu();
        CHECK(sdl::game_screen_in_front == 7 && sdl::game_menu_asked == -1);
        sdl::game_screen_in_front = 1;
        sdl::down(400,300);   // (the left button on the screen, away from the window: its control)
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT);
        CHECK(!sdl::hos_mouse_pointer(&out) || !out.pressed);   // (not the UI's)
        sdl::up(400,300);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::down(400,300,4);   // (a side button too)
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_X1);
        sdl::up(400,300,4);
        sdl::down(40,50);   // (on the mod window: the UI's click, no control)
        CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT && !sdl::mouse_captured);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT<<8);   // (told as the UI's: the input's)
        sdl::up(40,50);sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));   // (answered)
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::menu_mouse(1);   // (the Insert menu over the screen: the mouse its; no screen controls)
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown));
        sdl::menu_mouse(0);   // (closed with the screen still up: the mouse stays let go)
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown));
        sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();   // (the screens closed: the capture back)
        CHECK(sdl::mouse_captured && !sdl::hos_mouse_screen_buttons(&sdown));
        sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();   // (again: nothing)
        CHECK(sdl::mouse_captured);
        sdl::mouse_capture(0);   // (the mouse free as a screen opens: free after it too)
        sdl::hos_mouse_game_menu();sdl::game_menu_take();sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(!sdl::mouse_captured);
        sdl::mouse_capture(1);sdl::menu_mouse(1);   // (the Insert menu first, a screen under it, the screen gone first)
        sdl::hos_mouse_game_menu();sdl::game_menu_take();sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(!sdl::mouse_captured);
        sdl::menu_mouse(0);   // (the last to close gives the capture back)
        CHECK(sdl::mouse_captured);
        sdl::mouse_capture(1);sdl::hos_mouse_game_menu();sdl::game_menu_take();sdl::menu_mouse(1);   // (a screen, the Insert menu over it, the menu gone first)
        sdl::menu_mouse(0);CHECK(!sdl::mouse_captured);
        sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();CHECK(sdl::mouse_captured);
        // (a screen's opening told by the game while the window's thread waited, a press its first event: the screen
        //  open before the press is routed, so it is the screen's, not the camera's)
        sdl::hos_mouse_game_menu();sdl::down(400,300);
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT);
        sdl::up(400,300);sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();sdl::ptr_held=0;
        CHECK(sdl::mouse_captured);
        // (a press held from play as a screen opens, the right button for the ocarina's song sheet: the game's, named for
        //  the screen till its up)
        sdl::down(400,300,3);   // (the camera has the mouse: the camera's)
        sdl::hos_mouse_game_menu();sdl::game_menu_take();
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_RIGHT);
        sdl::up(400,300,3);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        // (the window losing the focus while a screen's press is held: dropped, its up may never come here; only a new
        //  down in this window names one again)
        sdl::down(400,300);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT);
        sdl::focus_lost();
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::hos_posix_window[0]=1;
        sdl::down(400,300);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT);
        sdl::up(400,300);sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(sdl::mouse_captured);
        // (the click that took the camera's capture, still held as a screen opens: nobody's control in play (nn_hid.c
        //  arms it out), so not the screen's either; a press made with the camera's mouse is, as above)
        sdl::mouse_capture(0);sdl::ptr_held=0;
        sdl::down(400,300);   // (the scene clicked: the camera takes the mouse)
        CHECK(sdl::mouse_captured);
        sdl::hos_mouse_game_menu();sdl::game_menu_take();
        CHECK(!sdl::mouse_captured && sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::up(400,300);sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(sdl::mouse_captured && !sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        // (a screen's press still held as the screens close: named on till its own up, so the input tells it from a
        //  later press of the same button)
        sdl::hos_mouse_game_menu();sdl::game_menu_take();
        sdl::down(400,300);
        sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(sdl::mouse_captured && !sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT);
        sdl::up(400,300);
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        // (let go on the screen and pressed again on the mod window before the screens close: that press is never named,
        //  on the screen or after it)
        sdl::hos_mouse_game_menu();sdl::game_menu_take();
        sdl::down(400,300);sdl::up(400,300);
        sdl::down(40,50);
        CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
        CHECK(sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT<<8);
        sdl::hos_mouse_game_menu_gone();sdl::game_menu_take();
        CHECK(sdl::mouse_captured && !sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT<<8);   // (the UI's on)
        sdl::up(40,50);sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));   // (answered)
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        // (a screen's opening told while the window's thread waited, a motion its first event: the free pointer's, not
        //  the camera's)
        sdl::mouse_dx=0;sdl::hos_mouse_game_menu();sdl::motion(410,310,25,0);
        CHECK(!sdl::mouse_captured && sdl::mouse_dx==0);
        // (the screens' closing told while the window's thread waited, a motion its first event: made with the pointer
        //  free, so not the camera's though the capture is back by then; the next one is)
        sdl::hos_mouse_game_menu_gone();sdl::motion(420,320,25,0);
        CHECK(sdl::mouse_captured && sdl::mouse_dx==0);
        sdl::motion(420,320,25,0);
        CHECK(sdl::mouse_dx==25);
        // (in play with the mouse free, no screen: the UI's press told the input too, till its up)
        sdl::mouse_capture(0);sdl::ptr_held=0;
        sdl::down(40,50);
        CHECK(sdl::hos_mouse_pointer(&out) && out.pressed==HOS_MOUSE_LEFT);
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown) && sdown==HOS_MOUSE_LEFT<<8);
        sdl::up(40,50);sdl::hos_display_ui_hits(UI_HITS_ARGS(drawn,1,1280,720,0));   // (answered)
        CHECK(!sdl::hos_mouse_screen_buttons(&sdown) && sdown==0);
        sdl::mouse_capture(1);
        hos_pointer_reset(&sdl::pointer);
    }
    sdl::mouse_capture(0);sdl::hos_display_ui_hits(UI_HITS_ARGS(nullptr,0,1280,720,0));sdl::menu_open=1;sdl::ptr_held=0;
    // Concurrent resize/scale samples are never torn. All button edges and wheel steps are drained once.
    HosPointer state = HOS_POINTER_INIT;
    std::atomic<bool> done{false}; std::atomic<int> reads{0};
    std::thread reader([&] {
        MkwVkPointer p{};
        do {
            if (hos_pointer_take(&state, &p)) {
                CHECK(p.y == p.x * 2 && p.width == p.x * 3 && p.height == p.x * 4);
                ++reads;
            }
        } while (!done.load(std::memory_order_acquire));
    });
    for (int i = 1; i <= 100000; ++i) {
        MkwVkPointer p{}; p.x = i, p.y = i * 2, p.width = i * 3, p.height = i * 4;
        hos_pointer_publish(&state, p, 1);
    }
    done.store(true, std::memory_order_release); reader.join(); CHECK(reads > 0);
    MkwVkPointer p{}; p.width = 3440, p.height = 1440, p.pressed = HOS_MOUSE_LEFT, p.wheel = 60;
    hos_pointer_publish(&state, p, 1); p.pressed = HOS_MOUSE_RIGHT; hos_pointer_publish(&state, p, 1);
    CHECK(hos_pointer_take(&state, &out) && out.pressed == (HOS_MOUSE_LEFT | HOS_MOUSE_RIGHT) && out.wheel == 1);
    CHECK(hos_pointer_take(&state, &out) && !out.pressed && !out.wheel);
    hos_pointer_publish(&state, p, 1); hos_pointer_reset(&state);
    int w, h; hos_pointer_size(&state, &w, &h); CHECK(w == 3440 && h == 1440);
    CHECK(!hos_pointer_take(&state, &out) && !out.pressed && !out.wheel && !out.held);
    std::puts("PASS: coherent host pointer samples, main-thread SDL, stationary resize, fractional DPI, captured hot path and event click lifetime");
}
