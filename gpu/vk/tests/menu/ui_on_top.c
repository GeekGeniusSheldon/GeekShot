/* hos_sdl.c's hos_sdl_window_on_top on SDL2 and SDL3 stand-ins (refusal passed on, no such ask -1), and display_sdl.c's
   pop_top_*: a refusal counted up to POP_TOP_TRIES for its own ask only. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int version;
static struct { void *SetWindowAlwaysOnTop, *GetCurrentVideoDriver; } f;
#define CALL(type, fn) ((type)f.fn)
static const char *driver = "x11";
static const char *current_driver(void) { return driver; }
static void *got_window;
static int got_on, calls, sdl3_says = 1;
static _Bool sdl3_set(void *w, _Bool on) { got_window = w, got_on = on, calls++; return sdl3_says; }   /* (SDL3: bool back) */
static void sdl2_set(void *w, int on) { got_window = w, got_on = on, calls++; }                     /* (SDL2: nothing back) */
#include "cut/ui_sdl_on_top.inc"
#include "cut/ui_pop_top.inc"
static int bad;
static void check(const char *what, int ok) { if (!ok) printf("FAIL: SDL%d: %s\n", version, what), bad = 1; }
static void reset(void) { got_window = NULL, got_on = -1, calls = 0; }
int ui_on_top_run(void) {
    int window;
    f.GetCurrentVideoDriver = (void *)current_driver;
    for (version = 2; version <= 3; version++) {
        void *set = version == 3 ? (void *)sdl3_set : (void *)sdl2_set;
        f.SetWindowAlwaysOnTop = set, driver = "x11";
        for (int on = 1; on >= 0; on--) {
            reset();
            const int r = hos_sdl_window_on_top(&window, on);
            check(on ? "on: asked of the open window, 1" : "off: asked of the open window, 1",
                  r == 1 && calls == 1 && got_window == &window && got_on == on);
        }
        reset();
        check("no window: 0, nothing asked", hos_sdl_window_on_top(NULL, 1) == 0 && calls == 0);
        driver = "wayland", reset();
        check("native Wayland: -1 (no such ask), nothing asked", hos_sdl_window_on_top(&window, 1) == -1 && calls == 0);
        driver = "x11", f.SetWindowAlwaysOnTop = NULL, reset();
        check("no SDL_SetWindowAlwaysOnTop: -1 (no such ask), a window like any", hos_sdl_window_on_top(&window, 1) == -1 && calls == 0);
    }
    version = 3, f.SetWindowAlwaysOnTop = (void *)sdl3_set, sdl3_says = 0, reset();
    check("refused: 0, SDL's answer passed on", hos_sdl_window_on_top(&window, 1) == 0 && calls == 1);

    /* (display_sdl.c's ask, as popouts_turn uses it: take, ask SDL without the lock, a refusal handed back) */
    int on, was, r;
    uint32_t gen;
    PopTop a = {0};
    pop_top_ask(&a, 1);
    for (int i = 1; i <= POP_TOP_TRIES; i++) {   /* (SDL3 refuses every time) */
        check("an ask: taken while it has tries", pop_top_take(&a, &on, &gen, &was) == 1 && on == 1 && was == 0);
        r = hos_sdl_window_on_top(&window, on);
        check("refused: its try counted, the window as it was", r == 0 && pop_top_refused(&a, gen, was) == i && a.set == 0);
    }
    check("POP_TOP_TRIES refusals: that ask asked no more", pop_top_take(&a, &on, &gen, &was) == 0);
    pop_top_ask(&a, 0), pop_top_ask(&a, 1);
    check("a new ask of the same value: tries of its own", a.tries == 0 && pop_top_take(&a, &on, &gen, &was) == 1);

    PopTop b = {0};   /* (BeanBot's L13: an ON ask in flight, the mod turns it off and on again meanwhile) */
    pop_top_ask(&b, 1);
    check("the ON ask taken", pop_top_take(&b, &on, &gen, &was) == 1 && on == 1 && b.set == 1);
    pop_top_ask(&b, 0), pop_top_ask(&b, 1);   /* (two presents while SDL is asked) */
    r = hos_sdl_window_on_top(&window, on);
    check("its refusal counts no try of the newer ask, the window as it was", r == 0 && pop_top_refused(&b, gen, was) == 0
          && b.tries == 0 && b.set == 0);
    for (int i = 1; i <= POP_TOP_TRIES; i++) {
        check("the newer ask: asked again", pop_top_take(&b, &on, &gen, &was) == 1 && on == 1);
        check("the newer ask: POP_TOP_TRIES tries of its own", pop_top_refused(&b, gen, was) == i);
    }
    check("the newer ask: asked no more after its own tries", pop_top_take(&b, &on, &gen, &was) == 0);

    sdl3_says = 1;
    PopTop c = {0};
    pop_top_ask(&c, 1);
    check("taken by SDL: asked once", pop_top_take(&c, &on, &gen, &was) == 1 && hos_sdl_window_on_top(&window, on) == 1
          && pop_top_take(&c, &on, &gen, &was) == 0);
    pop_top_ask(&c, 0);
    check("turned off: asked off", pop_top_take(&c, &on, &gen, &was) == 1 && on == 0 && was == 1);
    return bad;
}
