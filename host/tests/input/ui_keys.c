/* display_sdl.c's UI keys go by SDL's keycode (the layout's and the system's remaps: Caps Lock as Esc is Esc to the menu),
   the game's keys by their place, as the saved bindings are. */
#include <windows.h>
#include <stdio.h>
#include "c_check.h"
#include "cut/ui_key_vk.inc"
int main(void) {
    CHECK(ui_key_vk(0x1B, 57) == VK_ESCAPE);     /* (Caps Lock's place, Esc's keycode) */
    CHECK(ui_key_vk(0x1B, 41) == VK_ESCAPE);
    CHECK(ui_key_vk(0x40000039, 41) == 0);       /* (Esc's place remapped to Caps Lock) */
    CHECK(ui_key_vk(0, 41) == VK_ESCAPE);        /* (no keycode, the control bridge's: by its place) */
    CHECK(ui_key_vk(0x0D, 40) == VK_RETURN && ui_key_vk(0x40000052, 82) == VK_UP);
    CHECK(ui_key_vk('q', 20) == 'Q' && ui_key_vk('a', 20) == 'Q');   /* (a game key by its place: AZERTY's A is Q) */
    CHECK(scancode_vk(229) == VK_RSHIFT && scancode_vk(225) == VK_LSHIFT);
    return LS_DONE();
}
