/* The game's window (Windows): the renderer's surface (the Vulkan back end, gpu/vk). The native NVN layer (nvn_native.c)
   presents the game's window textures into it (rx_nvn_present). The title bar carries live numbers.
   TOTKPort's hos/display.c, without its emulated-GPU fallback (the window buffer read from guest memory): MKW has
   no emulated GPU, so the renderer is the only way to a picture.
   HOS_HEADLESS=1: no window (scripted runs; the renderer draws offscreen). Closing the window ends the run.
   HOS_WINDOW_NOACTIVATE=1: the window opens behind the one in front (test runs do not take the keyboard).
   HOS_WINDOW_SIZE=<w>x<h>: the client area (default 1280x720 at 96 dpi). F11 or Alt+Enter: fullscreen.
   Mouse: a click in the window captures the mouse (hidden, kept in the window), Esc or leaving the window releases
   it (nn_hid.c reads its motion). While the Insert menu is open the mouse is free (the cursor shown, for the menu's
   clicks: hos_mouse_pointer) and the game gets none of it; the capture it had comes back when the menu closes. The same
   while one of the game's own menus is open (game-core's menus.rs: hos_mouse_game_menu each frame it runs), its clicks and
   wheel for that menu (hos_mouse_game_pointer). */
#include "hos.h"
void hos_input_clear_toggles(void);
void hos_fast_forward_key_down(int vk), hos_fast_forward_focus_lost(void);   /* (Fast-forward toggle, host/nn_hid.c) */
void hos_gyro_aim_focus_lost(void);   /* (host/gyro_aim.c: a sample gathered before it is stale on focus regained) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>   /* (longshot: UI's text fields, the input method's composition; imm32.dll loaded when first needed) */
#include "hos_paths.h"   /* (hos_game_title: the game's own name, from its folder) */
#include "../gpu/render/rx.h"
void rx_close_asked(void);   /* host/rx_backend.c */
#include "../gpu/vk/vk_api.h"
#include "../gpu/vk/ui_draw.h"   /* (MkwUiPopoutAsk: the pop-out windows UI asks for) */
#include "display_pointer.h"
#include "launcher_startup.h"
#include "fullscreen_monitor.h"
#include "fullscreen_style.h"
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/longshot_env.h"
#endif
#include "game_settings.h"   /* the game's settings snapshot */

uint32_t hos_restart_window(int foreground);   /* (host/hos_close.c) */
void hos_window_closed_exit(void);
int hos_text_focus(void);          /* (host/rx_backend.c: the Insert menu's text fields, MkwVkHost.take_text) */
void hos_text_put(uint32_t c);
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

volatile LONG64 hos_present_count;   /* (nvn_native.c: the game's presents) */
static HWND hwnd;
static int renderer;   /* the renderer presents into the window */

/* (longshot) Pause in background (host/background_pause.c): the window minimised holds the game, and its focus changes
   wake a held game to look again */
#include "background_pause.h"
int hos_window_minimized(void) {
    HWND w = __atomic_load_n(&hwnd, __ATOMIC_RELAXED);
    return w && IsIconic(w);
}

/* mouse capture: raw motion accumulated here, taken by nn_hid.c */
static volatile LONG mouse_dx, mouse_dy;
static LONG mouse_captured;
static int cursor_hidden;

/* (nn_hid.c, the item carousel) captured at this moment, the motion left where it is */
int hos_mouse_captured_now(void) { return __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED); }

int hos_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = InterlockedExchange(&mouse_dx, 0);
    *dy = InterlockedExchange(&mouse_dy, 0);
    return hos_mouse_captured_now();
}

/* (mouse_native.c) motion taken and not used, put back for the next taker (the player camera's) */
void hos_mouse_give_back(int32_t dx, int32_t dy) {
    InterlockedExchangeAdd(&mouse_dx, dx);
    InterlockedExchangeAdd(&mouse_dy, dy);
}

/* the free mouse, for the Insert menu (gpu/vk/vk_api.h MkwVkPointer): set on the window's thread, read on the renderer's */
static HosPointer pointer = HOS_POINTER_INIT;
static int menu_open, captured_before_menu;
static int pointer_tracking;
/* Esc let the captured mouse go just before it opened the Insert menu (WM_KEYDOWN; Menu shortcut "Insert,
   F1 or Esc", gpu/vk/settings/): the capture that comes back when the menu closes. Spent by the next capture or menu */
static int esc_had_capture;
/* the game's own menus: open while one of their screens runs with the mouse (stamped each frame on the
   game's thread), their clicks */
static int game_menu_open;
/* (one of them has the mouse, the Insert menu closed: read on the game's thread, where the mouse's side buttons, which no
   menu takes, stay their controls'. host/nn_hid.c mouse_buttons_arm) */
static volatile LONG game_menu_mouse;
int hos_mouse_in_game_menu(void) { return (int)game_menu_mouse; }
/* (nn_hid.c) Linux's game screens with the mouse let go and no pointing of their own (host/posix/display_sdl.c): here the
   game's menus point with it, hos_mouse_in_game_menu */
int hos_mouse_screen_buttons(uint32_t *down) {
    *down = 0;
    return 0;
}
static volatile LONG64 game_menu_seen_ns;
static HosPointer game_pointer = HOS_POINTER_INIT;
/* The cursor over the game's window, in play and in the game's menus (not the Insert menu), is shown until the pads or
   the keys are used (nn_hid.c: hos_player_input_ns) and again once the mouse is (moved or a button pressed): a player on
   a controller sees it only until the first input, and a mouse at rest takes no part in the menus (no pointing or clicks
   while hidden). It hides after the mouse has been still for the idle delay while the window is in front, too, unless
   the Insert menu or a game menu has the pointer (their clicks need it shown); coming back to the window starts that
   delay again. The wheel works hidden too, and does not show it: a button held (R, for the item choice) counts as the
   pad in use, and hid the cursor again at each notch. gm_mx, gm_my: the last point a move counted at, in screen
   coordinates */
int64_t hos_player_input_ns(void);
static volatile LONG gm_shown = 1, gm_mx = -1, gm_my = -1;
static volatile LONG64 gm_mouse_ns;
/* (the idle delay: 2.5 s, long enough to find the pointer again after reading a screen and short enough that it is gone
   before it is in the way. The window's timer asks every 250 ms, so the hide lands within it) */
#define GM_IDLE_HIDE_NS 2500000000LL
static void gm_mouse_used(void) { InterlockedExchange64(&gm_mouse_ns, (LONG64)hos_now_ns()); InterlockedExchange(&gm_shown, 1); }
static int gm_cursor_shown(void) {
    if (gm_shown && hos_player_input_ns() > InterlockedCompareExchange64(&gm_mouse_ns, 0, 0)) InterlockedExchange(&gm_shown, 0);
    return (int)gm_shown;
}
/* The idle delay, asked by the window's timer and WM_SETCURSOR: the window thread only, where the mouse's use is stamped
   and the menus' state is current (gm_cursor_shown is asked on the game's thread too). Coming back in front starts the
   delay again, and shows a cursor only the delay had hidden: not one the pads or keys hid, nor a game menu's (hidden till
   the mouse is used there). The free cursor only: the capture's own Hide, and its camera motion, are no idle use */
static int gm_focused;
static void gm_focus_changed(int focused) {
    if (focused && !gm_focused && !game_menu_open && hos_player_input_ns() <= InterlockedCompareExchange64(&gm_mouse_ns, 0, 0))
        gm_mouse_used();
    gm_focused = focused;
}
static void gm_idle_tick(HWND w) {
    const int focused = GetForegroundWindow() == w;
    gm_focus_changed(focused);
    if (focused && gm_shown && !menu_open && !game_menu_open && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) &&
        (LONG64)hos_now_ns() - InterlockedCompareExchange64(&gm_mouse_ns, 0, 0) >= GM_IDLE_HIDE_NS)
        InterlockedExchange(&gm_shown, 0);
}
/* Whether a move to (x, y) is the mouse used, from the last point one counted at (ax, ay). While the cursor is shown any
   other point is. While it is hidden only one more than slack pixels away: a bumped desk or a sensor's noise does not
   bring it back in a cutscene. In screen coordinates, so the WM_MOUSEMOVE Windows sends when the window moves or
   resizes under a cursor at rest (F11, a DPI change: its client point changes, its screen point does not) is no move */
static int gm_move_counts(int shown, LONG x, LONG y, LONG ax, LONG ay, LONG slack) {
    const LONG dx = x > ax ? x - ax : ax - x, dy = y > ay ? y - ay : ay - y;
    return shown ? dx || dy : dx > slack || dy > slack;
}


/* (longshot, MkwVkHost.ui_hits, version 100) where a click in the game's picture is the UI's: its windows open there and an
   open dropdown's options, as last drawn, in the pixels of a picture ui_hits_w x ui_hits_h. Each press and the wheel are
   tested at their own point, once, as they come (a click before the next frame is still the window's by where it is),
   and the owner chosen then goes on through the capture and the mailboxes. Not while the camera has the mouse: its
   cursor is hidden, and every click is the camera's. The presenting thread tells; the window's thread reads */
static SRWLOCK ui_hits_lock = SRWLOCK_INIT;
static float (*ui_hits_rect)[4];   /* every one the UI gave: grown to fit, never shrunk */
static uint32_t ui_hits_n, ui_hits_cap, ui_hits_w, ui_hits_h;
static uint32_t ui_held;   /* the buttons whose press was the UI's: their release is its too */
static int ui_waiting;   /* the UI has not answered a press it read yet (ui_hits_lock: told with the rectangles that answer) */
static int64_t ui_press_ns;   /* when the last press was given to the UI (hos_now_ns; window-thread only) */
#define UI_ANSWER_NS 250000000LL   /* (a UI that has not answered in this long: a stalled one; clicks go on as before) */
void hos_display_ui_hits(const float *rects, uint32_t n, uint32_t width, uint32_t height, uint32_t waiting) {
    if (!rects) n = 0;
    AcquireSRWLockExclusive(&ui_hits_lock);   /* (the rectangles and the answer together: a click sees both or neither) */
    if (n > ui_hits_cap) {   /* (all of them, however many windows the mods have open: none dropped) */
        void *grown = realloc(ui_hits_rect, (size_t)n * sizeof *ui_hits_rect);
        if (grown) ui_hits_rect = (float (*)[4])grown, ui_hits_cap = n;
        else n = ui_hits_cap;
    }
    for (uint32_t i = 0; i < n; i++)
        for (int j = 0; j < 4; j++) ui_hits_rect[i][j] = rects[i * 4 + j];
    ui_hits_n = n, ui_hits_w = width, ui_hits_h = height;
    ui_waiting = waiting != 0;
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
/* one look at the UI's state for a press at a point of the client area (cw x ch), the mouse free: over one of its
   windows (the return), and, in `due` when asked, whether its answer to a press it was given is still to come (read,
   not yet ticked: a press on a window that takes the focus, whose rectangles come with the next frame; or not read
   yet), so a left click that misses is still its, never the camera's, and the click that takes that focus away reaches
   it. Both from one snapshot: the answer and the rectangles it brings are told together */
static int ui_hit(POINT at, LONG cw, LONG ch, int *due) {
    if (due) *due = 0;
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) || cw <= 0 || ch <= 0) return 0;
    int hit = 0;
    AcquireSRWLockShared(&ui_hits_lock);
    const float x = (float)at.x * (float)ui_hits_w / (float)cw, y = (float)at.y * (float)ui_hits_h / (float)ch;
    for (uint32_t i = 0; i < ui_hits_n && !hit; i++) {
        const float *r = ui_hits_rect[i];
        hit = x >= r[0] && x < r[2] && y >= r[1] && y < r[3];
    }
    if (due && !hit)
        *due = hos_now_ns() - ui_press_ns < UI_ANSWER_NS && (ui_waiting || hos_pointer_pending_press(&pointer));
    ReleaseSRWLockShared(&ui_hits_lock);
    return hit;
}
/* the UI owns a press or the wheel at client point `at`: the Insert menu is open, or it is over one of its windows;
   `due`, when asked: a left click there is still its, its answer to the last one to come (ui_hit) */
static int ui_owns_at(HWND w, POINT at, int *due) {
    RECT rc;
    if (due) *due = 0;
    return menu_open || (GetClientRect(w, &rc) && ui_hit(at, rc.right, rc.bottom, due));
}
/* the same at a button message's point (its lp: client coordinates) */
static int ui_owns(HWND w, LPARAM lp, int *due) {
    const POINT at = {(short)LOWORD(lp), (short)HIWORD(lp)};
    return ui_owns_at(w, at, due);
}

/* Publish client coordinates on the DPI-aware window thread, including the exact button event point. A press, a release
   and the wheel go to the UI's mailbox when `to_ui` (its owner, chosen once at the event), else to the game menu's: never
   both */
static void pointer_publish_to(HWND w, POINT at, uint32_t pressed, uint32_t released, int wheel, int to_ui) {
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return;
    RECT rc = {0};
    POINT screen = at;
    const int valid = GetClientRect(w, &rc) && ClientToScreen(w, &screen);
    const int over = valid && WindowFromPoint(screen) == w;
    MkwVkPointer sample = {0};
    sample.x = at.x, sample.y = at.y, sample.width = rc.right, sample.height = rc.bottom;
    static POINT last_screen;
    static uint32_t moves;
    if (valid && (!moves || screen.x != last_screen.x || screen.y != last_screen.y)) last_screen = screen, moves++;
    sample.moves = moves;
    sample.held = ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) ? HOS_MOUSE_LEFT : 0) |
                  ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) ? HOS_MOUSE_RIGHT : 0) |
                  ((GetAsyncKeyState(VK_MBUTTON) & 0x8000) ? HOS_MOUSE_MIDDLE : 0) |
                  ((GetAsyncKeyState(VK_XBUTTON1) & 0x8000) ? HOS_MOUSE_X1 : 0) |
                  ((GetAsyncKeyState(VK_XBUTTON2) & 0x8000) ? HOS_MOUSE_X2 : 0);
    const int inside = at.x >= 0 && at.y >= 0 && at.x < rc.right && at.y < rc.bottom;
    const int active = valid && !IsIconic(w) && GetForegroundWindow() == w &&
                       ((inside && over) || GetCapture() == w);
    sample.pressed = to_ui ? pressed : 0, sample.released = to_ui ? released : 0, sample.wheel = to_ui ? wheel : 0;
    hos_pointer_publish(&pointer, sample, active);
    sample.pressed = to_ui ? 0 : pressed, sample.released = 0, sample.wheel = to_ui ? 0 : wheel;
    hos_pointer_publish(&game_pointer, sample, active && game_menu_open && !menu_open);
}
/* A press or the wheel there: the UI's while the Insert menu is open, else the game menu's */
static void pointer_publish_at(HWND w, POINT at, uint32_t pressed, int wheel) {
    pointer_publish_to(w, at, pressed, 0, wheel, menu_open);
}

/* Moving/resizing with a stationary cursor also changes its client point. */
static void pointer_update_to(HWND w, uint32_t pressed, uint32_t released, int wheel, int to_ui) {
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return;   /* mouse_capture cleared both mailboxes on entry */
    POINT at = {0};
    if (!GetCursorPos(&at) || !ScreenToClient(w, &at)) {
        hos_pointer_reset(&pointer);
        hos_pointer_reset(&game_pointer);
        return;
    }
    pointer_publish_to(w, at, pressed, released, wheel, to_ui);
}
static void pointer_update(HWND w, uint32_t pressed, int wheel) { pointer_update_to(w, pressed, 0, wheel, menu_open); }

static HANDLE renderer_up;
static int fullscreen;
static WINDOWPLACEMENT windowed_place;
static MkwVkMonitor window_monitors[HOS_MONITOR_MAX];
static HMONITOR window_monitor_handles[HOS_MONITOR_MAX];
static int window_monitor_count;
static void
mouse_capture(HWND w,int on);

/* The monitor driver's DeviceString can be "Generic PnP Monitor" even when EDID supplies a model.
   Match the target's interface path, never its model name or current enumeration ordinal. */
static int monitor_friendly_name(const WCHAR *id,char *out,int size) {
    for (int attempt=0;attempt<3;attempt++) {
        UINT32 paths=0,modes=0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&paths,&modes)!=ERROR_SUCCESS || !paths) return 0;
        DISPLAYCONFIG_PATH_INFO *p=calloc(paths,sizeof *p);
        DISPLAYCONFIG_MODE_INFO *m=calloc(modes?modes:1,sizeof *m);
        if (!p || !m) { free(p); free(m); return 0; }
        LONG status=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&paths,p,&modes,m,NULL);
        if (status==ERROR_INSUFFICIENT_BUFFER) { free(p); free(m); continue; }
        int found=0;
        if (status==ERROR_SUCCESS) for (UINT32 i=0;i<paths;i++) {
            DISPLAYCONFIG_TARGET_DEVICE_NAME target={0};
            target.header.type=DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            target.header.size=sizeof target;
            target.header.adapterId=p[i].targetInfo.adapterId;
            target.header.id=p[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&target.header)==ERROR_SUCCESS &&
                !lstrcmpiW(id,target.monitorDevicePath) && target.monitorFriendlyDeviceName[0]) {
                found=WideCharToMultiByte(CP_UTF8,0,target.monitorFriendlyDeviceName,-1,out,size,NULL,NULL)!=0;
                break;
            }
        }
        free(p); free(m);
        return found;
    }
    return 0; /* Display hotplug kept changing the required buffers. */
}

static BOOL CALLBACK collect_monitor(HMONITOR mon,HDC dc,LPRECT rect,LPARAM data) {
    (void)dc; (void)rect; (void)data;
    if (window_monitor_count==HOS_MONITOR_MAX) return FALSE;
    MONITORINFOEXW mi={0}; DISPLAY_DEVICEW device={0};
    mi.cbSize=sizeof mi; device.cb=sizeof device;
    if (!GetMonitorInfoW(mon,(MONITORINFO *)&mi)) return TRUE;
    /* EDD_GET_DEVICE_INTERFACE_NAME returns a monitor interface path, not DISPLAY1's current ordinal. */
    if (!EnumDisplayDevicesW(mi.szDevice,0,&device,1) || !device.DeviceID[0]) return TRUE;
    MkwVkMonitor item={0};
    if (!WideCharToMultiByte(CP_UTF8,0,device.DeviceID,-1,item.id,sizeof item.id,NULL,NULL)) return TRUE;
    if (!monitor_friendly_name(device.DeviceID,item.name,sizeof item.name) &&
        !WideCharToMultiByte(CP_UTF8,0,device.DeviceString,-1,item.name,sizeof item.name,NULL,NULL)) return TRUE;
    item.width=mi.rcMonitor.right-mi.rcMonitor.left; item.height=mi.rcMonitor.bottom-mi.rcMonitor.top;
    item.flags=(mi.dwFlags&MONITORINFOF_PRIMARY)?HOS_MONITOR_PRIMARY:0;
    if (hwnd && mon==MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST)) item.flags|=HOS_MONITOR_CURRENT;
    window_monitor_handles[window_monitor_count]=mon;
    window_monitors[window_monitor_count++]=item;
    return TRUE;
}
static void refresh_monitors(void) {
    window_monitor_count=0;
    EnumDisplayMonitors(NULL,NULL,collect_monitor,0);
    hos_monitor_publish(window_monitors,window_monitor_count,hwnd!=NULL);
}
void hos_monitor_prepare(void) { refresh_monitors(); }
static HMONITOR fullscreen_target(HWND w) {
    char wanted[512]; hos_monitor_wanted(wanted);
    int pick=hos_monitor_find(window_monitors,window_monitor_count,wanted);
    return pick>=0?window_monitor_handles[pick]:MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST);
}

/* Whether the fullscreen window is the framed one now (HOS_FULLSCREEN_FRAMED, and its mark was taken): what the window
   procedure goes by, not the switch, which the plain fallback window also runs under. The window thread's alone. */
static int framed_fullscreen;
/* HOS_FULLSCREEN_FRAMED (fullscreen_style.h): read once, said once when it asks for anything */
static int fullscreen_framed(void) {
    static int mode = -1;
    if (mode < 0) {
        mode = env_on_or("HOS_FULLSCREEN_FRAMED", 1) ? 1 : 0;   /* (on unless set off: 0, off, false, no) */
        hos_log(mode ? "display: framed fullscreen: the fullscreen window keeps its caption's style, with no frame area (HOS_FULLSCREEN_FRAMED=0: plain)"
                     : "display: HOS_FULLSCREEN_FRAMED=0: the fullscreen window is the plain borderless one");
    }
    return mode;
}
/* The framed fullscreen window drawn by the desktop (another window over it, Alt+Tab): square corners and no border line,
   as the plain one; back to Windows' own when it is a window again. Where dwmapi has no such attribute nothing happens. */
static void fullscreen_frame_plain(HWND w, int on) {
    static HRESULT (WINAPI *set_attribute)(HWND, DWORD, LPCVOID, DWORD);
    static int looked;
    if (!looked) {
        looked = 1;
        const HMODULE dwm = LoadLibraryExA("dwmapi.dll", NULL, 0x00000800);   /* (LOAD_LIBRARY_SEARCH_SYSTEM32: Windows' own only) */
        if (dwm) set_attribute = (HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD))(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
    }
    if (!set_attribute) return;
    const DWORD corner = on ? 1 : 0;                       /* DWMWCP_DONOTROUND : DWMWCP_DEFAULT */
    const DWORD border = on ? 0xFFFFFFFEu : 0xFFFFFFFFu;   /* DWMWA_COLOR_NONE : DWMWA_COLOR_DEFAULT */
    set_attribute(w, 33, &corner, sizeof corner);          /* DWMWA_WINDOW_CORNER_PREFERENCE */
    set_attribute(w, 34, &border, sizeof border);          /* DWMWA_BORDER_COLOR */
}

static void set_fullscreen(HWND w, int on) {
    if (!on && !fullscreen) return;
    const LONG style = GetWindowLongA(w, GWL_STYLE);
    if (on) {
        MONITORINFO mi;
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoA(fullscreen_target(w), &mi)) return;
        RECT current;
        if (fullscreen && GetWindowRect(w,&current) && EqualRect(&current,&mi.rcMonitor)) return;
        if (!fullscreen) {
            windowed_place.length = sizeof windowed_place;
            if (!GetWindowPlacement(w,&windowed_place)) return;
        }
        const int framed=fullscreen_framed();
        const LONG fullscreen_style=(LONG)hos_fullscreen_style(style,WS_OVERLAPPEDWINDOW,framed);
        SetWindowLongA(w,GWL_STYLE,fullscreen_style);
        if (GetWindowLongA(w,GWL_STYLE)!=fullscreen_style) {
            hos_log("display: fullscreen style request failed");
            return;
        }
        const int was_fullscreen=fullscreen, was_framed=framed_fullscreen;
        framed_fullscreen=framed;   /* (before the move: its WM_NCCALCSIZE is the framed window's already) */
        fullscreen=1; /* re-entrant WM_DPICHANGED must not apply a windowed suggested rectangle */
        if (!SetWindowPos(w,HWND_TOP,mi.rcMonitor.left,mi.rcMonitor.top,mi.rcMonitor.right-mi.rcMonitor.left,
                          mi.rcMonitor.bottom-mi.rcMonitor.top,SWP_NOOWNERZORDER|SWP_FRAMECHANGED)) {
            SetWindowLongA(w,GWL_STYLE,style);
            fullscreen=was_fullscreen;
            framed_fullscreen=was_framed;
            hos_log("display: fullscreen monitor request failed (%lu)",(unsigned long)GetLastError());
            return;
        }
        fullscreen=1;
        if (framed && !SetPropA(w,HOS_FS_FRAMED_PROP,(HANDLE)1)) {
            /* (unmarked, the Insert menu's row would read its caption as a window: the plain fullscreen window instead) */
            hos_log("display: the framed fullscreen window could not be marked (%lu): the plain one",(unsigned long)GetLastError());
            framed_fullscreen=0;
            SetWindowLongA(w,GWL_STYLE,style&~WS_OVERLAPPEDWINDOW);
            SetWindowPos(w,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
        } else if (framed) fullscreen_frame_plain(w,1);
    } else {
        SetWindowLongA(w, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        fullscreen=0;
        if (GetWindowLongA(w,GWL_STYLE)!=(style|WS_OVERLAPPEDWINDOW) || !SetWindowPlacement(w,&windowed_place)) {
            SetWindowLongA(w,GWL_STYLE,style);
            fullscreen=1;
            hos_log("display: restoring window placement failed (%lu)",(unsigned long)GetLastError());
            return;
        }
        fullscreen=0;
        if (!SetWindowPos(w, NULL, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED))
            hos_log("display: refreshing restored window frame failed (%lu)",(unsigned long)GetLastError());
        /* (the mark goes last: until here the Insert menu's row still reads fullscreen, as on a failed restore above) */
        RemovePropA(w,HOS_FS_FRAMED_PROP);
        if (framed_fullscreen) fullscreen_frame_plain(w,0);
        framed_fullscreen=0;
    }
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) { mouse_capture(w,0); mouse_capture(w,1); }
    refresh_monitors();
    hos_log("display: %s", on ? "fullscreen (F11 for a window)" : "windowed");
}

static void dpi_aware_thread(void) {
    if (env_on("HOS_DPI_UNAWARE")) return;
    typedef void *(WINAPI * SetCtx)(void *);
    SetCtx set = (SetCtx)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetThreadDpiAwarenessContext");
    if (set) set((void *)(intptr_t)-4);
}

static UINT window_dpi(HWND w) {
    typedef UINT(WINAPI * GetDpi)(HWND);
    GetDpi get = (GetDpi)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForWindow");
    const UINT dpi = get ? get(w) : 96;
    return dpi ? dpi : 96;
}

/* WM_MOUSEMOVE, also under the Insert menu: a click that closes it leaves the cursor shown. 4 pixels of slack at 96 dpi */
static void gm_mouse_moved(HWND w) {
    const DWORD at = GetMessagePos();
    const LONG x = (short)LOWORD(at), y = (short)HIWORD(at);
    if (!gm_move_counts(gm_cursor_shown(), x, y, gm_mx, gm_my, MulDiv(4, (int)window_dpi(w), 96))) return;
    gm_mx = x, gm_my = y;
    gm_mouse_used();
}

/* game/game.h: the builder's clip_cursor (1 held, 0 not, -1 no builder that serves it) */
int game_builder_clip_cursor(int on);
/* whether the game asked the builder for the cursor's clip (its own ClipCursor refused): let go with the capture, answered
   or not (an answer that came late may have clipped it; the builder lets go only its own clip) */
static int builder_clip;

static void mouse_capture(HWND w, int on) {
    if (on && HOS_SETTING(mouse_camera, 0) == 2) return;   /* (Mouse camera Off: the mouse plays no part) */
    if (on == __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&mouse_captured, on, __ATOMIC_RELAXED);
    InterlockedExchange(&mouse_dx, 0);
    InterlockedExchange(&mouse_dy, 0);
    if (on) esc_had_capture = 0;   /* (captured again: Esc's note is spent) */
    if (on) {
        hos_pointer_reset(&pointer);
        hos_pointer_reset(&game_pointer);
        if (pointer_tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE | TME_CANCEL, w, 0};
            TrackMouseEvent(&t);
            pointer_tracking = 0;
        }
        RECT rc;
        GetClientRect(w, &rc);
        MapWindowPoints(w, NULL, (POINT *)&rc, 2);
        if (!ClipCursor(&rc)) {
            /* (refused: the sandbox's AppContainer has no WINSTA_WRITEATTRIBUTES, error 5, and the cursor would run onto the
               other monitors; the builder holds it in this window for the game, its window in front alone) */
            const DWORD err = GetLastError();
            const int held = game_builder_clip_cursor(1);
            builder_clip = held != -1;
            static int told;
            if (!told) {
                told = 1;
                hos_log("display: the cursor's clip refused (error %lu): %s", (unsigned long)err,
                        held == 1 ? "held by the builder" : "not held: it can leave the window");
            }
        }
        if (!cursor_hidden) { ShowCursor(FALSE); cursor_hidden = 1; }
    } else {
        ClipCursor(NULL);
        if (builder_clip) { game_builder_clip_cursor(0); builder_clip = 0; }
        if (cursor_hidden) { ShowCursor(TRUE); cursor_hidden = 0; }
        /* (the free cursor's idle delay starts now: after the pads' rule is asked, so a pad used while captured still hides it) */
        if (gm_cursor_shown()) InterlockedExchange64(&gm_mouse_ns, (LONG64)hos_now_ns());
    }
    pointer_update(w, 0, 0);
}

/* the cursor hidden now while it is over the window (not at the next move's WM_SETCURSOR) */
static void gm_cursor_off(HWND w) {
    POINT p;
    RECT rc;
    if (GetCursorPos(&p) && ScreenToClient(w, &p) && GetClientRect(w, &rc) && PtInRect(&rc, p)) SetCursor(NULL);
}

/* (longshot, MkwVkHost.cursor, version 88) the cursor's shape UI asks for over what is under the pointer (gpu/vk/ui_draw.h's
   MKW_UI_CURSOR_*: the arrow, a hand over what a click works, an I-beam over a text field...): kept here, set by
   WM_SETCURSOR over the client area while the cursor shows; a change is set at once by WM_APP + 16. The system's cursors,
   each loaded once. The presenting thread asks, only when the shape changed; the window's thread sets it */
static volatile LONG cursor_shape;
void hos_display_cursor(uint32_t shape) {
    if (InterlockedExchange(&cursor_shape, (LONG)shape) != (LONG)shape && hwnd) PostMessageA(hwnd, WM_APP + 16, 0, 0);
}
static HCURSOR cursor_of(LONG shape) {
    if (shape == 9) return NULL;   /* (MKW_UI_CURSOR_NONE: hidden, the pause map's own cursor shown in its place) */
    static const LPCTSTR ids[] = {IDC_ARROW, IDC_HAND, IDC_IBEAM, IDC_NO, IDC_SIZEWE, IDC_SIZENS, IDC_SIZENWSE, IDC_SIZEALL,
                                  IDC_CROSS};   /* (in MKW_UI_CURSOR_*'s order) */
    static HCURSOR loaded[sizeof ids / sizeof ids[0]];
    if (shape < 0 || shape >= (LONG)(sizeof ids / sizeof ids[0])) shape = 0;
    if (!loaded[shape]) loaded[shape] = LoadCursor(NULL, ids[shape]);
    return loaded[shape];
}
/* the shape set now while the cursor shows over the client area (not at the next move's WM_SETCURSOR) */
static void cursor_shape_now(HWND w) {
    POINT p;
    RECT rc;
    if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) || (!menu_open && !gm_cursor_shown()) ||
        GetForegroundWindow() != w) return;
    if (GetCursorPos(&p) && ScreenToClient(w, &p) && GetClientRect(w, &rc) && PtInRect(&rc, p))
        SetCursor(cursor_of(cursor_shape));
}
/* a menu opened (the Insert menu or the game's): the mouse let go (its capture kept for later); both closed: the capture
   back, if the window still has the focus */
static void menus_mouse(HWND w, int insert_open, int game_open) {
    const int was = menu_open || game_menu_open, now = insert_open || game_open, game_was = game_menu_open;
    const int insert_opened = insert_open && !menu_open;
    if ((insert_open && !menu_open) || (game_open && !game_was)) hos_input_clear_toggles();
    menu_open = insert_open, game_menu_open = game_open;
    InterlockedExchange(&game_menu_mouse, game_open && !insert_open);
    /* (hidden till used; a menu back within a second, a moment between its screens, keeps the cursor as it was) */
    static int64_t game_closed_ns;
    if (!game_open && game_was) game_closed_ns = hos_now_ns();
    if (game_open && !game_was && (!game_closed_ns || hos_now_ns() - game_closed_ns > 1000000000LL)) {
        POINT at = {0};
        GetCursorPos(&at);
        InterlockedExchange(&gm_shown, 0), gm_mx = at.x, gm_my = at.y;
    }
    if (now && !was) {
        /* (opened by Esc, which let it go) */
        captured_before_menu = __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) || (insert_open && esc_had_capture);
        esc_had_capture = 0;
        mouse_capture(w, 0);
    } else if (!now && was) {
        if (captured_before_menu && GetForegroundWindow() == w) mouse_capture(w, 1);
        captured_before_menu = 0;
    }
    /* (a game menu opened: its cursor hidden till the mouse is used, at once; the release above showed it) */
    if (game_open && !game_was && !insert_open) gm_cursor_off(w);
    if (insert_opened) cursor_shape_now(w);
    hos_pointer_reset(&pointer);
    hos_pointer_reset(&game_pointer);
    pointer_update(w, 0, 0);
}
static void menu_mouse(HWND w, int open, int opened_by_escape) {
    if (open == menu_open) return;
    if (!opened_by_escape) esc_had_capture = 0;
    menus_mouse(w, open, game_menu_open);
}

/* (game-core's menus.rs, the game's thread) one of the game's menus ran this frame */
void hos_mouse_game_menu(void) {
    const LONG64 before = InterlockedExchange64(&game_menu_seen_ns, (LONG64)hos_now_ns());
    if (!before && hwnd) PostMessageA(hwnd, WM_APP + 10, 1, 0);
}
/* (game-core's menus.rs, the game's thread) frames go on with none of the game's menus holding the mouse: closed now */
void hos_mouse_game_menu_gone(void) {
    const LONG64 seen = InterlockedCompareExchange64(&game_menu_seen_ns, 0, 0);
    if (seen && hwnd && InterlockedCompareExchange64(&game_menu_seen_ns, 0, seen) == seen) PostMessageA(hwnd, WM_APP + 11, 0, 0);
}
/* (game-core's menus.rs, the game's thread) the wheel's notches since the last call, for a screen that takes only the wheel
   and leaves the mouse as it is (the R button's item choice, in play: the mouse the camera's). Notches count only while
   such a screen reads them (a call in the last 200 ms): a wheel turned in play does not wait for the next one */
static volatile LONG play_wheel;
static volatile LONG64 play_wheel_ns;
int hos_mouse_wheel_take(void) {
    InterlockedExchange64(&play_wheel_ns, (LONG64)hos_now_ns());
    const LONG wl = InterlockedExchange(&play_wheel, 0);
    if (!hwnd || menu_open || GetForegroundWindow() != hwnd) return 0;
    if (wl % WHEEL_DELTA) InterlockedExchangeAdd(&play_wheel, wl % WHEEL_DELTA);
    return wl / WHEEL_DELTA;
}
/* (the game side's mouse::left_held) the left mouse button held now */
int hos_mouse_left_held(void) { return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0; }
/* the free mouse over the game's menus: its position (client pixels) and the window's size, the buttons pressed
   (HOS_MOUSE_*) and the wheel's notches since the last call. 0 when the Insert menu has it or it is outside the window;
   2 while the cursor is hidden: the wheel only (no presses; the position is not one to point with) */
int hos_mouse_game_pointer(int *x, int *y, int *w, int *h, uint32_t *pressed, int *wheel) {
    *pressed = 0, *wheel = 0;
    MkwVkPointer sample = {0};
    const int active = hos_pointer_take(&game_pointer, &sample);
    *x = sample.x, *y = sample.y, *w = sample.width, *h = sample.height;
    if (!active) return 0;
    const int shown = gm_cursor_shown();
    if (shown) *pressed = sample.pressed;
    *wheel = sample.wheel;
    return shown ? 1 : 2;
}
/* A mouse button's message (down or up): its HOS_MOUSE_* bit, the side buttons' (Mouse 4, Mouse 5) by its wParam; 0 for
   another message */
static uint32_t button_bit(UINT msg, WPARAM wp) {
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) return HOS_MOUSE_LEFT;
    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) return HOS_MOUSE_RIGHT;
    if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) return HOS_MOUSE_MIDDLE;
    if (msg != WM_XBUTTONDOWN && msg != WM_XBUTTONUP) return 0;
    return GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? HOS_MOUSE_X1 : GET_XBUTTON_WPARAM(wp) == XBUTTON2 ? HOS_MOUSE_X2 : 0;
}
static void game_menu_press(LPARAM lp, LONG bit) {
    const POINT at = {(short)LOWORD(lp), (short)HIWORD(lp)};
    gm_mouse_used();
    pointer_publish_at(hwnd, at, (uint32_t)bit, 0);
}
static void menu_press(HWND w, LPARAM lp, LONG bit) {   /* (a click the UI owns (ui_owns): the Insert menu's or a UI window's) */
    const POINT at = {(short)LOWORD(lp), (short)HIWORD(lp)};
    gm_mouse_used();   /* (the mouse used, as on Linux: a click that closes the menu leaves the cursor shown, its idle delay anew) */
    SetCapture(w);   /* a drag past the window edge still reaches it */
    ui_held |= (uint32_t)bit;   /* (its release is the UI's too) */
    ui_press_ns = hos_now_ns();   /* (its answer due: ui_hit) */
    pointer_publish_to(w, at, (uint32_t)bit, 0, 0, 1);
}
/* a button let go: its release to the UI when the press was its (or the Insert menu is open), latched, so a press and its
   release between two of the renderer's reads are both seen */
static void pointer_release(HWND w, uint32_t bit) {
    const int ui = menu_open || (ui_held & bit) != 0;
    ui_held &= ~bit;
    pointer_update_to(w, 0, ui ? bit : 0, 0, ui);
}
/* (longshot) the clipboard's first line into the Insert menu's text field that has the keyboard (Ctrl+V, Shift+Insert, or the
   menu's own Paste: WM_APP + 12), as typed: its characters as code points, a pair of UTF-16 halves as one */
void hos_text_paste(uint32_t c);   /* rx_backend.c: clipboard provenance survives Keyboard Auto/Off */
static uint32_t clipboard_line(HWND w, uint32_t *out, uint32_t max) {   /* (also a pop-out window's paste) */
    uint32_t n = 0;
    if (!OpenClipboard(w)) return 0;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *t = data ? (const WCHAR *)GlobalLock(data) : NULL;
    for (size_t i = 0; t && t[i] && t[i] != '\r' && t[i] != '\n' && n < max; i++) {
        uint32_t c = t[i];
        if (c >= 0xD800 && c < 0xDC00 && t[i + 1] >= 0xDC00 && t[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (t[++i] - 0xDC00);
        out[n++] = c;
    }
    if (t) GlobalUnlock(data);
    CloseClipboard();
    return n;
}
static void paste_clipboard(HWND w) {
    uint32_t c[256];   /* (rx_backend.c's TEXT_QUEUE: no more is taken) */
    const uint32_t n = hos_text_focus() ? clipboard_line(w, c, 256) : 0;
    for (uint32_t i = 0; i < n; i++) hos_text_paste(c[i]);
}
void hos_display_paste(void) {
    if (hwnd) PostMessageA(hwnd, WM_APP + 12, 0, 0);
}
/* (longshot, UI's text fields: rx_backend.c's version 66) the input method's composition read as the player types it
   (shown in the field, not in the input method's own window), what it gives typed (as code points: the window is an ANSI
   one, whose WM_CHAR drops a double-byte character), its windows placed by the field's caret, and the clipboard written */
void hos_text_compose(const char *utf8, int caret_chars);
int hos_text_area(float out[4]);
char *hos_clipboard_take(void);
void hos_display_text_area(void) {
    if (hwnd) PostMessageA(hwnd, WM_APP + 14, 0, 0);
}
void hos_display_clipboard(void) {
    if (hwnd) PostMessageA(hwnd, WM_APP + 15, 0, 0);
}
static struct {
    int tried;
    HIMC(WINAPI *get)(HWND);
    BOOL(WINAPI *release)(HWND, HIMC);
    LONG(WINAPI *string)(HIMC, DWORD, LPVOID, DWORD);
    BOOL(WINAPI *window)(HIMC, LPCOMPOSITIONFORM);
    BOOL(WINAPI *candidate)(HIMC, LPCANDIDATEFORM);
} imm;
static int imm_ready(void) {
    if (!imm.tried) {
        imm.tried = 1;
        HMODULE m = LoadLibraryExA("imm32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) {
            *(FARPROC *)&imm.get = GetProcAddress(m, "ImmGetContext");
            *(FARPROC *)&imm.release = GetProcAddress(m, "ImmReleaseContext");
            *(FARPROC *)&imm.string = GetProcAddress(m, "ImmGetCompositionStringW");
            *(FARPROC *)&imm.window = GetProcAddress(m, "ImmSetCompositionWindow");
            *(FARPROC *)&imm.candidate = GetProcAddress(m, "ImmSetCandidateWindow");
        }
    }
    return imm.get && imm.release && imm.string;
}
/* one of the composition's strings (GCS_COMPSTR, GCS_RESULTSTR) as UTF-8 into out (cut at a character), its length in
   UTF-16 units into *units */
static void imm_text(HIMC c, DWORD which, char *out, int max, int *units) {
    WCHAR w[128];
    const LONG bytes = imm.string(c, which, w, sizeof w);
    const int n = bytes > 0 ? (int)(bytes / 2) : 0;
    *units = n;
    const int got = n ? WideCharToMultiByte(CP_UTF8, 0, w, n, out, max - 1, NULL, NULL) : 0;
    out[got > 0 ? got : 0] = 0;
}
/* WM_IME_COMPOSITION while a field has the keyboard: 1 when it was taken (the composition the field's; the result typed) */
static int ime_composition(HWND w, LPARAM lp) {
    if (!hos_text_focus() || !imm_ready()) return 0;
    HIMC c = imm.get(w);
    if (!c) return 0;
    char text[256];
    int units = 0;
    if (lp & GCS_RESULTSTR) {
        WCHAR r[128];
        const LONG bytes = imm.string(c, GCS_RESULTSTR, r, sizeof r);
        for (int i = 0, n = bytes > 0 ? (int)(bytes / 2) : 0; i < n; i++) {
            uint32_t ch = r[i];
            if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < n && r[i + 1] >= 0xDC00 && r[i + 1] < 0xE000)
                ch = 0x10000 + ((ch - 0xD800) << 10) + (r[++i] - 0xDC00);
            hos_text_put(ch);
        }
        hos_text_compose(NULL, -1);
    }
    if (lp & GCS_COMPSTR) {
        imm_text(c, GCS_COMPSTR, text, sizeof text, &units);
        const LONG at = (lp & GCS_CURSORPOS) ? imm.string(c, GCS_CURSORPOS, NULL, 0) : -1;
        hos_text_compose(text, at >= 0 && at <= units ? (int)at : -1);   /* (UTF-16 units: a character each, but for a pair) */
    }
    imm.release(w, c);
    return 1;
}
/* WM_APP + 14: the input method's composition and candidate windows by the field's caret */
static void ime_place(HWND w) {
    float f[4];
    if (!hos_text_area(f) || !imm_ready() || !imm.window) return;
    RECT r;
    GetClientRect(w, &r);
    const LONG cw = r.right - r.left, ch = r.bottom - r.top;
    HIMC c = imm.get(w);
    if (!c) return;
    COMPOSITIONFORM cf = {CFS_POINT, {(LONG)(f[0] * cw), (LONG)(f[3] * ch)}, {0, 0, 0, 0}};
    imm.window(c, &cf);
    if (imm.candidate) {
        CANDIDATEFORM cand = {0, CFS_EXCLUDE, {(LONG)(f[0] * cw), (LONG)(f[3] * ch)},
                              {(LONG)(f[0] * cw), (LONG)(f[1] * ch), (LONG)(f[2] * cw) + 1, (LONG)(f[3] * ch)}};
        imm.candidate(c, &cand);
    }
    imm.release(w, c);
}
/* WM_APP + 15: the text UI copied on the clipboard, as UTF-16 */
static void clipboard_write(HWND w) {
    char *t = hos_clipboard_take();
    const int n = t ? MultiByteToWideChar(CP_UTF8, 0, t, -1, NULL, 0) : 0;
    HGLOBAL g = n > 0 ? GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(WCHAR)) : NULL;
    WCHAR *wt = g ? (WCHAR *)GlobalLock(g) : NULL;
    if (wt) {
        MultiByteToWideChar(CP_UTF8, 0, t, -1, wt, n);
        GlobalUnlock(g);
        if (OpenClipboard(w)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL;   /* (the system's now) */
            CloseClipboard();
        }
    }
    if (g) GlobalFree(g);
    free(t);
}

/* The first game frame asks the window thread to reveal the window. */
static LONG launcher_window_hidden;
void hos_display_first_frame(void) {
    if (__atomic_load_n(&launcher_window_hidden, __ATOMIC_RELAXED) &&
        __atomic_exchange_n(&launcher_window_hidden, 0, __ATOMIC_RELAXED))
        PostMessageA(hwnd, WM_APP + 13, 0, 0);
}

static void show_game_window(HWND window) {
    if (env_on("HOS_WINDOW_NOACTIVATE"))
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    else
        ShowWindow(window, SW_SHOW);
}

/* Group 1 is the shell icon. Use group 2 for each window icon size, reloading on a DPI change. */
static void set_window_icons(HWND w, UINT dpi) {
    static HICON owned[2];
    static const WPARAM kind[] = {ICON_SMALL, ICON_BIG};
    static const int pixels[] = {16, 32};
    HMODULE exe = GetModuleHandleA(NULL);
    for (unsigned i = 0; i < 2; ++i) {
        HICON next = NULL;
        if (dpi) {
            const int size = MulDiv(pixels[i], (int)dpi, 96);
            next = (HICON)LoadImageA(exe, MAKEINTRESOURCEA(2), IMAGE_ICON, size, size, 0);
            if (!next) continue;   /* a build with the old, shared class icon only */
        } else if (!owned[i]) continue;
        SendMessageA(w, WM_SETICON, kind[i], (LPARAM)next);
        if (owned[i]) DestroyIcon(owned[i]);
        owned[i] = next;
    }
}

static void popouts_sync(void);   /* (the pop-out windows, at the end of the file) */

/* (host/game_host.h) the Insert menu's Restart now and Quit, to the window's thread */
/* (game_host.h: the output sizes the game offers, api::services::output) */
int hos_screen_primary(int *width, int *height) {
    const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return hos_monitor_screen_size(width, height);
    *width = w, *height = h;
    return 1;
}
int hos_screen_mode(int index, int *width, int *height) {
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    /* (the primary's modes before there is a window) */
    const int known = hwnd && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&mi);
    DEVMODEW m;
    memset(&m, 0, sizeof m);
    m.dmSize = sizeof m;
    if (index < 0 || !EnumDisplaySettingsW(known ? mi.szDevice : NULL, (DWORD)index, &m)) return 0;
    *width = (int)m.dmPelsWidth, *height = (int)m.dmPelsHeight;
    return 1;
}
int hos_window_menu_mouse(int free, int esc_opened) {
    if (!hwnd) return 0;
    PostMessageA(hwnd, WM_APP + 8, free != 0, free && esc_opened);
    return 1;
}
void hos_window_restart(void) { if (hwnd) PostMessageA(hwnd, WM_APP + 9, 0, 0); }
void hos_window_quit(void) { if (hwnd) PostMessageA(hwnd, WM_CLOSE, 0, 0); }

static DWORD foreground_pid(void) {
    HWND front = GetForegroundWindow();
    DWORD pid = 0;
    if (front) GetWindowThreadProcessId(front, &pid);
    return pid;
}

static void log_managed_reveal(void) {
    const DWORD pid = foreground_pid(), ours = GetCurrentProcessId();
    hos_log("display: managed first reveal (foreground process %lu, game process %lu)",
            (unsigned long)pid, (unsigned long)ours);
}

static LRESULT CALLBACK wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    static int restart_waiting_for_enter;
    switch (msg) {
    case WM_APP + 17:   /* (longshot: the pop-out windows asked changed, MkwVkHost.popouts) */
        popouts_sync();
        return 0;
    case WM_MOUSEMOVE: {
        if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) return 0;
        gm_mouse_moved(w);
        if (!pointer_tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, w, 0};
            pointer_tracking = TrackMouseEvent(&t) != 0;
        }
        pointer_update(w, 0, 0);
        return 0;
    }
    case WM_MOUSELEAVE:
        pointer_tracking = 0;
        pointer_update(w, 0, 0);
        return 0;
    case WM_MOUSEWHEEL: {   /* (the UI's over one of its windows at the message's own point; else the game menu's) */
        POINT at = {(short)LOWORD(lp), (short)HIWORD(lp)};   /* (the screen's point the wheel turned at, not the cursor's now) */
        const int known = ScreenToClient(w, &at);
        const int ui = menu_open || (known && ui_owns_at(w, at, NULL));
        if ((ui || game_menu_open) && known) pointer_publish_to(w, at, 0, 0, GET_WHEEL_DELTA_WPARAM(wp), ui);   /* (hidden or not) */
        else if (ui || game_menu_open) pointer_update_to(w, 0, 0, GET_WHEEL_DELTA_WPARAM(wp), ui);
        else if ((LONG64)hos_now_ns() - InterlockedCompareExchange64(&play_wheel_ns, 0, 0) < 200000000LL)
            InterlockedExchangeAdd(&play_wheel, GET_WHEEL_DELTA_WPARAM(wp));   /* (a screen that takes the wheel only: its alone) */
        else {
            extern void hos_vk_note_wheel(int delta);
            hos_vk_note_wheel(GET_WHEEL_DELTA_WPARAM(wp));   /* (in play: a notch a press, for a mod's action) */
        }
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (ui_owns(w, lp, NULL)) menu_press(w, lp, HOS_MOUSE_RIGHT);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_RIGHT);
        return 0;
    case WM_MBUTTONDOWN:
        if (ui_owns(w, lp, NULL)) menu_press(w, lp, HOS_MOUSE_MIDDLE);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_MIDDLE);
        return 0;
    case WM_XBUTTONDOWN:   /* (the side buttons, Mouse 4 and 5: the Insert menu's, so a Keybind can take one, #3226; in a
                              game menu and in play their controls', read by nn_hid.c, so not game_menu_press, nor a mod
                              window's under the pointer: a game binding on them would count as well) */
        if (!menu_open) break;
        menu_press(w, lp, button_bit(msg, wp));
        return TRUE;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP:
        if (GetCapture() == w && !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2))) ReleaseCapture();
        pointer_release(w, button_bit(msg, wp));
        if (msg != WM_XBUTTONUP) return 0;
        if (menu_open) return TRUE;
        break;   /* (out of the Insert menu a side button goes on to DefWindowProc, as before) */
    case WM_APP + 8:   /* (the Insert menu opened or closed: hos_window_menu_mouse) */
        menu_mouse(w, (int)wp, wp && lp);
        return 0;
    case WM_APP + 10:   /* (a game menu opened: hos_mouse_game_menu) */
        if (!game_menu_open) menus_mouse(w, menu_open, 1);
        return 0;
    case WM_APP + 11:   /* (the game's menus closed: hos_mouse_game_menu_gone) */
        if (game_menu_open) menus_mouse(w, menu_open, 0);
        return 0;
    case WM_TIMER: {
        static DWORD monitor_poll;
        static char previous_monitor[512];
        char wanted_monitor[512]; hos_monitor_wanted(wanted_monitor);
        DWORD monitor_now=GetTickCount();
        if (monitor_now-monitor_poll>=1000 || strcmp(previous_monitor,wanted_monitor)) {
            monitor_poll=monitor_now; strcpy(previous_monitor,wanted_monitor);
            refresh_monitors();
            if (fullscreen) set_fullscreen(w,1); /* selection/hotplug changes, on the window thread */
        }
        pointer_update(w, 0, 0);
        /* (longshot) a controller is not input to Windows: playing with one, the display would go off at the power
           plan's timeout. While the game's window is in front and not minimized, the display's idle timer is reset every
           30 s (ES_DISPLAY_REQUIRED without ES_CONTINUOUS: nothing is held when the game is left or closed).
           HOS_KEEP_DISPLAY=0: Windows' timeout as before */
        static ULONGLONG last_awake;
        static int keep = -1;
        if (keep < 0) keep = env_on_or("HOS_KEEP_DISPLAY", 1);
        const ULONGLONG now = GetTickCount64();
        if (keep && renderer && now - last_awake >= 30000 && GetForegroundWindow() == w && !IsIconic(w)) {
            last_awake = now;
            SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        }
        /* (the game's menus closed: no frame of one for 300 ms) */
        const LONG64 seen = InterlockedCompareExchange64(&game_menu_seen_ns, 0, 0);
        if (game_menu_open && seen && (LONG64)hos_now_ns() - seen > 300000000LL &&
            InterlockedCompareExchange64(&game_menu_seen_ns, 0, seen) == seen)
            menus_mouse(w, menu_open, 0);
        /* (hidden by the pads or keys, or by the idle delay: at once, not at the next move's WM_SETCURSOR) */
        gm_idle_tick(w);
        if (!menu_open && !gm_cursor_shown() && GetForegroundWindow() == w) gm_cursor_off(w);
        return 0;
    }
    case WM_SYSCOMMAND:
        /* (an Alt tap, released: DefWindowProc's SC_KEYMENU with no character starts Windows' keyboard menu mode,
           which then beeps at the next key with no menu to open; Alt+Space's lParam is the space, its system menu) */
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        /* (asked only of the framed fullscreen window: the plain one makes no call here) */
        if (fullscreen && framed_fullscreen && hos_fullscreen_refuses_command(1, 1, IsIconic(w), (unsigned long)wp)) return 0;
        if ((wp & 0xFFF0) == SC_SCREENSAVE && !(wp & SCF_ISSECURE) &&
            renderer && GetForegroundWindow() == w && !IsIconic(w)) {
            BOOL secure = TRUE;   /* unknown or protected policy keeps Windows' normal handling */
            if (SystemParametersInfoA(SPI_GETSCREENSAVESECURE, 0, &secure, 0) && !secure) return 0;
        }
        break;
    case WM_INPUT: {
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) &&
            GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedExchangeAdd(&mouse_dx, ri.data.mouse.lLastX);
            InterlockedExchangeAdd(&mouse_dy, ri.data.mouse.lLastY);
        }
        return DefWindowProcA(w, msg, wp, lp);
    }
    case WM_LBUTTONDOWN: {   /* (the Insert menu's, a UI window's under the free pointer, a game menu's, else the camera's) */
        int due = 0;   /* (one look: the UI's rectangles and its answer as they were together) */
        if (ui_owns(w, lp, &due)) menu_press(w, lp, HOS_MOUSE_LEFT);
        else if (game_menu_open) game_menu_press(lp, HOS_MOUSE_LEFT);
        else if (due) menu_press(w, lp, HOS_MOUSE_LEFT);   /* (the UI's answer to its last click not in yet) */
        else if (renderer && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) mouse_capture(w, 1);
        return 0;
    }
    case WM_KEYDOWN: {
        extern void hos_vk_note_key_press(unsigned key);
        extern int hos_keyboard_counts(int key);
        extern void hos_keyboard_note_dropped(void);
        const int first = !(lp & (1 << 30));
        const int counts = hos_keyboard_counts((int)wp);
        /* (F1 and the Open menu keybind's key (Insert by default) stay ways out: a press they carry was not dropped) */
        const int way_out = wp == VK_F1 || (int)wp == HOS_SETTING(menu_shortcut, VK_INSERT);
        /* (the press is judged here, at the window event, and recorded only if it counts now: the Insert menu takes
           queued presses whenever it next runs, and the policy can flip in between (a pad hot-plugged or unplugged).
           Deciding at the drain lost keys the player was allowed (typed text dropped when a pad arrived mid-frame, an
           Escape that let the mouse capture go but never opened the menu) and replayed keys it had dropped (an Escape
           recorded while suppressed, delivered after unplugging). One decision, at the event: F1 and the Open menu
           key recorded either way) */
        if (first && (counts || way_out)) hos_vk_note_key_press((unsigned)wp);
        if (first && !counts && !way_out) hos_keyboard_note_dropped();
        if (first && counts) hos_fast_forward_key_down((int)wp);   /* (Fast-forward toggle: this window's presses alone) */
        if (wp == VK_ESCAPE && counts) {   /* (it may open the Insert menu too: a capture let go here comes back. Suppressed, it must not let the capture go: nothing would open the menu to give it back) */
            if (!menu_open && !game_menu_open && __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) esc_had_capture = 1;
            mouse_capture(w, 0);
        }
        if (wp == VK_F11 && !(lp & (1 << 30))) {
            const int mod = (GetKeyState(VK_SHIFT) | GetKeyState(VK_CONTROL) | GetKeyState(VK_MENU)) & 0x8000;
            if (!mod) set_fullscreen(w, !fullscreen);
        }
        if (hos_text_focus()) {   /* (a text field of the Insert menu has the keyboard: its editing keys, repeats too, and paste) */
            int hos_keyboard_counts(int key);
            if ((wp == 'V' && GetKeyState(VK_CONTROL) < 0) || (wp == VK_INSERT && GetKeyState(VK_SHIFT) < 0)) {
                if (!(lp & (1 << 30)) && hos_keyboard_counts((int)wp)) paste_clipboard(w);
            }
            else if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_HOME || wp == VK_END || wp == VK_BACK || wp == VK_DELETE ||
                     wp == VK_RETURN || wp == VK_ESCAPE ||
                     ((wp == 'A' || wp == 'C' || wp == 'X') && GetKeyState(VK_CONTROL) < 0))   /* (UI's select all, copy, cut) */
                hos_text_put(HOS_TEXT_KEY | (uint32_t)wp);
        }
        return 0;
    }
    case WM_CHAR: {   /* (longshot) a character typed, for the Insert menu's text fields (TranslateMessage, by the keyboard's
                         layout). The window is an ANSI one: a byte of the code page, ASCII as itself, which is what a field
                         takes; a double-byte character's two (a lead byte, then its trail) are left out together */
        static int trail;
        const BYTE c = (BYTE)wp;
        if (trail) trail = 0;
        else if (IsDBCSLeadByte(c)) trail = 1;
        else if (c >= 0x20 && c != 0x7F) hos_text_put(c);   /* (Backspace, Enter, Esc and Ctrl+letters: WM_KEYDOWN above) */
        return 0;
    }
    case WM_SYSKEYDOWN:   /* Alt+Enter, as on Linux (display_sdl.c); other Alt keys (Alt+F4) go on to Windows */
        if (wp == VK_MENU) {   /* (Alt alone comes here, not to WM_KEYDOWN: Fast-forward's key may be it) */
            int hos_keyboard_counts(int key);
            if (!(lp & (1 << 30)) && hos_keyboard_counts(VK_MENU)) hos_fast_forward_key_down(VK_MENU);
        }
        if (wp == VK_F10 && !(lp & (1 << 29))) {
            extern void hos_vk_note_key_press(unsigned key);
            if (!(lp & (1 << 30))) hos_vk_note_key_press(VK_F10);
            return 0;
        }
        if (wp == VK_RETURN && (lp & (1 << 29))) {
            if (!(lp & (1 << 30))) set_fullscreen(w, !fullscreen);
            return 0;
        }
        break;
    case WM_SYSCHAR:   /* (every Alt character but space is taken: Windows beeps at one with no menu, and space is its window menu) */
        if (wp == ' ') break;
        return 0;
    case WM_APP + 7:   /* (the Insert menu's row) */
        refresh_monitors();
        set_fullscreen(w, (int)wp);
        return 0;
    case WM_APP + 12:   /* (longshot: the Insert menu's Paste, MkwVkHost.take_text) */
        paste_clipboard(w);
        return 0;
    case WM_APP + 14:   /* (longshot: UI's field's caret moved, MkwVkHost.text_area) */
        ime_place(w);
        return 0;
    case WM_APP + 15:   /* (longshot: UI's copy, MkwVkHost.clipboard_put) */
        clipboard_write(w);
        return 0;
    case WM_APP + 16:   /* (longshot: UI's cursor's shape changed, MkwVkHost.cursor) */
        cursor_shape_now(w);
        return 0;
    case WM_IME_SETCONTEXT:   /* (longshot: a field shows the composition itself, so the input method's own window is not drawn) */
        if (hos_text_focus()) lp &= ~(LPARAM)ISC_SHOWUICOMPOSITIONWINDOW;
        break;
    case WM_IME_COMPOSITION:
        if (ime_composition(w, lp)) return 0;
        break;
    case WM_IME_ENDCOMPOSITION:
        hos_text_compose(NULL, -1);
        break;
    case WM_NCDESTROY:
        set_window_icons(w, 0);
        break;
    case WM_DPICHANGED:
        set_window_icons(w, LOWORD(wp));
        if (!fullscreen) {
            const RECT *s = (const RECT *)lp;
            SetWindowPos(w, NULL, s->left, s->top, s->right - s->left, s->bottom - s->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        pointer_update(w, 0, 0);
        return 0;
    case WM_SETFOCUS:
        gm_focus_changed(1);
        cursor_shape_now(w);
        hos_background_focus_changed();
        pointer_update(w, 0, 0);
        break;
    case WM_KILLFOCUS:
        gm_focus_changed(0);
        hos_fast_forward_focus_lost();
        hos_gyro_aim_focus_lost();
        /* fall through */
    case WM_CANCELMODE:
        hos_input_clear_toggles();
        esc_had_capture = 0;
        mouse_capture(w, 0);
        hos_pointer_reset(&pointer);
        hos_pointer_reset(&game_pointer);
        break;
    case WM_SETCURSOR:
        gm_idle_tick(w);
        if ((__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) || (!menu_open && !gm_cursor_shown())) && LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        if (LOWORD(lp) == HTCLIENT) {   /* (UI's shape: the class's arrow when it asks for none) */
            SetCursor(cursor_of(cursor_shape));
            return TRUE;
        }
        break;
    case WM_MOVE:
        /* (the clip follows the window) */
        if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) { mouse_capture(w, 0); mouse_capture(w, 1); }
        pointer_update(w, 0, 0);
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED || wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) hos_background_focus_changed();
        pointer_update(w, 0, 0);
        if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) { mouse_capture(w, 0); mouse_capture(w, 1); }
        if (renderer) rx_resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_PAINT:
        if (renderer) {   /* the renderer's surface: nothing to paint */
            ValidateRect(w, NULL);
            return 0;
        }
        break;
    case WM_NCCALCSIZE:   /* (HOS_FULLSCREEN_FRAMED: the framed fullscreen window's client area is the whole window) */
        if (fullscreen && framed_fullscreen && hos_fullscreen_no_frame_area(1, 1, IsIconic(w))) return 0;
        break;
    case WM_ERASEBKGND:
        return renderer ? 1 : DefWindowProcA(w, msg, wp, lp);
    case WM_APP + 13:
        show_game_window(w);
        if (hos_monitor_start_fullscreen()) set_fullscreen(w, 1);
        log_managed_reveal();
        launcher_game_ready();
        return 0;
    case WM_APP + 9:   /* (the Insert menu's Restart now: closed as by the player, then started again by the builder: host/hos_close.c) */
        /* Enter confirms on key-down. Wait for its key-up while we still own the foreground, since input
           delivered elsewhere after hiding can revoke the grant. GetKeyState follows this thread's queue. */
        if (GetKeyState(VK_RETURN) < 0 && foreground_pid() == GetCurrentProcessId()) {
            restart_waiting_for_enter = 1;
            return 0;
        }
        goto restart;
    case WM_ACTIVATEAPP:   /* (Pause in background, host/background_pause.c: a held game looks again at once) */
        hos_background_focus_changed();
        if (wp || !restart_waiting_for_enter) break;
        goto restart;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wp != VK_RETURN || !restart_waiting_for_enter) break;
    restart: {
        restart_waiting_for_enter = 0;
        const int foreground = msg != WM_ACTIVATEAPP && foreground_pid() == GetCurrentProcessId();
        const DWORD builder = hos_restart_window(foreground);
        /* The builder has accepted the restart. Pass it the grant before hiding, provided we still own the
           foreground. The builder can pass it on when it starts the replacement. */
        if (builder && foreground && foreground_pid() == GetCurrentProcessId())
            AllowSetForegroundWindow(builder);
    }
        /* fall through */
    case WM_CLOSE:
        restart_waiting_for_enter = 0;
        /* Release cursor capture and hide the window immediately so the player
           doesn't see a frozen game window while pipeline cache save, swapchain
           retirement, and save/pad cleanup finish synchronously. The HWND stays
           valid while hidden so Vulkan swapchain teardown still succeeds. */
        mouse_capture(w, 0);
        ShowWindow(w, SW_HIDE);
        rx_close_asked();   /* (a start still preparing the shaders keeps what it made) */
        hos_window_closed_exit();
        return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

static void display_start_failed(const char *operation) {
    const DWORD error = GetLastError();
    hos_log("display: %s failed (error %lu)", operation, (unsigned long)error);
    hos_log_flush();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
    ExitProcess(1);
}

static DWORD WINAPI display_main(void *p) {
    (void)p;
    {   /* (nothing is typed here. Windows' text services, set up under DefWindowProc as the window was sized, ended the process: a
           fail-fast in CoreMessaging, called from textinputframework) */
        HMODULE imm = LoadLibraryExA("imm32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);   /* (longshot: System32's only) */
        BOOL (WINAPI *ime_off)(DWORD) = imm ? (BOOL (WINAPI *)(DWORD))GetProcAddress(imm, "ImmDisableIME") : NULL;
        if (ime_off) ime_off((DWORD)-1);
    }
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));   /* (builder/crates/build-compile/src/generated/res.rs; none in a build without the picture) */
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = "Longshot";
    RegisterClassA(&wc);
    dpi_aware_thread();
    extern float hos_aspect_ratio;
    /* (the picture's shape when Monitor's shape set one, wider or narrower than 16:9: 960 x 720 for 4:3, 1720 x 720 for 21:9) */
    int win_w = hos_aspect_ratio > 0.0f ? (int)(720 * hos_aspect_ratio + 0.5f) : 1280, win_h = 720;
    if (getenv("HOS_WINDOW_SIZE")) {
        int w = 0, h = 0;
        if (sscanf(getenv("HOS_WINDOW_SIZE"), "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64) win_w = w, win_h = h;
    }
    RECT r = {0, 0, win_w, win_h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("Longshot", HOS_GAME_TITLE, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                         CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) display_start_failed("CreateWindowA");
    set_window_icons(hwnd, window_dpi(hwnd));
    if (window_dpi(hwnd) != 96) {
        const UINT dpi = window_dpi(hwnd);
        RECT s = {0, 0, (LONG)(win_w * dpi / 96), (LONG)(win_h * dpi / 96)};
        AdjustWindowRect(&s, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(hwnd, NULL, 0, 0, s.right - s.left, s.bottom - s.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    {   /* the game's own name for the window (host/hos_paths.h hos_game_title), as Unicode: the class is an ANSI one */
        wchar_t title[256];
        if (MultiByteToWideChar(CP_UTF8, 0, hos_game_title(HOS_GAME_TITLE), -1, title, 256))
            DefWindowProcW(hwnd, WM_SETTEXT, 0, (LPARAM)title);
    }
    const int managed = launcher_startup();
    __atomic_store_n(&launcher_window_hidden, managed, __ATOMIC_RELAXED);
    if (!managed) show_game_window(hwnd);
    hos_monitor_load();
    refresh_monitors();
    if (!managed && hos_monitor_start_fullscreen()) set_fullscreen(hwnd, 1);
    RAWINPUTDEVICE rid = {1, 2, 0, hwnd};   /* generic desktop mouse: WM_INPUT while the window is in front */
    RegisterRawInputDevices(&rid, 1, sizeof rid);
    pointer_update(hwnd, 0, 0);
    renderer = rx_start(hwnd);
    if (!renderer) {   /* (longshot) the game ends at once, as on Linux (host/posix/display_sdl.c renderer_main): behind a black
                          window it played on until the player closed it. The window after it reads this line */
        hos_log("display: the renderer did not start: the game ends, and the window after it says why");
        hos_log_flush();
        void hos_crash_clean_end(void);
        hos_crash_clean_end();
        ExitProcess(1);
    }
    SetEvent(renderer_up);
    SetTimer(hwnd, 1, 250, NULL);
    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    return 0;
}

/* (longshot) The game's first work for the GPU waits for the renderer. It ran beside the renderer's start, and what it submitted while the
   shaders were being prepared (80 s on a first start) was lost: that run had no ambient light, black foliage and dark characters. The
   game itself goes on starting as it did: held at the start instead, it left holes in the ground */
void hos_renderer_wait(void) {
    if (env_on("HOS_NO_RENDERER_WAIT")) return;   /* (=0: the wait, as without it) */   /* (a test: the game's first GPU work no longer waits for the renderer, as before lighting-fix) */
    if (renderer_up) WaitForSingleObject(renderer_up, INFINITE);
}

void hos_display_start(void) {
    if (env_on("HOS_HEADLESS")) {   /* no window: the renderer still draws, offscreen (screenshots, frame dumps) */
        rx_start(NULL);
        /* The renderer's startup may attach/free a console, which resets Windows' console handlers.
           Install the stop route afterwards; it needs neither a rendered frame nor the game's input loop. */
        int hos_windows_stop_start(void);
        if (!hos_windows_stop_start()) hos_log("stop: windowless stop route unavailable; use the control bridge");
        return;
    }
    renderer_up = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!renderer_up) display_start_failed("CreateEventA");
    HANDLE thread = CreateThread(NULL, 0, display_main, NULL, 0, NULL);
    if (!thread) display_start_failed("CreateThread");
    CloseHandle(thread);
}

/* (longshot, MkwVkHost version 94) The pop-out windows: a mod window UI shows in a system window of its own, beside the game's
   (a second monitor). The renderer asks for them once a present (hos_display_popouts: opened, closed, sized; what each did
   since given back) and hands each its picture (hos_display_popout_show: BGRA premultiplied, drawn by the renderer). They
   are the game window's thread's, as it is: layered windows (UpdateLayeredWindow: the picture's alpha is the window's, its
   rounded corners see-through), no frame, moved by the title bar UI says (WM_NCHITTEST), their size the picture's. Their
   mouse, keys and typed text are their own, apart from the game window's; their place is kept for the run, by key */
enum { POP_MAX = 8, POP_PLACES = 16 };
typedef struct Pop {
    uint64_t key;
    HWND w;
    int wanted, made, shown, close, failed;
    float size[2], drag[4];
    wchar_t title[128];
    int titled;   /* (the title set on the window is this one) */
    int on_top, topped;   /* (MKW_UI_POPOUT_ON_TOP asked; set on the window: topmost, once SetWindowPos took it) */
    int top_tries;        /* (SetWindowPos refused on_top this many times: tried again up to POP_TOP_TRIES) */
    uint32_t top_gen;     /* (each change of on_top a new ask, with tries of its own) */
    /* what it did since the last hos_display_popouts */
    int focused, pointer_in;
    float x, y;
    uint32_t held, pressed, released;
    int wheel;   /* 1/120 notches */
    uint32_t nkeys, ntext;
    uint16_t keys[MKW_VK_POPOUT_KEYS];
    uint32_t nrepeats;
    uint16_t repeats[MKW_VK_POPOUT_REPEATS];
    uint32_t text[MKW_VK_POPOUT_TEXT];
    int tracking;
    /* its picture: the newest the renderer gave, painted by the window's thread */
    uint8_t *pix;
    uint32_t pw, ph, pcap;
    int fresh;
    uint8_t *spare;   /* (the window's thread's: the picture swapped out of pix to be painted, its buffer reused) */
    uint32_t scap;
    HBITMAP dib;   /* (the window's thread's: what UpdateLayeredWindow takes, kept while its size holds) */
    void *dib_bits;
    uint32_t dw, dh;
} Pop;
static Pop pops[POP_MAX];
static SRWLOCK pop_lock = SRWLOCK_INIT;
static struct { uint64_t key; POINT at; } pop_places[POP_PLACES];   /* (where each was last: the run's) */
static int pop_place_next;
/* (pop_lock) WM_APP + 17: a sync asked, and its message in the game window's queue. One message at a time: a post that
   failed (the queue full) leaves it asked, posted again on the next present; popouts_sync takes both as it starts */
static int pop_sync_asked, pop_sync_queued;
enum { POP_TOP_TRIES = 3 };

int hos_display_popouts_able(void) {
    return hwnd && renderer && !env_on("HOS_HEADLESS") && !env_on("HOS_NO_POPOUTS");
}

static Pop *pop_of_window(HWND w) {
    for (int i = 0; i < POP_MAX; i++)
        if (pops[i].w == w) return &pops[i];
    return NULL;
}

/* (under pop_lock) whether one of them has the keyboard, for hos_popout_focused: read by the input's threads, no lock */
static volatile LONG pop_focused_now;
static void pop_focus_publish(void) {
    LONG any = 0;
    for (int i = 0; i < POP_MAX; i++) any |= pops[i].w && pops[i].focused;
    InterlockedExchange(&pop_focused_now, any);
}
/* A pop-out window has the keyboard, not the game's: the keys are its, the controllers still the game's (nn_hid.c) */
int hos_popout_focused(void) { return InterlockedCompareExchange(&pop_focused_now, 0, 0) != 0; }

static float pop_scale(HWND w) { return (float)window_dpi(w) / 96.0f; }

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
        if (!p) continue;   /* (more than POP_MAX: the rest stay in the picture's UI, never shown) */
        p->wanted = 1;
        if (p->size[0] != want[a].size[0] || p->size[1] != want[a].size[1]) sync = 1;
        memcpy(p->size, want[a].size, sizeof p->size);
        memcpy(p->drag, want[a].drag, sizeof p->drag);
        wchar_t t[128];
        const int units = want[a].title && want[a].ntitle
                              ? MultiByteToWideChar(CP_UTF8, 0, (const char *)want[a].title, (int)want[a].ntitle, t, 127) : 0;
        t[units > 0 ? units : 0] = 0;
        if (wcscmp(t, p->title)) wcscpy(p->title, t), p->titled = 0, sync = 1;
        const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;
        if (p->on_top != top) p->on_top = top, p->top_tries = 0, p->top_gen++, sync = 1;
    }
    for (int i = 0; i < POP_MAX; i++) {
        Pop *p = &pops[i];
        if (p->made && !p->wanted) p->made = 0, sync = 1;   /* (no longer asked: closed by the window's thread) */
        if (!p->made || !p->w || (uint32_t)n >= max) continue;
        MkwVkPopout *g = &got[n++];
        memset(g, 0, sizeof *g);   /* (size 0, 0: the player cannot resize these, frameless WS_POPUP windows whose
                                       WM_NCHITTEST says only HTCAPTION or HTCLIENT and whose size is the picture's) */
        g->key = p->key, g->scale = pop_scale(p->w), g->close = (uint32_t)p->close;
        /* (a button pressed or let go in it since the last report was over it, whatever came after: a quick click's
           WM_MOUSELEAVE, posted as its capture ended, would otherwise lose the click) */
        g->focused = (uint32_t)p->focused, g->pointer_in = (uint32_t)(p->pointer_in || p->pressed || p->released);
        g->x = p->x, g->y = p->y, g->held = p->held, g->pressed = p->pressed, g->released = p->released;
        g->wheel = p->wheel / 120, p->wheel %= 120;
        g->nkeys = p->nkeys, g->ntext = p->ntext, g->nrepeats = p->nrepeats;
        memcpy(g->keys, p->keys, sizeof g->keys);
        memcpy(g->repeats, p->repeats, sizeof g->repeats);
        memcpy(g->text, p->text, sizeof g->text);
        p->pressed = p->released = 0, p->nkeys = p->ntext = p->nrepeats = 0;
    }
    if (sync) pop_sync_asked = 1;
    const int post = pop_sync_asked && !pop_sync_queued && hwnd;
    if (post) pop_sync_queued = 1;
    ReleaseSRWLockExclusive(&pop_lock);
    if (post && !PostMessageA(hwnd, WM_APP + 17, 0, 0)) {   /* (still asked: the next present posts it again) */
        AcquireSRWLockExclusive(&pop_lock);
        pop_sync_queued = 0;
        ReleaseSRWLockExclusive(&pop_lock);
    }
    return n;
}

void hos_display_popout_show(uint64_t key, const void *bgra, uint32_t w, uint32_t h, uint32_t stride) {
    if (!bgra || !w || !h || w > 8192 || h > 8192) return;
    HWND to = NULL;
    AcquireSRWLockExclusive(&pop_lock);
    for (int i = 0; i < POP_MAX; i++) {
        Pop *p = &pops[i];
        if (!p->made || !p->w || p->key != key) continue;
        const uint32_t need = w * h * 4;
        if (p->pcap < need) {
            uint8_t *n = (uint8_t *)realloc(p->pix, need);
            if (!n) break;
            p->pix = n, p->pcap = need;
        }
        /* (a plain copy on the thread that presents, which the game waits for: what Windows needs of it, pop_paint, is
           done on the window's thread) */
        if (stride == w * 4) memcpy(p->pix, bgra, (size_t)need);
        else
            for (uint32_t y = 0; y < h; y++) memcpy(p->pix + (size_t)y * w * 4, (const uint8_t *)bgra + (size_t)y * stride, (size_t)w * 4);
        if (!p->fresh) to = p->w;   /* (one message till it is painted: the newest is what it paints) */
        p->pw = w, p->ph = h, p->fresh = 1;
        break;
    }
    ReleaseSRWLockExclusive(&pop_lock);
    if (to && !PostMessageW(to, WM_APP + 18, 0, 0)) {
        /* (not posted, its thread's queue full: no paint will clear fresh, so it is cleared here and the next picture
           posts again; none was on its way, as fresh was clear before this one. This picture is not painted: the
           window keeps the one before until the next comes) */
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(to);
        if (p) p->fresh = 0;
        ReleaseSRWLockExclusive(&pop_lock);
    }
}

/* (pop_lock held) the newest picture swapped out of pix into spare, no copy, and returned with its size; NULL when none is
   waiting. fresh is cleared so the next picture posts again, even when this one could not be painted. */
static const uint8_t *pop_take(Pop *p, uint32_t *pw, uint32_t *ph) {
    if (!p || !p->fresh || !p->pix) return NULL;
    uint8_t *const t = p->spare;
    const uint32_t tcap = p->scap;
    p->spare = p->pix, p->scap = p->pcap, p->pix = t, p->pcap = tcap;
    *pw = p->pw, *ph = p->ph;
    p->fresh = 0;
    return p->spare;
}

/* (its window's thread) the DIB a picture of pw x ph is premultiplied into, kept while its size holds and made again,
   the old one deleted, when the size changed (a larger picture never goes into a smaller DIB); NULL when it could not
   be made, tried again at the next picture */
static uint8_t *pop_dib(Pop *p, HDC mem, uint32_t pw, uint32_t ph) {
    if (p->dib && p->dw == pw && p->dh == ph) {
        GdiFlush();   /* (GDI done with it before it is written again) */
        return (uint8_t *)p->dib_bits;
    }
    if (p->dib) DeleteObject(p->dib);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = (LONG)pw, bi.bmiHeader.biHeight = -(LONG)ph;   /* (top-down) */
    bi.bmiHeader.biPlanes = 1, bi.bmiHeader.biBitCount = 32, bi.bmiHeader.biCompression = BI_RGB;
    p->dib_bits = NULL;
    p->dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &p->dib_bits, NULL, 0);
    if (p->dib && !p->dib_bits) DeleteObject(p->dib), p->dib = NULL;
    p->dw = p->dib ? pw : 0, p->dh = p->dib ? ph : 0;
    return p->dib ? (uint8_t *)p->dib_bits : NULL;
}

/* (its window's thread) the newest picture put on the layered window, which takes its size; shown the first time */
static void pop_paint(HWND w) {
    uint32_t pw = 0, ph = 0;
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    HBITMAP bmp = NULL;
    int first = 0;
    POINT at = {0, 0};
    const uint8_t *pic = NULL;
    AcquireSRWLockExclusive(&pop_lock);
    Pop *p = pop_of_window(w);
    /* (swapped out, no copy: the premultiply below runs after the lock is let go, so a present that hands the next
       picture never waits for its per-pixel loop) */
    pic = pop_take(p, &pw, &ph);
    ReleaseSRWLockExclusive(&pop_lock);
    /* (spare, the DIB and shown are this thread's alone: popouts_sync, which frees them, runs on it too) */
    uint8_t *d = pic ? pop_dib(p, mem, pw, ph) : NULL;
    if (d) {
        /* (premultiplied as Windows takes it: no colour above its alpha, which an sRGB image's encoding can leave at an
           edge's partly covered pixels) */
        const uint8_t *s = pic;
        for (size_t i = 0, n = (size_t)pw * ph; i < n; i++, s += 4, d += 4) {
            const uint8_t a = s[3];
            d[0] = s[0] < a ? s[0] : a, d[1] = s[1] < a ? s[1] : a, d[2] = s[2] < a ? s[2] : a, d[3] = a;
        }
        bmp = p->dib;
        first = !p->shown;
        p->shown = 1;
    }
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        SIZE size = {(LONG)pw, (LONG)ph};
        POINT src = {0, 0};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        RECT r;
        GetWindowRect(w, &r);
        at.x = r.left, at.y = r.top;
        UpdateLayeredWindow(w, screen, &at, &size, mem, &src, 0, &blend, ULW_ALPHA);
        SelectObject(mem, old);
        if (first) ShowWindow(w, SW_SHOWNA);   /* (the game keeps the keyboard: a click on it gives it the focus) */
    }
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

static void pop_place_keep(uint64_t key, POINT at) {
    for (int i = 0; i < POP_PLACES; i++)
        if (pop_places[i].key == key) { pop_places[i].at = at; return; }
    pop_places[pop_place_next].key = key, pop_places[pop_place_next].at = at;
    pop_place_next = (pop_place_next + 1) % POP_PLACES;
}

/* Where a new one opens: where it was last this run; else on a monitor other than the game's, in its middle, if there is
   one; else beside the game window's top-left */
static POINT pop_place(uint64_t key, int w, int h) {
    for (int i = 0; i < POP_PLACES; i++)
        if (pop_places[i].key == key && key) return pop_places[i].at;
    HMONITOR game = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    for (int i = 0; i < window_monitor_count; i++) {
        if (window_monitor_handles[i] == game) continue;
        MONITORINFO mi = {sizeof mi};
        if (!GetMonitorInfoA(window_monitor_handles[i], &mi)) continue;
        POINT at = {(mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2};
        return at;
    }
    RECT r;
    GetWindowRect(hwnd, &r);
    POINT at = {r.left + 48, r.top + 48};
    return at;
}

static LRESULT CALLBACK pop_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: {   /* (its title bar, but for its boxes: the system moves it) */
        POINT at = {(SHORT)LOWORD(lp), (SHORT)HIWORD(lp)};
        ScreenToClient(w, &at);
        const float s = pop_scale(w);
        AcquireSRWLockShared(&pop_lock);
        const Pop *p = pop_of_window(w);
        const int bar = p && at.x >= p->drag[0] * s && at.x < p->drag[2] * s && at.y >= p->drag[1] * s && at.y < p->drag[3] * s;
        ReleaseSRWLockShared(&pop_lock);
        return bar ? HTCAPTION : HTCLIENT;
    }
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP: {
        const uint32_t bit = button_bit(msg, wp);
        const int down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) {
            p->x = (float)(SHORT)LOWORD(lp), p->y = (float)(SHORT)HIWORD(lp), p->pointer_in = 1;
            if (bit && down) p->held |= bit, p->pressed |= bit;
            else if (bit) p->held &= ~bit, p->released |= bit;
            if (!p->tracking) {
                TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, w, 0};
                p->tracking = TrackMouseEvent(&t) != 0;
            }
        }
        const uint32_t held = p ? p->held : 0;
        ReleaseSRWLockExclusive(&pop_lock);
        if (bit && down) SetCapture(w);
        else if (bit && !held && GetCapture() == w) ReleaseCapture();
        return msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP;   /* (a side button's: TRUE, its message handled) */
    }
    case WM_MOUSELEAVE: {
        /* (also sent as a click's capture ends with the pointer still over it: in it while the cursor is; the next move
           tracks it again. Asked before the lock: WindowFromPoint hit-tests this thread's windows, WM_NCHITTEST locks) */
        POINT c;
        const int over = GetCursorPos(&c) && WindowFromPoint(c) == w;
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) p->tracking = 0, p->pointer_in = GetCapture() == w || over;
        ReleaseSRWLockExclusive(&pop_lock);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) p->wheel += GET_WHEEL_DELTA_WPARAM(wp);
        ReleaseSRWLockExclusive(&pop_lock);
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        /* The pop-out shares the game window's thread and may have received the confirming Enter. */
        if (wp == VK_RETURN && hwnd) wndproc(hwnd, msg, wp, lp);
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        if (msg == WM_SYSKEYDOWN && wp != VK_F10) break;   /* (Alt+F4 and the rest: Windows') */
        const int first = !(lp & (1 << 30));
        const int edit = wp == VK_LEFT || wp == VK_RIGHT || wp == VK_HOME || wp == VK_END || wp == VK_BACK || wp == VK_DELETE ||
                         wp == VK_RETURN || wp == VK_ESCAPE || ((wp == 'A' || wp == 'C' || wp == 'X') && GetKeyState(VK_CONTROL) < 0);
        /* (Ctrl+V, Shift+Insert: the clipboard's first line as typed, read before the lock) */
        uint32_t paste[MKW_VK_POPOUT_TEXT];
        const uint32_t npaste = first && ((wp == 'V' && GetKeyState(VK_CONTROL) < 0) || (wp == VK_INSERT && GetKeyState(VK_SHIFT) < 0))
                                    ? clipboard_line(w, paste, MKW_VK_POPOUT_TEXT) : 0;
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) {
            if (!first) mkw_vk_popout_repeat(p->repeats, &p->nrepeats, (uint16_t)wp);
            else if (p->nkeys < MKW_VK_POPOUT_KEYS) p->keys[p->nkeys++] = (uint16_t)wp;
        }
        if (p && edit && p->ntext < MKW_VK_POPOUT_TEXT) p->text[p->ntext++] = HOS_TEXT_KEY | (uint32_t)wp;   /* (repeats too) */
        for (uint32_t i = 0; p && i < npaste && p->ntext < MKW_VK_POPOUT_TEXT; i++) p->text[p->ntext++] = paste[i];
        ReleaseSRWLockExclusive(&pop_lock);
        return 0;
    }
    case WM_SYSCHAR:   /* (as the game window's: every Alt character but space is taken, so Windows does not beep at it) */
        if (wp == ' ') break;
        return 0;
    case WM_SYSCOMMAND:   /* (as the game window's: an Alt tap's keyboard menu mode would beep at the next key; Alt+Space's lParam is the space) */
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        break;
    case WM_CHAR: {   /* (a Unicode window: UTF-16, a pair of halves as one code point) */
        static uint32_t high;
        const uint32_t u = (uint32_t)wp;
        uint32_t c = 0;
        if (u >= 0xD800 && u < 0xDC00) { high = u; return 0; }
        if (u >= 0xDC00 && u < 0xE000) c = high ? 0x10000 + ((high - 0xD800) << 10) + (u - 0xDC00) : 0;
        else c = u;
        high = 0;
        if (c < 0x20 || c == 0x7F) return 0;   /* (Backspace, Enter, Esc and Ctrl+letters: WM_KEYDOWN above) */
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p && p->ntext < MKW_VK_POPOUT_TEXT) p->text[p->ntext++] = c;
        ReleaseSRWLockExclusive(&pop_lock);
        return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) {
            p->focused = msg == WM_SETFOCUS;
            if (!p->focused) p->released |= p->held, p->held = 0;
        }
        pop_focus_publish();
        ReleaseSRWLockExclusive(&pop_lock);
        hos_background_focus_changed();   /* (it is the game's: Pause in background holds nothing while it is in front) */
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {   /* (UI's shape for what is under the pointer) */
            SetCursor(cursor_of(cursor_shape));
            return TRUE;
        }
        break;
    case WM_MOVE: {
        RECT r;
        GetWindowRect(w, &r);
        AcquireSRWLockShared(&pop_lock);
        const Pop *p = pop_of_window(w);
        const uint64_t key = p ? p->key : 0;
        ReleaseSRWLockShared(&pop_lock);
        POINT at = {r.left, r.top};
        if (key) pop_place_keep(key, at);
        return 0;
    }
    case WM_DPICHANGED: {   /* (its place the system's; its size the next picture's, drawn at the new scale) */
        const RECT *s = (const RECT *)lp;
        SetWindowPos(w, NULL, s->left, s->top, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        return 0;
    }
    case WM_APP + 18:
        pop_paint(w);
        return 0;
    case WM_CLOSE: {   /* (the player closed it: hidden now, UI puts the window back in the picture and stops asking for it) */
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = pop_of_window(w);
        if (p) p->close = 1, p->focused = 0, p->pointer_in = 0, p->held = 0;
        pop_focus_publish();
        ReleaseSRWLockExclusive(&pop_lock);
        ShowWindow(w, SW_HIDE);
        return 0;
    }
    }
    return DefWindowProcW(w, msg, wp, lp);
}

/* WM_APP + 17 (the game window's thread): the windows made, closed, sized and titled as last asked */
static void popouts_sync(void) {
    static int registered;
    AcquireSRWLockExclusive(&pop_lock);
    pop_sync_asked = pop_sync_queued = 0;   /* (what is asked from here on, a present posts again) */
    ReleaseSRWLockExclusive(&pop_lock);
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = pop_wndproc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
        wc.lpszClassName = L"LongshotPopout";
        registered = RegisterClassW(&wc) != 0;
        if (!registered) {
            hos_log("display: the pop-out windows' class was not registered (error %lu)", (unsigned long)GetLastError());
            return;
        }
    }
    for (int i = 0; i < POP_MAX; i++) {
        AcquireSRWLockExclusive(&pop_lock);
        Pop *p = &pops[i];
        HWND gone = NULL, made = NULL;
        wchar_t title[128];
        int retitle = 0, make = p->made && !p->w && !p->failed, retop = 0;
        const int top = p->on_top;
        const uint32_t top_gen = p->top_gen;
        uint64_t key = p->key;
        float size[2] = {p->size[0], p->size[1]};
        if (!p->made && p->w) {
            gone = p->w;
            free(p->pix), free(p->spare);
            if (p->dib) DeleteObject(p->dib);
            memset(p, 0, sizeof *p);
            pop_focus_publish();
        } else if (p->made && p->w) {
            if (!p->titled) wcscpy(title, p->title), p->titled = 1, retitle = 1;
            retop = p->topped != top && p->top_tries < POP_TOP_TRIES;
            made = p->w;
        }
        ReleaseSRWLockExclusive(&pop_lock);
        if (gone) {
            RECT r;
            if (GetWindowRect(gone, &r)) {
                POINT at = {r.left, r.top};
                pop_place_keep(key, at);
            }
            DestroyWindow(gone);
        }
        if (retitle) SetWindowTextW(made, title);
        /* (popOutOnTop changed while it is out: asked topmost, or back among the windows like any. What Windows took is
           recorded, even when the mod asked otherwise meanwhile; a refusal counts a try only for its ask while it is still the
           current one (top_gen: a newer ask of the same value keeps its own tries). Either
           way, while the window is not as last asked, the next present's sync asks again, POP_TOP_TRIES times for an ask) */
        if (retop) {
            const BOOL ok = SetWindowPos(made, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            const DWORD error = ok ? 0 : GetLastError();
            int tries = 0;
            AcquireSRWLockExclusive(&pop_lock);
            if (p->w == made) {
                if (ok) p->topped = top;
                if (p->top_gen == top_gen) {
                    if (ok) p->top_tries = 0;
                    else tries = ++p->top_tries;
                }
                if (p->topped != p->on_top && p->top_tries < POP_TOP_TRIES) pop_sync_asked = 1;
            }
            ReleaseSRWLockExclusive(&pop_lock);
            if (tries) hos_log("display: a pop-out window was not set %s (error %lu, try %d of %d)", top ? "topmost" : "back from topmost",
                               (unsigned long)error, tries, (int)POP_TOP_TRIES);
        }
        if (!make) continue;
        const float s = (float)window_dpi(hwnd) / 96.0f;
        const int w = (int)(size[0] * s + 0.5f), h = (int)(size[1] * s + 0.5f);
        const POINT at = pop_place(key, w, h);
        HWND nw = CreateWindowExW(WS_EX_LAYERED | WS_EX_APPWINDOW | (top ? WS_EX_TOPMOST : 0), L"LongshotPopout", L"",
                                  WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU, at.x, at.y, w > 0 ? w : 1, h > 0 ? h : 1, NULL, NULL,
                                  GetModuleHandleA(NULL), NULL);
        if (!nw) {   /* (never shown: the window stays in the game's picture, UI never told it is out) */
            hos_log("display: a pop-out window was not made (error %lu)", (unsigned long)GetLastError());
            AcquireSRWLockExclusive(&pop_lock);
            if (p->key == key && p->made) p->failed = 1;
            ReleaseSRWLockExclusive(&pop_lock);
            continue;
        }
        AcquireSRWLockExclusive(&pop_lock);
        if (p->made && p->key == key && !p->w) {
            p->w = nw, p->topped = top;
            wcscpy(title, p->title), p->titled = 1;
            ReleaseSRWLockExclusive(&pop_lock);
            SetWindowTextW(nw, title);
        } else {   /* (no longer asked meanwhile) */
            ReleaseSRWLockExclusive(&pop_lock);
            DestroyWindow(nw);
        }
    }
}
