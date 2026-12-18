/* host/nn_hid.c pad_left_stick_way (cut): the left stick read into one way past half its travel, held to 30 percent, the
   way it leans most; its bits past the binds, before the right stick's. The Insert menu moves on it as on the D-pad. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gpu/vk/vk_api.h"
_Static_assert(HOS_PAD_LS_UP >= HOS_PAD_N && HOS_PAD_LS_RIGHT < HOS_PAD_RS_UP, "the left stick's ways past the binds, before the right stick's");
_Static_assert(HOS_PAD_LS_DOWN == HOS_PAD_LS_UP + 1 && HOS_PAD_LS_LEFT == HOS_PAD_LS_UP + 2 && HOS_PAD_LS_RIGHT == HOS_PAD_LS_UP + 3, "up, down, left, right");
_Static_assert((HOS_PAD_LS_MASK & HOS_PAD_RS_MASK) == 0 && !(HOS_PAD_LS_MASK >> HOS_PAD_TOUCHPAD & 1), "bits of their own");
#include "cut/input_left_stick.inc"
static const char *name(uint64_t way) {
    return way == 0 ? "none" : way == 1ULL << HOS_PAD_LS_UP ? "up" : way == 1ULL << HOS_PAD_LS_DOWN ? "down"
         : way == 1ULL << HOS_PAD_LS_LEFT ? "left" : way == 1ULL << HOS_PAD_LS_RIGHT ? "right" : "several";
}
static int failed;
static uint64_t expect(int32_t x, int32_t y, uint64_t held, uint64_t want, const char *why) {
    const uint64_t got = pad_left_stick_way(x, y, held);
    if (got != want) {
        fprintf(stderr, "(%ld, %ld) with %s held gave %s, wanted %s: %s\n", (long)x, (long)y, name(held), name(got), name(want), why);
        failed = 1;
    }
    return got;
}
int main(void) {
    const uint64_t up = 1ULL << HOS_PAD_LS_UP, down = 1ULL << HOS_PAD_LS_DOWN, left = 1ULL << HOS_PAD_LS_LEFT,
                   right = 1ULL << HOS_PAD_LS_RIGHT;
    expect(0, 0, 0, 0, "at rest");
    expect(0, 32767, 0, up, "pushed up (y is up, as the game has it)");
    expect(0, -32767, 0, down, "pushed down");
    expect(-32767, 0, 0, left, "pushed left");
    expect(32767, 0, 0, right, "pushed right");
    expect(0, 16000, 0, 0, "short of half its travel");
    expect(0, 17000, 0, up, "past half its travel");
    expect(30000, 12000, 0, right, "the way it leans most");
    expect(-12000, -30000, 0, down, "the way it leans most");
    expect(0, 12000, up, up, "held: still past 30 percent");
    expect(0, 9000, up, 0, "held: back under 30 percent");
    expect(15000, 15000, up, up, "held: a stick drifting toward the diagonal keeps its way");
    expect(30000, 2000, up, right, "held: turned the other way");
    expect(0, -12000, up, 0, "held up, now a little down: neither");
    expect(0, -20000, up, down, "held up, now down past half");
    /* a stick swept up from rest and back, a read every few ms: one press, held, let go once */
    uint64_t held = 0;
    int presses = 0;
    for (int i = 0; i <= 40; i++) {
        const int32_t y = (int32_t)(i <= 20 ? i : 40 - i) * 1600;
        const uint64_t now = pad_left_stick_way(0, y, held);
        presses += (now & ~held) != 0;
        held = now;
    }
    if (presses != 1 || held) fprintf(stderr, "a sweep up and back pressed %d times, ended %s\n", presses, name(held)), failed = 1;
    /* a mod page's arrow keys: the left stick's way, the camera's stick at rest; the stick itself first, and no key no change */
    const struct { int32_t stick[4]; int up, down, left, right; int32_t want[4]; } pages[] = {
        {{0, 0, 0, 32767}, 1, 0, 0, 0, {0, 32767, 0, 0}}, {{0, 0, 0, -32767}, 0, 1, 0, 0, {0, -32767, 0, 0}},
        {{0, 0, -32767, 0}, 0, 0, 1, 0, {-32767, 0, 0, 0}}, {{0, 0, 32767, 0}, 0, 0, 0, 1, {32767, 0, 0, 0}},
        {{0, 0, 0, 0}, 1, 1, 0, 0, {0, 0, 0, 0}}, {{0, 20000, 32767, 0}, 0, 0, 0, 1, {0, 20000, 0, 0}},
        {{0, 0, 900, 12000}, 0, 0, 0, 0, {0, 0, 900, 12000}},
    };
    for (size_t i = 0; i < sizeof pages / sizeof *pages; i++) {
        int32_t s[4];
        memcpy(s, pages[i].stick, sizeof s);
        page_arrows(s, pages[i].up, pages[i].down, pages[i].left, pages[i].right);
        if (memcmp(s, pages[i].want, sizeof s)) fprintf(stderr, "a page's arrows, case %d\n", (int)i), failed = 1;
    }
    return failed;
}
