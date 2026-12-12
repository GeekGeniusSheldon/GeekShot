/* While a game menu has the mouse, host/display.c tells the game's thread (hos_mouse_in_game_menu), so the mouse's side
   buttons stay their controls' (Mouse 4 on A confirmed nothing in a text box's choices, #1306): menus_mouse run through
   a game menu, the Insert menu over it and gone, and the Insert menu alone. */
#include <stdint.h>
#include <stdio.h>
typedef long LONG;
typedef int64_t LONG64;
typedef void *HWND;
typedef struct { LONG x, y; } POINT;
typedef struct { int unused; } HosPointer;
static LONG InterlockedExchange(volatile LONG *t, LONG v) { const LONG was = *t; *t = v; return was; }
static int64_t now_ns = 5000000000LL;
static int64_t hos_now_ns(void) { return now_ns += 1000000; }
void hos_input_clear_toggles(void) {}
static void GetCursorPos(POINT *at) { at->x = 300, at->y = 200; }
static HWND GetForegroundWindow(void) { return (HWND)(uintptr_t)1; }
static volatile LONG mouse_captured, gm_shown;
static LONG gm_mx, gm_my;
static HosPointer pointer, game_pointer;
static int menu_open, captured_before_menu, esc_had_capture, game_menu_open;
static void mouse_capture(HWND w, int on) { (void)w; mouse_captured = on; }
static void gm_cursor_off(HWND w) { (void)w; }
static void cursor_shape_now(HWND w) { (void)w; }
static void hos_pointer_reset(HosPointer *p) { (void)p; }
static void pointer_update(HWND w, uint32_t pressed, int wheel) { (void)w, (void)pressed, (void)wheel; }
#include "cut/gm_mouse.inc"
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    const HWND w = (HWND)(uintptr_t)1;
    CHECK(!hos_mouse_in_game_menu());                            /* play */
    mouse_captured = 1;
    menus_mouse(w, 0, 1);
    CHECK(hos_mouse_in_game_menu() && !mouse_captured);          /* a game menu opened: it has the mouse */
    menus_mouse(w, 1, 1);
    CHECK(!hos_mouse_in_game_menu());                            /* the Insert menu over it: the mouse is that one's */
    menus_mouse(w, 0, 1);
    CHECK(hos_mouse_in_game_menu() && !mouse_captured);          /* and the game menu's again */
    menus_mouse(w, 0, 0);
    CHECK(!hos_mouse_in_game_menu() && mouse_captured);          /* closed: the capture is back */
    menus_mouse(w, 1, 0);
    CHECK(!hos_mouse_in_game_menu() && !mouse_captured);         /* the Insert menu alone */
    menus_mouse(w, 0, 0);
    CHECK(!hos_mouse_in_game_menu() && mouse_captured);
    puts("ok");
    return 0;
}
