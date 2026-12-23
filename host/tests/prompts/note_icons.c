/* host/prompts.c's texture_runs, note_binds and letter_binds (cut) over a textures.bin as build-assets' textures.rs writes it: what each
   entry's runs are chosen for (note_icons.cpp's cases). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cut/prompts_switch_buttons.inc"
;
enum { HOS_PROMPT_SWITCH = 0, HOS_PROMPT_KEYBOARD = 5 };
/* (host/prompts_parts.h: the controls' Ocarina note rows, L R A Y X, after the buttons' and the movement keys: each row's pad
   input, then each row's first key) */
#define NOTE_ROW_PAD (2 * HOS_SW_N + 4)
#define NOTE_ROW_KEY (NOTE_ROW_PAD + 5)
#define BINDS (NOTE_ROW_KEY + 5)
static int keyboard_textures = 1;   /* (a build that drew the keyboard face's textures; 0: the Switch's on its controls) */
typedef struct { uint32_t off, len, idx; const uint8_t *data; } Run;
static void hos_log(const char *f, ...) { (void)f; }
static inline uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
enum { HOS_PAD_RS_UP = 26, HOS_PAD_RS_DOWN = 27, HOS_PAD_RS_LEFT = 28, HOS_PAD_RS_RIGHT = 29, HOS_PAD_N64_A = 30 };   /* (host/prompts_parts.h's) */
/* (each Switch button's pad input by default: A east, B south, X north, Y west, L and R the shoulder buttons) */
static const unsigned char hos_prompt_switch_pad[HOS_SW_N] = {
    [HOS_SW_A] = 1, [HOS_SW_B] = 0, [HOS_SW_X] = 3, [HOS_SW_Y] = 2, [HOS_SW_L] = 9, [HOS_SW_R] = 10};
#include "cut/prompts_texture_runs.inc"

void ring_places_of(int face, const int *bind, int place[4]) { ring_places(face, bind, place); }
void set_keyboard_textures(int on) { keyboard_textures = on; }
int sw_count(void) { return HOS_SW_N; }
int binds_count(void) { return BINDS; }
int note_row_pad(void) { return NOTE_ROW_PAD; }
int note_row_key(void) { return NOTE_ROW_KEY; }

/* entries of (Switch button, pad input, flags, one run at off of one byte) as a textures.bin: "HPTX", u32 count, each u8 u8
   u16 u32, u32 off, u32 len, byte; its bytes */
static size_t bin_of(uint8_t bin[8 + 32 * 17], const uint8_t (*entries)[4], const uint32_t *offs, int n) {
    size_t at = 8;
    memcpy(bin, "HPTX", 4);
    for (int i = 0; i < 4; i++) bin[4 + i] = (uint8_t)(n >> 8 * i);
    for (int e = 0; e < n; e++) {
        const uint32_t w[3] = {1, offs[e], 1};
        memcpy(bin + at, entries[e], 4);
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < 4; i++) bin[at + 4 + 4 * k + i] = (uint8_t)(w[k] >> 8 * i);
        bin[at + 16] = 'x';
        at += 17;
    }
    return at;
}
/* whether they have the N64's A, the file's last `cut` bytes missing (n < 0: no file) */
int n64_a_built_in(const uint8_t (*entries)[4], const uint32_t *offs, int n, int cut) {
    uint8_t bin[8 + 32 * 17];
    if (n < 0) return bin_has_n64_a(NULL, 0);
    const size_t at = bin_of(bin, entries, offs, n);
    return bin_has_n64_a(bin, (long)at - cut);
}
/* an entry of two runs, of 3 bytes and 5 (each byte the N64's A's number), then one for an input */
int n64_a_after_runs(int input) {
    uint8_t bin[8 + 8 + 8 + 3 + 8 + 5 + 8] = "HPTX";
    memset(bin + 24, HOS_PAD_N64_A, 3), memset(bin + 35, HOS_PAD_N64_A, 5);
    bin[4] = 2, bin[12] = 2, bin[20] = 3, bin[31] = 5, bin[41] = (uint8_t)input;
    return bin_has_n64_a(bin, sizeof bin);
}
/* the runs bind (BINDS) chooses on face (keyboard: its keys) */
int note_icon_chosen(const uint8_t (*entries)[4], const uint32_t *offs, int n, const int *bind, int face, uint32_t off) {
    uint8_t bin[8 + 32 * 17];
    const size_t at = bin_of(bin, entries, offs, n);
    size_t nruns;
    int notes[HOS_SW_N], letters[HOS_SW_N];
    const int *tb = face == HOS_PROMPT_KEYBOARD ? bind + HOS_SW_N : bind;   /* (texture_bind's, the keyboard's own textures) */
    Run *runs = texture_runs(face == HOS_PROMPT_KEYBOARD, bin, (long)at, tb, note_binds(face, tb, bind, bin, (long)at, notes),
                             letter_binds(face, tb, bin, (long)at, letters), &nruns);
    int found = 0;
    for (size_t i = 0; i < nruns; i++) found |= runs[i].off == off;
    free(runs);
    return found;
}
