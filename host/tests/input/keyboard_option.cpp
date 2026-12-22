// The Controls > Keyboard row (Auto, On, Off; host/nn_hid.c key and keyboard_counts, cut): Auto drops the keyboard's
// controls while a controller is connected (Steam Input's Desktop layout sends a pad as keys), Off drops them except in
// the menu with no controller; mouse buttons always count. And the movement keys count as the player's input.
#include "check.h"
#include "mod_toml.h"
#include "src_rules.h"
#include <cstdint>
#include <cstring>
#include <regex>
typedef int LONG;
typedef short SHORT;
static volatile LONG pad_count_now;
static int menu_open, keyboard_mode, key_down, mouse_button;
#define HOS_SETTING(field, otherwise) (std::strcmp(#field, "keyboard") ? (std::abort(), 0) : keyboard_mode < 0 ? (otherwise) : keyboard_mode)
static int hos_input_held() { return menu_open; }
int hos_popout_focused() { return 0; }   /* (host/display.c, posix/display_sdl.c: none) */
static SHORT GetAsyncKeyState(int vk) {
    const int button = vk >= 0x01 && vk <= 0x06 && vk != 0x03;
    return (button ? mouse_button : key_down) ? (SHORT)0x8000 : 0;
}
#include "cut/kmo_policy.inc"
#include "cut/ko_key.inc"

TEST_CASE("key(): the row, the menu, a pad, a mouse button") {
    // (menu open, the row (0 Auto, 1 On, 2 Off), a pad connected, the key down, a mouse button, wanted)
    const int cases[][6] = {{0, 0, 0, 1, 0, 1}, {0, 0, 1, 1, 0, 0}, {0, 0, 1, 0, 1, 1}, {0, 1, 0, 1, 0, 1}, {0, 1, 1, 1, 0, 1},
                            {0, 2, 0, 1, 0, 0}, {0, 2, 1, 1, 0, 0}, {1, 2, 0, 1, 0, 0}, {1, 0, 0, 1, 0, 0}, {0, 0, 0, 0, 0, 0}};
    for (const auto& c : cases) {
        CAPTURE(c[0]);
        CAPTURE(c[1]);
        CAPTURE(c[2]);
        CAPTURE(c[3]);
        CAPTURE(c[4]);
        menu_open = c[0], keyboard_mode = c[1], key_down = c[3], mouse_button = c[4];
        pad_count_now = c[2];
        CHECK(key(mouse_button ? 0x01 : 0x26) == c[5]);
    }
}

TEST_CASE("keyboard_counts(): the menu's own intake; no snapshot yet is On") {
    const int cases[][4] = {{0, 1, 1, 1}, {0, 1, 0, 1}, {0, 0, 1, 0}, {0, 0, 0, 1}, {0, 2, 0, 0}, {0, 2, 1, 0},
                            {1, 0, 1, 0}, {1, 2, 1, 0}, {1, 2, 0, 1}, {1, 0, 0, 1}, {0, -1, 1, 1}};
    for (const auto& c : cases) {
        CAPTURE(c[0]);
        CAPTURE(c[1]);
        CAPTURE(c[2]);
        menu_open = c[0], keyboard_mode = c[1], key_down = 1, mouse_button = 0;
        pad_count_now = c[2];
        CHECK(keyboard_counts(0x26) == c[3]);
    }
}
