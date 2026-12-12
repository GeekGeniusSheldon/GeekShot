/* The controls as the host reads them (host/nn_hid.c), over fake key states and the game's table's stand-in: a mouse
   button only from a press made while captured and the capturing click let go, kept till let go (#1130, #1306), both pad
   slots through one Hold/Toggle latch, the HUD shortcut owning its inputs, a read keeping its bindings, Alt+Enter no key. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "vk_api.h"
#include "host/hold_toggle.h"
typedef long LONG;
typedef unsigned long DWORD;
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void AcquireSRWLockShared(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockShared(SRWLOCK *p) { (void)p; }
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_CAPITAL 0x14
#define VK_SPACE 0x20
#define VK_NUMPAD0 0x60
#define VK_NUMPAD2 0x62
#define VK_NUMPAD4 0x64
#define VK_NUMPAD6 0x66
#define VK_NUMPAD8 0x68
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define MAX_PATH 260
#define NULL_MODULE 0
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) *p = v; return o; }
static void Sleep(int ms) { (void)ms; }
static void hos_log(const char *f, ...) { (void)f; }
#include "host/tests/game_binds_stub.h"
static int held[256];
static uint64_t pad_raw_game;
static int hud_toggles;
void hos_gameplay_hud_toggle(void) { hud_toggles++; }
static int key(int vk) { return held[vk & 255]; }
#include "host/kmap_down.h"
#include "cut/bound_keys.inc"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void release(void) { memset(held, 0, sizeof held); }
int main(void) {
    release(), held['W'] = 1;
    CHECK(bound_down(HOS_KEY_MOVE_UP, 0));
    release(), held[VK_LEFT] = 1;
    CHECK(bound_down(HOS_KEY_CAM_LEFT, 0));
    /* the mouse's left button: held when the capture begins, it counts only after it was let go */
    release(), held[VK_LBUTTON] = 1;
    mouse_buttons_arm(1, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(1, 0), held[VK_LBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    CHECK(!bound_down(HOS_SW_Y, 0));   /* not while the mouse is not captured */
    /* the capture ends with the button still held (one of the game's menus took the mouse: the ocarina's song sheet,
       shown while ZL is held): the press stays the game's until the button is let go, as a key's does. Dropped at
       once, the song sheet the right button opened closed again (Longshot #1130) */
    mouse_buttons_arm(0, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm(0, 0);
    CHECK(bound_down(HOS_SW_Y, 1) && !bound_down(HOS_SW_ZL, 1));   /* (for as long as it is held; no other button) */
    mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));   /* the capture back with it still held: still the same press */
    mouse_buttons_arm(0, 0), release(), mouse_buttons_arm(0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));   /* let go: over */
    held[VK_LBUTTON] = 1, mouse_buttons_arm(0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));   /* a press made while the mouse is free is the menu's click, not the game's */
    mouse_buttons_arm(1, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));   /* and a new capture arms again: not until it was let go */
    release(), mouse_buttons_arm(1, 0), held[VK_RBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_ZL, 1));   /* the right button, ZL: the report's case */
    mouse_buttons_arm(0, 0);
    CHECK(bound_down(HOS_SW_ZL, 1));
    release(), mouse_buttons_arm(0, 0);
    CHECK(!bound_down(HOS_SW_ZL, 1));
    /* one of the game's menus has the mouse: the side buttons stay their controls', the other three are its clicks */
    game_bind(HOS_BIND_KEY, HOS_SW_B, 1, VK_XBUTTON1), game_bind(HOS_BIND_KEY, HOS_SW_X, 1, VK_XBUTTON2);
    game_bind(HOS_BIND_KEY, HOS_SW_R, 1, VK_MBUTTON);
    release(), mouse_buttons_arm(0, 1);
    held[VK_LBUTTON] = held[VK_RBUTTON] = held[VK_MBUTTON] = held[VK_XBUTTON1] = held[VK_XBUTTON2] = 1;
    mouse_buttons_arm(0, 1);
    CHECK(bound_down(HOS_SW_B, 1) && bound_down(HOS_SW_X, 1));
    CHECK(!bound_down(HOS_SW_Y, 1) && !bound_down(HOS_SW_ZL, 1) && !bound_down(HOS_SW_R, 1));
    mouse_buttons_arm(0, 0);           /* the menu closed and the mouse is free: a press it got stays until let go */
    CHECK(bound_down(HOS_SW_B, 1));
    release(), mouse_buttons_arm(0, 0), held[VK_XBUTTON1] = 1, mouse_buttons_arm(0, 0);
    CHECK(!bound_down(HOS_SW_B, 1));   /* pressed while the mouse is free: not the game's */
    mouse_buttons_arm(0, 1);           /* held as the next menu opens: only after it was let go */
    CHECK(!bound_down(HOS_SW_B, 1));
    release(), mouse_buttons_arm(0, 1), held[VK_XBUTTON1] = 1, mouse_buttons_arm(1, 0), mouse_buttons_arm(0, 1);
    CHECK(bound_down(HOS_SW_B, 1));    /* from the menu into play and back, held: one press */
    release(), mouse_buttons_arm(0, 0);
    /* a game screen on Linux, the mouse let go and no pointing of the game's: the window's own events alone say which
       presses are its controls, each from its down to its up (host/posix/display_sdl.c hos_mouse_screen_buttons: 1 left,
       2 right, 4 middle, 8 and 16 the side buttons) */
    held[VK_LBUTTON] = 1, mouse_buttons_arm_screen(0, 0, 1, 1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));    /* the left button on the screen: Y, from the first read that sees it */
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    held[VK_LBUTTON] = 1, mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));   /* down, but the UI's (a click on a mod window): not the game's */
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    held[VK_RBUTTON] = held[VK_MBUTTON] = held[VK_XBUTTON1] = 1, mouse_buttons_arm_screen(0, 0, 1, 2 | 4 | 8, 0);
    CHECK(bound_down(HOS_SW_ZL, 1) && bound_down(HOS_SW_R, 1) && bound_down(HOS_SW_B, 1));
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    CHECK(!bound_down(HOS_SW_ZL, 1) && !bound_down(HOS_SW_R, 1) && !bound_down(HOS_SW_B, 1));
    /* Y counted, then let go and pressed again on a mod window between two reads: the screen's word is gone, so the
       new press, the UI's, is no Y though the button is down at both reads */
    held[VK_LBUTTON] = 1, mouse_buttons_arm_screen(0, 0, 1, 1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    /* that UI press still held as the screen closes and the camera takes the mouse: not Y till let go and pressed */
    mouse_buttons_arm(1, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(1, 0), held[VK_LBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(0, 0);
    /* held in play as a screen opens (the ocarina's song sheet, ZL held, lets the capture go): the host names it for the
       screen till its up, so it is the same press till let go */
    mouse_buttons_arm(1, 0), held[VK_RBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_ZL, 1));
    mouse_buttons_arm_screen(0, 0, 1, 2, 0);
    CHECK(bound_down(HOS_SW_ZL, 1));
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    CHECK(!bound_down(HOS_SW_ZL, 1));
    /* the game's input held (the Insert menu, a mod window with the focus): nothing counts, and a press made meanwhile
       never does, till let go and pressed again with the input free */
    held[VK_XBUTTON1] = 1, mouse_buttons_arm_screen(0, 0, 1, 8, 1);
    CHECK(!bound_down(HOS_SW_B, 1));
    mouse_buttons_arm_screen(0, 0, 1, 8, 0);
    CHECK(!bound_down(HOS_SW_B, 1));
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0), held[VK_XBUTTON1] = 1, mouse_buttons_arm_screen(0, 0, 1, 8, 0);
    CHECK(bound_down(HOS_SW_B, 1));
    mouse_buttons_arm_screen(0, 0, 1, 8, 1);   /* (and held again while it counts: nothing, till the input is free) */
    CHECK(!bound_down(HOS_SW_B, 1));
    /* Y on the screen, still held as the screens close and the camera takes the mouse: Y on while the window names that
       same press (it does till its up), off once it does not: let go and pressed again on a mod window between two
       reads, the button down at both, is the UI's press */
    release(), mouse_buttons_arm_screen(0, 0, 1, 0, 0);
    held[VK_LBUTTON] = 1, mouse_buttons_arm_screen(0, 0, 1, 1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(1, 0, 0, 1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(1, 0, 0, 1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(1, 0, 0, 0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(1, 0, 0, 0, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(1, 0), held[VK_LBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));   /* (let go: a press of the camera's mouse is Y as ever) */
    release(), mouse_buttons_arm(0, 0);
    /* a press the UI took (told shifted by 8), the system's state read apart and still showing the up before it: never
       armed meanwhile, so it is no Y when the system's state shows it down; let go (the window's up), Y as ever */
    release(), mouse_buttons_arm(1, 0);
    mouse_buttons_arm_screen(1, 0, 0, 1u << 8, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    held[VK_LBUTTON] = 1, mouse_buttons_arm_screen(1, 0, 0, 1u << 8, 0);
    CHECK(!bound_down(HOS_SW_Y, 1));
    mouse_buttons_arm_screen(1, 0, 0, 0, 0);   /* (let go in the window; the system's state still down) */
    CHECK(!bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(1, 0), held[VK_LBUTTON] = 1, mouse_buttons_arm(1, 0);
    CHECK(bound_down(HOS_SW_Y, 1));
    release(), mouse_buttons_arm(0, 0);
    /* Enter with Alt is fullscreen, not Plus */
    game_bind(HOS_BIND_KEY, HOS_SW_PLUS, 0, VK_RETURN);
    release(), held[VK_RETURN] = held[VK_MENU] = 1;
    CHECK(!bound_down(HOS_SW_PLUS, 0));
    /* both gamepad slots press the same logical button, through one latch */
    game_bind(HOS_BIND_PAD, HOS_SW_A, 1, HOS_PAD_RPADDLE1);
    const uint64_t face = 1ULL << HOS_PAD_EAST, paddle = 1ULL << HOS_PAD_RPADDLE1, a = 1ULL << HOS_SW_A;
    toggle_reset = 0;
    CHECK(bound_pad_buttons(face) == a && bound_pad_buttons(paddle) == a && bound_pad_buttons(face | paddle) == a);
    CHECK(toggle_reset);               /* (a change of the bindings releases the toggled buttons) */
    HoldToggle toggle = {0};
    CHECK(hold_toggle_apply(&toggle, bound_pad_buttons(face), a, 0) == a);
    CHECK(hold_toggle_apply(&toggle, 0, a, 0) == a);
    CHECK(hold_toggle_apply(&toggle, bound_pad_buttons(paddle), a, 0) == 0);
    CHECK(bound_pad_buttons(1ULL << HOS_PAD_TOUCHPAD) == 0);
    game_bind(HOS_BIND_PAD, HOS_SW_A, 1, -1);
    CHECK(bound_pad_buttons(paddle) == 0 && bound_pad_buttons(face) == a);
    /* a live shortcut may overlap another control's inputs: it owns each physical press */
    release(), hud_shortcut(1, 0);
    held['E'] = 1;
    game_bind(HOS_BIND_KEY, HOS_KEY_TOGGLE_HUD, 0, 'E');
    CHECK(!bound_down(HOS_SW_A, 0));
    hud_shortcut(0, 0);                /* the Insert menu owns the key while capturing */
    hud_shortcut(1, 0);                /* still held after rebinding */
    CHECK(hud_toggles == 0);
    release(), hud_shortcut(1, 0);
    held['E'] = 1;
    hud_shortcut(1, 0), hud_shortcut(1, 0);
    CHECK(hud_toggles == 1);
    release();
    game_bind(HOS_BIND_PAD, HOS_KEY_TOGGLE_HUD, 1, HOS_PAD_EAST);
    hud_shortcut(1, 0);
    pad_raw_game = face;
    hud_shortcut(1, 0), hud_shortcut(1, 0);
    CHECK(hud_toggles == 2 && bound_pad_buttons(face) == 0);
    game_bind(HOS_BIND_PAD, HOS_KEY_TOGGLE_HUD, 1, -1);
    CHECK(bound_pad_buttons(face) == a);
    game_bind(HOS_BIND_KEY, HOS_KEY_TOGGLE_HUD, 0, 0);
    held['E'] = 1;
    CHECK(bound_down(HOS_SW_A, 0));
    /* a read keeps the bindings it began with */
    binds_load();
    input_snapshot_active = 1;
    game_bind(HOS_BIND_KEY, HOS_SW_A, 0, 'T');
    CHECK(bound_down(HOS_SW_A, 0));
    input_snapshot_active = 0;
    CHECK(!bound_down(HOS_SW_A, 0));
    return fails != 0;
}
