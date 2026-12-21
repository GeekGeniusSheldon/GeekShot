/* A thread stack at Windows' commit limit (#1772), around mkw_glue.c's commit waits and the handlers hos_commit_init
   registers from them: the process fills a Job object's commit limit and a thread grows a reserved 64 MB stack.
   stack_commit.cpp runs each case in its own process. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUEST_SPACE (1ull << 30)
static uint8_t *A64_MEM;
#define HOS_GUEST_SPACE GUEST_SPACE
#define GP(a) ((void *)(A64_MEM + (a)))
/* (the real hos_vlog's 4.3 KB of stack, and no heap: at the limit) */
static void hos_log(const char *fmt, ...) {
    char buf[1024], line[3300];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    if (n < 0) return;
    n = snprintf(line, sizeof line, "[hos test] %s\n", buf);
    if (n < 0) return;
    if (n > (int)sizeof line - 1) n = (int)sizeof line - 1;
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, (DWORD)n, &w, NULL);
}
static void hos_fatal(void *c, const char *fmt, ...) {
    (void)c, (void)fmt;
    hos_log("FATAL (stand-in)");
    ExitProcess(3);
}
static int env_on(const char *name) { return !strcmp(name, "HOS_HEADLESS"); }   /* (no notice window in a test) */
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)a, (void)n; return NULL; }
void hos_alloc_gave_up(size_t n, const char *what);

#include "cut/stack_commit.inc"

static void register_handlers(void) {
#include "cut/stack_commit_handlers.inc"
}

/* ---- the case ---- */
static void *ballast[8];
static HANDLE go, ready;

/* (16 KB frames: each probed a page at a time below a stack pointer that is still well above, as large frames are) */
static int deep(int n) {
    volatile char buf[16384];
    buf[0] = (char)n;
    if (n == 0) return buf[0];
    return deep(n - 1) + buf[0];
}
/* (512-byte frames: the stack pointer itself is in the page Windows committed when the next one is refused, so the handler
   has under 4 KB to run on, as in the game's ucrtbase.dll frames of #1772 and #1919) */
static int shallow(int n) {
    volatile char buf[480];
    buf[0] = (char)n;
    if (n == 0) return buf[0];
    return shallow(n - 1) + buf[0];
}
static DWORD WINAPI grower(LPVOID depth) {
    if (SignalObjectAndWait(ready, go, INFINITE, FALSE) != WAIT_OBJECT_0) return 1;
    return (DWORD)deep((int)(intptr_t)depth) == 0xFFFFFFFF;
}
static DWORD WINAPI grower_small(LPVOID depth) {
    if (SignalObjectAndWait(ready, go, INFINITE, FALSE) != WAIT_OBJECT_0) return 1;
    return (DWORD)shallow((int)(intptr_t)depth) == 0xFFFFFFFF;
}
static DWORD WINAPI giver(LPVOID unused) {
    (void)unused;
    if (SignalObjectAndWait(ready, go, INFINITE, FALSE) != WAIT_OBJECT_0) return 1;
    Sleep(300);
    for (int i = 0; i < 8; i++) VirtualFree(ballast[i], 0, MEM_RELEASE);
    return 0;
}

static int setup_error(const char *what, int code) {
    hos_log("%s failed (error %lu)", what, GetLastError());
    return code;
}

static int worker_ready(const char *name) {
    const DWORD wait = WaitForSingleObject(ready, 10000);
    if (wait == WAIT_OBJECT_0) return 1;
    hos_log("FAIL: waiting for %s to start (wait %lu, error %lu)", name, wait, wait == WAIT_FAILED ? GetLastError() : 0UL);
    return 0;
}

int stack_commit_case(int argc, char **argv) {
    const char *c = argc > 1 ? argv[1] : "";
    register_handlers();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    go = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!go) return setup_error("creating the go event", 1);
    ready = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!ready) return setup_error("creating the ready event", 1);
    if (!strcmp(c, "ran-out")) {
        HANDLE t = CreateThread(NULL, 1 << 20, grower, (LPVOID)(intptr_t)100000, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!t) return setup_error("creating the 1 MB grower", 1);
        SetEvent(go);
        const DWORD waited = WaitForSingleObject(t, 20000);
        DWORD code = 0;
        GetExitCodeThread(t, &code);
        hos_log("FAIL: a 1 MB stack 1.6 GB deep came back (wait %lu, thread exit %#lx, error %lu)", waited, code, GetLastError());
        return 1;
    }
    if (strcmp(c, "recovers") && strcmp(c, "never")) return 2;
    /* CreateThread can return before the worker starts. Make sure both workers can reach their wait
       before filling the job, or even the thread that gives commit back can get stuck starting. */
    const int small = argc > 2 && !strcmp(argv[2], "small");
    HANDLE t = small ? CreateThread(NULL, 64 << 20, grower_small, (LPVOID)(intptr_t)12800, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL)
                     : CreateThread(NULL, 64 << 20, grower, (LPVOID)(intptr_t)400, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);   /* (6.4 MB) */
    if (!t) return setup_error("creating the grower", 4);   /* (the same setup skip as before) */
    if (!worker_ready("grower")) return 1;
    /* (the giver's 256 KB of stack committed now, not as it grows: at the limit it would need commit itself to give any back) */
    HANDLE g = NULL;
    if (!strcmp(c, "recovers")) {
        g = CreateThread(NULL, 256 << 10, giver, NULL, 0, NULL);
        if (!g) return setup_error("creating the giver", 1);
        if (!worker_ready("giver")) return 1;
    }
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {0};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    li.ProcessMemoryLimit = 256 << 20;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) ||
        !AssignProcessToJobObject(job, GetCurrentProcess())) {
        hos_log("SKIP: no Job object with a commit limit here (error %lu)", GetLastError());
        return 4;
    }
    for (int i = 0; i < 8; i++) ballast[i] = VirtualAlloc(NULL, 1 << 20, MEM_COMMIT, PAGE_READWRITE);
    for (SIZE_T step = 1 << 20; step >= 4096; step >>= 4)
        while (VirtualAlloc(NULL, step, MEM_COMMIT, PAGE_READWRITE)) {}
    if (!ballast[7] || GetLastError() != ERROR_COMMITMENT_LIMIT) {
        hos_log("FAIL: the commit limit was not reached (error %lu)", GetLastError());
        return 1;
    }
    SetEvent(go);
    WaitForSingleObject(t, INFINITE);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    if (g) WaitForSingleObject(g, INFINITE);
    hos_log("the thread grew its stack 6.4 MB deep at the commit limit and returned %lu", code);
    return (int)code;
}
