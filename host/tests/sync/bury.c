/* bury_locked (host/nn_os_sync.c) over a fake clock: an object dead 30 s with a condition variable waiter still in is
   not made a spare (its lock remade under the waiter); it is looked at again, and spared once the waiter is out. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "longshot_env.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { int x; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
typedef struct HosThread HosThread;
#include "cut/cvh_struct.inc"
#include "cut/cvh_graves.inc"
static Obj *spares;
static int64_t now_ns = 1000000000;
static int64_t hos_now_ns(void) { return now_ns; }
#include "cut/cvh_bury.inc"
static int spare(Obj *o) { for (Obj *s = spares; s; s = s->spare) if (s == o) return 1; return 0; }
int main(void) {
    static Obj a, b, c, d;
    a.cv_waiting = 1;   /* (a waiter still in: a misuse) */
    bury_locked(&a);
    now_ns += 31000000000ll;
    bury_locked(&b);    /* (a's 30 s are over) */
    CHECK(!spare(&a));
    now_ns += 31000000000ll;
    bury_locked(&c);    /* (b's are over; a, looked at again, still has its waiter) */
    CHECK(spare(&b) && !spare(&a));
    a.cv_waiting = 0;   /* (the waiter out) */
    now_ns += 31000000000ll;
    bury_locked(&d);
    CHECK(spare(&a) && spare(&c));
    puts("ok");
    return 0;
}
