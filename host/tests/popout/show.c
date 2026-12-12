/* host/display.c hos_display_popout_show: one paint message till the window paints, one that could not be posted leaves
   the next picture free to post; pop_dib kept while the picture's size holds, made again when it changes. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
typedef void *HWND;
typedef int BOOL;
#define WM_APP 0x8000u
typedef struct { void *p; } SRWLOCK;
#define SRWLOCK_INIT {0}
static int held, posts, fails, dibs, flushes, dib_fails;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l, held++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l, held--; }
static BOOL PostMessageW(HWND w, unsigned m, uintptr_t a, intptr_t b) {
    (void)w, (void)a, (void)b;
    if (m != WM_APP + 18 || held) return 0;   /* (outside the lock only) */
    posts++;
    if (fails) return fails--, 0;
    return 1;
}
typedef void *HDC;
typedef int32_t LONG;
typedef struct Dib { uint32_t w, h; uint8_t *bits; } *HBITMAP;
typedef struct { struct { uint32_t biSize; LONG biWidth, biHeight; uint16_t biPlanes, biBitCount; uint32_t biCompression; } bmiHeader; } BITMAPINFO;
#define BI_RGB 0
#define DIB_RGB_COLORS 0u
static HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *bi, unsigned use, void **bits, void *section, uint32_t at) {
    (void)dc, (void)use, (void)section, (void)at;
    if (dib_fails) return *bits = NULL, (HBITMAP)NULL;
    HBITMAP b = (HBITMAP)malloc(sizeof *b);
    b->w = (uint32_t)bi->bmiHeader.biWidth, b->h = (uint32_t)-bi->bmiHeader.biHeight;
    b->bits = (uint8_t *)calloc((size_t)b->w * b->h, 4), *bits = b->bits, dibs++;
    return b;
}
static int DeleteObject(void *o) { HBITMAP b = (HBITMAP)o; free(b->bits), free(b), dibs--; return 1; }
static int GdiFlush(void) { return flushes++, 1; }
#define POP_MAX 8
typedef struct Pop {
    uint64_t key; HWND w; int made; uint8_t *pix, *spare; uint32_t pw, ph, pcap, scap; int fresh;
    HBITMAP dib; void *dib_bits; uint32_t dw, dh;
} Pop;
static Pop pops[POP_MAX];
static SRWLOCK pop_lock = SRWLOCK_INIT;
#include "cut/popout_show.inc"

int main(void) {
    static int window;
    Pop *p = &pops[3];
    p->key = 7, p->w = (HWND)&window, p->made = 1;
    uint8_t img[2 * 12];   /* (2 x 2 pixels, rows of 12 bytes: 8 of picture, 4 of padding) */
    uint32_t w = 0, h = 0;
    const uint8_t *pic;
    for (int i = 0; i < (int)sizeof img; i++) img[i] = (uint8_t)i;
    hos_display_popout_show(7, img, 2, 2, 12);
    CHECK(posts == 1 && p->fresh && held == 0);
    CHECK(p->pix && !memcmp(p->pix, img, 8) && !memcmp(p->pix + 8, img + 12, 8));
    hos_display_popout_show(7, img, 2, 2, 8);   /* (before the paint: no second message) */
    CHECK(posts == 1 && p->fresh);
    pic = pop_take(p, &w, &h);
    CHECK(pic && !memcmp(pic, img, 16) && w == 2 && h == 2 && !p->fresh);
    img[0] = 50;
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 2 && p->fresh && pic[0] == 0);
    pop_take(p, &w, &h);
    fails = 1;   /* not posted: fresh cleared, the next picture posts again */
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 3 && !p->fresh && held == 0);
    img[0] = 99;
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 4 && p->fresh);
    pic = pop_take(p, &w, &h);
    CHECK(pic && pic[0] == 99);
    hos_display_popout_show(8, img, 2, 2, 8);   /* (a window not out) */
    CHECK(posts == 4 && !p->fresh);
    Pop q = {0};
    static const uint32_t sizes[][2] = {{3, 2}, {3, 4}, {2, 4}, {2, 3}};   /* (wider, taller, narrower, shorter) */
    uint8_t *bits = pop_dib(&q, NULL, 2, 2);
    CHECK(bits && dibs == 1 && q.dib->w == 2 && q.dib->h == 2);
    CHECK(pop_dib(&q, NULL, 2, 2) == bits && dibs == 1 && flushes == 1);
    for (int i = 0; i < 4; i++) {
        bits = pop_dib(&q, NULL, sizes[i][0], sizes[i][1]);
        CHECK(bits && bits == q.dib->bits && dibs == 1 && q.dib->w == sizes[i][0] && q.dib->h == sizes[i][1]);
    }
    dib_fails = 1;
    CHECK(pop_dib(&q, NULL, 5, 5) == NULL && !q.dib && dibs == 0 && !q.dw && !q.dh);
    dib_fails = 0;
    bits = pop_dib(&q, NULL, 5, 5);
    CHECK(bits && dibs == 1 && q.dib->w == 5 && q.dib->h == 5);
    return LS_DONE();
}
