/* pad_sdl.c's poll tells the Controller page whether the controller used last is a Switch 2 Pro Controller, which names
   its back buttons GR and GL: with an Xbox Elite connected too, each is named while it is the one in use, a trigger
   alone counting as use and a worn stick's drift not. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "c_check.h"
#include "host/vibration.h"
enum { MAX_PADS = 2 };
typedef struct { uint16_t vendor, product; int64_t used_ns; uint64_t input_sig; } Pad;
static const Pad ELITE = {0x045e, 0x0b00, 0, 0}, SWITCH2_PRO = {0x057e, 0x2069, 0, 0};
static Pad pads[MAX_PADS];
#include "cut/pad_trigger.inc"
#include "cut/pad_used.inc"
/* one pad's sticks as the poll takes them, Stick range at 70% */
#define HOS_SETTING(field, otherwise) 70
typedef long LONG;
static LONG InterlockedExchange(volatile LONG *to, LONG v) { const LONG was = *to; *to = v; return was; }
static volatile LONG pad_left_raw[2];
#include "cut/stick_range.inc"
static void poll_sticks(int i, int32_t v[4], int64_t now) {
    const uint64_t sig = 0;
    static const int pull[2];
#include "cut/pad_used_poll.inc"
}
static int names_switch2(int count) {
    int64_t status_used = -1;
    int status_pad = -1, state_switch2_pro = 0;
    for (int i = 0; i < count; i++) {
#include "cut/pad_used_pick.inc"
    }
#include "cut/pad_used_switch2.inc"
    return state_switch2_pro;
}
static int named_switch2(int count, Pad first, int64_t first_used, Pad second, int64_t second_used) {
    pads[0] = first, pads[1] = second;
    pads[0].used_ns = first_used, pads[1].used_ns = second_used;
    return names_switch2(count);
}
/* one poll of both controllers at `now`: the buttons each holds, and how far its left trigger is pulled */
static int poll(int64_t now, uint64_t first, int first_pull, uint64_t second, int second_pull) {
    static const int32_t rest[4];
    pad_used(0, first, rest, (const int[2]){first_pull, 0}, now);
    pad_used(1, second, rest, (const int[2]){second_pull, 0}, now);
    return names_switch2(2);
}
int main(void) {
    CHECK(!named_switch2(0, SWITCH2_PRO, 1, SWITCH2_PRO, 1));   /* (no controller) */
    CHECK(named_switch2(1, SWITCH2_PRO, 1, ELITE, 0));
    CHECK(!named_switch2(1, ELITE, 1, SWITCH2_PRO, 0));
    /* both connected, in either order: the one used last */
    CHECK(named_switch2(2, ELITE, 1, SWITCH2_PRO, 2));
    CHECK(!named_switch2(2, ELITE, 2, SWITCH2_PRO, 1));
    CHECK(named_switch2(2, SWITCH2_PRO, 2, ELITE, 1));
    CHECK(!named_switch2(2, SWITCH2_PRO, 1, ELITE, 2));
    /* the Elite's A, then nothing but the Pro Controller's ZL, then nothing but the Elite's LT */
    pads[0] = ELITE, pads[1] = SWITCH2_PRO;
    CHECK(!poll(1, 1, 0, 0, 0));
    CHECK(!poll(2, 0, 0, 0, 0));
    CHECK(poll(3, 0, 0, 0, 32767));
    CHECK(poll(4, 0, 0, 0, 32767));
    CHECK(poll(5, 0, 0, 0, 0));
    CHECK(!poll(6, 0, 32767, 0, 0));
    CHECK(!poll(7, 0, 32767, 0, 4000));   /* (a trigger resting a little in is no press) */
    /* the Elite's left stick drifts past the dead zone and back while the Pro Controller is used, then is pushed */
    static const int32_t rest[4], drift[4] = {-7200}, push[4] = {-30000};
    static const int none[2];
    CHECK(poll(8, 0, 0, 1, 0));
    pad_used(0, 0, drift, none, 9);
    CHECK(names_switch2(2));
    pad_used(0, 0, rest, none, 10);
    CHECK(names_switch2(2));
    pad_used(0, 0, push, none, 11);
    CHECK(!names_switch2(2));
    /* the Elite's stick at 37% of its way: no use, though Stick range makes it 52% for the game; at 55% it is */
    CHECK(poll(12, 0, 0, 2, 0));
    poll_sticks(0, (int32_t[4]){0}, 13);
    poll_sticks(1, (int32_t[4]){0}, 14);
    CHECK(names_switch2(2));
    int32_t tilt[4] = {12000};
    poll_sticks(0, tilt, 15);
    CHECK(tilt[0] == 17142 && names_switch2(2));
    poll_sticks(0, (int32_t[4]){18000}, 16);
    CHECK(!names_switch2(2));
    return LS_DONE();
}
