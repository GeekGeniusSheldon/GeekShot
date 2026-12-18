/* game_call.c's hos.h for game_call.c: a context with the runtime's poll, the guest thread and the virtual cores. */
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct GuestContext {   /* (builder/rt/a64.h's, with its poll; tail: whatever follows it) */
    uint64_t x[32];
    uint64_t pc;
    uint8_t n, z, c, v;
    int halted;
    uint64_t vreg[32][2];
    uint64_t tpidr_el0, tpidrro_el0;
    void *thread;
    uint32_t poll;
    int tail;
} GuestContext;
typedef GuestContext Ctx;
typedef void (*A64Fn)(Ctx *c);
#include "cut/gc_own.inc"   /* (HosOwn, hos_own, hos_own_back) */
A64Fn hos_game_lookup(uint64_t fn);   /* (host/game_module.c: the game module's lookup) */
void *hos_self(void);
Ctx *hos_ctx(void);
int hos_vcore_held(void);
void hos_vcore_back(void);
int hos_vcore_away(void);
int hos_vcore_kicked(void);
void hos_log(const char *fmt, ...);
