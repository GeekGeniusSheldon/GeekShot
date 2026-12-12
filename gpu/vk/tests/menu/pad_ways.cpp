// vk_ui_keys.h pad_ways and PadWays: the Insert menu moves on the D-pad, and on the left stick only while it is open;
// a stick held as the menu opens is held, not pressed.
#include "check.h"
#include "gpu/vk/vk_ui_keys.h"
#include "gpu/vk/vk_api.h"
#include <cstdio>
using namespace mkwvk::ui_keys;
static_assert(kUp == HOS_PAD_UP && kDown == HOS_PAD_DOWN && kLeft == HOS_PAD_LEFT && kRight == HOS_PAD_RIGHT, "the D-pad");
static_assert(kStickUp == HOS_PAD_LS_UP && kStickDown == HOS_PAD_LS_DOWN && kStickLeft == HOS_PAD_LS_LEFT &&
              kStickRight == HOS_PAD_LS_RIGHT, "the left stick's ways");
static void expect(uint32_t raw, bool menu, uint32_t want, const char* why) {
    CAPTURE(why);
    CHECK(pad_ways(raw, menu) == want);
}
TEST_CASE("pad_ways and PadWays") {
    // (the moves: bit 0 up, 1 down, 2 left, 3 right)
    expect(0, true, 0, "nothing held");
    expect(1u << HOS_PAD_UP, true, 1, "the D-pad up");
    expect(1u << HOS_PAD_RIGHT, false, 8, "the D-pad right, a debug page in play");
    expect(1u << HOS_PAD_LS_UP, true, 1, "the left stick up, the menu open");
    expect(1u << HOS_PAD_LS_DOWN, true, 2, "the left stick down, the menu open");
    expect(1u << HOS_PAD_LS_LEFT, true, 4, "the left stick left, the menu open");
    expect(1u << HOS_PAD_LS_RIGHT, true, 8, "the left stick right, the menu open");
    expect(1u << HOS_PAD_LS_UP, false, 0, "the left stick in play is Link's, not a debug page's");
    expect(1u << HOS_PAD_LS_UP | 1u << HOS_PAD_UP, true, 1, "both up: one move");
    expect(HOS_PAD_RS_MASK | 1u << HOS_PAD_SOUTH | 1u << HOS_PAD_LSTICK, true, 0, "the right stick, A, the stick's click: no move");
    // (present by present: the moves pressed, and held for the repeats)
    struct Step { uint32_t raw; bool menu; uint32_t pressed, down; const char* why; };
    const uint32_t up = 1u << HOS_PAD_LS_UP, dpad_up = 1u << HOS_PAD_UP;
    const Step steps[] = {
        {up, false, 0, 0, "Link walks up, the menu closed: no move"},
        {up, true, 0, 1, "the menu opens with the stick still up: held, not pressed (no move, so no repeats)"},
        {up, true, 0, 1, "still held"},
        {0, true, 0, 0, "let go"},
        {up, true, 1, 1, "pushed again: one move"},
        {up, true, 0, 1, "held: no second press (the repeats are HeldRepeats')"},
        {0, true, 0, 0, "let go"},
        {dpad_up, false, 1, 1, "the D-pad, a debug page in play: a move"},
        {dpad_up | up, true, 0, 1, "the D-pad held through the opening, the stick pushed too: still the one hold"},
        {up, true, 0, 1, "the D-pad let go, the stick still up: the same hold"},
    };
    PadWays w;
    for (const Step& s : steps) {
        uint32_t down = 0;
        const uint32_t pressed = w.tick(s.raw, s.menu, &down);
        CAPTURE(s.why);
        CHECK((pressed == s.pressed && down == s.down));
    }
}
