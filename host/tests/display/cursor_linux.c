/* The cursor over the SDL window (host/posix/display_sdl.c) hides once the pads or keys are used and after the idle
   delay with the focus, and shows when the mouse is used, as on Windows (#892); moves of up to 4 units, or the first
   after a resize, do not bring it back; the menu and a lost focus show it; the capture restarts the delay. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
static int64_t now_ns = 1000, input_ns;
int64_t hos_now_ns(void) { return ++now_ns; }
static int menu_open;
static volatile int hos_posix_window[4] = {1};
volatile int mouse_captured;   /* (the camera's mouse: the idle rule leaves it to the relative mode) */
static int calls, shown_now = 1;
static void hos_sdl_cursor(int shown) { calls++, shown_now = shown; }
static void hos_sdl_mouse_position(float *x, float *y) { *x = 500; *y = 400; }
static void hos_sdl_cursor_shape(int shape) { (void)shape; }   /* (hos_sdl.c's: UI's cursor shapes) */
#include "cut/cursor_linux.inc"
/* (the capture: what it asks of SDL and of the camera's motion does nothing here) */
static volatile int mouse_dx, mouse_dy;
#define InterlockedExchange(p, v) (*(p) = (v))
static int esc_had_capture;
static void *window;
static void hos_sdl_relative_mouse(void *w, int on) { (void)w, (void)on; }
#include "host_settings.h"
int setting_value(const char *field, int otherwise) { (void)field; return otherwise; }
#include "cut/cursor_linux_capture.inc"
int64_t hos_player_input_ns(void) { return input_ns; }
static void pad(void) { input_ns = ++now_ns; }
static int shown(void) { cursor_apply(); return shown_now; }
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    CHECK(shown() && calls == 0);                   /* the window opens with its cursor shown, and SDL is not asked */
    gm_mouse_init();                                /* the current position, before any motion event */
    pad(); CHECK(!shown() && calls == 1);           /* the first pad or key input hides it */
    CHECK(!shown() && calls == 1);                  /* once: SDL is asked again only for a change */
    gm_mouse_moved(505, 400); CHECK(shown() && calls == 2);   /* the first motion shows it */
    gm_mouse_moved(500, 400); CHECK(shown());
    pad(); CHECK(!shown() && calls == 3);
    gm_mouse_moved(500, 400); CHECK(!shown());      /* a repeat at rest */
    gm_mouse_moved(503.5f, 396); CHECK(!shown());   /* within 4 units of where it was hidden */
    gm_mouse_moved(496, 404); CHECK(!shown());      /* (from that point, not from the last move) */
    gm_mouse_moved(504.5f, 400); CHECK(shown() && calls == 4);   /* past them: the mouse used */
    gm_mouse_moved(504.75f, 400); CHECK(shown());   /* shown: any other point counts, a fraction too (SDL3), */
    pad(); CHECK(!shown());
    gm_mouse_moved(507, 400); CHECK(!shown());      /* and it is the point measured from next (2.25 from it, 7 from the first) */
    gm_mouse_moved(504.75f, 395); CHECK(shown());   /* either axis, from the last point a move counted at */
    pad(); CHECK(!shown());
    gm_rebase = 1; gm_mouse_moved(900, 700); CHECK(!shown());   /* the window changed size under a cursor at rest (F11) */
    gm_mouse_moved(903, 697); CHECK(!shown());      /* the new point is the one measured from */
    gm_mouse_moved(905, 700); CHECK(shown());
    pad(); CHECK(!shown());
    gm_mouse_used(); CHECK(shown());                /* a button pressed */
    pad(); CHECK(!shown());
    menu_open = 1; CHECK(shown());                  /* the Insert menu shows it, for its clicks */
    menu_open = 0; CHECK(!shown());                 /* and closed without the mouse used, it hides again */
    hos_posix_window[0] = 0; CHECK(shown());        /* without the focus it is shown */
    hos_posix_window[0] = 1; CHECK(!shown());
    /* the idle delay: still and in front, hidden; a move brings it back, and the menu or the focus keeps it */
    gm_mouse_used(); CHECK(shown());
    now_ns += 3000000000LL; CHECK(!shown());        /* the mouse still past the delay: hidden */
    gm_mouse_moved(900, 400); CHECK(shown());       /* a move brings it back */
    gm_mouse_used(); now_ns += 1000000000LL; CHECK(shown());   /* under the delay: shown */
    menu_open = 1; now_ns += 3000000000LL; CHECK(shown());     /* the Insert menu's clicks need it */
    gm_mouse_moved(901, 400); menu_open = 0; CHECK(shown());   /* so a one-unit move under it counted: closed, shown */
    menu_open = 1; now_ns += 3000000000LL; CHECK(shown());
    menu_open = 0; CHECK(!shown());                            /* closed by a key, the mouse still: hidden */
    gm_mouse_used(); hos_posix_window[0] = 0; now_ns += 3000000000LL; CHECK(shown());   /* without the focus: not hidden */
    hos_posix_window[0] = 1; CHECK(shown());        /* back in front (Alt+Tab): the delay starts again */
    now_ns += 1000000000LL; CHECK(shown());
    now_ns += 2000000000LL; CHECK(!shown());        /* and past it, hidden */
    hos_posix_window[0] = 0; CHECK(shown());        /* hidden by the delay, away (shown without the focus) */
    hos_posix_window[0] = 1; CHECK(shown());        /* and back: shown, the delay again */
    now_ns += 1000000000LL; CHECK(shown());
    now_ns += 2000000000LL; CHECK(!shown());
    hos_posix_window[0] = 0; gm_focus_changed(0);
    hos_posix_window[0] = 1; gm_focus_changed(1); CHECK(shown()); /* both events between cursor applications */
    now_ns += 3000000000LL; CHECK(!shown());
    gm_mouse_used(); pad(); CHECK(!shown());
    hos_posix_window[0] = 0; gm_focus_changed(0);
    hos_posix_window[0] = 1; gm_focus_changed(1); CHECK(!shown()); /* pad-hidden stays hidden */
    hos_posix_window[0] = 0; CHECK(shown());
    hos_posix_window[0] = 1; CHECK(!shown());       /* hidden by the pads, away and back: still hidden */
    esc_had_capture = 1;
    gm_mouse_used(); mouse_capture(1); CHECK(mouse_captured && !esc_had_capture);   /* (captured again: Esc's note is spent) */
    now_ns += 3000000000LL; CHECK(shown());         /* the captured mouse is the camera's (the relative mode hides it) */
    mouse_capture(0); CHECK(shown());               /* let go past the delay: shown, the delay starts now */
    now_ns += 1000000000LL; CHECK(shown());
    now_ns += 2000000000LL; CHECK(!shown());        /* and past it, hidden */
    gm_mouse_used(); mouse_capture(1); pad(); mouse_capture(0);
    CHECK(!shown());                                /* a pad used while captured: hidden when let go */
    puts("ok");
    return 0;
}
