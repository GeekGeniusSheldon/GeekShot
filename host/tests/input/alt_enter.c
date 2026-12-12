/* Alt+Enter toggles fullscreen and presses no button (#390): kmap_down (host/kmap_down.h) hides Enter while Alt is held. And
   the window procedures' WM_SYSCHAR and WM_SYSCOMMAND cases (host/display.c, the game's window and a pop-out's), each alone:
   Alt+letter never reaches DefWindowProc (Windows beeps), Alt+Space does; an Alt tap's SC_KEYMENU starts no menu mode.
   ALT_CASE: 0 kmap_down, 1/2 WM_SYSCHAR (game/pop), 3/4 WM_SYSCOMMAND (game/pop). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
#if ALT_CASE == 0
#define VK_RETURN 0x0D
#define VK_MENU 0x12
#define VK_TAB 0x09
static int held[256];
static int down(int vk) { return held[vk & 255]; }
#include "host/kmap_down.h"
int main(void) {
    held[VK_RETURN] = 1;
    CHECK(kmap_down(VK_RETURN, down));   /* Enter alone is Plus */
    held[VK_MENU] = 1;
    CHECK(!kmap_down(VK_RETURN, down));  /* Alt+Enter is not */
    held[VK_TAB] = 1;
    CHECK(kmap_down(VK_TAB, down));      /* Alt hides no other key */
    held[VK_RETURN] = 0;
    CHECK(!kmap_down(VK_RETURN, down));
    held[VK_MENU] = 0;
    CHECK(!kmap_down(VK_MENU, down) && kmap_down(VK_TAB, down));
    return 0;
}
#else
typedef void *HWND;
typedef unsigned UINT;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef int BOOL;
#define TRUE 1
#define WM_SYSCHAR 0x106
#define WM_SYSCOMMAND 0x112
#define SC_KEYMENU 0xF100
#define SC_CLOSE 0xF060
#define SC_SCREENSAVE 0xF140
#define SCF_ISSECURE 0x00000001
#define SPI_GETSCREENSAVESECURE 0x0076
static int forwarded, fullscreen, framed_fullscreen, renderer;
static UINT forwarded_msg;
static WPARAM forwarded_wp;
static LPARAM forwarded_lp;
static const LRESULT default_result = 77;
static int hos_fullscreen_refuses_command(int a, int b, int iconic, unsigned long command) { (void)a, (void)b, (void)iconic, (void)command; return 0; }
static BOOL IsIconic(HWND w) { (void)w; return 0; }
static HWND GetForegroundWindow(void) { return NULL; }
static BOOL SystemParametersInfoA(UINT action, UINT param, void *value, UINT flags) { (void)action, (void)param, (void)value, (void)flags; return 0; }
static LRESULT def_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    (void)w;
    forwarded++, forwarded_msg = msg, forwarded_wp = wp, forwarded_lp = lp;
    return default_result;
}
#define DefWindowProcA def_proc
#define DefWindowProcW def_proc
static LRESULT call(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
#if ALT_CASE == 1
#include "cut/alt_syschar_game.inc"
#elif ALT_CASE == 2
#include "cut/alt_syschar_pop.inc"
#elif ALT_CASE == 3
#include "cut/alt_syscommand_game.inc"
#else
#include "cut/alt_syscommand_pop.inc"
#endif
    }
    return def_proc(w, msg, wp, lp);
}
int main(void) {
    (void)fullscreen, (void)framed_fullscreen, (void)renderer;
    (void)hos_fullscreen_refuses_command, (void)IsIconic, (void)GetForegroundWindow, (void)SystemParametersInfoA;
#if ALT_CASE <= 2
    const LPARAM alt_press = (1 << 29) | 1, space_lp = alt_press | (0x39 << 16);
    const struct { WPARAM ch; LPARAM scan; } eaten[] = {{'w', 0x11}, {'1', 0x02}, {'.', 0x34}, {'\r', 0x1C}};
    for (int i = 0; i < 4; i++) {   /* (Alt+letter, digit, punctuation, Enter: no sound) */
        forwarded = 0;
        CHECK(call(NULL, WM_SYSCHAR, eaten[i].ch, alt_press | (eaten[i].scan << 16)) == 0);
        CHECK(forwarded == 0);
    }
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, ' ', space_lp) == default_result);
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCHAR && forwarded_wp == ' ' && forwarded_lp == space_lp);
#else
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCOMMAND, SC_KEYMENU, 0) == 0);   /* an Alt tap: no menu mode */
    CHECK(forwarded == 0);
    CHECK(call(NULL, WM_SYSCOMMAND, SC_KEYMENU, ' ') == default_result);   /* Alt+Space: the system menu */
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCOMMAND && forwarded_wp == SC_KEYMENU && forwarded_lp == ' ');
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCOMMAND, SC_CLOSE, 0) == default_result);
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCOMMAND && forwarded_wp == SC_CLOSE);
#endif
    return 0;
}
#endif
