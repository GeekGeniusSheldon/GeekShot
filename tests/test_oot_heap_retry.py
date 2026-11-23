"""The OptimizeChangeBank thread's allocations are tried again when their heap is full (host/oot_heap_retry.c, the hook sites heap.*).

Issue 1697 (thread OptimizeChangeBanc writes guest 0x8 a few frames after loading a save) and TomShafford/Hookshot's crash at
backflip + attack: a model's CPU buffer (a heap's tryAlloc) or GPU memory (f_80522050) came back null from a full heap and the
game wrote through it. Builds host/oot_heap_retry.c, as it is, over a guest memory of its own with made-up sead heaps (name,
size, parent, a vtable with tryAlloc and getFreeSize) and a stand-in for the game's f_80522050, then checks:

- an allocation that succeeds is the game's alone: one call, nothing logged, nothing changed;
- a GPU allocation that fails is tried again in each parent with room, then in the game's default heap (no waits:
  it never sleeps); the request names its own heap again afterwards; nothing with room: it fails as before;
- the CPU buffer is tried in each parent with room, returned in x0, the other registers and the flags as they were;
- HOS_GPU_ALLOC_RETRY=0: the game's call alone, as shipped; HOS_GPU_ALLOC_TEST_FAIL=<n>: the first n refused by the named
  heap without calling it (nothing leaks), and the retry makes them;
- the four calls are replace sites (host/game/sites.toml, host/oot_sites.c's callbacks): built as the emit makes them and,
  side by side, as the text patch they replaced had them (OLD_*, on main), over stand-ins that log each call to the host and the
  game: the same calls with the same arguments and the same registers, for a refusal or not and a null or not (x30 aside where
  the patch made no call under HOS_GPU_ALLOC_TEST_FAIL: the hook's x30 is the return address, as a call leaves it).

python -I -B tests/test_oot_heap_retry.py [--cc gcc]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

# (env_on, the switches' rule, before the code cut out of the sources: gpu/vk/compat/longshot_env.h)
ENV_ON_H = str(Path(__file__).resolve().parents[1] / "gpu" / "vk" / "compat" / "longshot_env.h")
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import site, callback, gone, hooks, slot  # noqa: E402

# (the four calls as the lift writes them, and as the text patch had them on main)
GPU_CALL = "c->x[30] = %#xULL; f_80522050(c);"
OLD_GPU = "c->x[30] = %#xULL; hos_oot_gpu_alloc(c, f_80522050);   /* (nx2/oot_patches.py: host/oot_heap_retry.c) */"
CPU_CALL = "{ uint64_t _t = c->x[8]; c->x[30] = %#xULL; A64_ICALL(c, _t); }\n"
OLD_CPU = ("{ const uint64_t _hh = c->x[0], _hn = c->x[1], _ha = c->x[2];   /* (nx2/oot_patches.py: host/oot_heap_retry.c) */\n"
           "  if (hos_oot_heap_refuse()) c->x[0] = 0;\n"
           "  else { uint64_t _t = c->x[8]; c->x[30] = %#xULL; A64_ICALL(c, _t); }\n"
           "  if (!c->x[0]) hos_oot_heap_retry(c, _hh, _hn, _ha, %#xULL); }\n")
SITES = (("heap.cpuAlloc", 0x22c, CPU_CALL, OLD_CPU), ("heap.cpuAllocOther", 0x6c0, CPU_CALL, OLD_CPU),
         ("heap.gpuAlloc", 0x838, GPU_CALL, OLD_GPU), ("heap.gpuAllocOther", 0x9b4, GPU_CALL, OLD_GPU))
SIDE = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define A64_NOESC
typedef struct { uint64_t x[32]; uint8_t n, z, c, v; } Ctx;
typedef void (*A64Fn)(Ctx *);
static uint64_t log_[64];
static int logged, refuse, null_result;
static void note(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    if (logged < 60) log_[logged++] = a, log_[logged++] = b, log_[logged++] = c, log_[logged++] = d;
}
void f_80522050(Ctx *c) { note(1, c->x[1], c->x[30], 0); c->x[0] = !null_result; c->x[9] = 0xdead; }
static void try_alloc(Ctx *c) { note(2, c->x[0], c->x[1], c->x[30]); c->x[0] = null_result ? 0 : 0x80080000ull; c->x[3] = 0xdead; }
A64Fn a64_lookup(uint64_t a) { return a == 0x80522050ull ? f_80522050 : a == 0x80002000ull ? try_alloc : NULL; }
_Thread_local uint64_t hos_site_callee;   /* (host/game/sites.c's: a replaced bl's callee, which its hook stores) */
void a64_icall(Ctx *c, uint64_t a) { a64_lookup(a)(c); }
#define A64_ICALL(c, t) a64_icall(c, t)
void hos_oot_gpu_alloc(Ctx *c, A64Fn game) { note(3, c->x[1], c->x[30], 0); if (!refuse) game(c); else c->x[0] = 0; }
int hos_oot_heap_refuse(void) { note(4, 0, 0, 0); return refuse; }
void hos_oot_heap_retry(Ctx *c, uint64_t heap, uint64_t size, uint64_t align, uint64_t lr) {
    note(5, heap, size, align), note(6, lr, 0, 0);
    c->x[0] = 0x80090000ull;
}
@CALLBACKS@
@FUNCTIONS@
typedef void (*Fn)(Ctx *);
int main(void) {
    static const Fn hooked[] = {@HOOKED@}, patched[] = {@PATCHED@};
    int fails = 0;
    for (unsigned k = 0; k < sizeof hooked / sizeof hooked[0]; k++)
        for (refuse = 0; refuse < 2; refuse++)
            for (null_result = 0; null_result < 2; null_result++) {
                Ctx a, b;
                memset(&a, 0, sizeof a);
                for (int r = 0; r < 31; r++) a.x[r] = 0x9e3779b97f4a7c15ull * (r + 1);
                a.x[8] = 0x80002000ull, a.n = 1, a.v = 1;
                b = a;
                uint64_t la[64];
                int na;
                logged = 0, memset(log_, 0, sizeof log_);
                hooked[k](&a);
                memcpy(la, log_, sizeof la), na = logged;
                logged = 0, memset(log_, 0, sizeof log_);
                patched[k](&b);
                if (refuse && k < 2) b.x[30] = a.x[30];   /* (refused: the patch made no call, the hook's x30 is a call's) */
                if (na != logged || memcmp(la, log_, sizeof la) || memcmp(&a, &b, sizeof a)) {
                    printf("FAIL: call %u, refuse %d, null %d\n", k, refuse, null_result);
                    fails++;
                }
            }
    if (!fails) printf("same\n");
    return fails != 0;
}
"""

# (host/game/game.h for the stand-in Ctx: the fixture's game_call_more calls through a64_lookup as host/game/game.c does,
# x0.. the arguments, LR as given (else 0), the whole context put back)
GAME_H = r'''#pragma once
#include <stdint.h>
typedef struct { int set_x8; uint64_t x8; int set_lr; uint64_t lr; float *s0, *s1; } GameCallMore;
int game_has(uint64_t fn);
int game_call_more(Ctx *c, uint64_t fn, uint64_t sp, int nargs, const uint64_t *args, uint64_t *ret, const GameCallMore *more);
'''

HOS_H = r'''#pragma once
#include <stdint.h>
#include <string.h>
typedef struct { uint64_t x[32]; uint8_t n, z, c, v; } Ctx;
typedef void (*A64Fn)(Ctx *);
#define GUEST 0x80000000ull
extern unsigned char mem[0x100000];
static inline uint64_t recomp_load8(Ctx *c, uint64_t a) { (void)c; return mem[a - GUEST]; }
static inline uint64_t recomp_load64(Ctx *c, uint64_t a) { uint64_t v; (void)c; memcpy(&v, mem + (a - GUEST), 8); return v; }
static inline void recomp_store64(Ctx *c, uint64_t a, uint64_t v) { (void)c; memcpy(mem + (a - GUEST), &v, 8); }
A64Fn a64_lookup(uint64_t a);
void a64_icall(Ctx *c, uint64_t a);
void hos_log(const char *fmt, ...);
void hos_sleep_ns(int64_t ns);
'''

FIXTURE = r'''#include "hos.h"
#include "game/game.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
unsigned char mem[0x100000];
static int logs, sleeps, game_calls;
void hos_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); putchar('\n'); logs++; }
void hos_sleep_ns(int64_t ns) { (void)ns; sleeps++; }

/* heaps: at H(i), +0 the vtable, +0x20 its name, +0x30 its size, +0x38 its parent; the room left in room[i] */
#define VT 0x80001000ull
#define FN_TRY 0x80002000ull
#define FN_FREE 0x80002100ull
#define H(i) (0x80010000ull + 0x100ull * (i))
#define NAME(i) (0x80020000ull + 0x40ull * (i))
static uint64_t room[8], next_block = 0x80080000ull, free_after_calls[8];
static uint64_t heap_index(uint64_t h) { return (h - H(0)) / 0x100; }
/* (host/game/game.c's call over this context; in_call while the callee runs, and each method reached any other way, or
   with another LR than the failed call's, counted in outside) */
static int in_call, outside;
static uint64_t want_lr, free_lr;
int game_has(uint64_t fn) { return fn && a64_lookup(fn) != NULL; }
int game_call_more(Ctx *c, uint64_t fn, uint64_t sp, int nargs, const uint64_t *args, uint64_t *ret, const GameCallMore *more) {
    const A64Fn f = fn ? a64_lookup(fn) : NULL;
    if (!f || nargs < 0 || nargs > 8 || (nargs && !args)) return 0;
    const Ctx saved = *c;
    if (sp) c->x[31] = sp & ~0xfULL;
    for (int i = 0; i < nargs; i++) c->x[i] = args[i];
    if (more && more->set_x8) c->x[8] = more->x8;
    c->x[30] = more && more->set_lr ? more->lr : 0;
    in_call++, f(c), in_call--;
    if (ret) *ret = c->x[0];
    *c = saved;
    return 1;
}
static void try_alloc(Ctx *c) {   /* tryAlloc(heap, size, align): the block or 0 */
    if (!in_call || (want_lr && c->x[30] != want_lr)) outside++;
    const uint64_t i = heap_index(c->x[0]), size = c->x[1];
    c->x[1] = c->x[2] = c->x[3] = 0xdead;   /* (a callee's scratch registers) */
    c->n = c->z = c->c = c->v = 1;
    if (room[i] < size) { c->x[0] = 0; return; }
    room[i] -= size;
    c->x[0] = next_block, next_block += (size + 15) & ~15ull;
}
static void get_free(Ctx *c) {   /* (its LR: the context's own, as getFreeSize is asked; in free_lr) */
    if (!in_call) outside++;
    free_lr = c->x[30];
    c->x[0] = room[heap_index(c->x[0])]; c->x[5] = 0xdead;
}
A64Fn a64_lookup(uint64_t a) { return a == FN_TRY ? try_alloc : a == FN_FREE ? get_free : NULL; }
void a64_icall(Ctx *c, uint64_t a) { a64_lookup(a)(c); }
static void make_heap(int i, int parent, uint64_t free_room, const char *name) {
    recomp_store64(NULL, H(i), VT);
    strcpy((char *)mem + (NAME(i) - GUEST), name);
    recomp_store64(NULL, H(i) + 0x20, NAME(i));
    recomp_store64(NULL, H(i) + 0x30, 0x100000);
    recomp_store64(NULL, H(i) + 0x38, parent < 0 ? 0 : H(parent));
    room[i] = free_room;
}

/* the game's f_80522050: x1 the request (+0 count, +8 the heap, 0: the default, heap 3), x2 the size of one; x0 bit 0 */
static uint64_t default_heap = H(3);
static void game_gpu_alloc(Ctx *c) {
    game_calls++;
    uint64_t heap = recomp_load64(c, c->x[1] + 8);
    if (!heap) heap = default_heap;
    const uint64_t i = heap_index(heap), size = recomp_load64(c, c->x[1]) * c->x[2];
    if (free_after_calls[i] && game_calls >= (int)free_after_calls[i]) room[i] += size;   /* (a free landed) */
    c->x[0] = room[i] >= size ? (room[i] -= size, 1) : 0;
    c->x[9] = 0xdead;
}
void hos_oot_gpu_alloc(Ctx *c, void (*game)(Ctx *));
int hos_oot_heap_refuse(void);
void hos_oot_heap_retry(Ctx *c, uint64_t heap, uint64_t size, uint64_t align, uint64_t lr);

#define REQ 0x80030000ull
static void request(Ctx *c, uint64_t heap, uint64_t count) {
    memset(c, 0, sizeof *c);
    recomp_store64(c, REQ, count);
    recomp_store64(c, REQ + 8, heap);
    recomp_store64(c, REQ + 0x20, NAME(7));
    c->x[0] = 0x80040000ull, c->x[1] = REQ, c->x[2] = 0x100, c->x[30] = 0x80456f1cull;
    game_calls = logs = sleeps = 0;
}
static void reset(void) {
    memset(free_after_calls, 0, sizeof free_after_calls);
    make_heap(0, 1, 0, "OptimizeChangeBank");   /* (the named heap; its parent 1, whose parent is the root 2) */
    make_heap(1, 2, 0, "Model");
    make_heap(2, -1, 0, "Root");
    make_heap(3, -1, 0, "Default");
}
int main(int argc, char **argv) {
    Ctx c;
    recomp_store64(NULL, VT + 0x30, FN_TRY);
    recomp_store64(NULL, VT + 0x80, FN_FREE);
    strcpy((char *)mem + (NAME(7) - GUEST), "gsys::ModelResource(MatBlock)");
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp(mode, "off")) {   /* HOS_GPU_ALLOC_RETRY=0: the game's call alone */
        reset(), room[1] = 1 << 20;
        request(&c, H(0), 4);
        hos_oot_gpu_alloc(&c, game_gpu_alloc);
        CHECK(!(c.x[0] & 1) && game_calls == 1 && !logs);
        c.x[0] = 0;
        hos_oot_heap_retry(&c, H(0), 0x4198, 8, 0x80456910ull);
        CHECK(c.x[0] == 0 && room[1] == 1 << 20);
        CHECK(!hos_oot_heap_refuse());
        puts("PASS: HOS_GPU_ALLOC_RETRY=0: the game's own call alone");
        return 0;
    }
    if (!strcmp(mode, "off-refuse")) {   /* HOS_GPU_ALLOC_RETRY=0 HOS_GPU_ALLOC_TEST_FAIL=1: the full heap's failure, as shipped */
        reset(), room[0] = room[1] = 1 << 20;
        request(&c, H(0), 4);
        hos_oot_gpu_alloc(&c, game_gpu_alloc);
        CHECK(!(c.x[0] & 1) && game_calls == 0 && room[0] == 1 << 20 && room[1] == 1 << 20);
        CHECK(hos_oot_heap_refuse() && !hos_oot_heap_refuse());
        c.x[0] = 0;
        hos_oot_heap_retry(&c, H(0), 0x4198, 8, 0x80456910ull);
        CHECK(c.x[0] == 0 && room[1] == 1 << 20);
        puts("PASS: HOS_GPU_ALLOC_RETRY=0 with HOS_GPU_ALLOC_TEST_FAIL=1: the failure the game crashes on, not tried again");
        return 0;
    }
    if (!strcmp(mode, "refuse")) {   /* HOS_GPU_ALLOC_TEST_FAIL=2 */
        reset(), room[0] = room[1] = 1 << 20;
        for (int k = 0; k < 3; k++) {
            request(&c, H(0), 4);
            const uint64_t named = room[0], parent = room[1];
            hos_oot_gpu_alloc(&c, game_gpu_alloc);
            CHECK(c.x[0] & 1);
            if (k < 2) CHECK(room[0] == named && room[1] == parent - 0x400 && !sleeps);   /* (refused: made in the parent) */
            else CHECK(room[0] == named - 0x400 && game_calls == 1);                 /* (then the game's own again) */
        }
        CHECK(hos_oot_heap_refuse() && hos_oot_heap_refuse() && !hos_oot_heap_refuse());
        puts("PASS: HOS_GPU_ALLOC_TEST_FAIL=2: two refused by their heap without a call, made by the retry, then as shipped");
        return 0;
    }
    if (!strcmp(mode, "split")) {   /* HOS_GPU_ALLOC_TEST_FAIL=0,1: the model buffer alone */
        reset(), room[0] = 1 << 20;
        request(&c, H(0), 4);
        hos_oot_gpu_alloc(&c, game_gpu_alloc);
        CHECK((c.x[0] & 1) && game_calls == 1 && !logs);
        CHECK(hos_oot_heap_refuse() && !hos_oot_heap_refuse());
        puts("PASS: HOS_GPU_ALLOC_TEST_FAIL=0,1: the GPU memory as shipped, one model buffer refused");
        return 0;
    }

    /* made at once: the game's alone */
    reset(), room[0] = 1 << 20;
    request(&c, H(0), 4);
    hos_oot_gpu_alloc(&c, game_gpu_alloc);
    CHECK((c.x[0] & 1) && game_calls == 1 && !logs && !sleeps && recomp_load64(&c, REQ + 8) == H(0));

    /* full, its parent with room: made there at once, no sleep */
    reset(), room[1] = 1 << 20;
    request(&c, H(0), 4);
    hos_oot_gpu_alloc(&c, game_gpu_alloc);
    CHECK((c.x[0] & 1) && game_calls == 2 && !sleeps && room[1] == (1 << 20) - 0x400 && recomp_load64(&c, REQ + 8) == H(0));

    /* full, its parent too, the root has room: made there; the request names its heap again */
    reset(), room[2] = 1 << 20;
    request(&c, H(0), 4);
    hos_oot_gpu_alloc(&c, game_gpu_alloc);
    CHECK((c.x[0] & 1) && room[2] == (1 << 20) - 0x400 && recomp_load64(&c, REQ + 8) == H(0));
    CHECK(c.x[30] == 0x80456f1cull);

    /* no parent with room: the game's default heap */
    reset(), room[3] = 1 << 20;
    request(&c, H(0), 4);
    hos_oot_gpu_alloc(&c, game_gpu_alloc);
    CHECK((c.x[0] & 1) && room[3] == (1 << 20) - 0x400 && recomp_load64(&c, REQ + 8) == H(0));

    /* nothing has room: it fails, as before, and says so */
    reset();
    request(&c, H(0), 4);
    hos_oot_gpu_alloc(&c, game_gpu_alloc);
    CHECK(!(c.x[0] & 1) && logs >= 3 && recomp_load64(&c, REQ + 8) == H(0));
    CHECK(!sleeps);
    puts("PASS: GPU memory from a full heap: in a parent with room, in the default heap, or not at all; never a sleep");

    /* the CPU buffer: in the nearest parent with room; x0 the block, everything else as it was */
    reset(), room[2] = 1 << 20;
    memset(&c, 0, sizeof c);
    for (int r = 1; r < 31; r++) c.x[r] = 0x1000 + r;
    c.n = 1, c.z = 0, c.c = 1, c.v = 0;
    Ctx before = c;
    want_lr = 0x80456910ull;   /* (tryAlloc asked again with the failed call's return address) */
    hos_oot_heap_retry(&c, H(0), 0x4198, 8, 0x80456910ull);
    CHECK(c.x[0] >= 0x80080000ull && room[2] == (1 << 20) - 0x4198);
    CHECK(free_lr == before.x[30]);   /* (getFreeSize with the context's own LR) */
    for (int r = 1; r < 31; r++) CHECK(c.x[r] == before.x[r]);
    CHECK(c.n == 1 && c.z == 0 && c.c == 1 && c.v == 0);
    reset(), room[1] = 0x4198 + 0x1000;   /* (a parent without the margin is passed over) */
    c = before;
    hos_oot_heap_retry(&c, H(0), 0x4198, 8, 0x80456910ull);
    CHECK(c.x[0] == 0 && room[1] == 0x4198 + 0x1000);
    reset(), room[1] = 1 << 20;
    c = before;
    hos_oot_heap_retry(&c, H(0), 0x4198, 8, 0x80456910ull);
    CHECK(c.x[0] && room[1] == (1 << 20) - 0x4198);
    reset(), room[1] = 1 << 20;   /* (the second site, the +168 buffer, the same way) */
    c = before;
    want_lr = 0x80456da4ull;
    hos_oot_heap_retry(&c, H(0), 0x800, 8, 0x80456da4ull);
    CHECK(c.x[0] && room[1] == (1 << 20) - 0x800);
    CHECK(!hos_oot_heap_refuse());
    CHECK(!outside);   /* (every heap method called through game_call_more, with the failed call's LR where it is told) */
    puts("PASS: the model buffer from a full heap: made in its nearest parent with room, x0 alone changed");
    return 0;
}
'''

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()

    gone("804566e0", "80522050", "hos_oot_gpu_alloc", "hos_oot_heap_")
    sites = [site(name, "f_804566e0", "replace", offset) for name, offset, _, _ in SITES]
    functions, hooked_names, patched_names = [], [], []
    for x, (name, offset, call, old) in zip(sites, SITES):
        lr = 0x804566e0 + offset + 4
        lifted = call % lr
        hook = hooks.call_replaced(hooks.line(x), 0x804566e0 + offset, 0x80522050 if call == GPU_CALL else None) + "\n" + lifted.rstrip("\n") + "\n" + hooks.REPLACE_END
        ident = x.ident
        functions.append("static void new_%s(Ctx *c) {\n%s\n}\nstatic void old_%s(Ctx *c) {\n%s\n}\n"
                         % (ident, hook, ident, old % ((lr,) if call == GPU_CALL else (lr, lr))))
        hooked_names.append("new_" + ident)
        patched_names.append("old_" + ident)
    side = (SIDE.replace("@CALLBACKS@", callback("int hos_site_gpu_alloc(") + "\n" + callback("int hos_site_heap_alloc(") + "\n"
                         + "".join(slot(x) for x in sites))
            .replace("@FUNCTIONS@", "".join(functions)).replace("@HOOKED@", ", ".join(hooked_names))
            .replace("@PATCHED@", ", ".join(patched_names)))
    cc = shutil.which(a.cc) or shutil.which("gcc") or shutil.which("clang")
    if cc:
        with tempfile.TemporaryDirectory(prefix="heap-retry-sites-") as tmp:
            c, exe = Path(tmp) / "side.c", Path(tmp) / "side.exe"
            c.write_text(side, encoding="utf-8")
            subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("FAIL: the sites and the text patch differ:\n" + r.stdout + r.stderr)
        print("PASS: the four calls through their sites, as through the text patch: the same calls, arguments and registers")

    cc = shutil.which(a.cc) or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("SKIP: no C compiler")
        return
    with tempfile.TemporaryDirectory(prefix="heap-retry-") as tmp:
        tmp = Path(tmp)
        (tmp / "hos.h").write_text(HOS_H, encoding="utf-8")
        (tmp / "game").mkdir()
        (tmp / "game" / "game.h").write_text(GAME_H, encoding="utf-8")
        (tmp / "fixture.c").write_text(FIXTURE, encoding="utf-8")
        (tmp / "oot_heap_retry.c").write_text((ROOT / "host" / "oot_heap_retry.c").read_text(encoding="utf-8"),
                                              encoding="utf-8")
        exe = tmp / ("fixture.exe" if os.name == "nt" else "fixture")
        subprocess.run([cc, "-std=gnu11", "-O1", "-include", ENV_ON_H, "-Wall", "-Wextra", "-Werror", "-I", str(tmp), str(tmp / "fixture.c"),
                        str(tmp / "oot_heap_retry.c"), "-o", str(exe)], check=True)
        env = {k: v for k, v in os.environ.items() if not k.startswith("HOS_GPU_ALLOC")}
        for mode, extra in (("", {}), ("off", {"HOS_GPU_ALLOC_RETRY": "0"}), ("refuse", {"HOS_GPU_ALLOC_TEST_FAIL": "2"}),
                            ("off-refuse", {"HOS_GPU_ALLOC_RETRY": "0", "HOS_GPU_ALLOC_TEST_FAIL": "1"}),
                            ("split", {"HOS_GPU_ALLOC_TEST_FAIL": "0,1"})):
            r = subprocess.run([str(exe), mode], env=dict(env, **extra), capture_output=True, text=True)
            print("\n".join(line for line in r.stdout.splitlines() if line.startswith("PASS")))
            if r.returncode:
                raise SystemExit("FAIL (%s):\n%s%s" % (mode or "retry", r.stdout, r.stderr))


if __name__ == "__main__":
    main()
