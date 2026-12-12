/* The paste shortcuts follow the Keyboard row: SDL's text_key (display_sdl.c) and Windows' WM_KEYDOWN (display.c) ask
   it before a paste; a repeat never pastes again; the editing keys still reach the field. */
#include <stdint.h>
#include <stddef.h>
#include "c_check.h"
#include "cut/text_enums.inc"
enum { VK_CONTROL = 0x11, VK_SHIFT = 0x10, VK_INSERT = 0x2d, VK_LEFT = 0x25, VK_RIGHT = 0x27,
       VK_HOME = 0x24, VK_END = 0x23, VK_BACK = 8, VK_DELETE = 0x2e, VK_RETURN = 13, VK_ESCAPE = 0x1b };
typedef struct { int key, mod, scancode, repeat; } HosSdlEvent;
static int allowed, pastes, keys, ctrl, shift;
int hos_keyboard_counts(int key) { (void)key; return allowed; }
static void hos_text_put(uint32_t c) { (void)c; keys++; }
static int hos_text_focus(void) { return 1; }
static int GetKeyState(int k) { return (k == VK_CONTROL ? ctrl : shift) ? -1 : 0; }
static int ui_key_vk(int key, int scancode) {   /* (by the key's place alone) */
    static const int sc[][2] = {{80, VK_LEFT}, {79, VK_RIGHT}, {74, VK_HOME}, {77, VK_END}, {42, VK_BACK},
                                {76, VK_DELETE}, {40, VK_RETURN}, {88, VK_RETURN}, {41, VK_ESCAPE}};
    (void)key;
    for (size_t i = 0; i < sizeof sc / sizeof sc[0]; i++) if (sc[i][0] == scancode) return sc[i][1];
    return 0;
}
#define paste_clipboard(...) (pastes++)
#include "cut/text_policy_sdl.inc"
static void keydown(uint32_t wp, intptr_t lp) {
    const int w = 0;
#include "cut/text_win_keys.inc"
}
int main(void) {
    HosSdlEvent e = {'v', 0xC0, 0, 0};
    text_key(&e);
    CHECK(pastes == 0);
    e = (HosSdlEvent){0, 3, 73, 0};
    text_key(&e);
    CHECK(pastes == 0);
    allowed = 1;
    text_key(&e);
    CHECK(pastes == 1);
    e.repeat = 1;
    text_key(&e);
    CHECK(pastes == 1);
    e = (HosSdlEvent){0, 0, 40, 0};
    text_key(&e);
    CHECK(keys == 1);
    allowed = 0, ctrl = 1;   /* (Windows: Ctrl+V and Shift+Insert refused by the row) */
    keydown('V', 0);
    ctrl = 0, shift = 1;
    keydown(VK_INSERT, 0);
    CHECK(pastes == 1);
    return LS_DONE();
}
