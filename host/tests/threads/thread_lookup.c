/* hos_thread_of answers a reused ThreadType with the record created last on it: hos_thread_destroy fills a hole with the
   last entry, so a registry position is not an age. Over the real track, destroy and thread_arg. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
typedef struct { int unused; } Ctx;
typedef struct HosThread { uint64_t guest_tt, id; void *handle, *wake; Ctx ctx; } HosThread;
typedef struct { int unused; } SRWLOCK;
static SRWLOCK threads_lock;
static HosThread *threads[1024];
static int nthreads;
static _Thread_local HosThread *cur;
static uint64_t next_id = 0x50;
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void CloseHandle(void *h) { (void)h; }
static void hos_fatal(Ctx *c, const char *fmt, ...) { (void)c, (void)fmt; }
static uintptr_t forgotten;
static void hos_setjmp_forget(const Ctx *c) { forgotten = (uintptr_t)c; }
#include "cut/thread_lookup.inc"
#include "cut/thread_arg.inc"
static HosThread *create(uint64_t tt) {
    HosThread *t = calloc(1, sizeof *t);
    t->guest_tt = tt, t->id = ++next_id;
    track(t);
    return t;
}
static int index_of(const HosThread *t) {
    for (int i = 0; i < nthreads; i++) if (threads[i] == t) return i;
    return -1;
}
static void reset(void) {
    for (int i = 0; i < nthreads; i++) free(threads[i]);
    nthreads = 0, cur = NULL;
}
int main(void) {
    HosThread *old = create(0x1000), *new = create(0x1000);   /* (append order: the first match is the old one) */
    CHECK(hos_thread_of(0x1000) == new && old);
    reset();
    HosThread *a = create(0x1000), *b = create(0x2000);
    CHECK(hos_thread_of(0x1000) == a && hos_thread_of(0x2000) == b && hos_thread_of(0x3000) == NULL);
    reset();   /* (a destroy: [B][old][new] -> [new][old], the last match now the old one) */
    HosThread *c = create(0x2000), *old2 = create(0x1000), *new2 = create(0x1000);
    hos_thread_destroy(c);
    CHECK(nthreads == 2 && index_of(new2) == 0 && index_of(old2) == 1);
    CHECK(hos_thread_of(0x1000) == new2);
    reset();
    HosThread *gone = create(0x3000);
    const uintptr_t gone_ctx = (uintptr_t)&gone->ctx;
    hos_thread_destroy(gone);
    CHECK(hos_thread_of(0x3000) == NULL && forgotten == gone_ctx);   /* (its setjmp slots let go) */
    reset();
    HosThread *old3 = create(0x1000), *new3 = create(0x1000);
    hos_thread_destroy(new3);
    CHECK(hos_thread_of(0x1000) == old3);
    reset();   /* (the calling thread's own ThreadType wins over a newer record) */
    HosThread *old4 = create(0x1000), *new4 = create(0x1000), *third = create(0x2000);
    cur = old4;
    CHECK(thread_arg(NULL, 0x1000) == old4);
    cur = third;
    CHECK(thread_arg(NULL, 0x1000) == new4);
    cur = NULL;
    CHECK(thread_arg(NULL, 0x1000) == new4);
    return LS_DONE();
}
