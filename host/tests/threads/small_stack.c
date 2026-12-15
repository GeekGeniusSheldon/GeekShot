/* CreateThread with a small explicit stack (host/posix/win32_posix.c) grows past glibc's static TLS block: the shipped
   host's PT_TLS is 61,936 bytes, so HOS_AB's 64 KiB thread could not start ("the A/B's thread did not start"). The real
   stack_round .. CreateThread over a block that size; what a thread got is read back inside it. */
#include <windows.h>
#include <link.h>
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static __thread char tls_block[61936];
static void *volatile tls_keep;   /* (escaped, so the TLS segment stays) */
static __thread DWORD last_error;
static DWORD error_of(int e) { return (DWORD)e; }
typedef struct HThread { pthread_t th; pid_t tid; pthread_mutex_t mu; pthread_cond_t cv; LPTHREAD_START_ROUTINE fn; void *arg; int refs; } HThread;
static HThread *thread_new(void) { return (HThread *)calloc(1, sizeof(HThread)); }
static void *thread_entry(void *p) {
    HThread *t = (HThread *)p;
    t->tid = 1;
    t->fn(t->arg);
    return NULL;
}
#include "cut/small_stack_create.inc"

static _Atomic int ran;
static _Atomic size_t got;
static DWORD WINAPI body(void *arg) {
    memset(tls_block, (int)(intptr_t)arg, sizeof tls_block);
    tls_keep = tls_block;
    pthread_attr_t a;
    size_t n = 0;
    if (!pthread_getattr_np(pthread_self(), &a)) pthread_attr_getstacksize(&a, &n), pthread_attr_destroy(&a);
    atomic_store(&got, n);
    atomic_store(&ran, 1);
    return 0;
}
static size_t started(SIZE_T ask) {   /* (the stack the thread got) */
    assert(CreateThread(NULL, ask, body, NULL, 0, NULL));
    const struct timespec pause = {0, 1000 * 1000};
    for (int i = 0; i < 5000 && !atomic_load(&ran); i++) nanosleep(&pause, NULL);
    assert(atomic_load(&ran));
    atomic_store(&ran, 0);
    return atomic_load(&got);
}

int main(void) {
    assert(static_tls_size() >= sizeof tls_block);
    /* (the floor asserted directly: the retry below would hide a missing one) */
    const SIZE_T floor = sizeof tls_block + (64u << 10);
    assert(stack_want(64u << 10) >= floor && stack_want(128u << 10) >= floor && stack_want(64u << 10) % 0x10000 == 0);
    assert(stack_want(1u << 20) == (1u << 20) && stack_want(64u << 20) == (64u << 20) && stack_want(0) == (8u << 20));
    assert(stack_want((SIZE_T)-4096) == 0);
    assert(started(64u << 10) >= sizeof tls_block + (32u << 10));    /* (HOS_AB's size: grown) */
    assert(started(128u << 10) >= sizeof tls_block + (32u << 10));   /* (above the block, under the floor: grown) */
    assert(started(0) == (8u << 20) && started(64u << 20) == (64u << 20) && started(1u << 20) == (1u << 20));
    assert(CreateThread(NULL, (SIZE_T)-4096, body, NULL, 0, NULL) == NULL && !atomic_load(&ran));   /* (refused) */
    puts("ok");
    return 0;
}
