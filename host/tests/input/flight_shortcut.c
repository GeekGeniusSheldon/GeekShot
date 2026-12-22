/* The no-clip flight's double-tap (host/nn_hid.c flight_jump_shortcut) toggles flight only with Double-tap to fly on,
   and only on Jump (X, or B with the game's Swap Jump Controls on): Enable cheats alone armed it, and double-pressed B
   (closing a text box) began a flight. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int cheats, row, armed, ready = 1;
static int64_t now = 1000000000;
static int game_setting_get(const char *key) {
    if (!strcmp(key, "debug_tools")) return cheats;
    if (!strcmp(key, "no-clip_flight")) return row;
    if (!strcmp(key, "double-tap_to_fly")) return armed;
    return 0;
}
static void game_setting_set(const char *key, int v) { if (!strcmp(key, "no-clip_flight")) row = v; }
static int game_flight_shortcut_ready(void) { return ready; }
static int game_in_front(void) { return 1; }
int hos_popout_focused(void) { return 0; }   /* (host/display.c, posix/display_sdl.c: none) */
static int notes, menu_screen;
static int game_note_wait(void) { return notes; }
static int game_menu_screen_up(void) { return menu_screen; }
static int64_t hos_now_ns(void) { return now; }
#define hos_log(...) ((void)0)
static int swapped;   /* the game's Swap Jump Controls */
uint64_t game_jump_button(void);
#include "cut/input_flight.inc"
uint64_t game_jump_button(void) { return 1ULL << (swapped ? B_B : B_X); }

static int failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

/* one read with these buttons, 50 ms after the last: what the game is left with */
static uint64_t read_pad(uint64_t buttons) {
    now += 50000000;
    flight_jump_shortcut(&buttons, flight_mode(), 0, 0);
    return buttons;
}
static void double_tap(int button) {
    now += 1000000000;
    read_pad(0);
    read_pad(1ULL << button);
    read_pad(0);
    read_pad(1ULL << button);
    read_pad(0);
}

int main(void) {
    cheats = 1;   /* Enable cheats alone */
    double_tap(B_B);
    CHECK(row == 0);
    double_tap(B_X);
    CHECK(row == 0);

    armed = 1;   /* Double-tap to fly on */
    double_tap(B_B);
    CHECK(row == 0);
    double_tap(B_X);
    CHECK(row == 1);   /* took off */
    double_tap(B_X);
    CHECK(row == 0);   /* landed */

    ready = 0;   /* an event plays */
    double_tap(B_X);
    CHECK(row == 0);
    ready = 1;

    notes = 1;   /* the ocarina is out: X is a note */
    double_tap(B_X);
    CHECK(row == 0);
    notes = 0;

    swapped = 1;   /* the game's Swap Jump Controls on: Jump is B, and X closes a text box */
    double_tap(B_X);
    CHECK(row == 0);
    double_tap(B_B);
    CHECK(row == 1);
    double_tap(B_B);
    CHECK(row == 0);
    CHECK(flight_climb() == ((1ULL << B_B) | (1ULL << B_R)));   /* the climb: Jump (B) or R; X closes a text box */
    swapped = 0;
    CHECK(flight_climb() == ((1ULL << B_X) | (1ULL << B_R)));

    /* the flight takes its buttons and the stick only outside menus: the game's pause menu keeps its Back, B with the
       swap on, its page turns and its stick; nor the Insert menu, nor the ocarina's notes and Cancel. Link not seen
       for a moment (a hitch) takes nothing from the flight: Jump and R held to climb never reach the game */
    CHECK(flight_takes_input(1, 0));
    CHECK(!flight_takes_input(0, 0));
    CHECK(!flight_takes_input(1, 1));
    menu_screen = 1;
    CHECK(!flight_takes_input(1, 0));
    menu_screen = 0, notes = 1;
    CHECK(!flight_takes_input(1, 0));
    notes = 0, ready = 0;
    CHECK(flight_takes_input(1, 0));
    ready = 1;

    cheats = 0;   /* the tools off */
    double_tap(B_X);
    CHECK(row == 0);

    cheats = 1, armed = 0, row = 1;   /* flight from its row, no shortcut: still flying, and the taps are climbing */
    uint64_t none = 0;
    CHECK(flight_jump_shortcut(&none, flight_mode(), 0, 0) == 1);
    double_tap(B_X);
    CHECK(row == 1);

    return failed;
}
