/* hos_thread_destroy over counted handles: out of the registry before anything is released, its thread handle then its
   wake event closed once each before the record is freed (no wake leak over 10000 lifecycles), null handles skipped. */
#include <stdio.h>
#include <stdlib.h>
#include "c_check.h"
typedef struct { int closed, kind; } HostHandle;
typedef HostHandle *HANDLE;
typedef struct { HANDLE handle, wake; int ctx; } HosThread;
static void hos_setjmp_forget(const void *c) { (void)c; }
static HosThread *threads[1024], *destroying;
static int nthreads, threads_lock, lock_held, frees, thread_closes, wake_closes;
static void AcquireSRWLockExclusive(int *lock) { CHECK(lock == &threads_lock && !lock_held); lock_held = 1; }
static void ReleaseSRWLockExclusive(int *lock) { CHECK(lock == &threads_lock && lock_held); lock_held = 0; }
static void check_unregistered(void) {
    CHECK(!lock_held);
    for (int i = 0; i < nthreads; i++) CHECK(threads[i] != destroying);
}
static int CloseHandle(HANDLE h) {
    CHECK(h && !h->closed && (h == destroying->handle || h == destroying->wake));
    check_unregistered();
    if (h->kind == 1) thread_closes++;
    else {
        CHECK(!destroying->handle || destroying->handle->closed);
        wake_closes++;
    }
    h->closed = 1;
    return 1;
}
static void checked_free(void *memory) {
    CHECK(memory == destroying);
    check_unregistered();
    CHECK(!destroying->handle || destroying->handle->closed);
    CHECK(!destroying->wake || destroying->wake->closed);
    frees++;
    free(memory);
}
#define free checked_free
#include "cut/thread_destroy.inc"
#undef free
static void cycle(int handles, int registered) {
    HostHandle thread = {0, 1}, wake = {0, 2};
    HosThread before = {0}, after = {0};
    destroying = calloc(1, sizeof *destroying);
    if (handles & 1) destroying->handle = &thread;
    if (handles & 2) destroying->wake = &wake;
    threads[0] = &before;
    if (registered) threads[1] = destroying, threads[2] = &after, nthreads = 3;
    else threads[1] = &after, nthreads = 2;
    hos_thread_destroy(destroying);
    CHECK(nthreads == 2 && threads[0] == &before && threads[1] == &after);
    destroying = NULL;
}
int main(void) {
    for (int i = 0; i < 10000; i++) cycle(3, 1);
    CHECK(frees == 10000 && thread_closes == 10000 && wake_closes == 10000);
    frees = thread_closes = wake_closes = 0;
    for (int registered = 0; registered < 2; registered++)
        for (int handles = 0; handles < 4; handles++) cycle(handles, registered);
    CHECK(frees == 8 && thread_closes == 4 && wake_closes == 4);
    return LS_DONE();
}
