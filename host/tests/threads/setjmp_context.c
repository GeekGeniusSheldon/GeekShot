/* host/hos_setjmp.c: lifted code's setjmp slots are a guest context's, found from it on any host thread (a fiber resumed
   elsewhere pops there); a push past the depth is refused into the process's one buffer, moving no live slot.
   argv[1]: threads, deep or refused. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test, message) do { if (!(test)) { fprintf(stderr, "%s\n", message); exit(1); } } while (0)
typedef struct { uint64_t x[32]; } Ctx;
typedef pthread_rwlock_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_RWLOCK_INITIALIZER
static __attribute__((unused)) void AcquireSRWLockShared(SRWLOCK *l) { pthread_rwlock_rdlock(l); }
static __attribute__((unused)) void ReleaseSRWLockShared(SRWLOCK *l) { pthread_rwlock_unlock(l); }
static __attribute__((unused)) void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_wrlock(l); }
static __attribute__((unused)) void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_unlock(l); }
static int logs;
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }

#include "cut/threads_setjmp.inc"

static Ctx fiber;
static void **pushed;
static void *push_on_a(void *arg) {
    (void)arg;
    pushed = recomp_sj_push(&fiber, 0x81681690, 0, 0, 0);
    return NULL;
}
static void *pop_on_b(void *arg) {
    (void)arg;
    CHECK(hos_setjmp_depth(&fiber) == 1, "the slot pushed on thread A is not the context's on thread B");
    recomp_sj_pop(pushed);
    CHECK(hos_setjmp_depth(&fiber) == 0, "the pop on thread B left the context's slot");
    return NULL;
}

typedef struct { Ctx c; void **over; } Deep;
static Deep deep_a, deep_b;
static void *refuse(void *arg) {
    Deep *d = (Deep *)arg;
    for (int i = 0; i <= DEPTH; i++) d->over = recomp_sj_push(&d->c, 0x1000 + (uint64_t)i, 0, 0, 0);
    return NULL;
}

static SjSlot *slot_of(void **buf) { return (SjSlot *)((char *)buf - offsetof(SjSlot, buf)); }

int main(int argc, char **argv) {
    CHECK(argc == 2, "usage: check <case>");
    if (!strcmp(argv[1], "threads")) {
        pthread_t a, b;
        CHECK(!pthread_create(&a, NULL, push_on_a, NULL) && !pthread_join(a, NULL), "thread A");
        CHECK(!pthread_create(&b, NULL, pop_on_b, NULL) && !pthread_join(b, NULL), "thread B");
        Ctx other;
        recomp_sj_push(&other, 1, 2, 3, 4);
        CHECK(hos_setjmp_depth(&other) == 1 && hos_setjmp_depth(&fiber) == 0, "two contexts share their slots");
        hos_setjmp_forget(&other);
        CHECK(hos_setjmp_depth(&other) == 0, "a forgotten context kept its slots");
        return 0;
    }
    if (!strcmp(argv[1], "deep")) {
        static Ctx c;
        void **bufs[DEPTH];
        for (int i = 0; i < DEPTH; i++) bufs[i] = recomp_sj_push(&c, 0x1000 + (uint64_t)i, 0, 0, 0);
        void **over = recomp_sj_push(&c, 0x9000, 0, 0, 0);
        void **again = recomp_sj_push(&c, 0x9004, 0, 0, 0);
        CHECK(hos_setjmp_depth(&c) == DEPTH, "a push past the depth was taken");
        for (int i = 0; i < DEPTH; i++)
            CHECK(slot_of(bufs[i])->rets[0] == 0x1000 + (uint64_t)i, "a push past the depth moved a live slot");
        CHECK(slot_of(over)->rets[0] != 0x9000 && slot_of(again)->rets[0] != 0x9004,
              "a refused push's slot matches its return address");
        CHECK(logs == 1, "a refused push is not logged once");
        recomp_sj_pop(again);
        recomp_sj_pop(over);
        CHECK(hos_setjmp_depth(&c) == DEPTH, "a refused push's pop dropped slots");
        recomp_sj_pop(bufs[DEPTH - 1]);
        CHECK(hos_setjmp_depth(&c) == DEPTH - 1, "the newest slot's pop");
        return 0;
    }
    if (!strcmp(argv[1], "refused")) {   /* (two threads refused at once, both ended; their pushes popped on this thread) */
        pthread_t a, b;
        CHECK(!pthread_create(&a, NULL, refuse, &deep_a) && !pthread_create(&b, NULL, refuse, &deep_b) &&
              !pthread_join(a, NULL) && !pthread_join(b, NULL), "the refusing threads");
        /* (the threads have ended: a buffer of their own would be freed memory now, and its pop a use after free) */
        CHECK(deep_a.over && deep_a.over == deep_b.over, "a refused push's buffer is not the process's one");
        CHECK(recomp_sj_target(deep_a.over) == 0, "a refused push's buffer has a target");
        recomp_sj_pop(deep_a.over);   /* (a fiber's refused push, popped where it was resumed) */
        recomp_sj_pop(deep_b.over);
        CHECK(hos_setjmp_depth(&deep_a.c) == DEPTH && hos_setjmp_depth(&deep_b.c) == DEPTH,
              "a refused push's pop on another thread dropped slots");
        return 0;
    }
    return 2;
}
