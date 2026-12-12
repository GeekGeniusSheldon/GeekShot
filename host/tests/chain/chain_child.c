/* hos_chain.c from its recorder on (cut), over stubs for the HLE calls and Win32, on one thread: Sleep() is the hook that
   opens the window (<file>.go), records `fill` notes and reads back the file the recorder wrote; calloc, getenv, fwrite,
   ferror and free are counted or made to fail. chain_records.cpp runs it, each case in a process of its own. */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef long LONG;
typedef long long LONG64;
typedef unsigned long DWORD;
typedef void *HANDLE;
#define WINAPI
typedef struct { uint64_t x[31]; } Ctx;
typedef struct HosThread { int id; } HosThread;
static HosThread the_thread;
static HosThread *hos_self(void) { return &the_thread; }
static const char *hos_thread_name(HosThread *t) { (void)t; return "Main Thread"; }
static Ctx *hos_ctx(void) { return NULL; }
static int64_t clock_ns;
static int64_t hos_now_ns(void) { return ++clock_ns; }
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("LOG: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static unsigned long long calloc_max = ~0ull;   /* (records: a request for more fails) */
static void *test_calloc(size_t n, size_t size) {
    printf("CALLOC: %llu\n", (unsigned long long)n);
    return n > calloc_max ? NULL : calloc(n, size);
}
static char *test_getenv(const char *name) {
    printf("GETENV: %s\n", name);
    return getenv(name);
}
static long long fwrite_max = -1;   /* (records: a write of more puts only this many, as on a full disk) */
static size_t test_fwrite(const void *p, size_t size, size_t n, FILE *f) {
    if (fwrite_max >= 0 && n > (size_t)fwrite_max) n = (size_t)fwrite_max;
    return fwrite(p, size, n, f);
}
static int ferror_set;   /* (the chain file's error flag reads as set, as after a failed flush; no other stream's) */
static FILE *chain_stream;   /* (the stream the writer opened for writing) */
static FILE *test_fopen(const char *name, const char *how) {
    FILE *f = fopen(name, how);
    if (strchr(how, 'w')) chain_stream = f;
    return f;
}
static int test_ferror(FILE *f) { return (ferror_set && f && f == chain_stream) || ferror(f); }
static void test_free(void *p) {
    if (p) printf("FREE\n");
    free(p);
}
static void Sleep(DWORD ms);
static HANDLE CreateThread(void *attr, size_t stack, DWORD (*fn)(void *), void *arg, DWORD flags, DWORD *id);
typedef int BOOL;
static BOOL CloseHandle(HANDLE h);
#define calloc test_calloc
#define free test_free
#define getenv test_getenv
#define fwrite test_fwrite
#define ferror test_ferror
#define fopen test_fopen
#include "cut/chain_source.inc"
#undef calloc
#undef free
#undef getenv
#undef fwrite
#undef ferror
#undef fopen

static const char *mode, *path;
static char go[1024];
static long long fill;
static int stuck;
static int stage;

static void verify(void) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("NOFILE\n"); exit(0); }
    char line[256];
    long long n = -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "records %lld", &n) == 1) break;
    long long bad = -1, got = 0;
    unsigned char rec[32];
    while (fread(rec, sizeof rec, 1, f) == 1) {
        int64_t t;
        uint64_t key;
        memcpy(&t, rec, 8);
        memcpy(&key, rec + 8, 8);
        if (bad < 0 && (t != got + 1 || key != (uint64_t)got)) bad = got;
        got++;
    }
    fclose(f);
    printf("FILE: records %lld, %lld in the file, first out of order %lld\n", n, got, bad);
}

static int short_sleeps;   /* (Sleep calls other than the recorder's 100 ms poll: the stop's wait) */
static void Sleep(DWORD ms) {
    if (ms != 100) { short_sleeps++; return; }
    stage++;
    if (stage == 1) {   /* the window opens */
        FILE *g = fopen(go, "wb");
        if (g) fclose(g);
        return;
    }
    if (stage == 2) {
        printf("ON: %d\n", hos_chain_on);
        if (!strcmp(mode, "size")) exit(0);
        long long stopped = -1;
        for (long long k = 0; k < fill; k++) {
            hos_chain_note(1, (uint64_t)k, 0x10);
            if (stopped < 0 && !hos_chain_on) stopped = k;
        }
        printf("STOPPED: %lld\n", stopped);
        if (stuck) __atomic_add_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);   /* (a note that never finishes) */
        if (hos_chain_on) remove(go);   /* (the window ends before the buffer is full) */
        return;
    }
    printf("POLLED AGAIN\n");   /* (main's recorder: it never returns) */
    remove(go);
    verify();
    exit(0);
}

static BOOL CloseHandle(HANDLE h) { (void)h; return 1; }

static HANDLE CreateThread(void *attr, size_t stack, DWORD (*fn)(void *), void *arg, DWORD flags, DWORD *id) {
    (void)attr; (void)stack; (void)flags; (void)id;
    printf("THREAD\n");
    fn(arg);   /* (returns when there is no memory for the records, or once they are written) */
    if (stage >= 2) {   /* (written: the file read back) */
        printf("SHORT SLEEPS: %d\n", short_sleeps);
        remove(go);
        verify();
        exit(0);
    }
    printf("THREAD RETURNED\n");
    return NULL;
}

int chain_child(int argc, char **argv) {
    if (argc != 3) return 2;
    mode = argv[1];
    fill = atoll(argv[2]);
    const char *m = getenv("TEST_CALLOC_MAX");
    if (m) calloc_max = strtoull(m, NULL, 10);
    const char *w = getenv("TEST_FWRITE_MAX");
    if (w) fwrite_max = atoll(w);
    ferror_set = getenv("TEST_FERROR") != NULL;
    stuck = getenv("TEST_STUCK") != NULL;
    path = getenv("HOS_CHAIN");
    if (path) snprintf(go, sizeof go, "%s.go", path);
    hos_chain_start();
    printf("RETURNED\n");
    return 0;
}
