"""A detached window's picture changes hands by swapping two buffers (pix, which the present fills, and spare, which the
window's thread shows), and the swap must show the newest picture: three pictures in a row show the last, with nothing
waiting nothing is shown, and on Linux an uncovered or restored window shows the picture it had (the spare, swapped back),
not the one before it nor none, and one still waiting is left alone; each buffer keeps the capacity that is its own.

pop_take (host/display.c for Windows, host/posix/display_sdl.c for Linux) and pop_expose (Linux) are cut from the real
sources and compiled with a Pop holding only the fields they use. On Windows hos_display_popout_show is cut too, with a
stand-in PostMessageW that can fail: one paint message till the window paints, and one that could not be posted (its
queue full) leaves the next picture free to post again; and pop_dib, with a stand-in DIB section of its own size: kept
while the picture's size holds, made again when it changes. What it does not run: the window's thread, the real lock,
GDI and the premultiply (pop_take's `return p->spare` -> `return p->pix`, its swap undone, its swap of pcap and scap
undone, a failed post that leaves fresh set, or a DIB kept at another size, is caught here; the thread's timing is not).

python -I -B tests/test_popout_handoff.py [--cc gcc]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
TAKE = "static const uint8_t *pop_take(Pop *p, uint32_t *pw, uint32_t *ph) {"
EXPOSE = "static void pop_expose(Pop *p) {"

FIXTURE = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct Pop { uint8_t *pix, *spare; uint32_t pw, ph, pcap, scap; int fresh; } Pop;
@CUT@
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
/* (each buffer's real size, so a swap that leaves a capacity with the wrong buffer shows: present grows pix only while
   pcap < need, and a pcap larger than pix's real size is a write past its end) */
static struct { uint8_t *at; uint32_t size; } made[16];
static int n_made;
static uint32_t real_size(const uint8_t *b) {
    for (int i = n_made - 1; i >= 0; i--) if (made[i].at == b) return made[i].size;
    return 0;
}
/* (the present: fills pix, growing it as the host does, its size following the number so a swap that returns the wrong
   buffer shows in the size too) */
static void present(Pop *p, uint8_t n) {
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
    CHECK(pop_take(&p, &w, &h) == NULL);   /* nothing waiting */
    for (uint8_t n = 1; n <= 3; n++) {     /* three pictures in a row: each taken is the one just presented */
        present(&p, n);
        pic = pop_take(&p, &w, &h);
        CHECK(pic && pic[0] == n && w == n && h == n + 1u && !p.fresh);
        CHECK(CAPS_HELD(p));               /* each capacity goes with its buffer */
        present(&p, n);                    /* the next present writes elsewhere (the other buffer) */
        p.pix[0] = 200;
        CHECK(pic[0] == n);                /* the picture taken is the window's thread's while it shows it */
        p.fresh = 0;
    }
    CHECK(pop_take(&p, &w, &h) == NULL && !p.fresh);   /* taken once only */
    present(&p, 4), present(&p, 5);        /* two before a take: the newest */
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5 && CAPS_HELD(p));
#ifdef LINUX
    /* uncovered with nothing newer waiting: the picture shown (5) comes back, whole */
    pop_expose(&p);
    CHECK(p.fresh);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5 && h == 6 && !p.fresh);
    pop_expose(&p), pop_expose(&p);        /* twice before it is shown: still that picture */
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 5 && w == 5);
    /* uncovered with a newer one waiting: nothing moves, and the newer is what is shown */
    present(&p, 6);
    pop_expose(&p);
    pic = pop_take(&p, &w, &h);
    CHECK(pic && pic[0] == 6 && w == 6);
    /* uncovered before anything was ever shown: nothing to show */
    Pop q = {0};
    pop_expose(&q);
    CHECK(!q.fresh && pop_take(&q, &w, &h) == NULL);
#endif
    puts("ok");
    return 0;
}
'''

# Windows' hand-off: hos_display_popout_show, pop_of_window and pop_take cut from host/display.c, with stand-ins for the
# lock and PostMessageW (made to fail when asked): one paint message till the window has painted, and a message that
# could not be posted leaves the next picture free to post again, so the window is never left waiting for none.
SHOW = "void hos_display_popout_show(uint64_t key, const void *bgra, uint32_t w, uint32_t h, uint32_t stride) {"
OF_WINDOW = "static Pop *pop_of_window(HWND w) {"
DIB = "static uint8_t *pop_dib(Pop *p, HDC mem, uint32_t pw, uint32_t ph) {"
SHOW_FIXTURE = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void *HWND;
typedef int BOOL;
#define WM_APP 0x8000u
typedef struct { void *p; } SRWLOCK;
#define SRWLOCK_INIT {0}
static int held;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l, held++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l, held--; }
static int posts, fails;   /* (paint messages asked; how many of the next ones fail, a full queue) */
static BOOL PostMessageW(HWND w, unsigned m, uintptr_t a, intptr_t b) {
    (void)w, (void)a, (void)b;
    if (m != WM_APP + 18 || held) return 0;   /* (posted outside the lock only) */
    posts++;
    if (fails) return fails--, 0;
    return 1;
}
/* (GDI's DIB section: a picture of its own size, so a DIB kept at a smaller size than the picture shows) */
typedef void *HDC;
typedef int32_t LONG;
typedef struct Dib { uint32_t w, h; uint8_t *bits; } *HBITMAP;
typedef struct { struct { uint32_t biSize; LONG biWidth, biHeight; uint16_t biPlanes, biBitCount; uint32_t biCompression; }
                 bmiHeader; } BITMAPINFO;
#define BI_RGB 0
#define DIB_RGB_COLORS 0u
static int dibs, flushes, dib_fails;
static HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *bi, unsigned use, void **bits, void *section, uint32_t at) {
    (void)dc, (void)use, (void)section, (void)at;
    if (dib_fails) return *bits = NULL, (HBITMAP)NULL;
    HBITMAP b = (HBITMAP)malloc(sizeof *b);
    b->w = (uint32_t)bi->bmiHeader.biWidth, b->h = (uint32_t)-bi->bmiHeader.biHeight;   /* (top-down) */
    b->bits = (uint8_t *)calloc((size_t)b->w * b->h, 4), *bits = b->bits, dibs++;
    return b;
}
static int DeleteObject(void *o) {
    HBITMAP b = (HBITMAP)o;
    free(b->bits), free(b), dibs--;
    return 1;
}
static int GdiFlush(void) { return flushes++, 1; }
#define POP_MAX 8
typedef struct Pop {
    uint64_t key; HWND w; int made; uint8_t *pix, *spare; uint32_t pw, ph, pcap, scap; int fresh;
    HBITMAP dib; void *dib_bits; uint32_t dw, dh;
} Pop;
static Pop pops[POP_MAX];
static SRWLOCK pop_lock = SRWLOCK_INIT;
@CUT@
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    static int window;
    Pop *p = &pops[3];
    p->key = 7, p->w = (HWND)&window, p->made = 1;
    uint8_t img[2 * 12];   /* (2 x 2 pixels, rows of 12 bytes: 8 of picture and 4 of padding) */
    uint32_t w = 0, h = 0;
    const uint8_t *pic;
    for (int i = 0; i < (int)sizeof img; i++) img[i] = (uint8_t)i;
    hos_display_popout_show(7, img, 2, 2, 12);
    CHECK(posts == 1 && p->fresh && held == 0);
    CHECK(p->pix && !memcmp(p->pix, img, 8) && !memcmp(p->pix + 8, img + 12, 8));   /* (the rows, not the padding) */
    hos_display_popout_show(7, img, 2, 2, 8);   /* (another before the paint: no second message) */
    CHECK(posts == 1 && p->fresh);
    pic = pop_take(p, &w, &h);                 /* (painted) */
    CHECK(pic && !memcmp(pic, img, 16) && w == 2 && h == 2 && !p->fresh);
    img[0] = 50;
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 2 && p->fresh);
    CHECK(pic[0] == 0);                         /* (the picture taken is not written by the next present) */
    pop_take(p, &w, &h);
    /* the message could not be posted: fresh cleared, the next picture posts again and is the one painted */
    fails = 1;
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 3 && !p->fresh && held == 0);
    img[0] = 99;
    hos_display_popout_show(7, img, 2, 2, 8);
    CHECK(posts == 4 && p->fresh);
    pic = pop_take(p, &w, &h);
    CHECK(pic && pic[0] == 99);
    hos_display_popout_show(8, img, 2, 2, 8);   /* (a window not out: nothing) */
    CHECK(posts == 4 && !p->fresh);
    /* the DIB: kept (and flushed) while the size holds, made again at each new size, never a larger picture in a smaller
       one; one that could not be made is tried again at the next picture */
    Pop q = {0};
    uint8_t *bits = pop_dib(&q, NULL, 2, 2);
    CHECK(bits && dibs == 1 && q.dib->w == 2 && q.dib->h == 2);
    CHECK(pop_dib(&q, NULL, 2, 2) == bits && dibs == 1 && flushes == 1);
    bits = pop_dib(&q, NULL, 3, 2);
    CHECK(bits && bits == q.dib->bits && dibs == 1 && q.dib->w == 3 && q.dib->h == 2);
    bits = pop_dib(&q, NULL, 3, 4);
    CHECK(bits && dibs == 1 && q.dib->w == 3 && q.dib->h == 4);
    bits = pop_dib(&q, NULL, 2, 4);   /* (narrower: a new DIB, never the wider one kept) */
    CHECK(bits && dibs == 1 && q.dib->w == 2 && q.dib->h == 4);
    bits = pop_dib(&q, NULL, 2, 3);   /* (shorter) */
    CHECK(bits && dibs == 1 && q.dib->w == 2 && q.dib->h == 3);
    dib_fails = 1;
    CHECK(pop_dib(&q, NULL, 5, 5) == NULL && !q.dib && dibs == 0 && !q.dw && !q.dh);
    dib_fails = 0;
    bits = pop_dib(&q, NULL, 5, 5);
    CHECK(bits && dibs == 1 && q.dib->w == 5 && q.dib->h == 5);
    puts("ok");
    return 0;
}
'''


def run_show(cc):
    name = ("host/display.c: one paint message till painted, a message not posted lets the next picture post, "
            "and the DIB is made again at each new size")
    text = (ROOT / "host/display.c").read_text(encoding="utf-8")
    cut = "\n".join(block(text, m) for m in (OF_WINDOW, SHOW, TAKE, DIB))
    with tempfile.TemporaryDirectory(prefix="popout-show-") as tmp:
        c, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
        c.write_text(SHOW_FIXTURE.replace("@CUT@", cut), encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", str(exe), str(c)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or r.stdout.strip() != "ok":
            print(f"FAIL {name}: {r.stdout.strip()}")
            return 1
    print(f"ok   {name}")
    return 0


def run(cc, name, source, extra):
    text = (ROOT / source).read_text(encoding="utf-8")
    cut = block(text, TAKE)
    if extra:
        cut += "\n" + block(text, EXPOSE)
    with tempfile.TemporaryDirectory(prefix="popout-handoff-") as tmp:
        c, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
        c.write_text(("#define LINUX 1\n" if extra else "") + FIXTURE.replace("@CUT@", cut), encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", str(exe), str(c)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or r.stdout.strip() != "ok":
            print(f"FAIL {name}: {r.stdout.strip()}")
            return 1
    print(f"ok   {name}")
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    return run(a.cc, "host/display.c: a pop-out's picture is taken by swapping buffers", "host/display.c", False) \
        | run(a.cc, "host/posix/display_sdl.c: taken by swapping, and an exposed window shows its newest again",
              "host/posix/display_sdl.c", True) \
        | run_show(a.cc)


if __name__ == "__main__":
    sys.exit(main())
