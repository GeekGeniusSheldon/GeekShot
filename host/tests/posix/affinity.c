/* SetThreadAffinityMask (host/posix/win32_posix.c, linked whole) over a counting pthread_setaffinity_np: a set to the mask the
   thread has is skipped only when it is the mask this asked the kernel for last. A first ask for the mask the thread already
   has still reaches the kernel, which keeps the mask asked for: a cpuset that narrowed the thread and grows again gives it back */
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include "windows.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static int sets;
int pthread_setaffinity_np(pthread_t th, size_t size, const cpu_set_t *set) {
    static int (*real)(pthread_t, size_t, const cpu_set_t *);
    if (!real) real = (int (*)(pthread_t, size_t, const cpu_set_t *))dlsym(RTLD_NEXT, "pthread_setaffinity_np");
    sets++;
    return real(th, size, set);
}
int main(void) {
    CHECK(GetCurrentThreadId() != 0);   /* (the main thread registered, given the process's affinity: not counted) */
    sets = 0;
    cpu_set_t now;
    CPU_ZERO(&now);
    CHECK(pthread_getaffinity_np(pthread_self(), sizeof now, &now) == 0);
    DWORD_PTR has = 0;
    for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &now)) has |= (DWORD_PTR)1 << i;
    if (!has) {   /* (the shim's masks name processors 0 to 63) */
        puts("skipped: no processor below 64");
        return 0;
    }
    HANDLE me = GetCurrentThread();
    CHECK(SetThreadAffinityMask(me, has) == has && sets == 1);   /* (the mask it has, asked for the first time: the kernel told) */
    CHECK(SetThreadAffinityMask(me, has) == has && sets == 1);   /* (asked again: skipped) */
    const DWORD_PTR one = has & (~has + 1);
    if (one != has) {
        CHECK(SetThreadAffinityMask(me, one) == has && sets == 2);
        CHECK(SetThreadAffinityMask(me, has) == one && sets == 3);
        CHECK(SetThreadAffinityMask(me, has) == has && sets == 3);
    }
    puts("ok");
    return 0;
}
