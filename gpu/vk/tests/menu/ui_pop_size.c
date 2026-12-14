/* display_sdl.c's pop-out sizes (pop_size_*): a size the player gives a pop-out's system window goes to UI, and UI's asks,
   which lag a present or more behind the player (each saying the player's resize it answers), never size the window back,
   and the host's own asks come back, late or out of turn, are never the player's; and its edges resize it (pop_edge). */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../../../../host/hos_sdl.h"
#include "cut/ui_pop_size.inc"
static int bad;
static void check(const char *what, int ok) { if (!ok) printf("FAIL: pop-out size: %s\n", what), bad = 1; }
int ui_pop_size_run(void) {
    const float k = 2.0f;   /* (window units per virtual px) */
    const uint32_t T = 5000;   /* (GetTickCount()'s ms) */
    PopSize s;
    memset(&s, 0, sizeof s);
    pop_size_made(&s, 400, 300, T);
    check("made: its size come back is the host's own, not the player's", pop_size_now(&s, 400, 300, k, T) == 0 && s.user[0] == 0 && s.gen == 0);
    check("the same ask again: nothing sized", pop_size_ask(&s, 400, 300, 0, T) == 0);

    /* (the player drags its edge, step by step, while UI's asks follow a present or more behind, each answering the
       player's resize it had seen) */
    check("a player's step: theirs, numbered", pop_size_now(&s, 500, 360, k, T) == 1 && s.user[0] == 250.0f && s.user[1] == 180.0f && s.gen == 1);
    check("UI's old ask, answering none of the player's: the window not sized back", pop_size_ask(&s, 400, 300, 0, T) == 0);
    check("the next step: theirs", pop_size_now(&s, 520, 380, k, T) == 1 && s.user[0] == 260.0f && s.user[1] == 190.0f && s.gen == 2);
    check("UI asking the first step: behind the player, not sized back", pop_size_ask(&s, 500, 360, 1, T) == 0);
    check("UI asking the newest step (rounded a unit off): caught up, nothing sized", pop_size_ask(&s, 521, 380, 2, T) == 0);

    /* (its mod's own size after the player's: asked of SDL, and that ask come back is the host's own) */
    check("a mod's new size: asked of SDL", pop_size_ask(&s, 600, 300, 2, T) == 1 && s.npend == 1);
    check("that ask come back: the host's own", pop_size_now(&s, 600, 300, k, T) == 0 && s.user[0] == 260.0f && s.gen == 2 && s.npend == 0);
    check("then the player again: theirs", pop_size_now(&s, 400, 300, k, T) == 1 && s.user[0] == 200.0f && s.user[1] == 150.0f && s.gen == 3);
    check("a size of UI's own that is not the player's: asked", pop_size_ask(&s, 700, 500, 3, T) == 1);
    check("nothing asked for a broken size", pop_size_ask(&s, 0, 300, 3, T) == 0 && pop_size_now(&s, 0, 0, k, T) == 0);

    /* (the host asks A, then B, before A comes back (an asynchronous compositor): both are the host's, neither the
       player's) */
    PopSize a;
    memset(&a, 0, sizeof a);
    pop_size_made(&a, 100, 100, T);
    pop_size_now(&a, 100, 100, k, T);
    check("A asked", pop_size_ask(&a, 300, 200, 0, T) == 1);
    check("B asked before A came back", pop_size_ask(&a, 400, 250, 0, T) == 1 && a.npend == 2);
    check("A come back late: the host's own, not the player's", pop_size_now(&a, 300, 200, k, T) == 0 && a.gen == 0 && a.user[0] == 0 && a.npend == 1);
    check("B come back: the host's own", pop_size_now(&a, 400, 250, k, T) == 0 && a.gen == 0 && a.npend == 0);
    check("then the player: theirs", pop_size_now(&a, 300, 200, k, T) == 1 && a.gen == 1 && a.user[0] == 150.0f);

    /* (a long drag, its steps many more than any queue, UI's ask for its first step come back at the end: stale) */
    PopSize t;
    memset(&t, 0, sizeof t);
    pop_size_made(&t, 100, 100, T);
    pop_size_now(&t, 100, 100, k, T);
    for (int i = 1; i <= 40; i++) pop_size_now(&t, 100 + 10 * i, 100, k, T);
    check("a long drag: every step numbered", t.gen == 40 && t.user[0] == 250.0f);
    check("UI's ask for its first step, come back late: never sizes it back", pop_size_ask(&t, 110, 100, 1, T) == 0);
    check("nor for a step near the end", pop_size_ask(&t, 480, 100, 38, T) == 0);
    check("UI caught up with the newest", pop_size_ask(&t, 500, 100, 40, T) == 0);
    check("then a size of its own, answering the newest: asked", pop_size_ask(&t, 520, 140, 40, T) == 1);

    /* (the player gives the same size again after the mod's: a new resize, numbered) */
    PopSize r;
    memset(&r, 0, sizeof r);
    pop_size_made(&r, 100, 100, T);
    pop_size_now(&r, 100, 100, k, T);
    pop_size_now(&r, 200, 200, k, T);
    check("the mod's B after the player's A", pop_size_ask(&r, 300, 300, 1, T) == 1 && pop_size_now(&r, 300, 300, k, T) == 0);
    check("the player's A again: a new number", pop_size_now(&r, 200, 200, k, T) == 1 && r.gen == 2);

    /* (the player gives A, its mod B, then its mod A again: the window is at B, so A is asked of SDL, whatever size the
       player gave last) */
    PopSize m;
    memset(&m, 0, sizeof m);
    pop_size_made(&m, 100, 100, T);
    pop_size_now(&m, 100, 100, k, T);
    check("the player's A", pop_size_now(&m, 200, 200, k, T) == 1 && m.gen == 1);
    check("the mod's B: asked", pop_size_ask(&m, 300, 300, 1, T) == 1 && pop_size_now(&m, 300, 300, k, T) == 0);
    check("the mod's A again: asked, the window at B", pop_size_ask(&m, 200, 200, 1, T) == 1);
    check("its coming back: the host's own", pop_size_now(&m, 200, 200, k, T) == 0 && m.gen == 1);

    /* (SDL answers only the last of two asks: the first done with; a size asked and never answered is forgotten after
       POP_PEND_MS, so the player giving it later is the player's) */
    PopSize c;
    memset(&c, 0, sizeof c);
    pop_size_made(&c, 100, 100, T);
    pop_size_now(&c, 100, 100, k, T);
    pop_size_ask(&c, 300, 200, 0, T), pop_size_ask(&c, 400, 250, 0, T);
    check("only the last ask come back: the host's own, both done with", pop_size_now(&c, 400, 250, k, T) == 0 && c.npend == 0);
    check("then the player at the first: theirs", pop_size_now(&c, 300, 200, k, T + 10) == 1 && c.gen == 1);
    check("a size of its mod's asked", pop_size_ask(&c, 500, 300, 1, T + 20) == 1 && c.npend == 1);
    check("never answered, the player at it long after: theirs", pop_size_now(&c, 500, 300, k, T + 20 + POP_PEND_MS) == 1 && c.gen == 2 && c.npend == 0);

    /* (an ask answered after a player's resize: the window is that size then, so UI follows it as the player's) */
    PopSize l;
    memset(&l, 0, sizeof l);
    pop_size_made(&l, 100, 100, T);
    pop_size_now(&l, 100, 100, k, T);
    check("A asked", pop_size_ask(&l, 300, 200, 0, T) == 1);
    check("the player's C before A came back: theirs, the asks done with", pop_size_now(&l, 250, 250, k, T) == 1 && l.npend == 0);
    check("A come back after: the window's size, UI told", pop_size_now(&l, 300, 200, k, T) == 1 && l.gen == 2 && l.user[0] == 150.0f);

    /* (more asks than the queue keeps before any comes back: the window and UI end at the same size) */
    PopSize q;
    memset(&q, 0, sizeof q);
    pop_size_made(&q, 100, 100, T);
    pop_size_now(&q, 100, 100, k, T);
    for (int i = 1; i <= POP_PEND + 2; i++) pop_size_ask(&q, 100 + 10 * i, 100, 0, T);
    check("the queue kept to its newest asks", q.npend == POP_PEND && q.pend[POP_PEND - 1][0] == 100 + 10 * (POP_PEND + 2));
    for (int i = 1; i <= POP_PEND + 2; i++) pop_size_now(&q, 100 + 10 * i, 100, k, T);
    check("every one come back: UI at the window's size", q.npend == 0 && (q.gen == 0 || q.user[0] * k == 100 + 10 * (POP_PEND + 2)));

    /* (its edges and corners resize it; inside them nothing) */
    check("left", pop_edge(0, 150, 400, 300) == HOS_SDL_HIT_LEFT);
    check("right", pop_edge(399, 150, 400, 300) == HOS_SDL_HIT_RIGHT);
    check("top", pop_edge(200, 0, 400, 300) == HOS_SDL_HIT_TOP);
    check("bottom", pop_edge(200, 299, 400, 300) == HOS_SDL_HIT_BOTTOM);
    check("top-left", pop_edge(2, 2, 400, 300) == HOS_SDL_HIT_TOPLEFT);
    check("top-right, along the top", pop_edge(390, 1, 400, 300) == HOS_SDL_HIT_TOPRIGHT);
    check("bottom-left, along the left", pop_edge(1, 290, 400, 300) == HOS_SDL_HIT_BOTTOMLEFT);
    check("bottom-right", pop_edge(398, 298, 400, 300) == HOS_SDL_HIT_BOTTOMRIGHT);
    check("inside: its own (the title bar's drag, its controls)", pop_edge(200, 20, 400, 300) == HOS_SDL_HIT_NORMAL);
    check("no size yet: nothing", pop_edge(0, 0, 0, 0) == HOS_SDL_HIT_NORMAL);
    return bad;
}
