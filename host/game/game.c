/* Game services (game.h): calls into the game's functions.

   Before, each tool called the game its own way: hos_main.c's Debug tab looked a function up (a64_lookup), copied the
   context, set the stack and the arguments and called it, and hos_hostcall.c had a hos_call_guest (a64_icall, LR kept)
   that nothing used any more. game_call is that, once, with the virtual-core rule the callers had to know: lifted code
   runs only on a thread that holds one of the game's cores (or ran without one since an escape), so a thread that gave
   its core up for a block takes one back first (hos_vcore_back) and gives it up again after (hos_vcore_away), and the
   block around it finds the thread as it left it. */
#include "../hos.h"
#include "game.h"

int game_has(uint64_t fn) { return fn && a64_lookup(fn) != NULL; }

int game_call(Ctx *c, uint64_t fn, uint64_t sp, int nargs, const uint64_t *args, uint64_t *ret) {
    const A64Fn f = fn ? a64_lookup(fn) : NULL;
    if (!c) c = hos_ctx();
    if (!f || !c || !hos_self() || nargs < 0 || nargs > 8 || (nargs && !args)) {
        static volatile int told;
        if (f && !__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
            hos_log("game: a call of %#llx was refused: %s", (unsigned long long)fn,
                    !c || !hos_self() ? "not on a guest thread" : "more than 8 arguments");
        return 0;
    }
    const int take = !hos_vcore_held();
    if (take) hos_vcore_back();
    const Ctx saved = *c;
    if (sp) c->x[31] = sp & ~0xfULL;
    for (int i = 0; i < nargs; i++) c->x[i] = args[i];
    c->x[30] = 0;
    f(c);
    if (ret) *ret = c->x[0];
    *c = saved;
    if (take) hos_vcore_away();
    return 1;
}
