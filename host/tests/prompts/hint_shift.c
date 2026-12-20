/* host/prompts.c's hint_shift (cut): the ocarina hint's icons spaced for what they show. Each note's icon the input on its
   Switch button (an Xbox pad's LB and RB wider than the room the game leaves); once the texts show the Ocarina note rows
   (rows), a row's input in the column the face shows in place of its button's (host/nn_hid.c oc_notes plays it so), a way
   of the right stick a disc, as wide as the game's icons. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cut/prompts_switch_buttons.inc"
;
enum { HOS_PROMPT_KEYBOARD = 5 };
/* (host/prompts_parts.h: the controls' Ocarina note rows, L R A Y X, after the buttons' and the movement keys: each row's pad
   input, then each row's first key) */
#define NOTE_ROW_PAD (2 * HOS_SW_N + 4)
#define NOTE_ROW_KEY (NOTE_ROW_PAD + 5)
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
    int bind[NOTE_ROW_KEY + 5] = {0};
    for (int r = 0; r < 5; r++) bind[NOTE_ROW_PAD + r] = -1;   /* (the note rows unset) */
    bind[HOS_SW_A] = 1, bind[HOS_SW_B] = 0, bind[HOS_SW_X] = 3, bind[HOS_SW_Y] = 2, bind[HOS_SW_L] = 9, bind[HOS_SW_R] = 10;
    float s[6];
    const long n = 8 + 4 * 17;
    hint_shift(hint, n, 1, bind, 0, s);
    if (!same(s, (const float[6]){-22, -12, 0, 0, 0, -22}, "LB RB Y X A")) return 1;
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-22, -12, 0, 0, 0, -22}, "no row set: as the buttons")) return 1;
    /* (the L note row on the D-pad's up, no wider than the room: L's LB no longer shown; the R row on its key alone: on a
       pad R's RB still, which still plays it) */
    bind[NOTE_ROW_PAD + 0] = 11, bind[NOTE_ROW_KEY + 1] = 0x4B;
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-12, -12, 0, 0, 0, -12}, "the L row on up, the R row on a key")) return 1;
    hint_shift(hint, n, 1, bind, 0, s);
    if (!same(s, (const float[6]){-22, -12, 0, 0, 0, -22}, "the texts not showing the rows yet: the buttons")) return 1;
    bind[NOTE_ROW_KEY + 1] = 0, bind[NOTE_ROW_PAD + 4] = 10;   /* (the X row on RB) */
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-24, -24, -12, -12, 0, -24}, "the L row on up, R on RB, the X row on RB")) return 1;
    bind[NOTE_ROW_PAD + 1] = 27;   /* (the R row on the right stick's down: its disc, no wider) */
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-12, -12, -12, -12, 0, -12}, "the R row on a way of the right stick")) return 1;
    bind[NOTE_ROW_PAD + 3] = 9;   /* (the Y row, B's note, on LB: B's icon that wide; the A row unset) */
    hint_shift(hint, n, 1, bind, 1, s);
    if (!same(s, (const float[6]){-22, -22, -22, -12, 0, -22}, "the Y row on LB")) return 1;
    /* (the keyboard face: by key; Switch A on the key 0x45, its icon 7 wider, L on 0x51, 9 wider) */
    for (int r = 0; r < 5; r++) bind[NOTE_ROW_PAD + r] = -1;
    memset(hint + 8, 0, 4 * 256);
    hint[4] = 0, hint[5] = 1;   /* (256 keys) */
    extra(0x45, 7), extra(0x51, 9);
    bind[HOS_SW_N + HOS_SW_A] = 0x45, bind[HOS_SW_N + HOS_SW_L] = 0x51;
    hint_shift(hint, (long)sizeof hint, HOS_PROMPT_KEYBOARD, bind, 1, s);
    if (!same(s, (const float[6]){-9, 0, 0, 0, 0, -9}, "keyboard: L's key")) return 1;
    /* (the L row on the key 0x45: its icon 7 wider, not L's key's 9; Switch Y on the key 0x51 and the Y row on a pad input
       alone: on the keyboard Y's key still, which still plays it) */
    bind[HOS_SW_N + HOS_SW_Y] = 0x51, bind[NOTE_ROW_KEY + 0] = 0x45, bind[NOTE_ROW_PAD + 3] = 2;
    hint_shift(hint, (long)sizeof hint, HOS_PROMPT_KEYBOARD, bind, 1, s);
    if (!same(s, (const float[6]){-16, -9, -9, 0, 0, -16}, "keyboard: the L row's key, Y's own key")) return 1;
    puts("ok");
    return 0;
}
