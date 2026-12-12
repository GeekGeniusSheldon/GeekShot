/* display.c's WM_KEYDOWN while a text field has the keyboard (cut): its editing keys, repeats and paste reach it. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
enum { VK_CONTROL = 0x11, VK_SHIFT = 0x10, VK_INSERT = 0x2d, VK_LEFT = 0x25, VK_RIGHT = 0x27,
       VK_HOME = 0x24, VK_END = 0x23, VK_BACK = 8, VK_DELETE = 0x2e, VK_RETURN = 13, VK_ESCAPE = 0x1b };
#include "cut/text_enums.inc"
static int focused = 1, ctrl = 0, shift = 0, pastes = 0, keys = 0;
static uint32_t last_key;
static int hos_text_focus(void) { return focused; }
static int GetKeyState(int k) { return (k == VK_CONTROL ? ctrl : shift) ? -1 : 0; }
static void paste_clipboard(int w) { (void)w; pastes++; }
static void hos_text_put(uint32_t c) { last_key = c; keys++; }
int hos_keyboard_counts(int key) { (void)key; return 1; }   /* (display.c's paste shortcut asks the keyboard policy: here it always counts) */
static void keydown(uint32_t wp, intptr_t lp) {
    const int w = 0;
    #include "cut/text_win_keys.inc"
}
int main(void) {
    ctrl = 1;
    keydown('V', 0), keydown('V', (intptr_t)1 << 30);
    CHECK(pastes == 1 && keys == 0);
    ctrl = 0, shift = 1;
    keydown(VK_INSERT, 0), keydown(VK_INSERT, (intptr_t)1 << 30);
    CHECK(pastes == 2 && keys == 0);
    shift = 0;
    keydown('V', 0), keydown(VK_INSERT, 0);
    CHECK(pastes == 2 && keys == 0);
    keydown(VK_BACK, 0), keydown(VK_BACK, (intptr_t)1 << 30);
    CHECK(keys == 2 && last_key == (HOS_TEXT_KEY | VK_BACK));
    focused = 0, ctrl = 1;
    keydown('V', 0), keydown(VK_BACK, 0);
    CHECK(pastes == 2 && keys == 2);
    puts("PASS: test_windows_paste_repeats: Ctrl+V and Shift+Insert once per press; editing keys still repeat");
    return 0;
}
