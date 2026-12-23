/* The Keyboard layout setting's Auto reads the keyboard the game's keys are read with (host/nn_hid.c hos_keyboard_layout).

Windows names a letter key by the layout of the thread whose input it is: the game's keys (GetAsyncKeyState) by the
layout of the thread owning the game's window, while it is in front. Windows may keep a layout per app: the app the
game was started from can type AZERTY while the game's new window types US QWERTY. Read at the start, before the game's
window, Auto took the window in front's (that app's) and laid Z and Q out for moving, keys the game's window never gave.
hos_keyboard_layout answers -1 until a window of the game's process is in front, then its thread's layout; the caller's
own (the settings' thread at the start: no window, the default input language) is never read.

hos_keyboard_layout is cut out of nn_hid.c and compiled against stand-ins for user32: the caller on the default input
language, another app's window and the game's window, each thread on its own layout, each layout's keys at the US Q, W,
E, R and Y places.

*/
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#define _WIN32 1   /* (the Windows half of the cut: user32 is the stand-ins below) */
#endif
typedef unsigned int UINT;
typedef unsigned long DWORD;
typedef struct Window *HWND;
typedef void *HKL;
#define MAPVK_VSC_TO_VK 1u
#define VK_OEM_COMMA 0xBCu
#define VK_OEM_PERIOD 0xBEu
#define VK_OEM_7 0xDEu
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
/* the keys at scan codes 0x10 to 0x15 (the US Q W E R T Y places) of US, AZERTY, QWERTZ, Dvorak and Colemak */
static const UINT layouts[5][6] = {
    {'Q', 'W', 'E', 'R', 'T', 'Y'},
    {'A', 'Z', 'E', 'R', 'T', 'Y'},
    {'Q', 'W', 'E', 'R', 'T', 'Z'},
    {VK_OEM_7, VK_OEM_COMMA, VK_OEM_PERIOD, 'P', 'Y', 'F'},
    {'Q', 'W', 'F', 'P', 'G', 'J'},
};
struct Window { DWORD thread, pid; };
static struct Window game = {7, 1}, other = {9, 2};   /* (the game's window, in this process; another app's) */
static HWND front;             /* (the window in front; NULL none) */
static int caller_layout;      /* (the calling thread's: the default input language) */
static int game_layout;        /* (the game's window's thread's) */
static int other_layout;       /* (the other app's window's thread's) */
static HKL hkl_of(int layout) { return (HKL)(&layouts[layout]); }
static UINT key_at(UINT scan, HKL hkl) {
    const UINT (*l)[6] = (const UINT (*)[6])hkl;
    return scan >= 0x10 && scan <= 0x15 ? (*l)[scan - 0x10] : 0;
}
static HWND GetForegroundWindow(void) { return front; }
static DWORD GetWindowThreadProcessId(HWND w, DWORD *pid) {
    if (pid) *pid = w ? w->pid : 0;
    return w ? w->thread : 0;
}
static DWORD GetCurrentProcessId(void) { return 1; }
static HKL GetKeyboardLayout(DWORD thread) {
    return hkl_of(thread == 7 ? game_layout : thread == 9 ? other_layout : caller_layout);
}
static UINT MapVirtualKeyExW(UINT code, UINT map, HKL hkl) { return map == MAPVK_VSC_TO_VK ? key_at(code, hkl) : 0; }
static UINT MapVirtualKeyW(UINT code, UINT map) { return MapVirtualKeyExW(code, map, hkl_of(caller_layout)); }
#include "cut/keyboard_layout.inc"
int main(void) {
    (void)MapVirtualKeyW, (void)MapVirtualKeyExW, (void)GetForegroundWindow, (void)GetWindowThreadProcessId;
    (void)GetKeyboardLayout, (void)GetCurrentProcessId;   /* (the stand-ins the cut may leave unused) */
    for (int l = 0; l < 5; l++) {
        caller_layout = l, front = NULL;
        CHECK(hos_keyboard_layout() == -1);   /* (no window in front: not yet, whatever the caller's) */
    }
    /* (the app the game was started from types AZERTY, in front; the game's window, not made yet or behind, US) */
    caller_layout = 0, other_layout = 1, game_layout = 0, front = &other;
    CHECK(hos_keyboard_layout() == -1);
    /* (the game's window in front: its own thread's layout, US, not the other app's AZERTY) */
    front = &game;
    CHECK(hos_keyboard_layout() == 0);
    /* (French and US installed, US the default input language, AZERTY in use in the game's window) */
    for (int l = 0; l < 5; l++) {
        game_layout = l, other_layout = (l + 1) % 5;
        CHECK(hos_keyboard_layout() == l);
    }
    printf("PASS: Auto reads the keyboard of the game's window, once it is in front\n");
    return 0;
}
