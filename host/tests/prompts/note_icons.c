/* host/prompts.c's texture_runs (cut) over a textures.bin as build-assets' textures.rs writes it: what each entry's runs are
   chosen for (note_icons.cpp's cases). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cut/prompts_switch_buttons.inc"
;
typedef struct { uint32_t off, len, idx; const uint8_t *data; } Run;
static void hos_log(const char *f, ...) { (void)f; }
static inline uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
#include "cut/prompts_texture_runs.inc"

int sw_count(void) { return HOS_SW_N; }
int sw_a(void) { return HOS_SW_A; }

/* entries of (Switch button, pad input, flags, one run at off of one byte): "HPTX", u32 count, each u8 u8 u16 u32, u32 off, u32 len, byte */
int note_icon_chosen(const uint8_t (*entries)[4], const uint32_t *offs, int n, const int *bind, int n64, uint32_t off) {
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
    Run *runs = texture_runs(bin, (long)at, bind, n64, &nruns);
    int found = 0;
    for (size_t i = 0; i < nruns; i++) found |= runs[i].off == off;
    free(runs);
    return found;
}
