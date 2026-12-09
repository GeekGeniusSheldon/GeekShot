/* HOS_CHAIN=<path> (diagnostic): the guest threads' blocks and wake-ups, for the frame's critical path.

   While <path>.go exists, every wait that blocks (events, semaphores, message queues, mutexes, condition variables,
   multi-waits), every signal that can end one, every guest sleep and every present is recorded with the time, the
   thread, the object's guest address and the guest caller (lr). When <path>.go goes away (or the buffer is full), the
   records go to <path>. scripts/perf.py chain walks each frame back from its present: the thread that ran, the wait
   that stopped it, the signal that ended that wait and the thread that sent it, and so on to the frame before; it
   prints how much of the frame each thread's running time, the wake-ups and the sleeps take, and with HOS_SAMPLE_ALL
   samples of the same run, the functions on that path.

   The buffer holds 2,097,152 records (64 MB: about 6 s of Hyrule Field with the camera turning), or what
   HOS_CHAIN_RECORDS=<n> asks for, from 1,048,576 to 33,554,432 records (32 MB to 1 GB of memory while it records, and
   that much file). Unset, 0, not a whole number or out of that range: the default. Its size is fixed before recording
   starts; when the memory is not there then, the default size instead. The log says the size it records with. One
   capture a run: once the file is written the buffer is freed and the recorder's thread ends, so a .go file made again
   records nothing.

   Off (no HOS_CHAIN): one load and a branch per wait and signal (hos_chain_on). */
#include "hos.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

volatile int hos_chain_on;

typedef struct {   /* (32 bytes; scripts/profiling/chain.py reads them as "<qQQHB5x") */
    int64_t t;          /* hos_now_ns */
    uint64_t key, lr;   /* the object's guest address (a sleep: its length in ns), the guest caller */
    uint16_t thread;    /* index into names */
    uint8_t kind;       /* HOS_CHAIN_* */
    uint8_t pad[5];
} ChainRec;

enum { CHAIN_CAP_DEFAULT = 2 << 20, CHAIN_CAP_MIN = 1 << 20, CHAIN_CAP_MAX = 32 << 20, CHAIN_THREADS = 1024 };
/* (the records recs holds: both set before hos_chain_on first goes to 1, by a sequentially consistent store, and never
   changed while it records; a note reads them only after its own sequentially consistent load sees the recording on) */
static LONG64 chain_cap = CHAIN_CAP_DEFAULT;
static ChainRec *recs;
static volatile LONG64 nrecs;
/* (notes past the recording's check and not yet done: the recorder turns the recording off, then waits for none before
   it writes the records and frees them. A note counts itself in before it checks the recording again and the recorder
   turns it off before it reads the count, both sequentially consistent: either the note sees it off and leaves without
   a record, or the recorder sees the note and waits for it) */
static volatile LONG chain_writers;
static HosThread *threads[CHAIN_THREADS];   /* (names resolved when written: games name threads after they start) */
static volatile LONG nthreads;
static _Thread_local int my_index = -1;

void hos_chain_note(int kind, uint64_t key, uint64_t lr) {
    if (!hos_chain_on) return;
    __atomic_add_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);
    if (!__atomic_load_n(&hos_chain_on, __ATOMIC_SEQ_CST)) {
        __atomic_sub_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);
        return;
    }
    const LONG64 i = InterlockedIncrement64(&nrecs) - 1;
    if (i >= chain_cap) {
        __atomic_store_n(&hos_chain_on, 0, __ATOMIC_SEQ_CST);
        __atomic_sub_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);
        return;
    }
    if (my_index < 0) {
        const LONG k = InterlockedIncrement(&nthreads) - 1;
        my_index = k < CHAIN_THREADS ? (int)k : CHAIN_THREADS - 1;
        if (k < CHAIN_THREADS) threads[k] = hos_self();
    }
    if (!lr) {
        Ctx *c = hos_ctx();
        lr = c ? c->x[30] : 0;
    }
    ChainRec *r = &recs[i];
    r->t = hos_now_ns();
    r->key = key;
    r->lr = lr;
    r->thread = (uint16_t)my_index;
    r->kind = (uint8_t)kind;
    __atomic_sub_fetch(&chain_writers, 1, __ATOMIC_SEQ_CST);
}

static void chain_write(const char *path) {
    LONG64 n = nrecs;
    if (n > chain_cap) n = chain_cap;
    FILE *f = fopen(path, "wb");
    if (!f) { hos_log("chain: cannot write %s", path); return; }
    const LONG seen = nthreads;   /* (read once: a late note may still take an index) */
    const int nt = seen < CHAIN_THREADS ? (int)seen : CHAIN_THREADS;
    fprintf(f, "HOSCHAIN1\n");
    for (int i = 0; i < nt; i++) {
        char name[64];
        if (threads[i]) snprintf(name, sizeof name, "%s", hos_thread_name(threads[i]));
        else snprintf(name, sizeof name, "host-%d", i);   /* (a host thread: the vsync timer, the renderer's) */
        for (char *q = name; *q; q++) if (*q == ' ' || *q == '\n') *q = '_';
        fprintf(f, "thread %d %s\n", i, name);
    }
    fprintf(f, "records %lld\n", (long long)n);
    const size_t put = fwrite(recs, sizeof *recs, (size_t)n, f);
    /* (a short write, a full disk say, leaves a file the reader refuses: logged as such, not as written. ferror also
       catches a failed flush of the header, which fwrite's count for the records doesn't show) */
    const int failed = ferror(f);
    const int closed = fclose(f) == 0;
    if (failed || !closed || put != (size_t)n) {
        hos_log("chain: writing %s failed after %llu of %lld records", path, (unsigned long long)put, (long long)n);
        return;
    }
    hos_log("chain: %lld records of %d threads written to %s", (long long)n, nt, path);
}

static DWORD WINAPI chain_thread(void *p) {
    const char *path = (const char *)p;
    char go[1024];
    snprintf(go, sizeof go, "%s.go", path);
    for (;;) {
        Sleep(100);
        FILE *g = fopen(go, "rb");
        if (g) fclose(g);
        if (g && !hos_chain_on && !nrecs) {
            recs = (ChainRec *)calloc((size_t)chain_cap, sizeof *recs);
            if (!recs && chain_cap != CHAIN_CAP_DEFAULT) {
                hos_log("chain: no memory for %lld records (HOS_CHAIN_RECORDS); %d instead", (long long)chain_cap,
                        CHAIN_CAP_DEFAULT);
                chain_cap = CHAIN_CAP_DEFAULT;
                recs = (ChainRec *)calloc((size_t)chain_cap, sizeof *recs);
            }
            if (!recs) { hos_log("chain: no memory for the records"); return 0; }
            hos_log("chain: recording (%s, at most %lld records)", path, (long long)chain_cap);
            __atomic_store_n(&hos_chain_on, 1, __ATOMIC_SEQ_CST);
        } else if (nrecs && (!g || !hos_chain_on)) {
            __atomic_store_n(&hos_chain_on, 0, __ATOMIC_SEQ_CST);
            /* (the notes under way finish: a note is a few stores, so a second only passes for a thread stopped inside
               one; then the buffer is kept rather than freed under it) */
            int waited = 0;
            while (__atomic_load_n(&chain_writers, __ATOMIC_SEQ_CST) && waited++ < 100) Sleep(10);
            const int quiet = __atomic_load_n(&chain_writers, __ATOMIC_SEQ_CST) == 0;
            if (!quiet)
                hos_log("chain: a note was still being written after about 1 s; the records are written as they are");
            chain_write(path);
            if (quiet) {
                free(recs);
                recs = NULL;
            }
            return 0;   /* (one recording a run) */
        }
    }
}

/* HOS_CHAIN_RECORDS's value as a number of records: a whole decimal number from CHAIN_CAP_MIN to CHAIN_CAP_MAX (spaces
   around it allowed), else 0 */
static LONG64 chain_records(const char *v) {
    char *end;
    errno = 0;
    const long long n = strtoll(v, &end, 10);
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') end++;
    if (end == v || *end || errno || n < CHAIN_CAP_MIN || n > CHAIN_CAP_MAX) return 0;
    return (LONG64)n;
}

void hos_chain_start(void) {
    const char *path = getenv("HOS_CHAIN");
    if (!path || !*path) return;
    const char *v = getenv("HOS_CHAIN_RECORDS");   /* (read only with HOS_CHAIN, before its thread starts) */
    if (v && *v) {
        const LONG64 n = chain_records(v);
        if (n) chain_cap = n;
        else hos_log("chain: HOS_CHAIN_RECORDS=%s is not a number of records from %d to %d; %d instead", v,
                     CHAIN_CAP_MIN, CHAIN_CAP_MAX, CHAIN_CAP_DEFAULT);
    }
    HANDLE t = CreateThread(NULL, 0, chain_thread, (void *)path, 0, NULL);
    if (t) CloseHandle(t);   /* (the thread ends after its one recording) */
}
