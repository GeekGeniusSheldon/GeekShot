/* host/posix/win32_posix.c SetThreadPriority on a thread just made takes effect on Linux: asked before the thread wrote its
   kernel id, the lowering was dropped. One processor, so the new thread waits; it reads its own nice value. */
#define _GNU_SOURCE
#include <windows.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
static HANDLE go;
static volatile int seen;
static DWORD lowered(void *p) {
    (void)p;
    WaitForSingleObject(go, INFINITE);
    seen = getpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid));
    return 0;
}
int main(void) {
    if (getpriority(PRIO_PROCESS, 0) >= 10) return puts("SKIP: this process runs at nice 10 or more"), 0;
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(sched_getcpu(), &one);
    sched_setaffinity(0, sizeof one, &one);
    int lost = 0;
    for (int i = 0; i < 20; i++) {
        go = CreateEventA(NULL, TRUE, FALSE, NULL);
        HANDLE h = CreateThread(NULL, 0, lowered, NULL, 0, NULL);
        SetThreadPriority(h, THREAD_PRIORITY_LOWEST);
        SetEvent(go);
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h), CloseHandle(go);
        lost += seen != 10;
    }
    if (lost) fprintf(stderr, "FAIL: %d of 20 threads lowered right after CreateThread kept the normal priority\n", lost);
    return lost != 0;
}
