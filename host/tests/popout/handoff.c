/* A pop-out's picture changes hands by swapping two buffers (pop_take): the newest shows, nothing twice, each capacity
   stays with its buffer; on Linux an uncovered window (pop_expose) shows the picture it had, not one still waiting. */
#include <stdint.h>
#include <stdlib.h>
#include "c_check.h"
typedef struct Pop { uint8_t *pix, *spare; uint32_t pw, ph, pcap, scap; int fresh; } Pop;
#ifdef LINUX
#include "cut/popout_take_sdl.inc"
#else
#include "cut/popout_take_win.inc"
#endif
static struct { uint8_t *at; uint32_t size; } made[16];
static int n_made;
static uint32_t real_size(const uint8_t *b) {
    for (int i = n_made - 1; i >= 0; i--) if (made[i].at == b) return made[i].size;
    return 0;
}
static void present(Pop *p, uint8_t n) {   /* (fills pix, growing it as the host does, its size following n) */
    const uint32_t need = 16u * n;
    if (p->pcap < need) {
        p->pix = (uint8_t *)realloc(p->pix, need), p->pcap = need;
        made[n_made].at = p->pix, made[n_made].size = need, n_made++;
    }
    p->pix[0] = n, p->pw = n, p->ph = n + 1u, p->fresh = 1;
}
#define CAPS_HELD(p) ((!(p).pix || real_size((p).pix) == (p).pcap) && (!(p).spare || real_size((p).spare) == (p).scap))

int main(void) {
    Pop p = {0};
    uint32_t w = 0, h = 0;
    const uint8_t *pic;
    CHECK(pop_take(&p, &w, &h) == NULL);
    for (uint8_t n = 1; n <= 3; n++) {
        present(&p, n);
        pic = pop_take(&p, &w, &h);
        CHECK(pic && pic[0] == n && w == n && h == n + 1u && !p.fresh && CAPS_HELD(p));
        present(&p, n);   /* the next present writes the other buffer */
        p.pix[0] = 200;
        CHECK(pic[0] == n);
        p.fresh = 0;
    }
    CHECK(pop_take(&p, &w, &h) == NULL && !p.fresh);
    present(&p, 4), present(&p, 5);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5 && CAPS_HELD(p));
#ifdef LINUX
    pop_expose(&p);   /* uncovered, nothing newer: the picture shown comes back whole */
    CHECK(p.fresh);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5 && h == 6 && !p.fresh);
    pop_expose(&p), pop_expose(&p);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5);
    present(&p, 6);   /* a newer one waiting: it is what shows */
    pop_expose(&p);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 6 && w == 6);
    Pop q = {0};
    pop_expose(&q);
    CHECK(!q.fresh && pop_take(&q, &w, &h) == NULL);
#endif
    return LS_DONE();
}
