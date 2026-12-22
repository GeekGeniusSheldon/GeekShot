/* (linux) The game's window on SDL (host/hos_sdl.c: SDL3, Wayland when there is one, else X11; or SDL2): what
   host/display.c is on Windows. The window lives on the process's main thread, as SDL wants it (hos_main.c runs the
   game on a thread of its own on Linux); the Vulkan back end makes its surface through SDL (gpu/vk/vk_api.h
   MkwVkWindow), on a thread of its own so the window keeps answering while the shaders are prepared.

   The keyboard's state goes to hos_posix_keys (GetAsyncKeyState, for nn_hid.c and the Insert menu), each key pressed to
   the renderer's single presses (hos_vk_note_key_press, as host/display.c's WM_KEYDOWN), the window's focus and the
   screen's size to hos_posix_window (GetForegroundWindow, GetSystemMetrics).
   HOS_HEADLESS=1: no window. HOS_WINDOW_SIZE=<w>x<h>: its size (default 1280x720). F11: fullscreen (HOS_FULLSCREEN=1 to
   start so). Mouse: a click in the window captures it (relative motion, for nn_hid.c), Esc or leaving releases it.
   While the Insert menu is open the mouse is free (the cursor shown, for the menu's clicks: hos_mouse_pointer) and
   the game gets none of it; the capture it had comes back when the menu closes. */
#include "../hos.h"
void hos_input_clear_toggles(void);
void hos_fast_forward_key_down(int vk), hos_fast_forward_focus_lost(void);   /* (Fast-forward toggle, host/nn_hid.c) */
void hos_gyro_aim_focus_lost(void);   /* (host/gyro_aim.c: a sample gathered before it is stale on focus regained) */
#include "../hos_sdl.h"
#if defined(__APPLE__)
#include "darwin_vulkan.h"
#endif

/* (the window's app id: an applications menu entry for the game names it as its StartupWMClass) */
#define HOS_APP_ID "dev.magicbean.Longshot"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "../hos_paths.h"   /* (the game folder: its title and icon) */
#include "../../gpu/vk/vk_api.h"
#include "../../gpu/vk/ui_draw.h"   /* (MkwUiPopoutAsk: the pop-out windows UI asks for) */
#include "../display_pointer.h"
#include "../hos_video_order.h"   /* (the driver order a run asks for) */
#include "../launcher_startup.h"
#include "../fullscreen_monitor.h"
#include <math.h>
#include <limits.h>
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../../gpu/vk/compat/longshot_env.h"
#endif
#include "../game_settings.h"   /* the game's settings snapshot */

int rx_start(void *hwnd);
void rx_resize(int width, int height);
void rx_close_asked(void);
void hos_sdl_pads_pump(void);   /* host/pad_sdl.c: controllers, on this thread, as SDL's queue wants */
void hos_restart_ask(void);        /* (host/hos_close.c: the Insert menu's Restart now) */
void hos_window_closed_exit(void);
int hos_text_focus(void);           /* (host/rx_backend.c: the Insert menu's text fields, MkwVkHost.take_text) */
void hos_text_put(uint32_t c);
void hos_text_put_utf8(const char *s, int first_line);
void hos_vk_note_key_press(unsigned key);   /* (host/rx_backend.c: the renderer's single key presses) */
void hos_vk_note_bridge_key_press(unsigned key);   /* (the same, a press the control bridge sent: hos_display_push_key) */
void hos_vk_note_wheel(int delta);   /* (the wheel in play: a notch a press of the game's latch, for a mod's action) */

volatile LONG64 hos_present_count;   /* (nvn_native.c: the game's presents) */
__attribute__((visibility("default"))) volatile uint8_t hos_posix_keys[256];
__attribute__((visibility("default"))) volatile int hos_posix_window[5];   /* focused, screen width, screen height, fullscreen, a pop-out window focused */
/* (longshot) 1 while a key the control bridge pushed is held (keys_update, kBridgeHoldMs): a scripted run's key counts as
   the game's though its window has no focus (game_host.c hos_input_taken, through win32_posix.c hos_bridge_key_held) */
__attribute__((visibility("default"))) volatile int hos_posix_bridge_held;
/* (longshot) Pause in background (host/background_pause.c): SDL's focus events wake a held game; a minimised window is
   not asked for here (the window loses the keyboard's focus when it is minimised, on X11 and Wayland alike) */
#include "../background_pause.h"
int hos_window_minimized(void) { return 0; }

static volatile LONG mouse_dx, mouse_dy;
static LONG mouse_captured;

/* (nn_hid.c, the item carousel) captured at this moment, the motion left where it is */
int hos_mouse_captured_now(void) { return __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED); }

int hos_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = InterlockedExchange(&mouse_dx, 0);
    *dy = InterlockedExchange(&mouse_dy, 0);
    return hos_mouse_captured_now();
}

/* (nn_hid.c) the game's menus do not point with the mouse here (no clicks of their own, side buttons or others): a
   game screen's mouse buttons are its controls, hos_mouse_screen_buttons */
int hos_mouse_in_game_menu(void) { return 0; }

/* (nn_hid.c) one of the game's screens is in front with the mouse let go (game_menu_mouse), the Insert menu closed: the
   return. In `down`, the buttons pressed there and held that are the game's controls, from the window's own events: not
   one the UI took (a click on a mod window), nor the click that took the camera's capture. One held from play as the
   screen opened is named too, and each stays named after the screen till its own up, so the input tells that press from
   a later one of the same button (nn_hid.c mouse_carried). Above them, shifted by 8, the buttons whose press the UI
   took, from its down to its up, a screen in front or not: the system's button state the input reads (keys_update) is
   published apart and later, so it keeps those out till the window says they are let go. Bit 31 says the screen; the
   window's thread tells it */
static volatile uint32_t screen_buttons;
int hos_mouse_screen_buttons(uint32_t *down) {
    const uint32_t v = __atomic_load_n(&screen_buttons, __ATOMIC_ACQUIRE);
    *down = v & 0x1F1Fu;
    return (v >> 31) != 0;
}

/* (mouse_native.c) motion taken and not used, put back for the next taker (the player camera's) */
void hos_mouse_give_back(int32_t dx, int32_t dy) {
    InterlockedExchangeAdd(&mouse_dx, dx);
    InterlockedExchangeAdd(&mouse_dy, dy);
}

/* ---- the free mouse, for the Insert menu (gpu/vk/vk_api.h MkwVkPointer): set on the main thread, read on the renderer's ---- */
static HosPointer pointer = HOS_POINTER_INIT;
static int ptr_in;
static uint32_t ptr_held;
static float ptr_ev_x, ptr_ev_y;   /* (the pointer's point as the window's events last gave it, in their order: the wheel's,
                                      whose event carries none on SDL2; window-thread only) */
static int menu_open;   /* window-thread only */
/* (whether SDL has said the window has the focus: 0 until its first focus-gained event, unlike hos_posix_window[0],
   which starts at 1 for the gates that take the window as in front until told otherwise. Fast-forward toggle takes the
   control bridge's F3 only with it, so a press while the launcher has the window hidden at startup never counts;
   window-thread only) */
static int focus_reported;
static void *window;
/* SDL window operations run on the main thread. One game frame requests the reveal. */
static int launcher_window;
void hos_display_first_frame(void) {
    int hidden = 1;
    if (__atomic_load_n(&launcher_window, __ATOMIC_RELAXED) == hidden)
        __atomic_compare_exchange_n(&launcher_window, &hidden, 2, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

/* (longshot, tests) the control bridge's pointer (hos_display_pointer): while on, its point and buttons stand for the real
   mouse's in every sample, so a click lands where the test put it whatever the real cursor does; off again with its leave */
static volatile int bridge_ptr_on;
static volatile int32_t bridge_ptr_x, bridge_ptr_y;
static volatile uint32_t bridge_ptr_held;

/* (a variable with a value: a wrapper that exports a name and sets it to nothing is a placeholder, not evidence) */
static int hos_env_set(const char *name) {
    const char *v = getenv(name);
    return v && *v;
}

/* (longshot, MkwVkHost.ui_hits, version 100) where a click in the game's picture is the UI's: its windows open there and an
   open dropdown's options, as last drawn, in the pixels of a picture ui_hits_w x ui_hits_h. Each press and the wheel are
   tested at their own point, once, as they come, as on Windows (host/display.c). Not while the camera has the mouse. The
   presenting thread tells; the window's thread reads */
static SRWLOCK ui_hits_lock = SRWLOCK_INIT;
static float (*ui_hits_rect)[4];   /* every one the UI gave: grown to fit, never shrunk */
static uint32_t ui_hits_n, ui_hits_cap, ui_hits_w, ui_hits_h;
static uint32_t ui_held;   /* the buttons whose press was the UI's: their release is its too (window-thread only) */
static uint32_t capture_down;   /* the button whose press took the camera's capture, till its up: nobody's control
                                   (nn_hid.c arms it out), so never a game screen's either (window-thread only) */
static int ui_waiting;   /* the UI has not answered a press it read yet (ui_hits_lock: told with the rectangles that answer) */
static int64_t ui_press_ns;   /* when the last press was given to the UI (hos_now_ns; window-thread only) */
#define UI_ANSWER_NS 250000000LL   /* (a UI that has not answered in this long: a stalled one; clicks go on as before) */
void hos_display_ui_hits(const float *rects, uint32_t n, uint32_t width, uint32_t height, uint32_t waiting) {
    if (!rects) n = 0;
    AcquireSRWLockExclusive(&ui_hits_lock);   /* (the rectangles and the answer together: a click sees both or neither) */
    ui_waiting = waiting != 0;
    if (n > ui_hits_cap) {   /* (all of them, however many windows the mods have open: none dropped) */
        void *grown = realloc(ui_hits_rect, (size_t)n * sizeof *ui_hits_rect);
        if (grown) ui_hits_rect = (float (*)[4])grown, ui_hits_cap = n;
        else n = ui_hits_cap;
    }
    for (uint32_t i = 0; i < n; i++)
        for (int j = 0; j < 4; j++) ui_hits_rect[i][j] = rects[i * 4 + j];
    ui_hits_n = n, ui_hits_w = width, ui_hits_h = height;
    ReleaseSRWLockExclusive(&ui_hits_lock);
}
/* the renderer's read of the UI's pointer: a press it takes waits for the UI's answer, from the same step (a click
   between the read and the mark sees it unread or waiting, never neither) */
int hos_mouse_pointer(MkwVkPointer *out) {
    AcquireSRWLockExclusive(&ui_hits_lock);
    const int active = hos_pointer_take(&pointer, out);
    if (active && out->pressed) ui_waiting = 1;   /* (until the renderer says the UI answered it) */
    ReleaseSRWLockExclusive(&ui_hits_lock);
    return active;
}
/* the UI owns a press or the wheel at the window's point (x, y) (SDL's window coordinates): the Insert menu is open, or it is
   over one of its windows with the mouse free; `due`, when asked: a left click there that misses is still its, its answer
   to a press it was given to come (as on Windows, host/display.c's ui_hit). One snapshot of both */
static int ui_owns(float x, float y, int *due) {
    if (due) *due = 0;
    if (menu_open) return 1;
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return 0;
    int ww = 0, wh = 0, hit = 0;
    hos_sdl_window_size(window, &ww, &wh);
    if (ww <= 0 || wh <= 0) return 0;
    AcquireSRWLockShared(&ui_hits_lock);
    const float px = x * (float)ui_hits_w / (float)ww, py = y * (float)ui_hits_h / (float)wh;
    for (uint32_t i = 0; i < ui_hits_n && !hit; i++) {
        const float *r = ui_hits_rect[i];
        hit = px >= r[0] && px < r[2] && py >= r[1] && py < r[3];
    }
    if (due && !hit)
        *due = hos_now_ns() - ui_press_ns < UI_ANSWER_NS && (ui_waiting || hos_pointer_pending_press(&pointer));
    ReleaseSRWLockShared(&ui_hits_lock);
    return hit;
}

/* SDL's window/mouse queries belong on the main thread, never on the renderer's pointer callback. */
static void pointer_publish_with(float x, float y, uint32_t pressed, uint32_t released, int wheel) {
    int ww = 0, wh = 0, pw = 0, ph = 0;
    hos_sdl_window_size(window, &ww, &wh);
    hos_sdl_pixel_size(window, &pw, &ph);
    MkwVkPointer sample = {0};
    sample.width = pw, sample.height = ph;
    const double px = ww > 0 ? floor((double)x * pw / ww) : 0;
    const double py = wh > 0 ? floor((double)y * ph / wh) : 0;
    const int valid = ww > 0 && wh > 0 && isfinite(px) && isfinite(py) &&
                      px >= INT32_MIN && px <= INT32_MAX && py >= INT32_MIN && py <= INT32_MAX;
    if (valid) sample.x = (int32_t)px, sample.y = (int32_t)py;
    sample.held = ptr_held, sample.pressed = pressed, sample.released = released, sample.wheel = wheel;
    if (__atomic_load_n(&bridge_ptr_on, __ATOMIC_ACQUIRE)) {   /* (the bridge's point and buttons; the window's size still) */
        sample.x = __atomic_load_n(&bridge_ptr_x, __ATOMIC_RELAXED), sample.y = __atomic_load_n(&bridge_ptr_y, __ATOMIC_RELAXED);
        sample.held = __atomic_load_n(&bridge_ptr_held, __ATOMIC_RELAXED), sample.pressed = 0;
        hos_pointer_publish(&pointer, sample, pw > 0 && ph > 0 && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED));
        return;
    }
    hos_pointer_publish(&pointer, sample, valid && ptr_in && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) &&
                       hos_posix_window[0]);
}
static void pointer_publish_at(float x, float y, uint32_t pressed, int wheel) { pointer_publish_with(x, y, pressed, 0, wheel); }
static void pointer_update(uint32_t pressed, int wheel) {
    float x = 0, y = 0;
    hos_sdl_mouse_position(&x, &y);
    pointer_publish_at(x, y, pressed, wheel);
}
static uint32_t sdl_button_bit(int b) {   /* (SDL's 4 and 5 are the side buttons, Mouse 4 and 5: #3226) */
    return b == 1 ? HOS_MOUSE_LEFT : b == 3 ? HOS_MOUSE_RIGHT : b == 2 ? HOS_MOUSE_MIDDLE : b == 4 ? HOS_MOUSE_X1 : b == 5 ? HOS_MOUSE_X2 : 0;
}

/* ---- (longshot) the cursor over the window, as host/display.c's on Windows (gm_cursor_shown): shown until the pads or the keys
   are used (nn_hid.c: hos_player_input_ns), and again once the mouse is (moved, or a button pressed). Before, it was hidden
   only while the mouse was captured, so a player on a controller had it in the middle of the picture. It hides after the
   mouse has been still for the idle delay while the window has the focus, too, unless the Insert menu has the pointer (its
   clicks need it shown); coming back to the window starts that delay again. While it is hidden a move of up to 4 units
   (SDL's window units) does not bring it back, nor does the first move after the window changed size (SDL can report the
   cursor at rest at its new point in the window: F11). The Insert menu shows it, for its clicks; a move under it counts as
   the mouse used. Without the focus it is shown. The capture's relative mode hides it on its own. Window thread only ---- */
int64_t hos_player_input_ns(void);
static int gm_shown = 1, gm_rebase = 1, cursor_hidden, gm_focused;
static float gm_mx, gm_my;
static int64_t gm_mouse_ns;
/* (the idle delay: 2.5 s, as on Windows, where the timer asks every 250 ms) */
#define GM_IDLE_HIDE_NS 2500000000LL
static void gm_mouse_init(void) { hos_sdl_mouse_position(&gm_mx, &gm_my); gm_rebase = 0; }
static void gm_mouse_used(void) { gm_mouse_ns = hos_now_ns(), gm_shown = 1; }
static int gm_cursor_shown(void) {
    if (gm_shown && hos_player_input_ns() > gm_mouse_ns) gm_shown = 0;
    return gm_shown;
}
/* the idle delay, asked before the cursor is applied. Coming back in front starts it again, and shows a cursor only the
   delay had hidden (not one the pads or keys hid). The free cursor only: the capture's relative mode hides it, and its
   motion is the camera's */
static void gm_focus_changed(int focused) {
    if (focused && !gm_focused && hos_player_input_ns() <= gm_mouse_ns) gm_mouse_used();
    gm_focused = focused;
}
static void gm_idle_tick(void) {
    const int focused = hos_posix_window[0];
    gm_focus_changed(focused);
    if (focused && gm_shown && !menu_open && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) &&
        hos_now_ns() - gm_mouse_ns >= GM_IDLE_HIDE_NS) gm_shown = 0;
}
/* a move to (x, y): from the last point a move counted at, any other point while shown, more than 4 units away while hidden */
static void gm_mouse_moved(float x, float y) {
    if (gm_rebase) {
        gm_rebase = 0, gm_mx = x, gm_my = y;
        return;
    }
    const float slack = gm_cursor_shown() ? 0.0f : 4.0f;
    if (fabsf(x - gm_mx) <= slack && fabsf(y - gm_my) <= slack) return;
    gm_mx = x, gm_my = y;
    gm_mouse_used();
}
/* (longshot, MkwVkHost.cursor, version 88) the cursor's shape UI asks for over what is under the pointer (gpu/vk/ui_draw.h's
   MKW_UI_CURSOR_*): the presenting thread keeps it here when it changes, this thread sets it at its next turn; the arrow while
   the cursor is hidden or the mouse captured, the shape back with the cursor */
static volatile int cursor_wanted;
static int cursor_shape_set;
void hos_display_cursor(uint32_t shape) { __atomic_store_n(&cursor_wanted, (int)shape, __ATOMIC_RELEASE); }
static void cursor_apply(void) {
    gm_idle_tick();
    /* (MKW_UI_CURSOR_NONE, 9: hidden while UI asks, the pause map's own cursor shown in its place) */
    const int hide = (!menu_open && hos_posix_window[0] && !gm_cursor_shown()) ||
                     __atomic_load_n(&cursor_wanted, __ATOMIC_ACQUIRE) == 9;
    if (hide != cursor_hidden) cursor_hidden = hide, hos_sdl_cursor(!hide);
    const int shape = hide || __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) ?
                      0 : __atomic_load_n(&cursor_wanted, __ATOMIC_ACQUIRE);
    if (shape != cursor_shape_set) cursor_shape_set = shape, hos_sdl_cursor_shape(shape);
}

/* ---- keys: SDL's scancodes (USB HID usages) as Windows' virtual keys ---- */
static int scancode_vk(int sc) {   /* 0: none */
    if (sc >= 4 && sc <= 29) return 'A' + sc - 4;
    if (sc >= 30 && sc <= 38) return '1' + sc - 30;
    if (sc >= 58 && sc <= 69) return VK_F1 + sc - 58;
    if (sc >= 89 && sc <= 97) return VK_NUMPAD0 + 1 + sc - 89;
    switch (sc) {
    case 39: return '0';
    case 40: case 88: return VK_RETURN;   /* (and the keypad's Enter) */
    case 41: return VK_ESCAPE;
    case 42: return VK_BACK;
    case 43: return VK_TAB;
    case 44: return VK_SPACE;
    case 45: return VK_OEM_MINUS;
    case 46: return VK_OEM_PLUS;
    case 47: return VK_OEM_4;   /* ([, then ] \ ; ' ` , . / below, by the US layout's places) */
    case 48: return VK_OEM_6;
    case 49: return VK_OEM_5;
    case 51: return VK_OEM_1;
    case 52: return VK_OEM_7;
    case 53: return VK_OEM_3;
    case 54: return VK_OEM_COMMA;
    case 55: return VK_OEM_PERIOD;
    case 56: return VK_OEM_2;
    case 57: return VK_CAPITAL;
    case 72: return VK_PAUSE;
    case 73: return VK_INSERT;
    case 74: return VK_HOME;
    case 75: return VK_PRIOR;
    case 76: return VK_DELETE;
    case 77: return VK_END;
    case 78: return VK_NEXT;
    case 79: return VK_RIGHT;
    case 80: return VK_LEFT;
    case 81: return VK_DOWN;
    case 82: return VK_UP;
    case 84: return VK_DIVIDE;
    case 85: return VK_MULTIPLY;
    case 86: return VK_SUBTRACT;
    case 87: return VK_ADD;
    case 98: return VK_NUMPAD0;
    case 99: return VK_DECIMAL;
    case 224: return VK_LCONTROL;
    case 225: return VK_LSHIFT;
    case 226: return VK_LMENU;
    case 228: return VK_RCONTROL;
    case 229: return VK_RSHIFT;
    case 230: return VK_RMENU;
    default: return 0;
    }
}
/* The UI's keys (Esc, Enter, Tab, Backspace, Delete, the arrows) by the key the layout and the system's remaps make of the
   press (SDL's keycode: Caps Lock remapped to Esc, XKB's caps:escape, is Esc), every other key by its place (its
   scancode, as the game's controls and the saved bindings are) */
static int ui_key_vk(int keycode, int scancode) {
    switch (keycode) {
    case 0x1B: return VK_ESCAPE;
    case 0x0D: case 0x40000058: return VK_RETURN;   /* (SDLK_RETURN, SDLK_KP_ENTER) */
    case 0x09: return VK_TAB;
    case 0x08: return VK_BACK;
    case 0x7F: return VK_DELETE;
    case 0x4000004F: return VK_RIGHT;
    case 0x40000050: return VK_LEFT;
    case 0x40000051: return VK_DOWN;
    case 0x40000052: return VK_UP;
    default: break;
    }
    const int vk = scancode_vk(scancode);
    /* (a key whose place is a UI key but which the layout made something else: not that UI key) */
    switch (vk) {
    case VK_ESCAPE: case VK_RETURN: case VK_TAB: case VK_BACK: case VK_DELETE:
    case VK_RIGHT: case VK_LEFT: case VK_DOWN: case VK_UP:
        return keycode ? 0 : vk;
    default: return vk;
    }
}
/* (longshot) a key the control bridge pushed is held for kBridgeHoldMs from its press (hos_display_push_key): its down
   and up arrive in one batch, so SDL's state never shows it, and what reads held keys (a mod's action key, longshot/input,
   game_host.c hos_key_down) would never see it. Its press still goes to the renderer's queue as the bridge's (key_press).
   Held whether or not the window has the focus, as the bridge's presses count (a test's windowed run) */
enum { kBridgeHoldMs = 150 };
static volatile LONG bridge_until[256];   /* (GetTickCount() at the hold's end, 0 none; written on the bridge's thread) */
static void keys_update(void) {
    int n = 0;
    const uint8_t *k = hos_sdl_keys(&n);
    uint8_t v[256];
    memset(v, 0, sizeof v);
    if (k && hos_posix_window[0]) {
        for (int sc = 0; sc < n; sc++) {
            const int vk = k[sc] ? scancode_vk(sc) : 0;
            if (vk) v[vk] = 1;
        }
        v[VK_CONTROL] = v[VK_LCONTROL] || v[VK_RCONTROL];
        v[VK_SHIFT] = v[VK_LSHIFT] || v[VK_RSHIFT];
        v[VK_MENU] = v[VK_LMENU] || v[VK_RMENU];
        const uint32_t b = hos_sdl_mouse_buttons();
        v[VK_LBUTTON] = (b & 1) != 0, v[VK_MBUTTON] = (b & 2) != 0, v[VK_RBUTTON] = (b & 4) != 0;
        v[VK_XBUTTON1] = (b & 8) != 0, v[VK_XBUTTON2] = (b & 16) != 0;   /* (SDL's X1 and X2: Mouse 4 and 5) */
    }
    const DWORD now = GetTickCount();
    int bridge = 0;
    for (int i = 1; i < 256; i++) {
        LONG until = __atomic_load_n(&bridge_until[i], __ATOMIC_ACQUIRE);
        if (!until) continue;
        if ((LONG)(until - (LONG)now) > 0) v[i] = 1, bridge = 1;
        else __atomic_compare_exchange_n(&bridge_until[i], &until, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);   /* (unless pushed again) */
    }
    v[VK_CONTROL] |= v[VK_LCONTROL] || v[VK_RCONTROL];
    v[VK_SHIFT] |= v[VK_LSHIFT] || v[VK_RSHIFT];
    for (int i = 0; i < 256; i++) __atomic_store_n(&hos_posix_keys[i], v[i], __ATOMIC_RELAXED);
    __atomic_store_n(&hos_posix_bridge_held, bridge, __ATOMIC_RELEASE);
}
/* a key pressed, for the renderer's single presses (host/rx_backend.c hos_vk_note_key_press, MkwVkHost.take_key_press),
   as Windows' WM_KEYDOWN notes them (host/display.c): not a held key's repeats; Shift and Ctrl as VK_SHIFT and
   VK_CONTROL; nothing with Alt (Windows sends those as WM_SYSKEYDOWN: Alt+Enter is fullscreen, not Enter). A key the
   control bridge pushed (e->bridge, hos_display_push_key) is noted as the bridge's: the menu takes it unfocused too */
static void key_press(const HosSdlEvent *e) {
    int vk = ui_key_vk(e->key, e->scancode);
    if (e->repeat || (e->mod & 0x300) || vk == VK_LMENU || vk == VK_RMENU) return;
    if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT;
    if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
    if (vk && e->bridge) hos_log("input: the control bridge pressed key 0x%02x", vk);   /* (tests only: why a press went) */
    if (vk && e->bridge) hos_vk_note_bridge_key_press((unsigned)vk);
    else if (vk) hos_vk_note_key_press((unsigned)vk);
}

/* ---- (longshot) typed text, for the Insert menu's text field that has the keyboard (MkwVkHost.take_text): SDL's text input on
   only while one has it (hos_text_focus), so no input method opens over the game; its editing keys, repeats too; paste ---- */
static volatile int paste_asked;
void hos_display_paste(void) { __atomic_store_n(&paste_asked, 1, __ATOMIC_RELEASE); }   /* (the menu's Paste: on this thread) */
/* (longshot, UI's text fields: rx_backend.c's version 66) the input method's windows by the caret, and the clipboard written,
   both done on this thread at its next turn */
static volatile int text_area_asked, clipboard_asked;
void hos_display_text_area(void) { __atomic_store_n(&text_area_asked, 1, __ATOMIC_RELEASE); }
void hos_display_clipboard(void) { __atomic_store_n(&clipboard_asked, 1, __ATOMIC_RELEASE); }
int hos_text_area(float out[4]);
char *hos_clipboard_take(void);
void hos_text_compose(const char *utf8, int caret_chars);
static void paste_clipboard(void) {   /* (the clipboard's first line, as typed) */
    char *t = hos_sdl_clipboard();
    hos_text_put_utf8(t, 1);
    hos_sdl_free(t);
}
static void text_key(const HosSdlEvent *e) {
    int hos_keyboard_counts(int key);
    static const struct { int scancode, vk; } keys[] = {{80, VK_LEFT}, {79, VK_RIGHT}, {74, VK_HOME}, {77, VK_END}, {42, VK_BACK},
                                                       {76, VK_DELETE}, {40, VK_RETURN}, {88, VK_RETURN}, {41, VK_ESCAPE}};
    if ((e->key == 'v' && (e->mod & 0xC0)) || (e->scancode == 73 && (e->mod & 3))) {   /* (Ctrl+V, Shift+Insert) */
        if (!e->repeat && hos_keyboard_counts(0)) paste_clipboard();
        return;
    }
    if ((e->key == 'a' || e->key == 'c' || e->key == 'x') && (e->mod & 0xC0) && !(e->mod & 0x300)) {   /* (UI's select all, copy, cut) */
        if (!e->repeat) hos_text_put(HOS_TEXT_KEY | (uint32_t)(e->key - 'a' + 'A'));
        return;
    }
    const int vk = ui_key_vk(e->key, e->scancode);   /* (by the layout's key: a remapped Esc is Esc) */
    for (size_t i = 0; i < sizeof keys / sizeof keys[0] && !(e->mod & 0x300); i++)   /* (not with Alt: Alt+Enter is fullscreen) */
        if (vk == keys[i].vk) {
            hos_text_put(HOS_TEXT_KEY | (uint32_t)keys[i].vk);
            break;
        }
}

/* ---- the window ---- */
static volatile int renderer;   /* the renderer presents into the window */
int rx_start_failure_claim(void);   /* rx_backend.c: coordinate with every close path */
static HANDLE renderer_up;   /* (set once rx_start has returned, ready or not: hos_renderer_wait) */
static int fullscreen;
/* (longshot) the control bridge's key command (host/control.c, a test's keyboard): the key pressed then let go, on SDL's
   event queue as the keyboard's own, so it comes through the window's loop below; 0 with no window (HOS_HEADLESS) */
int hos_display_push_key(int scancode) {
    if (!__atomic_load_n(&window, __ATOMIC_ACQUIRE) || scancode <= 0 || scancode > 255) return 0;
    const int vk = scancode_vk(scancode);
    if (vk) {   /* (held a moment, for what reads held keys: keys_update) */
        LONG until = (LONG)(GetTickCount() + kBridgeHoldMs);
        __atomic_store_n(&bridge_until[vk], until ? until : 1, __ATOMIC_RELEASE);
    }
    return hos_sdl_push_key(scancode, 1) && hos_sdl_push_key(scancode, 0);
}
/* (longshot) the control bridge's pointer command (host/control.c, a test's mouse): action 0 moves it to x, y (the window's
   pixels, the swapchain's as a rule: MkwVkPointer), 1 presses button there (HOS_MOUSE_* bits), 2 lets it go, 3 gives the
   mouse back to the real one. Published at once, as the window's own samples are, whether or not the window has the focus
   (as the bridge's keys count); not while the game has the mouse captured. 0 with no window (HOS_HEADLESS) or no size yet */
int hos_display_pointer(int action, int x, int y, uint32_t button) {
    if (!__atomic_load_n(&window, __ATOMIC_ACQUIRE) || action < 0 || action > 3) return 0;
    if (action == 3) {
        __atomic_store_n(&bridge_ptr_on, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&bridge_ptr_held, 0, __ATOMIC_RELAXED);
        hos_pointer_reset(&pointer);   /* (the real mouse's next sample sets it again) */
        return 1;
    }
    MkwVkPointer sample = {0};
    hos_pointer_size(&pointer, &sample.width, &sample.height);
    if (sample.width <= 0 || sample.height <= 0) return 0;
    uint32_t held = __atomic_load_n(&bridge_ptr_held, __ATOMIC_RELAXED);
    button &= HOS_MOUSE_LEFT | HOS_MOUSE_RIGHT | HOS_MOUSE_MIDDLE | HOS_MOUSE_X1 | HOS_MOUSE_X2;
    if (action == 1) held |= button, sample.pressed = button;
    if (action == 2) held &= ~button;
    __atomic_store_n(&bridge_ptr_held, held, __ATOMIC_RELAXED);
    __atomic_store_n(&bridge_ptr_x, x, __ATOMIC_RELAXED);
    __atomic_store_n(&bridge_ptr_y, y, __ATOMIC_RELAXED);
    __atomic_store_n(&bridge_ptr_on, 1, __ATOMIC_RELEASE);
    sample.x = x, sample.y = y, sample.held = held;
    hos_pointer_publish(&pointer, sample, !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED));
    return 1;
}
static MkwVkMonitor window_monitors[HOS_MONITOR_MAX];
static uint32_t window_monitor_tokens[HOS_MONITOR_MAX];
static int window_monitor_count;
static void refresh_monitors(void) {
    window_monitor_count=hos_sdl_monitor_list(window,window_monitors,window_monitor_tokens,HOS_MONITOR_MAX);
    hos_monitor_publish(window_monitors,window_monitor_count,window!=NULL);
}
/* On Linux the SDL/main thread publishes the snapshot before starting the game's thread. */
void hos_monitor_prepare(void) {}

static int create_surface(void *w, void *instance, void *surface) { return hos_sdl_vulkan_surface(w, instance, surface); }
static void drawable_size(void *w, int *width, int *height) {
    (void)w;
    hos_pointer_size(&pointer, width, height);
}
/* (SDL's display calls belong on this thread: the loop asks every second, the renderer reads what it found) */
static volatile int refresh_now;
static int refresh_mhz(void *w) { (void)w; return __atomic_load_n(&refresh_now, __ATOMIC_RELAXED); }
/* (the desktop's size in pixels, read on this thread once the window is made: the Quality preset Auto (this PC)) */
static volatile int desktop_w, desktop_h;
static void desktop_size(void *w, int *width, int *height) {
    (void)w;
    *width = __atomic_load_n(&desktop_w, __ATOMIC_RELAXED), *height = __atomic_load_n(&desktop_h, __ATOMIC_RELAXED);
}
static MkwVkWindow vk_window = {MKWVK_WINDOW_VERSION, create_surface, drawable_size, NULL, refresh_mhz, desktop_size};

/* Esc let the captured mouse go just before it opened the Insert menu (Menu shortcut "Insert, F1 or Esc"):
   the capture that comes back when the menu closes. Spent by the next capture or menu */
static int esc_had_capture;
static void mouse_capture(int on) {
    if (on && HOS_SETTING(mouse_camera, 0) == 2) return;   /* (Mouse camera Off: the mouse plays no part) */
    if (on == __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&mouse_captured, on, __ATOMIC_RELAXED);
    InterlockedExchange(&mouse_dx, 0);
    InterlockedExchange(&mouse_dy, 0);
    if (on) esc_had_capture = 0;
    else if (gm_cursor_shown()) gm_mouse_ns = hos_now_ns();   /* (the free cursor's idle delay starts now, the pads' rule asked first) */
    hos_sdl_relative_mouse(window, on);
}
static void set_fullscreen(int on) {
    static int failed_logged;
    char wanted[512]; hos_monitor_wanted(wanted);
    int pick=hos_monitor_find(window_monitors,window_monitor_count,wanted);
    uint32_t token=pick>=0?window_monitor_tokens[pick]:UINT32_MAX;
    if (on==fullscreen && (!on || token==UINT32_MAX || token==hos_sdl_window_display(window))) return;
    if (!hos_sdl_fullscreen_target(window,on,token)) {
        if (!failed_logged) hos_log("display: fullscreen monitor request failed: %s",hos_sdl_error());
        failed_logged=1;
        return;
    }
    failed_logged=0;
    /* (what was asked is the state: SteamOS's Gamescope composites the game to the whole screen but never grants
       SDL's fullscreen flag, and a menu that read the flag back would "correct" the player's own Fullscreen off
       and save that, starting them windowed every time: issue #3498. hos_sdl_fullscreen_target already returned
       ok, so the request stands.) */
    fullscreen=on; hos_posix_window[3]=on;
    refresh_monitors();
    hos_log("display: %s", fullscreen ? "fullscreen (F11 for a window)" : "windowed");
}

static DWORD WINAPI renderer_main(void *p) {
    (void)p;
    const int ok = rx_start(&vk_window);
    if (!ok) {   /* (longshot) the game ends at once: behind a black window it played on with its sound until the player closed
                    it, and only then did the window after it say why. That window (the builder's: builder/crates/crash/src/facts.rs)
                    reads this line */
        if (!rx_start_failure_claim()) return 0;
        hos_log("display: the renderer did not start: the game ends, and the window after it says why");
        hos_log_flush();
        void hos_crash_clean_end(void);
        hos_crash_clean_end();
        ExitProcess(1);
    }
    renderer = ok;
    if (ok) {   /* (a size change while it started) */
        int w = 0, h = 0;
        hos_pointer_size(&pointer, &w, &h);
        if (w > 0 && h > 0) rx_resize(w, h);
    }
    SetEvent(renderer_up);
    return 0;
}

/* (longshot) host/display.c's: the game's first work for the GPU waits for the renderer (nvn_native.c), so nothing it submits while
   the shaders are prepared is lost. Without a window the renderer has started before this is asked: the game's thread waited
   for it (headless_renderer_start) */
void hos_renderer_wait(void) {
    if (env_on("HOS_NO_RENDERER_WAIT")) return;
    if (renderer_up) WaitForSingleObject(renderer_up, INFINITE);
}

static volatile int start_asked;
static volatile int fullscreen_asked = -1;   /* (the Insert menu's row, from the renderer's thread: applied on this one) */
static volatile int menu_asked = -1;         /* (the Insert menu opened or closed, likewise) */
static volatile int restart_asked;           /* (the Insert menu's Restart now: the window closes as by the player) */
static volatile int close_asked;             /* (the Insert menu's Quit: likewise, without the relaunch) */

/* PostMessageA to the window (host/posix/win32_posix.c): WM_APP + 7, the Insert menu's Fullscreen row, WM_APP + 8 the
   menu opened or closed, WM_APP + 9 its Restart now, WM_CLOSE its Quit
   (host/display.c's) */
__attribute__((visibility("default"))) void hos_posix_post_message(uint32_t msg, uintptr_t wp, intptr_t lp) {
    if (msg == WM_APP + 7) __atomic_store_n(&fullscreen_asked, wp ? 1 : 0, __ATOMIC_RELEASE);
    if (msg == WM_APP + 8) {
        /* Keep the opening reason in the same atomic as the requested state. */
        __atomic_store_n(&menu_asked, !wp ? 0 : 1 + (lp != 0), __ATOMIC_RELEASE);
    }
    if (msg == WM_APP + 9) __atomic_store_n(&restart_asked, 1, __ATOMIC_RELEASE);
    if (msg == WM_CLOSE) __atomic_store_n(&close_asked, 1, __ATOMIC_RELEASE);
}
/* (host/game_host.h) the Insert menu's Restart now and Quit: a headless run's restart too
   (hos_display_wait_windowless), a Quit with a window alone, as host/display.c's */
/* (game_host.h: the output sizes the game offers; SDL lists no display modes here) */
int hos_screen_primary(int *width, int *height) {
    return hos_monitor_screen_size(width, height) || hos_sdl_desktop_size(width, height);
}
int hos_screen_mode(int index, int *width, int *height) { (void)index; (void)width; (void)height; return 0; }
int hos_window_menu_mouse(int free, int esc_opened) {
    if (!window) return 0;
    hos_posix_post_message(WM_APP + 8, free != 0, free && esc_opened);
    return 1;
}
void hos_window_restart(void) { hos_posix_post_message(WM_APP + 9, 0, 0); }
void hos_window_quit(void) {
    if (window) hos_posix_post_message(WM_CLOSE, 0, 0);
}
/* one of the game's own screens in front (pause, items, map, the title's; game-core's menus.rs: hos_mouse_game_menu each
   frame one runs), window thread only; and the mouse's buttons pressed there that are its controls (screen_buttons) */
static int game_menu_open;
static uint32_t screen_down;
static void screen_buttons_tell(void) {
    if (menu_open) screen_down = 0;   /* (the Insert menu takes them; a screen closing does not: each till its up) */
    const uint32_t v = (game_menu_open && !menu_open ? 0x80000000u : 0) | screen_down | (ui_held & ptr_held) << 8;
    __atomic_store_n(&screen_buttons, v, __ATOMIC_RELEASE);
}
/* the menu opened: the mouse let go (its capture kept for later); closed: the capture back, if the window still has the focus.
   A game screen still in front keeps it let go: the capture comes back as that closes (game_menu_mouse) */
static int captured_before_menu;
static void menu_mouse(int request) {
    const int open = request != 0;
    if (open == menu_open) return;
    menu_open = open;
    if (open) {
        hos_input_clear_toggles();
        /* (opened by Esc, which let it go; over a game screen, which let it go first: as that one kept it) */
        captured_before_menu = __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) || (request == 2 && esc_had_capture) ||
                               (game_menu_open && captured_before_menu);
        esc_had_capture = 0;
        mouse_capture(0);
        hos_pointer_reset(&pointer);
        pointer_update(0, 0);
    } else if (!game_menu_open) {
        if (captured_before_menu && hos_posix_window[0]) mouse_capture(1);
        captured_before_menu = 0;
    }
    screen_buttons_tell();
}
/* one of the game's screens opened: a mouse the camera holds let go (its capture kept for later), so the cursor is free
   there and a mod window takes its clicks; closed: the capture back, if the window still has the focus. The Insert menu
   open over it decides nothing meanwhile: whichever closes last gives the capture back. As on Windows (host/display.c
   menus_mouse), with no pointing of the game's own: its buttons stay its controls (hos_mouse_screen_buttons) */
static void game_menu_mouse(int open) {
    if (open == game_menu_open) return;
    game_menu_open = open;
    if (!menu_open) {
        if (open) {
            captured_before_menu = __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED);
            mouse_capture(0);
            gm_shown = 0;   /* (hidden till the mouse is used, at once, as on Windows: a pad's player sees no cursor) */
            /* (a press held from play is the game's: named for the screen till its up, so it goes on counting, as the
               ocarina's song sheet needs of ZL; one the UI took is not, nor the click that took the capture) */
            screen_down = ptr_held & ~ui_held & ~capture_down;
        } else {
            if (captured_before_menu && hos_posix_window[0]) mouse_capture(1);
            captured_before_menu = 0;
        }
    }
    screen_buttons_tell();
}
/* (game-core's menus.rs, the game's thread) one of the game's screens is in front this frame, told each frame it is;
   frames go on with none of them in front: told to the window's thread at its next turn (game_menu_asked), once a
   change. game_screen_in_front is whether one is: a frame that changes nothing reads it and writes nothing (no time is kept
   here, unlike Windows' host/display.c, whose 300 ms fallback reads its time) */
static volatile int game_menu_asked = -1;
static volatile int game_screen_in_front;
void hos_mouse_game_menu(void) {
    if (__atomic_load_n(&game_screen_in_front, __ATOMIC_RELAXED)) return;   /* (a steady frame) */
    int was = 0;
    if (__atomic_compare_exchange_n(&game_screen_in_front, &was, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        __atomic_store_n(&game_menu_asked, 1, __ATOMIC_RELEASE);
}
void hos_mouse_game_menu_gone(void) {
    if (!__atomic_load_n(&game_screen_in_front, __ATOMIC_RELAXED)) return;   /* (none up: a steady frame) */
    int was = 1;
    if (__atomic_compare_exchange_n(&game_screen_in_front, &was, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        __atomic_store_n(&game_menu_asked, 0, __ATOMIC_RELEASE);
}
/* (the window's thread, each turn) a screen opened or the screens closed, as the game's thread told it */
static void game_menu_take(void) {
    const int asked = __atomic_exchange_n(&game_menu_asked, -1, __ATOMIC_ACQ_REL);
    if (asked >= 0) game_menu_mouse(asked);
}
static int sdl_ready;
int hos_display_owns_sdl(void) { return sdl_ready; }   /* (controllers stay on this thread while it runs SDL) */

/* main(), before the game: SDL's video on this, the main, thread; the screen's size for GetSystemMetrics.
   Returns 1 when ready, 0 for explicit headless, -1 for startup failure. */
static const char *window_title(const char *fallback) {
    const char *e = getenv("HOS_WINDOW_TITLE");
    return (e && e[0]) ? e : fallback;
}

int hos_display_init(void) {
    if (env_on("HOS_HEADLESS")) return 0;
    if (!hos_sdl_load()) {
        hos_log("display: no SDL: no window");
        fprintf(stderr, "display: no SDL: no window\n");
        return -1;
    }
    const char *env_class = getenv("HOS_WM_CLASS");
    const char *app_id = (env_class && env_class[0]) ? env_class : HOS_APP_ID;
    hos_sdl_identity(window_title("Longshot"), app_id);
    hos_sdl_hint("SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR", "0");
    hos_sdl_hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    /* (bundled SDL tries x11 before wayland. NVIDIA's X11 surface has no mailbox, and an immediate
       present then drops vblank for every output. Wayland has mailbox. SDL_VIDEODRIVER (SDL3: SDL_VIDEO_DRIVER) still wins.
       Under gamescope (XDG_CURRENT_DESKTOP names it: Steam Deck game mode) SDL keeps its own order.) */
    const char* desktop = getenv("XDG_CURRENT_DESKTOP");
    const int gamescope = desktop && strstr(desktop, "gamescope");
#if defined(__APPLE__)
    if (!getenv("SDL_VIDEODRIVER") && !getenv("SDL_VIDEO_DRIVER") && !gamescope)
        hos_sdl_hint(hos_sdl_load() == 3 ? "SDL_VIDEO_DRIVER" : "SDL_VIDEODRIVER", "cocoa");
#else
    /* (started by Steam on a Steam Deck's desktop session, ask for an X11 window first. Steam is an X11 client and
       does not follow the focus of a native Wayland window, so it keeps the desktop layout bound to the controller and
       the player's presses arrive as the desktop's keys (a controller button opening the in-game menu, L2 sending
       Escape). Given an X11 window it follows the focus and hands the controller to the game, as it does in Game
       Mode. Only the Deck: elsewhere the cost of leaving Wayland's mailbox present is unmeasured, so those desktops
       keep Wayland, and a session without XWayland falls back to it, keeping Steam's desktop layout, its own bug) */
    /* (a variable Steam sets is evidence; one set to nothing is a wrapper's placeholder, not a launch: see hos_env_set) */
    const int steam_launch = hos_env_set("SteamGameId") || hos_env_set("SteamAppId") ||
                             hos_env_set("STEAM_COMPAT_CLIENT_INSTALL_PATH");
    const char* order = hos_sdl_video_order(steam_launch, gamescope, hos_sdl_is_deck());
    if (!hos_env_set("SDL_VIDEODRIVER") && !hos_env_set("SDL_VIDEO_DRIVER") && order)
        hos_sdl_hint(hos_sdl_load() == 3 ? "SDL_VIDEO_DRIVER" : "SDL_VIDEODRIVER", order);
#endif
    /* (SDL2 on Wayland: libdecor from the start. SDL2 2.32 asks for the compositor's decorations before the window's first
       configure, and a compositor that answers "the client draws them" (COSMIC) has it unmap and map the window again
       with libdecor inside that wait, which then waits forever on a field the switch cleared: no window, no renderer.
       libdecor takes the compositor's decorations itself where they are offered; with no libdecor SDL keeps
       its own. SDL3 waits on the window's state and is left alone; SDL_VIDEO_WAYLAND_PREFER_LIBDECOR still wins) */
    if (hos_sdl_load() == 2) hos_sdl_hint("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR", "1");
    if (!hos_sdl_init(HOS_SDL_VIDEO | HOS_SDL_EVENTS)) {
        hos_log("display: SDL_Init: %s: no window", hos_sdl_error());
        fprintf(stderr, "display: SDL_Init: %s: no window\n", hos_sdl_error());
        return -1;
    }
    int w = 0, h = 0;
    if (hos_sdl_desktop_size(&w, &h)) hos_posix_window[1] = w, hos_posix_window[2] = h;
    refresh_monitors();
    /* (the screen's shape before the game's settings are first read, here on the main thread before the game's: an older
       file's Aspect ratio migrates to it, longshot-game options_store.rs migrate's version 6. The current or main
       monitor's, since the saved fullscreen monitor is itself a setting; hos_main.c sets it the same way on Windows) */
    {
        extern float hos_screen_ratio;
        int mw = w, mh = h;
        (void)hos_monitor_main_size(&mw, &mh);
        if (mh > 0) hos_screen_ratio = (float)mw / (float)mh;
    }
    hos_monitor_load();
    if (hos_monitor_screen_size(&w,&h)) hos_posix_window[1]=w,hos_posix_window[2]=h;
    sdl_ready = 1;
    return 1;
}

/* (longshot) Without a window the renderer starts on a thread of its own, as renderer_main does with one, and the game's thread
   waits for it. Started on the game's thread, the renderer's module (longshot_vk.so, which has its own copy of win32_posix.c)
   took that thread's affinity for the process's when it was loaded, and hos_thread_pin had kept the game's thread off the
   reserved core: usable_cpus and usable_cores counted the process without it ("CPUs 8 (6 usable, 3 cores)" on a Steam Deck
   started headless, "8 usable, 4 cores" when it prepares or starts with a window) and Threaded rendering's Auto counted 3
   cores, and the module's threads were kept to that mask. A thread made by CreateThread starts with the process's affinity
   (win32_posix.c thread_entry), so the module now sees what a windowed start sees. Named mkw_vk_start, so that the all-thread
   sampler (host/posix/prof.c: guest threads and mkw_vk*) still sees the renderer's start, as it did on the game's thread: once
   named, the thread asks the sampler to take its thread list again at its next sweep (hos_prof_relist), not up to 5 s later,
   when a short start would be over */
void hos_prof_relist(void);   /* (host/posix/prof.c) */
static DWORD WINAPI headless_renderer_main(void *p) {
    (void)p;
    SetThreadDescription(GetCurrentThread(), L"mkw_vk_start");   /* (itself, before the start: its pthread id is its own) */
    hos_prof_relist();   /* (named: the all-thread sampler, if one runs, lists it at its next sweep) */
    rx_start(NULL);
    return 0;
}
static void headless_renderer_start(void) {
    HANDLE t = CreateThread(NULL, 0, headless_renderer_main, NULL, 0, NULL);
    if (!t) {   /* (no thread: on this one, as before) */
        rx_start(NULL);
        return;
    }
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

/* the game's thread, when NVN is up (hos_main.c): the window is made on the main thread, which waits for this */
void hos_display_start(void) {
    if (env_on("HOS_HEADLESS") || !sdl_ready) {   /* no window: the renderer still draws, offscreen (screenshots) */
        headless_renderer_start();
        return;
    }
    renderer_up = CreateEventA(NULL, TRUE, FALSE, NULL);
    __atomic_store_n(&start_asked, 1, __ATOMIC_RELEASE);
}

/* the main thread with no window (HOS_HEADLESS), until the game's thread ends: the Insert menu's Restart now and Quit
   (WM_APP + 9, WM_CLOSE) still end the run as a window's do, so a scripted run can press them */
void hos_display_wait_windowless(HANDLE game) {
    while (WaitForSingleObject(game, 50) != WAIT_OBJECT_0) {
        if (__atomic_load_n(&restart_asked, __ATOMIC_ACQUIRE)) hos_restart_ask();
        if (__atomic_load_n(&restart_asked, __ATOMIC_ACQUIRE) || __atomic_load_n(&close_asked, __ATOMIC_ACQUIRE)) {
            rx_close_asked();
            hos_window_closed_exit();
        }
    }
}

/* the main thread's loop, until the process ends: the window once asked for, then its events */
/* ---- (longshot, MkwVkHost version 94) the pop-out windows: a mod window UI shows in a system window of its own, beside the
   game's (a second monitor), as host/display.c's on Windows. The renderer asks for them once a present (hos_display_popouts)
   and hands each its picture (hos_display_popout_show); this thread makes, sizes and closes them at its next turn
   (popouts_turn), puts each picture on its window's surface (over the theme's dark: SDL's windows have no see-through
   corners here) and routes their events to them (popout_event), apart from the game window's. Borderless, moved by the
   title bar UI says and resized by their edges (SDL_SetWindowHitTest) or the window manager's own ways (Alt+drag): a size
   the player gives one goes to UI (MkwVkPopout.size, version 108), which lays the window out at it and asks it back, and
   an ask sizes the window only when it changes (pop_size_*), so the player's size is never undone. Their place kept for
   the run, by key (Wayland: the compositor places them). None under gamescope (Steam Deck's Game Mode, a nested gamescope):
   one window is all it shows ---- */
enum { POP_MAX = 8, POP_PLACES = 16, POP_TOP_TRIES = 3 };
/* (pop_lock) a pop-out's popOutOnTop: what its mod asks (on; each change a new ask, gen), what was last asked of SDL for
   its window (set), and how many times SDL refused the current ask (tries) */
typedef struct PopTop {
    int on, set, tries;
    uint32_t gen;
} PopTop;
/* (pop_lock) its mod's ask this present: a change is a new ask, with tries of its own */
static void pop_top_ask(PopTop *t, int on) {
    if (t->on != on) t->on = on, t->tries = 0, t->gen++;
}
/* (pop_lock) what this turn asks of SDL, while the window is not as last asked and that ask has tries left: 1, the value
   (*on), its ask (*gen) and what was asked before (*was); the window is taken as asked meanwhile */
static int pop_top_take(PopTop *t, int *on, uint32_t *gen, int *was) {
    if (t->set == t->on || t->tries >= POP_TOP_TRIES) return 0;
    *on = t->on, *gen = t->gen, *was = t->set, t->set = t->on;
    return 1;
}
/* (pop_lock) SDL refused the value asked for gen: the window as it was before, so a later turn asks again; a try is
   counted only for that ask while it is still the current one (a newer ask keeps its own tries). Its tries (0: none) */
static int pop_top_refused(PopTop *t, uint32_t gen, int was) {
    t->set = was;
    return t->gen == gen ? ++t->tries : 0;
}
/* (pop_lock) a pop-out window's size, window units: what UI last asked (asked_*, and asked_gen, the player's resize it
   answers), what SDL last said it is (units_*), and the sizes asked of SDL still to come back (pend, oldest first, npend of
   them, each with the time it was asked: a compositor may answer two asks late, the first after the second was asked, or
   only the last of them, or never); the player's own size (user, virtual px; 0, 0 none) and its number (gen: one more
   for every size the player gives it, 0 none yet). Times are GetTickCount()'s, ms */
enum { POP_PEND = 8, POP_PEND_MS = 1000 };
typedef struct PopSize {
    int asked_w, asked_h, units_w, units_h, npend;
    uint32_t asked_gen, gen;
    int pend[POP_PEND][2];
    uint32_t pend_at[POP_PEND];
    float user[2];
} PopSize;
/* (pop_lock) the sizes asked of SDL longer than POP_PEND_MS ago forgotten: one never answered (the compositor gave
   another, or the window was that size already) is no longer the host's, so the player giving that size is theirs */
static void pop_size_expire(PopSize *s, uint32_t now) {
    int i = 0;
    while (i < s->npend && now - s->pend_at[i] >= POP_PEND_MS) i++;
    if (i) s->npend -= i, memmove(s->pend[0], s->pend[i], sizeof s->pend[0] * (size_t)s->npend),
           memmove(s->pend_at, s->pend_at + i, sizeof s->pend_at[0] * (size_t)s->npend);
}
/* (pop_lock) its window made at w x h units at now, as asked: that size still to come back, no size of the player's */
static void pop_size_made(PopSize *s, int w, int h, uint32_t now) {
    memset(s, 0, sizeof *s);
    s->asked_w = s->units_w = s->pend[0][0] = w, s->asked_h = s->units_h = s->pend[0][1] = h, s->pend_at[0] = now;
    s->npend = 1;
}
static int pop_size_near(int w, int h, int x, int y) { return w - x <= 1 && x - w <= 1 && h - y <= 1 && y - h <= 1; }
/* (pop_lock) UI's ask at now, w x h units, answering the player's resize gen (MkwUiPopoutAsk.size_gen): 1 when the window
   is to be sized to it. An ask is taken when it changes, and sizes the window only when it answers the player's newest
   resize (UI asks a size the player gave a present or more after the player gave it: while the player drags an edge its
   asks answer the drag's earlier steps, never to size the window back, however many steps the drag takes) and the window
   is not that size already, as SDL said it last or as last asked of SDL and still to come back (UI caught up with the
   player, or its mod asking again the size it has; never the player's last size, which a mod's own may have replaced).
   A size within a unit of one is that one (UI's virtual px rounded back to units) */
static int pop_size_ask(PopSize *s, int w, int h, uint32_t gen, uint32_t now) {
    if (w <= 0 || h <= 0 || (w == s->asked_w && h == s->asked_h && gen == s->asked_gen)) return 0;
    s->asked_w = w, s->asked_h = h, s->asked_gen = gen;
    if (gen != s->gen) return 0;
    pop_size_expire(s, now);
    const int *will = s->npend ? s->pend[s->npend - 1] : (const int[]){s->units_w, s->units_h};
    if (pop_size_near(will[0], will[1], w, h)) return 0;
    /* (a size of UI's own, its mod's: asked of SDL, and still to come back) */
    if (s->npend == POP_PEND) memmove(s->pend[0], s->pend[1], sizeof s->pend[0] * (POP_PEND - 1)),
                              memmove(s->pend_at, s->pend_at + 1, sizeof s->pend_at[0] * (POP_PEND - 1)), s->npend--;
    s->pend[s->npend][0] = w, s->pend[s->npend][1] = h, s->pend_at[s->npend] = now, s->npend++;
    return 1;
}
/* (pop_lock) SDL says the window is w x h units at now; k its units per virtual px. A size asked of SDL come back (it,
   and those asked before it, which SDL went past, done with): 0. Else the player's (or the window manager's) size: kept in
   user, virtual px, for UI, under a new number (gen), and the sizes still asked of SDL forgotten (the player's resize
   came after them: one of them come back later is the size the window then is, which UI then follows as the player's): 1 */
static int pop_size_now(PopSize *s, int w, int h, float k, uint32_t now) {
    if (w <= 0 || h <= 0 || !(k > 0)) return 0;
    s->units_w = w, s->units_h = h;
    pop_size_expire(s, now);
    for (int i = 0; i < s->npend; i++)
        if (s->pend[i][0] == w && s->pend[i][1] == h) {
            s->npend -= i + 1;
            memmove(s->pend[0], s->pend[i + 1], sizeof s->pend[0] * (size_t)s->npend);
            memmove(s->pend_at, s->pend_at + i + 1, sizeof s->pend_at[0] * (size_t)s->npend);
            return 0;
        }
    s->user[0] = (float)w / k, s->user[1] = (float)h / k, s->npend = 0;
    if (!++s->gen) s->gen = 1;
    return 1;
}
/* how a press at x, y (window units) of a w x h window resizes it: HOS_SDL_HIT_* by its edge (POP_EDGE deep, a corner
   POP_CORNER along each side), HOS_SDL_HIT_NORMAL inside them */
enum { POP_EDGE = 6, POP_CORNER = 16 };
static int pop_edge(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return HOS_SDL_HIT_NORMAL;
    const int l = x < POP_EDGE, r = x >= w - POP_EDGE, t = y < POP_EDGE, b = y >= h - POP_EDGE;
    const int lc = x < POP_CORNER, rc = x >= w - POP_CORNER, tc = y < POP_CORNER, bc = y >= h - POP_CORNER;
    if ((t && lc) || (l && tc)) return HOS_SDL_HIT_TOPLEFT;
    if ((t && rc) || (r && tc)) return HOS_SDL_HIT_TOPRIGHT;
    if ((b && lc) || (l && bc)) return HOS_SDL_HIT_BOTTOMLEFT;
    if ((b && rc) || (r && bc)) return HOS_SDL_HIT_BOTTOMRIGHT;
    return t ? HOS_SDL_HIT_TOP : b ? HOS_SDL_HIT_BOTTOM : l ? HOS_SDL_HIT_LEFT : r ? HOS_SDL_HIT_RIGHT : HOS_SDL_HIT_NORMAL;
}
/* the least the player resizes a pop-out window to, virtual px: its title bar's boxes and a row (above game/crates/ui's
   POP_MIN), or its own size when it is smaller (never made bigger than UI asks) */
static const float POP_MIN_W = 162.0f, POP_MIN_H = 108.0f;
typedef struct Pop {
    uint64_t key;
    void *w;
    uint32_t id;
    int wanted, made, close, failed, shown;
    float size[2], drag[4];
    uint32_t size_gen;   /* (the player's resize its asked size answers: MkwUiPopoutAsk.size_gen) */
    char title[128];
    int titled, min_w, min_h;
    PopSize sz;   /* (its size: asked, as it is, as the player gave it) */
    PopTop top;   /* (MKW_UI_POPOUT_ON_TOP: asked by its mod, asked of SDL) */
    float scale, density;   /* (this thread's reading, for the renderer's thread) */
    int focused, pointer_in;
    float x, y;
    uint32_t held, pressed, released;
    int wheel;   /* 1/120 notches */
    uint32_t nkeys, ntext;
    uint16_t keys[MKW_VK_POPOUT_KEYS];
    uint32_t nrepeats;
    uint16_t repeats[MKW_VK_POPOUT_REPEATS];
    uint32_t text[MKW_VK_POPOUT_TEXT];
    uint8_t *pix;
    uint32_t pw, ph, pcap;
    int fresh;
    uint8_t *spare;   /* (this thread's: the picture it blits, swapped with pix when a newer one came) */
    uint32_t scap;
} Pop;
static Pop pops[POP_MAX];

/* (pop_lock held) the newest picture swapped out of pix into spare, no copy, and returned with its size; NULL when none is
   waiting */
static const uint8_t *pop_take(Pop *p, uint32_t *pw, uint32_t *ph) {
    if (!p->fresh || !p->pix) return NULL;
    uint8_t *const t = p->spare;
    const uint32_t tcap = p->scap;
    p->spare = p->pix, p->scap = p->pcap, p->pix = t, p->pcap = tcap;
    *pw = p->pw, *ph = p->ph;
    p->fresh = 0;
    return p->spare;
}

/* (pop_lock held) uncovered or restored: with nothing newer waiting, the picture on screen is the spare, pop_take's last
   swap; it goes back in pix to be blitted again. pw/ph still describe it while fresh is clear, and popouts_turn runs on
   this thread, so no blit reads the spare now */
static void pop_expose(Pop *p) {
    if (p->fresh || !p->spare) return;
    uint8_t *const t = p->pix;
    const uint32_t tcap = p->pcap;
    p->pix = p->spare, p->pcap = p->scap, p->spare = t, p->scap = tcap;
    p->fresh = 1;
}
static SRWLOCK pop_lock = SRWLOCK_INIT;
static volatile int pop_sync_asked;
static struct { uint64_t key; int x, y; } pop_places[POP_PLACES];
static int pop_place_next;
enum { POP_BACKGROUND = 0x1c1611 };   /* (what shows where the picture is see-through: the menu theme's dark) */

/* (under pop_lock) a focused pop-out window keeps the game in front (GetForegroundWindow, host/posix/win32_posix.c: Pause in
   background, the game's sound), as Windows' windows of the process do; the game window's own focus ([0]: its keys, its
   cursor) stays its own */
static void pop_focus_publish(void) {
    int any = 0;
    for (int i = 0; i < POP_MAX; i++) any |= pops[i].w && pops[i].focused;
    __atomic_store_n(&hos_posix_window[4], any, __ATOMIC_RELEASE);
}
/* A pop-out window has the keyboard, not the game's: the keys are its, the controllers still the game's (nn_hid.c) */
int hos_popout_focused(void) {
    return __atomic_load_n(&hos_posix_window[4], __ATOMIC_ACQUIRE) && !__atomic_load_n(&hos_posix_window[0], __ATOMIC_ACQUIRE);
}

int hos_display_popouts_able(void) {
    static int able = -1;
    if (able < 0) {
        const char *desktop = getenv("XDG_CURRENT_DESKTOP");
        able = !env_on("HOS_HEADLESS") && !env_on("HOS_NO_POPOUTS") && !hos_env_set("GAMESCOPE_WAYLAND_DISPLAY") &&
               !(desktop && strstr(desktop, "gamescope"));
    }
    return able && window && renderer;
}

int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {
    int n = 0, sync = 0;
    AcquireSRWLockExclusive(&pop_lock);
    for (int i = 0; i < POP_MAX; i++) pops[i].wanted = 0;
    for (uint32_t a = 0; a < nwant && want; a++) {
        Pop *p = NULL;
        for (int i = 0; i < POP_MAX && !p; i++)
            if (pops[i].made && pops[i].key == want[a].key) p = &pops[i];
        for (int i = 0; i < POP_MAX && !p; i++)
            if (!pops[i].made && !pops[i].w) {
                p = &pops[i];
                memset(p, 0, sizeof *p);
                p->key = want[a].key, p->made = 1, sync = 1;
            }
        if (!p) continue;
        p->wanted = 1;
        if (p->size[0] != want[a].size[0] || p->size[1] != want[a].size[1]) sync = 1;
        memcpy(p->size, want[a].size, sizeof p->size);
        if (p->size_gen != want[a].size_gen) p->size_gen = want[a].size_gen, sync = 1;
        memcpy(p->drag, want[a].drag, sizeof p->drag);
        char t[128];
        const uint32_t nt = want[a].title ? (want[a].ntitle < sizeof t ? want[a].ntitle : (uint32_t)sizeof t - 1) : 0;
        if (nt) memcpy(t, want[a].title, nt);
        t[nt] = 0;
        if (strcmp(t, p->title)) strcpy(p->title, t), p->titled = 0, sync = 1;
        const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;   /* (this thread's next turn sets it on the window) */
        pop_top_ask(&p->top, top);
    }
    for (int i = 0; i < POP_MAX; i++) {
        Pop *p = &pops[i];
        if (p->made && !p->wanted) p->made = 0, sync = 1;
        if (!p->made || !p->w || (uint32_t)n >= max) continue;
        MkwVkPopout *g = &got[n++];
        memset(g, 0, sizeof *g);
        g->key = p->key, g->scale = p->scale > 0 ? p->scale : 1.0f, g->close = (uint32_t)p->close;
        g->size[0] = p->sz.user[0], g->size[1] = p->sz.user[1], g->size_gen = p->sz.gen;   /* (the player's size, every call while it is open) */
        /* (a button pressed or let go in it since the last report was over it, whatever came after: a leave queued
           behind a quick click would otherwise lose the click) */
        g->focused = (uint32_t)p->focused, g->pointer_in = (uint32_t)(p->pointer_in || p->pressed || p->released);
        g->x = p->x, g->y = p->y, g->held = p->held, g->pressed = p->pressed, g->released = p->released;
        g->wheel = p->wheel / 120, p->wheel %= 120;
        g->nkeys = p->nkeys, g->ntext = p->ntext, g->nrepeats = p->nrepeats;
        memcpy(g->keys, p->keys, sizeof g->keys);
        memcpy(g->repeats, p->repeats, sizeof g->repeats);
        memcpy(g->text, p->text, sizeof g->text);
        p->pressed = p->released = 0, p->nkeys = p->ntext = p->nrepeats = 0;
    }
    ReleaseSRWLockExclusive(&pop_lock);
    if (sync) __atomic_store_n(&pop_sync_asked, 1, __ATOMIC_RELEASE);
    return n;
}

void hos_display_popout_show(uint64_t key, const void *bgra, uint32_t w, uint32_t h, uint32_t stride) {
    if (!bgra || !w || !h || w > 8192 || h > 8192) return;
    AcquireSRWLockExclusive(&pop_lock);
    for (int i = 0; i < POP_MAX; i++) {
        Pop *p = &pops[i];
        if (!p->made || !p->w || p->key != key) continue;
        const uint32_t need = w * h * 4;
        if (p->pcap < need) {
            uint8_t *nb = (uint8_t *)realloc(p->pix, need);
            if (!nb) break;
            p->pix = nb, p->pcap = need;
        }
        for (uint32_t y = 0; y < h; y++) memcpy(p->pix + (size_t)y * w * 4, (const uint8_t *)bgra + (size_t)y * stride, (size_t)w * 4);
        p->pw = w, p->ph = h, p->fresh = 1;
        break;
    }
    ReleaseSRWLockExclusive(&pop_lock);
}

/* (SDL's hit test, on this thread) a press on its edges resizes it (it has no frame), one on its title bar, but for its
   boxes, moves it */
static int pop_hit(void *w, int x, int y, void *data) {
    (void)data;
    int hit = HOS_SDL_HIT_NORMAL;
    AcquireSRWLockShared(&pop_lock);
    for (int i = 0; i < POP_MAX; i++) {
        const Pop *p = &pops[i];
        if (p->w != w) continue;
        const float k = p->density > 0 && p->scale > 0 ? p->scale / p->density : 1.0f;   /* (window units per virtual px) */
        hit = pop_edge(x, y, p->sz.units_w, p->sz.units_h);
        if (hit == HOS_SDL_HIT_NORMAL && x >= p->drag[0] * k && x < p->drag[2] * k && y >= p->drag[1] * k && y < p->drag[3] * k)
            hit = HOS_SDL_HIT_DRAG;
    }
    ReleaseSRWLockShared(&pop_lock);
    return hit;
}

static void pop_place_keep(uint64_t key, int x, int y) {
    for (int i = 0; i < POP_PLACES; i++)
        if (pop_places[i].key == key) { pop_places[i].x = x, pop_places[i].y = y; return; }
    pop_places[pop_place_next].key = key, pop_places[pop_place_next].x = x, pop_places[pop_place_next].y = y;
    pop_place_next = (pop_place_next + 1) % POP_PLACES;
}

/* (under pop_lock) UTF-8 typed, or pasted (first_line: up to its first line break), into its text as code points; a broken
   sequence left out */
static void pop_text_utf8(Pop *p, const char *utf8, int first_line) {
    for (const unsigned char *s = (const unsigned char *)utf8; s && *s && p->ntext < MKW_VK_POPOUT_TEXT;) {
        uint32_t c = *s++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        for (; more && (*s & 0xC0) == 0x80; more--) c = c << 6 | (*s++ & 0x3F);
        if (first_line && (c == '\n' || c == '\r')) break;
        if (!more && c >= 0x20 && c != 0x7F) p->text[p->ntext++] = c;
    }
}

/* an event of a pop-out window's (1: it was one's), on this thread */
static int popout_event(const HosSdlEvent *e) {
    if (!e->window) return 0;
    int ours = 0, text = -1, paste = 0;
    void *w = NULL;
    AcquireSRWLockExclusive(&pop_lock);
    for (int i = 0; i < POP_MAX && !ours; i++) {
        Pop *p = &pops[i];
        if (!p->w || p->id != e->window) continue;
        ours = 1, w = p->w;
        const float d = p->density > 0 ? p->density : 1.0f;   /* (the mouse in window units: its pixels) */
        switch (e->type) {
        case HOS_SDL_EV_CLOSE: p->close = 1, p->focused = 0, p->pointer_in = 0, p->held = 0; break;
        case HOS_SDL_EV_FOCUS_GAINED: p->focused = 1, text = 1; break;
        case HOS_SDL_EV_FOCUS_LOST: p->focused = 0, p->released |= p->held, p->held = 0, text = 0; break;
        case HOS_SDL_EV_MOUSE_ENTER: p->pointer_in = 1; break;
        case HOS_SDL_EV_MOUSE_LEAVE: p->pointer_in = p->held != 0; break;
        case HOS_SDL_EV_MOUSE_MOTION: p->x = e->x * d, p->y = e->y * d, p->pointer_in = 1; break;
        case HOS_SDL_EV_MOUSE_DOWN:
        case HOS_SDL_EV_MOUSE_UP: {
            const uint32_t bit = sdl_button_bit(e->button);
            p->x = e->x * d, p->y = e->y * d, p->pointer_in = 1;
            if (e->type == HOS_SDL_EV_MOUSE_DOWN) p->held |= bit, p->pressed |= bit;
            else p->held &= ~bit, p->released |= bit;
            break;
        }
        case HOS_SDL_EV_MOUSE_WHEEL: p->wheel += (int)(e->wheel * 120); break;
        case HOS_SDL_EV_KEY_DOWN: {
            int vk = ui_key_vk(e->key, e->scancode);
            if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT;
            if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
            if (vk && !(e->mod & 0x300)) {
                if (e->repeat) mkw_vk_popout_repeat(p->repeats, &p->nrepeats, (uint16_t)vk);
                else if (p->nkeys < MKW_VK_POPOUT_KEYS) p->keys[p->nkeys++] = (uint16_t)vk;
            }
            /* (a text field's editing keys, repeats too; UI's select all, copy, cut) */
            int edit = 0;
            if ((e->key == 'a' || e->key == 'c' || e->key == 'x') && (e->mod & 0xC0) && !(e->mod & 0x300))
                edit = e->repeat ? 0 : (int)(e->key - 'a' + 'A');
            else if (!(e->mod & 0x300) && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END || vk == VK_BACK ||
                                           vk == VK_DELETE || vk == VK_RETURN || vk == VK_ESCAPE))
                edit = vk;
            if (edit && p->ntext < MKW_VK_POPOUT_TEXT) p->text[p->ntext++] = HOS_TEXT_KEY | (uint32_t)edit;
            /* (Ctrl+V, Shift+Insert: the clipboard, read once the lock is let go) */
            paste = !e->repeat && ((e->key == 'v' && (e->mod & 0xC0)) || (e->scancode == 73 && (e->mod & 3)));
            break;
        }
        case HOS_SDL_EV_TEXT: pop_text_utf8(p, e->text, 0); break;
        case HOS_SDL_EV_EXPOSED:
            pop_expose(p);
            break;
        case HOS_SDL_EV_RESIZED: {   /* (the player's size for UI, unless it is the host's own ask come back) */
            int uw = 0, uh = 0;
            hos_sdl_window_size(p->w, &uw, &uh);
            pop_size_now(&p->sz, uw, uh, p->density > 0 && p->scale > 0 ? p->scale / p->density : 1.0f, (uint32_t)GetTickCount());
            break;
        }
        default: break;
        }
    }
    const int focus_moved = ours && (text >= 0 || e->type == HOS_SDL_EV_CLOSE);
    if (focus_moved) pop_focus_publish();
    ReleaseSRWLockExclusive(&pop_lock);
    if (text >= 0) hos_sdl_text_input(w, text);   /* (its own: SDL3's is a window's; SDL2's one for all) */
    if (focus_moved) hos_background_focus_changed();
    if (paste) {
        char *t = hos_sdl_clipboard();
        AcquireSRWLockExclusive(&pop_lock);
        for (int i = 0; i < POP_MAX; i++)
            if (pops[i].w == w) pop_text_utf8(&pops[i], t, 1);
        ReleaseSRWLockExclusive(&pop_lock);
        hos_sdl_free(t);
    }
    /* (one of a pop-out window gone: SDL2 sends a destroyed window's focus lost and leave as it goes, after popouts_turn
       emptied its slot. No window's: not the game window's, whose close ends the game) */
    const uint32_t game = hos_sdl_window_id(window);
    return ours || (game && e->window != game);
}

/* this thread's turn: the windows made, closed, sized and titled as last asked; their scales read; the newest pictures shown */
static void popouts_turn(void) {
    const int sync = __atomic_exchange_n(&pop_sync_asked, 0, __ATOMIC_ACQ_REL);
    for (int i = 0; i < POP_MAX; i++) {
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = &pops[i];
        void *gone = NULL;
        uint64_t key = p->key;
        int make = sync && p->made && !p->w && !p->failed;
        if (sync && !p->made && p->w) {
            gone = p->w;
            free(p->pix), free(p->spare);
            memset(p, 0, sizeof *p);
            pop_focus_publish();
        }
        float size[2] = {p->size[0], p->size[1]};
        char title[128];
        strcpy(title, p->title);
        ReleaseSRWLockExclusive(&pop_lock);
        if (gone) {
            hos_background_focus_changed();
            int x, y;
            hos_sdl_window_position(gone, &x, &y);
            pop_place_keep(key, x, y);
            hos_sdl_destroy_window(gone);
            continue;
        }
        if (make) {
            const float k = hos_sdl_window_scale(window) / hos_sdl_window_density(window);
            const int uw = (int)(size[0] * k + 0.5f), uh = (int)(size[1] * k + 0.5f);
            int x = 0x2FFF0000, y = 0x2FFF0000;   /* (SDL_WINDOWPOS_CENTERED: the system's place) */
            for (int j = 0; j < POP_PLACES; j++)
                if (pop_places[j].key == key && key) x = pop_places[j].x, y = pop_places[j].y;
            void *nw = hos_sdl_popout_window(title, uw > 0 ? uw : 1, uh > 0 ? uh : 1, x, y);
            if (!nw) {
                hos_log("display: a pop-out window was not made: %s", hos_sdl_error());
                AcquireSRWLockExclusive(&pop_lock);
                if (p->key == key && p->made) p->failed = 1;
                ReleaseSRWLockExclusive(&pop_lock);
                continue;
            }
            const uint32_t id = hos_sdl_window_id(nw);
            const float scale = hos_sdl_window_scale(nw), density = hos_sdl_window_density(nw);
            AcquireSRWLockExclusive(&pop_lock);
            const int keep = p->made && p->key == key && !p->w;
            if (keep) p->w = nw, p->id = id, p->scale = scale, p->density = density, p->titled = !strcmp(title, p->title),
                      pop_size_made(&p->sz, uw > 0 ? uw : 1, uh > 0 ? uh : 1, (uint32_t)GetTickCount());
            ReleaseSRWLockExclusive(&pop_lock);
            if (!keep) { hos_sdl_destroy_window(nw); continue; }
            hos_sdl_window_hit_test(nw, pop_hit, NULL);
        }
        /* (a shown one: its scale, its size and title as asked, its newest picture) */
        AcquireSRWLockExclusive(&pop_lock);
        void *w = p->w;
        ReleaseSRWLockExclusive(&pop_lock);
        if (!w) continue;
        const float scale = hos_sdl_window_scale(w), density = hos_sdl_window_density(w);
        const uint8_t *pix = NULL;
        uint32_t pw = 0, ph = 0;
        int resize = 0, retitle = 0, first = 0, uw = 0, uh = 0, retop = 0, top = 0, top_was = 0, least = 0, mw = 0, mh = 0;
        uint32_t top_gen = 0;
        AcquireSRWLockExclusive(&pop_lock);
        p->scale = scale, p->density = density;
        const float k = scale / density;
        uw = (int)(p->size[0] * k + 0.5f), uh = (int)(p->size[1] * k + 0.5f);
        resize = pop_size_ask(&p->sz, uw, uh, p->size_gen, (uint32_t)GetTickCount());
        mw = (int)(POP_MIN_W * k + 0.5f), mh = (int)(POP_MIN_H * k + 0.5f);
        if (uw > 0 && uh > 0) mw = mw < uw ? mw : uw, mh = mh < uh ? mh : uh;
        if (mw != p->min_w || mh != p->min_h) p->min_w = mw, p->min_h = mh, least = 1;
        if (!p->titled) strcpy(title, p->title), p->titled = 1, retitle = 1;
        retop = pop_top_take(&p->top, &top, &top_gen, &top_was);
        /* (swapped out, no copy: the blit runs without the lock on this thread's buffer) */
        if ((pix = pop_take(p, &pw, &ph))) first = !p->shown, p->shown = 1;
        ReleaseSRWLockExclusive(&pop_lock);
        if (least) hos_sdl_set_window_min_size(w, mw, mh);
        if (resize) hos_sdl_set_window_size(w, uw, uh);
        if (retitle) hos_sdl_set_window_title(w, title);
        /* (popOutOnTop: asked to stay above ordinary windows, or back among them; before it is first shown. Where there is no
           such ask (an old SDL, native Wayland) it is a window like any, said once) */
        if (retop) {
            static int unasked_said;
            const int got = hos_sdl_window_on_top(w, top);
            if (got < 0 && top && !unasked_said)
                unasked_said = 1, hos_log("display: pop-out windows cannot be asked to stay on top here (video driver %s, or no "
                                          "SDL_SetWindowAlwaysOnTop): they stay windows like any", hos_sdl_video_driver());
            else if (!got) {   /* (refused: the window as it was, asked again on the next turns, POP_TOP_TRIES times for an ask) */
                int tries = 0;
                AcquireSRWLockExclusive(&pop_lock);
                if (p->w == w) tries = pop_top_refused(&p->top, top_gen, top_was);
                ReleaseSRWLockExclusive(&pop_lock);
                if (tries) hos_log("display: a pop-out window's stay-on-top (%s) was refused (try %d of %d): %s", top ? "on" : "off",
                                   tries, (int)POP_TOP_TRIES, hos_sdl_error());
                else hos_log("display: a pop-out window's stay-on-top (%s) was refused, for an ask since changed: %s", top ? "on" : "off",
                             hos_sdl_error());
            }
        }
        if (pix) {
            if (first) hos_sdl_show_window(w);
            hos_sdl_window_blit(w, pix, (int)pw, (int)ph, (int)pw * 4, POP_BACKGROUND);
        }
    }
}

void hos_display_loop(void) {
    if (!sdl_ready) {
        for (;;) Sleep(1000);
    }
    HosSdlEvent e;
    while (!__atomic_load_n(&start_asked, __ATOMIC_ACQUIRE)) hos_sdl_wait_event(&e, 10);   /* (nothing to show yet) */
    extern float hos_aspect_ratio;
    /* (the picture's shape when Monitor's shape set one, wider or narrower than 16:9: 960 x 720 for 4:3, 1720 x 720 for 21:9) */
    int win_w = hos_aspect_ratio > 0.0f ? (int)(720 * hos_aspect_ratio + 0.5f) : 1280, win_h = 720;
    if (getenv("HOS_WINDOW_SIZE")) {
        int w = 0, h = 0;
        if (sscanf(getenv("HOS_WINDOW_SIZE"), "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64) win_w = w, win_h = h;
    }
    const int managed = launcher_startup();
    window = hos_sdl_window(window_title(hos_game_title(HOS_GAME_TITLE)), win_w, win_h, managed);   /* (the game's own name: host/hos_paths.h) */
    if (!window) {
        hos_log("display: SDL_CreateWindow: %s: no window", hos_sdl_error());
        fprintf(stderr, "display: SDL_CreateWindow: %s: no window\n", hos_sdl_error());
        hos_log_flush();
        void hos_crash_clean_end(void);
        hos_crash_clean_end();
        ExitProcess(1);
    }
    vk_window.window = window;
#if defined(__APPLE__)
    if (!hos_darwin_vulkan_capture(window)) {
        hos_log("display: no Vulkan instance extensions for the SDL window");
        hos_log_flush();
        void hos_crash_clean_end(void);
        hos_crash_clean_end();
        ExitProcess(1);
    }
#endif
    __atomic_store_n(&hos_posix_window[0], 1, __ATOMIC_RELEASE);
    {   /* the window's icon: longshot.png in the game folder (longshot-builder puts the compact mark there),
           for X11 and the compositors that take one from the window; the others find it through the menu entry. (The folder, not
           the exe's: the game was bin/longshot in an older packaged builder's folder, and the icon was looked for in bin/) */
        char png[MAX_PATH];
        DWORD n = hos_game_path_a(png, MAX_PATH);
        while (n && png[n - 1] != '/') n--;
        snprintf(png + n, sizeof png - n, "%s", hos_organized_build() ? "data/longshot.png" : "longshot.png");
        hos_sdl_icon(window, png);
    }
    refresh_monitors();
    if (!managed && hos_monitor_start_fullscreen()) set_fullscreen(1);
    __atomic_store_n(&refresh_now, hos_sdl_refresh_mhz(window), __ATOMIC_RELAXED);
    {   /* (the desktop's size, before the renderer starts: the Quality preset Auto (this PC) reads it once, desktop_size) */
        int dw, dh;
        if (hos_monitor_screen_size(&dw, &dh))
            __atomic_store_n(&desktop_w, dw, __ATOMIC_RELAXED), __atomic_store_n(&desktop_h, dh, __ATOMIC_RELAXED);
    }
    gm_mouse_init();   /* establish the point before the first motion, even if the pads are used first */
    pointer_update(0, 0);
    __atomic_store_n(&launcher_window, managed, __ATOMIC_RELAXED);
    CloseHandle(CreateThread(NULL, 0, renderer_main, NULL, 0, NULL));
    DWORD refresh_asked = GetTickCount();
    int text_on = 0;
    hos_sdl_text_input(window, 0);   /* (SDL2 starts with it on: off until a text field of the menu has the keyboard) */
    for (;;) {
        if (__atomic_load_n(&launcher_window, __ATOMIC_ACQUIRE) == 2) {
            __atomic_store_n(&launcher_window, 0, __ATOMIC_RELAXED);
            if (!hos_sdl_show_window(window)) {
                hos_log("display: SDL_ShowWindow: %s", hos_sdl_error());
                hos_log_flush();
                void hos_crash_clean_end(void);
                hos_crash_clean_end();
                ExitProcess(1);
            }
            if (hos_monitor_start_fullscreen()) set_fullscreen(1);
            launcher_game_ready();
        }
        hos_sdl_pads_pump();
        if (GetTickCount() - refresh_asked >= 1000) {   /* (the window may have moved to another display) */
            refresh_asked = GetTickCount();
            /* (fullscreen stays what was asked, not what the compositor reports: see set_fullscreen, issue #3498.
               refresh_monitors and the retarget below still follow a display change.) */
            refresh_monitors();
            if (fullscreen) set_fullscreen(1);
            int dw,dh;
            if (hos_monitor_screen_size(&dw,&dh)) {
                __atomic_store_n(&desktop_w,dw,__ATOMIC_RELAXED);
                __atomic_store_n(&desktop_h,dh,__ATOMIC_RELAXED);
                hos_posix_window[1]=dw; hos_posix_window[2]=dh;
            }
            __atomic_store_n(&refresh_now, hos_sdl_refresh_mhz(window), __ATOMIC_RELAXED);
        }
        { /* Renderer requests are resolved/applied here, never on the renderer's thread. */
            static char last_wanted[512];
            char wanted[512]; hos_monitor_wanted(wanted);
            if (strcmp(wanted,last_wanted)) {
                strcpy(last_wanted,wanted); refresh_monitors();
                if (fullscreen) set_fullscreen(1);
            }
        }
        if (hos_sdl_wait_event(&e, 4)) {
            do {
                if (popout_event(&e)) continue;   /* (a pop-out window's: its own, not the game window's) */
                switch (e.type) {
                case HOS_SDL_EV_QUIT:
                case HOS_SDL_EV_CLOSE:
                    rx_close_asked();
                    hos_window_closed_exit();
                case HOS_SDL_EV_RESIZED:
                    gm_rebase = 1;
                    pointer_update(0, 0);   /* publish pixels before waking the renderer's size consumer */
                    if (renderer) {
                        int w = 0, h = 0;
                        hos_pointer_size(&pointer, &w, &h);
                        rx_resize(w, h);
                    }
                    break;
                case HOS_SDL_EV_FOCUS_GAINED:
                    focus_reported = 1;
                    __atomic_store_n(&hos_posix_window[0], 1, __ATOMIC_RELEASE);   /* (read on the game's thread) */
                    gm_focus_changed(1);
                    hos_background_focus_changed();   /* (Pause in background: a held game goes on at once) */
                    break;
                case HOS_SDL_EV_FOCUS_LOST:
                    gm_focus_changed(0);
                    focus_reported = 0;
                    hos_fast_forward_focus_lost();
                    hos_gyro_aim_focus_lost();
                    hos_input_clear_toggles();
                    __atomic_store_n(&hos_posix_window[0], 0, __ATOMIC_RELEASE);
                    hos_background_focus_changed();
                    esc_had_capture = 0;
                    mouse_capture(0);
                    ptr_in = 0, ptr_held = 0, capture_down = 0;
                    /* (a game screen's presses dropped with the focus: their up may come to another window, or none
                       at all; only a down in this window names one again) */
                    screen_down = 0, screen_buttons_tell();
                    break;
                case HOS_SDL_EV_MOUSE_LEAVE:
                    /* (Wayland: turning the relative mode on sends a leave in the same millisecond (Mutter), and
                       releasing here dropped the capture before the first motion: the mouse turned nothing and its
                       buttons did nothing. The capture goes with the window's focus, not with the pointer: Windows
                       releases on WM_KILLFOCUS alone, host/display.c.) */
                    ptr_in = 0;
                    break;
                case HOS_SDL_EV_MOUSE_ENTER:
                    ptr_in = 1;
                    break;
                case HOS_SDL_EV_KEY_DOWN: {
                    const int scancode = e.scancode, mod = e.mod;
                    {
                        /* (the shared keyboard policy: a press it drops is noted once, and Esc's capture release
                           waits for it: suppressed, nothing would open the menu to give the capture back) */
                        int hos_keyboard_counts(int key);
                        void hos_keyboard_note_dropped(void);
                        const int counts = hos_keyboard_counts(0);
                        if (!e.repeat && !counts) hos_keyboard_note_dropped();
                        /* (Fast-forward toggle: this window's presses alone, as Windows' WM_KEYDOWN notes them. The control
                           bridge's only once SDL has said the window has the focus (focus_reported): pressed unfocused,
                           or while the window is still hidden at startup, it would turn on with no focus loss to come
                           and turn it off) */
                        const int ff_vk = ui_key_vk(e.key, scancode);   /* (Alt+ a key is no press of it; Alt itself is) */
                        const int alt_key = ff_vk == VK_LMENU || ff_vk == VK_RMENU;
                        if (!e.repeat && counts && (!(mod & 0x300) || alt_key) && (!e.bridge || focus_reported))
                            hos_fast_forward_key_down(ff_vk);
                        if (ui_key_vk(e.key, scancode) == VK_ESCAPE && counts) {   /* Esc, a remapped one too (it may open the Insert menu: the capture comes back) */
                            if (!menu_open && __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) esc_had_capture = 1;
                            mouse_capture(0);
                        }
                    }
                    if (!e.repeat && ((scancode == 68 && !(mod & 0x0FC3)) || (scancode == 40 && (mod & 0x300)))) set_fullscreen(!fullscreen);   /* F11, Alt+Enter */
                    key_press(&e);
                    if (hos_text_focus()) text_key(&e);   /* (a text field of the Insert menu has the keyboard) */
                    break;
                }
                case HOS_SDL_EV_MOUSE_DOWN: {
                    game_menu_take();   /* (a screen opened or closed since the last turn: before this press is routed) */
                    const uint32_t bit = sdl_button_bit(e.button);
                    ptr_ev_x = e.x, ptr_ev_y = e.y;
                    ptr_in = 1;
                    ptr_held |= bit;
                    gm_mouse_used();
                    /* (the menu's click, or a UI window's at its point; the side buttons stay their controls' outside the
                       menu, as on Windows) */
                    int due = 0;   /* (one look: the UI's rectangles and its answer as they were together) */
                    if (menu_open || (!(bit & (HOS_MOUSE_X1 | HOS_MOUSE_X2)) && ui_owns(e.x, e.y, &due)) ||
                        (bit == HOS_MOUSE_LEFT && due)) {   /* (the UI's answer to its last click not in yet) */
                        ui_held |= bit;
                        ui_press_ns = hos_now_ns();
                        pointer_publish_at(e.x, e.y, bit, 0);
                    } else {
                        ui_held &= ~bit;   /* (a press of the UI's whose up never came here, lost with the focus) */
                        if (game_menu_open) screen_down |= bit;   /* (a game screen: its control, never the camera's capture) */
                        else if (renderer && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) {
                            mouse_capture(1);
                            if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) capture_down |= bit;
                        }
                    }
                    screen_buttons_tell();   /* (the screen's presses and the UI's, as they are now: the input's) */
                    break;
                }
                case HOS_SDL_EV_MOUSE_UP: {
                    game_menu_take();
                    const uint32_t bit = sdl_button_bit(e.button);
                    ptr_ev_x = e.x, ptr_ev_y = e.y;
                    ptr_held &= ~bit;
                    /* (the release of a press the UI took, latched: a tap's press and release between two frames) */
                    if (menu_open || (ui_held & bit)) pointer_publish_with(e.x, e.y, 0, bit, 0);
                    ui_held &= ~bit, capture_down &= ~bit, screen_down &= ~bit;
                    screen_buttons_tell();
                    break;
                }
                case HOS_SDL_EV_MOUSE_WHEEL:   /* (the UI's over one of its windows, at the point it turned: the event's
                                                    own where the SDL gives it, else the one the events had reached) */
                    game_menu_take();
                    if (e.at) ptr_ev_x = e.x, ptr_ev_y = e.y;
                    if (ui_owns(ptr_ev_x, ptr_ev_y, NULL)) pointer_publish_at(ptr_ev_x, ptr_ev_y, 0, (int)(e.wheel * 120));
                    else if (!game_menu_open) {   /* (in play, no game menu open: a notch a press, for a mod's action) */
                        static float wheel_rest;   /* (SDL3's fractions of a notch kept until they come to a unit of 120;
                                                      a turn back drops them, as the latch drops its rest) */
                        if ((wheel_rest > 0 && e.wheel < 0) || (wheel_rest < 0 && e.wheel > 0)) wheel_rest = 0;
                        wheel_rest += e.wheel * 120;
                        const int units = (int)wheel_rest;
                        wheel_rest -= (float)units;
                        if (units) hos_vk_note_wheel(units);
                    }
                    break;
                case HOS_SDL_EV_MOUSE_MOTION: {
                    /* (a screen opened or closed since, told first: a motion made while the pointer was free is never
                       the camera's, the capture taken back meanwhile or not) */
                    const int captured_before = (int)__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED);
                    game_menu_take();
                    ptr_ev_x = e.x, ptr_ev_y = e.y;
                    if (!__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) ptr_in = 1, gm_mouse_moved(e.x, e.y);
                    else if (captured_before) {   /* (SDL3's motion comes in fractions of a pixel: the remainders kept for the next) */
                        static float rx, ry;
                        rx += e.dx, ry += e.dy;
                        const LONG dx = (LONG)rx, dy = (LONG)ry;
                        rx -= (float)dx, ry -= (float)dy;
                        InterlockedExchangeAdd(&mouse_dx, dx);
                        InterlockedExchangeAdd(&mouse_dy, dy);
                    }
                    break;
                }
                case HOS_SDL_EV_TEXT:
                    hos_text_put_utf8(e.text, 0);
                    hos_text_compose(NULL, -1);   /* (what was composed is typed: no composition left) */
                    break;
                case HOS_SDL_EV_EDIT:
                    hos_text_compose(e.text, e.edit_start);
                    break;
                }
                pointer_update(0, 0);
            } while (hos_sdl_poll_event(&e));
        }
        if (hos_text_focus() != text_on) hos_sdl_text_input(window, text_on = hos_text_focus());
        if (__atomic_exchange_n(&paste_asked, 0, __ATOMIC_ACQ_REL)) paste_clipboard();
        if (__atomic_exchange_n(&text_area_asked, 0, __ATOMIC_ACQ_REL)) {
            float r[4];
            if (hos_text_area(r)) hos_sdl_text_area(window, r);
        }
        if (__atomic_exchange_n(&clipboard_asked, 0, __ATOMIC_ACQ_REL)) {
            char *c = hos_clipboard_take();
            hos_sdl_set_clipboard(c);
            free(c);
        }
        const int asked = __atomic_exchange_n(&fullscreen_asked, -1, __ATOMIC_ACQ_REL);
        if (asked >= 0) set_fullscreen(asked);
        const int menu = __atomic_exchange_n(&menu_asked, -1, __ATOMIC_ACQ_REL);
        if (menu >= 0) menu_mouse(menu);
        game_menu_take();
        if (__atomic_load_n(&restart_asked, __ATOMIC_ACQUIRE)) {
            hos_restart_ask();
            rx_close_asked();
            hos_window_closed_exit();
        }
        if (__atomic_load_n(&close_asked, __ATOMIC_ACQUIRE)) {
            rx_close_asked();
            hos_window_closed_exit();
        }
        popouts_turn();
        pointer_update(0, 0);
        keys_update();
        cursor_apply();
    }
}
