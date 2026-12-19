/* On Linux a key pressed in the game's window reaches the key press queue (host/rx_backend.c, take_key_press): the
   event loop's key-down case (host/posix/display_sdl.c, cut) fed SDL events: a press taken once, repeats and Alt+ keys
   not presses, Shift as VK_SHIFT; the control bridge's key counts with the window unfocused, a real one does not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "host/hos_sdl.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)

#include "cut/kpq_api.inc"

#include "cut/kpq_queue.inc"

/* ---- host/posix/display_sdl.c: the window's state the key-down case reads, stood in for ---- */
volatile uint8_t hos_posix_keys[256];
volatile int hos_posix_window[4] = {1};
volatile int hos_posix_bridge_held;   /* (a key the control bridge holds: none here) */
const uint8_t *hos_sdl_keys(int *n) { *n = 0; return NULL; }   /* (no key held: the presses come from the events) */
uint32_t hos_sdl_mouse_buttons(void) { return 0; }
static volatile LONG mouse_captured;
static int menu_open, esc_had_capture, fullscreen, fullscreen_set;
static void mouse_capture(int on) { mouse_captured = on; }
static void set_fullscreen(int on) { fullscreen = on, fullscreen_set++; }
static int hos_text_focus(void) { return 0; }
static void text_key(const HosSdlEvent *e) { (void)e; }
static void hos_log(const char *fmt, ...) { (void)fmt; }   /* (the keys' part logs the bridge's presses: no log here) */
/* (host/nn_hid.c's keyboard policy, #152: the keyboard counts here, On) */
int hos_keyboard_counts(int key) { (void)key; return 1; }
void hos_keyboard_note_dropped(void) {}
static int ff_presses, ff_alt;   /* (host/nn_hid.c's Fast-forward toggle: F3's and Alt's presses the window notes; its
                                    latch is fast_forward_toggle.c's) */
static void hos_fast_forward_key_down(int vk) { ff_presses += vk == 0x72, ff_alt += vk == VK_LMENU || vk == VK_RMENU; }
static int focus_reported;   /* (display_sdl.c's: SDL has said the window has the focus) */

#include "cut/kpq_keys.inc"

static void key_event(int scancode, int repeat, int mod, int bridge) {
    HosSdlEvent e;
    memset(&e, 0, sizeof e);
    e.type = HOS_SDL_EV_KEY_DOWN, e.scancode = scancode, e.repeat = repeat, e.mod = (uint16_t)mod, e.bridge = bridge;
    switch (e.type) {
#include "cut/kpq_key_down.inc"
    }
}
static void key_down(int scancode, int repeat, int mod) { key_event(scancode, repeat, mod, 0); }

int main(void) {
    int (*take)(int) = host_take_key_press;
    CHECK(take != NULL);                        /* the renderer has the queue on Linux (MkwVkHost.take_key_press) */
    CHECK(!take(VK_INSERT));
    key_down(73, 0, 0);                         /* Insert */
    CHECK(take(VK_INSERT));                     /* one press... */
    CHECK(!take(VK_INSERT));                    /* ...taken once */
    key_down(73, 1, 0);                         /* SDL's repeat of a held key: no new press */
    CHECK(!take(VK_INSERT));
    key_down(81, 0, 0), key_down(81, 1, 0), key_down(81, 1, 0);   /* Down, held */
    CHECK(take(VK_DOWN) && !take(VK_DOWN));
    key_down(4, 0, 0);                          /* A */
    CHECK(take('A'));
    key_down(40, 0, 0), key_down(41, 0, 0);     /* Enter, Esc */
    CHECK(take(VK_RETURN) && take(VK_ESCAPE) && !esc_had_capture);   /* (the mouse was free: none to give back) */
    key_down(229, 0, 3);                        /* right Shift: VK_SHIFT, as Windows' WM_KEYDOWN gives it */
    CHECK(take(VK_SHIFT));
    key_down(40, 0, 0x100);                     /* Alt+Enter: fullscreen, not Enter (Windows: WM_SYSKEYDOWN) */
    CHECK(fullscreen_set == 1 && !take(VK_RETURN));
    /* the control bridge's key (hos_display_push_key: SDL's event marked, read back with bridge set), the window not
       focused, as a windowed test run's: taken as the bridge's, and the menu counts it; a real press there it does not */
    hos_posix_window[0] = 0;
    key_event(73, 0, 0, 1);
    const int bridged = take(VK_INSERT);
    CHECK(bridged == MKW_VK_KEY_PRESS_BRIDGE && mkw_vk_key_press_counts(bridged, 0));
    CHECK(!take(VK_INSERT));
    key_down(73, 0, 0);
    const int own = take(VK_INSERT);
    CHECK(own == MKW_VK_KEY_PRESS_OWN && !mkw_vk_key_press_counts(own, 0) && mkw_vk_key_press_counts(own, 1));
    key_down(73, 0, 0), key_event(73, 0, 0, 1);   /* (both before a take: the bridge's, so it counts) */
    CHECK(take(VK_INSERT) == MKW_VK_KEY_PRESS_BRIDGE);
    CHECK(!mkw_vk_key_press_counts(0, 1));
    hos_posix_window[0] = 1;
    /* Fast-forward toggle's F3 presses: F3's first key-down in the window, never a repeat or Alt+F3; the control
       bridge's only once SDL has said the window has the focus (focus_reported): pressed unfocused, or while the
       launcher still has the window hidden at startup (hos_posix_window[0] is 1 from the start), it would turn on with
       no focus loss to come and turn it off */
    key_down(60, 0, 0);                         /* F3 */
    CHECK(ff_presses == 1);
    key_down(60, 1, 0), key_down(60, 0, 0x100); /* its repeat; Alt+F3 */
    CHECK(ff_presses == 1);
    key_event(60, 0, 0, 1);                     /* the bridge's F3 at startup: no focus reported yet */
    CHECK(ff_presses == 1);
    focus_reported = 1;
    key_event(60, 0, 0, 1);                     /* the bridge's F3, the window focused */
    CHECK(ff_presses == 2);
    focus_reported = 0;
    key_event(60, 0, 0, 1);                     /* the bridge's F3 after the focus was lost */
    CHECK(ff_presses == 2);
    /* Alt itself is a press (a Fast-forward key may be it), its own modifier set as SDL sends it; not its repeat */
    key_down(226, 0, 0x100), key_down(230, 0, 0x200), key_down(226, 1, 0x100);
    CHECK(ff_alt == 2);
    /* the wheel in play (hos_vk_note_wheel, the windows' wheel case): a notch (120) a press of the game's latch under
       WheelUp (0x0E: byte 1, bit 6) or WheelDown (0x0F: bit 7), read once (hos_key_take_presses); never the menu's
       queue (the Insert menu has the wheel as itself) */
    uint8_t got[32];
    hos_key_take_presses(got);
    hos_vk_note_wheel(60);
    hos_key_take_presses(got);
    CHECK(!(got[1] & 0xC0));                    /* half a notch: no press yet */
    hos_vk_note_wheel(60);
    hos_key_take_presses(got);
    CHECK(got[1] == 0x40);                      /* the rest of it: WheelUp */
    hos_key_take_presses(got);
    CHECK(!(got[1] & 0xC0));                    /* taken once */
    hos_vk_note_wheel(120), hos_vk_note_wheel(120), hos_vk_note_wheel(120);
    hos_key_take_presses(got);
    CHECK(got[1] == 0x40);                      /* several notches between two reads: one press */
    hos_key_take_presses(got);
    CHECK(!(got[1] & 0xC0));
    hos_vk_note_wheel(60), hos_vk_note_wheel(-40), hos_vk_note_wheel(-40);
    hos_key_take_presses(got);
    CHECK(!(got[1] & 0xC0));                    /* a turn back starts again: 80 of the 120 down */
    hos_vk_note_wheel(-40);
    hos_key_take_presses(got);
    CHECK(got[1] == 0x80);                      /* WheelDown */
    CHECK(!take(0x0E) && !take(0x0F));          /* the menu's queue: nothing */
    return 0;
}
