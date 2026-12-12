/* host/shadow_slot.h: a character's square shadow map (384 to 1920, drifting a few pixels a frame) reserves the storage of
   the next multiple of 384, so the targets made after it keep their place; shadow.characterSide rounds its side up to 64. */
#include <stdio.h>
#include "host/shadow_slot.h"
static int fails;
#define CHECK(name, cond) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", name, __LINE__); fails++; } } while (0)
#define SIDE(w) hos_shadow_slot_side(1, 0x34, 1, 1, (w), (w), HOS_SHADOW_SLOT_STEP)
int main(void) {
    CHECK("the step is 384, the format NVN 0x34, the cap 1920", HOS_SHADOW_SLOT_STEP == 384 && HOS_SHADOW_SLOT_FORMAT == 0x34 &&
                                                                HOS_SHADOW_SLOT_MAX == 1920);
    /* (the sides the game was seen to ask for in Castle Town's market, a frame apart) */
    CHECK("397..698 all reserve 768", SIDE(397) == 768 && SIDE(439) == 768 && SIDE(479) == 768 && SIDE(698) == 768 && SIDE(768) == 768);
    CHECK("769..1152 reserve 1152", SIDE(769) == 1152 && SIDE(1118) == 1152 && SIDE(1152) == 1152);
    CHECK("1153..1536 reserve 1536", SIDE(1156) == 1536 && SIDE(1277) == 1536 && SIDE(1536) == 1536);
    CHECK("1537..1920 reserve 1920", SIDE(1537) == 1920 && SIDE(1920) == 1920);
    /* (not a ramped map: its own storage) */
    CHECK("the common 384 x 384 map keeps its own", SIDE(384) == 0 && SIDE(256) == 0 && SIDE(1) == 0);
    CHECK("past the game's cap: its own (the 2400 and 4096 static maps)", SIDE(1921) == 0 && SIDE(2400) == 0 && SIDE(4096) == 0);
    CHECK("not square: its own (the frame's 1280 x 720 depth)", hos_shadow_slot_side(1, 0x34, 1, 1, 1280, 720, 384) == 0);
    CHECK("another format: its own", hos_shadow_slot_side(1, 0x32, 1, 1, 500, 500, 384) == 0 &&
                                     hos_shadow_slot_side(1, 0x25, 1, 1, 500, 500, 384) == 0);
    CHECK("more than one level: its own", hos_shadow_slot_side(1, 0x34, 2, 1, 500, 500, 384) == 0);
    CHECK("three-dimensional or not 2D: its own", hos_shadow_slot_side(1, 0x34, 1, 4, 500, 500, 384) == 0 &&
                                                  hos_shadow_slot_side(0, 0x34, 1, 1, 500, 500, 384) == 0);
    /* (the switch) */
    CHECK("step 0: off", hos_shadow_slot_side(1, 0x34, 1, 1, 500, 500, 0) == 0);
    CHECK("another step: its multiples, never past the cap", hos_shadow_slot_side(1, 0x34, 1, 1, 500, 500, 128) == 512 &&
                                                              hos_shadow_slot_side(1, 0x34, 1, 1, 500, 500, 1024) == 1024 &&
                                                              hos_shadow_slot_side(1, 0x34, 1, 1, 1500, 1500, 1024) == 1920);
    /* (the side's rounding: shadow.characterSide, HOS_SHADOW_SIDE) */
#define UP(w) hos_shadow_side_round(w)
    CHECK("the step is 64", HOS_SHADOW_SIDE_STEP == 64);
    {   /* (a side drifting by a few texels a frame inside one step: one size; across a step: the next) */
        unsigned sizes = 0, last = 0;
        for (unsigned w = 770; w <= 830; w += 3) {
            const unsigned r = UP(w);
            if (r != last) sizes++, last = r;
        }
        CHECK("a side drifting from 770 to 830 makes one size, 832", sizes == 1 && last == 832);
        CHECK("and one across 832 the next, 896", UP(833) == 896 && UP(860) == 896);
    }
    CHECK("up", UP(384) == 384 && UP(385) == 448 && UP(395) == 448 && UP(449) == 512 && UP(1857) == 1920);
    CHECK("a size class the game or the Shadows mod tells apart stays: 384 and 768 are steps",
          UP(384) == 384 && UP(383) == 384 && UP(768) == 768 && UP(767) == 768 && UP(769) == 832);
    CHECK("a side outside 2..8191, or one that would round past it: the game's own",
          UP(0) == 0 && UP(1) == 1 && UP(9000) == 9000 && UP(8190) == 8190);
    {
        long sum = 0;
        for (unsigned w = 64; w <= 8127; w++) {
            const unsigned u = UP(w);
            CHECK("never less than the game's side, less than a step more, a multiple of 64", u >= w && u - w < 64 && u % 64 == 0);
            CHECK("never across 384 or 768", (w <= 384) == (u <= 384) && (w <= 768) == (u <= 768));
            sum += (long)u - w;
        }
        CHECK("on average +31.5", sum * 2 == (8127 - 64 + 1) * 63L);
    }
    for (unsigned w = 385; w <= 1856; w++)   /* (a rounded side still reserves a slot that holds it) */
        CHECK("the rounded side's slot holds it", SIDE(UP(w)) >= UP(w));
    /* (a side never reserves less than its own) */
    for (unsigned w = 385; w <= 1920; w++) CHECK("the slot is at least the map", SIDE(w) >= w && SIDE(w) - w < 384);
    if (!fails) puts("PASS: a ramped shadow map reserves the next multiple of 384; every other texture its own storage; its side "
                     "rounds up to a multiple of 64");
    return fails ? 1 : 0;
}
