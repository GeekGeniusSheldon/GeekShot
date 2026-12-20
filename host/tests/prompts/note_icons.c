/* host/prompts.c's texture_runs and note_binds (cut) over a textures.bin as build-assets' textures.rs writes it: what each
   entry's runs are chosen for (note_icons.cpp's cases). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cut/prompts_switch_buttons.inc"
;
enum { HOS_PROMPT_KEYBOARD = 5 };
/* (host/prompts_parts.h: the controls' Ocarina note rows, L R A Y X, after the buttons' and the movement keys: each row's pad
   input, then each row's first key) */
#define NOTE_ROW_PAD (2 * HOS_SW_N + 4)
#define NOTE_ROW_KEY (NOTE_ROW_PAD + 5)
#define BINDS (NOTE_ROW_KEY + 5)
static int keyboard_textures = 1;   /* (a build that drew the keyboard face's textures; 0: the Switch's on its controls) */
typedef struct { uint32_t off, len, idx; const uint8_t *data; } Run;
static void hos_log(const char *f, ...) { (void)f; }
static inline uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
#include "cut/prompts_texture_runs.inc"

void set_keyboard_textures(int on) { keyboard_textures = on; }
int sw_count(void) { return HOS_SW_N; }
int binds_count(void) { return BINDS; }
int note_row_pad(void) { return NOTE_ROW_PAD; }
int note_row_key(void) { return NOTE_ROW_KEY; }

/* entries of (Switch button, pad input, flags, one run at off of one byte): "HPTX", u32 count, each u8 u8 u16 u32, u32 off,
   u32 len, byte; the runs bind (BINDS) chooses on face (keyboard: its keys) */
int note_icon_chosen(const uint8_t (*entries)[4], const uint32_t *offs, int n, const int *bind, int face, uint32_t off) {
    uint8_t bin[8 + 32 * 17];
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
    size_t nruns;
    int notes[HOS_SW_N];
    const int *tb = face == HOS_PROMPT_KEYBOARD ? bind + HOS_SW_N : bind;   /* (texture_bind's, the keyboard's own textures) */
    Run *runs = texture_runs(bin, (long)at, tb, note_binds(face, tb, bind, notes), &nruns);
    int found = 0;
    for (size_t i = 0; i < nruns; i++) found |= runs[i].off == off;
    free(runs);
    return found;
}
