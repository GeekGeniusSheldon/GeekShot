/* host/prompts.c's hint_shift (cut): the ocarina hint's icons spaced for what they show. Switch 2: each note's icon the pad
   input on its Switch button (an Xbox pad's LB and RB wider than the room the game leaves). N64 / GameCube: the low D on
   the A button's, the other four the right stick's own icons, so no room made for LB and RB. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cut/prompts_switch_buttons.inc"
;
enum { HOS_PROMPT_KEYBOARD = 5 };
static inline uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
#include "cut/prompts_hint_shift.inc"

/* hint.bin's head as build-assets' layout.rs hint_bin writes it: "HPHN", the pad inputs' count, each one's extra width */
static uint8_t hint[8 + 4 * 256];
static void extra(int input, float w) { memcpy(hint + 8 + 4 * input, &w, 4); }

static int same(const float *got, const float *want, const char *what) {
    for (int i = 0; i < 6; i++)
        if (got[i] != want[i]) {
            printf("%s: pane %d at %g, not %g\n", what, i, got[i], want[i]);
            return 0;
        }
    return 1;
}

int main(void) {
    memcpy(hint, "HPHN", 4);
    hint[4] = 17;   /* (the pad inputs: up to the right trigger) */
    extra(9, 10), extra(10, 12);   /* (LB and RB: wider than the hint's room) */
    int bind[2 * HOS_SW_N] = {0};
    bind[HOS_SW_A] = 1, bind[HOS_SW_B] = 0, bind[HOS_SW_X] = 3, bind[HOS_SW_Y] = 2, bind[HOS_SW_L] = 9, bind[HOS_SW_R] = 10;
    float s[6];
    const long n = 8 + 4 * 17;
    hint_shift(hint, n, 1, bind, 0, s);
    if (!same(s, (const float[6]){-22, -12, 0, 0, 0, -22}, "Switch 2, LB RB Y X A")) return 1;
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){0, 0, 0, 0, 0, 0}, "N64 / GameCube, A and the right stick")) return 1;
    bind[HOS_SW_A] = 9;   /* (Switch A on LB: the low D's icon that wide) */
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-10, 0, 0, 0, 0, -10}, "N64 / GameCube, A on LB")) return 1;
    /* (the keyboard face: by key; Switch A on the key 0x45, its icon 7 wider) */
    memset(hint + 8, 0, 4 * 256);
    hint[4] = 0, hint[5] = 1;   /* (256 keys) */
    extra(0x45, 7), extra(0x51, 9);
    bind[HOS_SW_N + HOS_SW_A] = 0x45, bind[HOS_SW_N + HOS_SW_L] = 0x51;
    hint_shift(hint, (long)sizeof hint, HOS_PROMPT_KEYBOARD, bind, 0, s);
    if (!same(s, (const float[6]){-9, 0, 0, 0, 0, -9}, "keyboard, Switch 2: L's key")) return 1;
    hint_shift(hint, (long)sizeof hint, HOS_PROMPT_KEYBOARD, bind, 1, s);
    if (!same(s, (const float[6]){-7, 0, 0, 0, 0, -7}, "keyboard, N64 / GameCube: A's key")) return 1;
    puts("ok");
    return 0;
}
