/* The host's log writer (host/hos_thread.c) with a gate at queue admission and CRT stream calls replaced by spies.
   Real threads, SRW locks and condition variables. The fixture also counts thread starts and gates lock calls in the
   order case. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>   /* (_exit: the watchdog) */
#ifndef _WIN32
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#endif

/* ACTUAL_WAIT */

static SRWLOCK spy_lock = SRWLOCK_INIT;
static char out[1 << 20];
static size_t out_len;
static int writes, spy_overflow;   /* (under spy_lock, with out_len) */

/* (the close and exit cases: the last batch's write lets a thread log a line then, and waits 300 ms for its log call to
   return. The exit case's output also goes to stdout, for the parent: the process ends in ExitProcess) */
static LONG close_gate, producer_go, producer_done, passthrough;
static LONG pipe_stderr, pipe_writer_at, pipe_raw_writes;
/* (the deadline case: advance the clock seen by the queue by 100 ms for each successful raw write) */
static LONG slow_raw, raw_ms;
__attribute__((unused)) static ULONGLONG spy_GetTickCount64(void) {
    if (__atomic_load_n(&slow_raw, __ATOMIC_ACQUIRE)) return (ULONGLONG)__atomic_load_n(&raw_ms, __ATOMIC_ACQUIRE);
    return GetTickCount64();
}
static void spy_append(const void *p, size_t n) {
    if (__atomic_load_n(&pipe_stderr, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&pipe_writer_at, 1, __ATOMIC_RELEASE);
        DWORD written;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), p, (DWORD)n, &written, NULL);
        return;
    }
    if (__atomic_exchange_n(&close_gate, 0, __ATOMIC_ACQ_REL)) {
        __atomic_store_n(&producer_go, 1, __ATOMIC_RELEASE);
        for (const ULONGLONG until = GetTickCount64() + 300; !__atomic_load_n(&producer_done, __ATOMIC_ACQUIRE) &&
                                                             GetTickCount64() < until;)
            Sleep(1);
    }
    AcquireSRWLockExclusive(&spy_lock);
    if (out_len + n <= sizeof out) memcpy(out + out_len, p, n), out_len += n;
    else spy_overflow = 1;   /* (output past the buffer: a check of it would pass on what it never saw) */
    writes++;
    if (__atomic_load_n(&passthrough, __ATOMIC_ACQUIRE) && write(1, p, n) != (ssize_t)n) spy_overflow = 1;
    ReleaseSRWLockExclusive(&spy_lock);
}
__attribute__((unused)) static int spy_fputs(const char *s, FILE *f) {
    (void)f;
    spy_append(s, strlen(s));
    return 0;
}
__attribute__((unused)) static size_t spy_fwrite(const void *p, size_t size, size_t n, FILE *f) {
    (void)f;
    spy_append(p, size * n);
    return n;
}
__attribute__((unused)) static int spy_fflush(FILE *f) {
    (void)f;
    return 0;
}
static size_t out_size(void) {
    AcquireSRWLockExclusive(&spy_lock);
    const size_t n = out_len;
    ReleaseSRWLockExclusive(&spy_lock);
    return n;
}
static int writes_now(void) {
    AcquireSRWLockExclusive(&spy_lock);
    const int n = writes;
    ReleaseSRWLockExclusive(&spy_lock);
    return n;
}

/* (the order case's gates: a flush that holds the write lock asks for the queue's lock only once the writer, between its
   batch's wait and its write, has asked for the write lock: the one interleaving where two lock orders hang. The writer is
   any thread but the flusher that takes the write lock) */
static _Thread_local int is_flusher;
static LONG gate_armed, writer_at, flusher_has;
static void gate_wait(LONG *flag) {   /* (at most 5 s: past that the other side is not coming) */
    for (int i = 0; i < 5000 && !__atomic_load_n(flag, __ATOMIC_ACQUIRE); i++) Sleep(1);
}
static void gated_acquire(SRWLOCK *l, int write_lock) {
    const int armed = __atomic_load_n(&gate_armed, __ATOMIC_ACQUIRE);
    if (armed && write_lock && !is_flusher) {
        __atomic_store_n(&writer_at, 1, __ATOMIC_RELEASE);
        gate_wait(&flusher_has);
    } else if (armed && !write_lock && is_flusher && __atomic_load_n(&flusher_has, __ATOMIC_ACQUIRE)) {
        gate_wait(&writer_at);
        __atomic_store_n(&gate_armed, 0, __ATOMIC_RELEASE);
    }
    AcquireSRWLockExclusive(l);
    if (armed && write_lock && is_flusher) __atomic_store_n(&flusher_has, 1, __ATOMIC_RELEASE);
}
/* (a crash report's lines: written to the handle, no allocation, the thread's id never asked: on Linux that registers a
   thread it meets first, an allocation) */
static LONG threads_started, allocs, tids, pause_copy, producer_at, producer_resume;
__attribute__((unused)) static LONG pause_enqueue;   /* (older sources can lack the admission gate) */
static void pause_producer(LONG *armed) {
    if (__atomic_load_n(armed, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&producer_at, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&producer_resume, __ATOMIC_ACQUIRE)) Sleep(1);
    }
}
__attribute__((unused)) static char *spy_strdup(const char *s) {
    __atomic_add_fetch(&allocs, 1, __ATOMIC_ACQ_REL);
    char *copy = strdup(s);
    pause_producer(&pause_copy);
    return copy;
}
__attribute__((unused)) static void *spy_malloc(size_t n) {
    __atomic_add_fetch(&allocs, 1, __ATOMIC_ACQ_REL);
    return malloc(n);
}
__attribute__((unused)) static BOOL spy_WriteFile(HANDLE h, const void *p, DWORD n, DWORD *put, OVERLAPPED *ov) {
    if (__atomic_load_n(&pipe_stderr, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&pipe_raw_writes, 1, __ATOMIC_ACQ_REL);
        return WriteFile(h, p, n, put, ov);
    }
    spy_append(p, n);
    if (__atomic_load_n(&slow_raw, __ATOMIC_ACQUIRE)) __atomic_add_fetch(&raw_ms, 100, __ATOMIC_ACQ_REL);
    if (put) *put = n;
    return TRUE;
}
__attribute__((unused)) static DWORD spy_GetCurrentThreadId(void) {
    __atomic_add_fetch(&tids, 1, __ATOMIC_ACQ_REL);
    return GetCurrentThreadId();
}
/* (the env case: the writer's start held until the case lets it go; and its handle, which the block closes) */
static LONG hold_writer, writer_go, writer_closed;
static LPTHREAD_START_ROUTINE held_fn;
static void *held_arg;
static HANDLE writer_handle;
#if LOG_CRASH_INIT
static DWORD WINAPI log_raw_main(void *p);
#endif
static DWORD WINAPI held_start(void *p) {
    (void)p;
    while (!__atomic_load_n(&writer_go, __ATOMIC_ACQUIRE)) Sleep(1);
    return held_fn(held_arg);
}
__attribute__((unused)) static HANDLE spy_CreateThread(void *attr, SIZE_T stack, LPTHREAD_START_ROUTINE fn, void *arg, DWORD flags,
                                                       DWORD *id) {
#if LOG_CRASH_INIT
    if (fn == log_raw_main) return CreateThread(attr, stack, fn, arg, flags, id);
#endif
    __atomic_add_fetch(&threads_started, 1, __ATOMIC_ACQ_REL);
    if (__atomic_load_n(&hold_writer, __ATOMIC_ACQUIRE)) held_fn = fn, held_arg = arg, fn = held_start, arg = NULL;
    writer_handle = CreateThread(attr, stack, fn, arg, flags, id);
    return writer_handle;
}
__attribute__((unused)) static BOOL spy_CloseHandle(HANDLE h) {
    if (h && h == writer_handle) __atomic_store_n(&writer_closed, 1, __ATOMIC_RELEASE);
    return CloseHandle(h);
}
/* (the wakes case: the writer woken for its first line and for a queue half full, not for each line) */
static LONG wakes;
__attribute__((unused)) static void spy_WakeConditionVariable(CONDITION_VARIABLE *cv) {
    __atomic_add_fetch(&wakes, 1, __ATOMIC_ACQ_REL);
    WakeConditionVariable(cv);
}
static void set_env(const char *name, const char *value) {   /* (NULL: unset) */
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

#define fputs spy_fputs
#define fwrite spy_fwrite
#define fflush spy_fflush
#define AcquireSRWLockExclusive(l) gated_acquire((l), (l) == &log_write_lock)
#define CreateThread spy_CreateThread
#define CloseHandle spy_CloseHandle
#define WakeConditionVariable spy_WakeConditionVariable
#undef _strdup   /* (host/posix/windows.h's, strdup) */
#define _strdup spy_strdup
#define malloc spy_malloc
#define WriteFile spy_WriteFile
#define GetCurrentThreadId spy_GetCurrentThreadId
#define GetTickCount64 spy_GetTickCount64
/* (log_main is a thread that never returns: its for (;;) has no return after it. GCC's C front end warns for a static function
   with no return statement at all, whatever its loop; clang, which builds the game, does not) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
/* ACTUAL_LOG */
#pragma GCC diagnostic pop
#undef GetTickCount64
#undef GetCurrentThreadId
#undef WriteFile
#undef malloc
#undef _strdup
#undef WakeConditionVariable
#undef CloseHandle
#undef CreateThread
#undef AcquireSRWLockExclusive
#undef fflush
#undef fwrite
#undef fputs

#if LOG_CRASH_END
#define finish_crash_report() log_crash_end()
#else
#define finish_crash_report() log_flush()
#endif

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static char expect[1 << 20];
static size_t expect_len;
static int queue_expected(int i, const char *prefix) {
    char line[64];
    const int n = snprintf(line, sizeof line, "[hos test] line %d\n", i);
    const size_t prefix_len = strlen(prefix);
    memcpy(expect + expect_len, prefix, prefix_len);
    expect_len += prefix_len;
    memcpy(expect + expect_len, line, (size_t)n);
    expect_len += (size_t)n;
    return log_queue(line);
}
static int queue(int i) { return queue_expected(i, ""); }
#if LOG_CRASH
static const char pre_crash[] = "[longshot pre-crash] ";
#endif
static int wait_for(size_t n, DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    while (out_size() < n && GetTickCount64() < end) Sleep(1);
    return out_size() >= n;
}
static int same(void) {
    AcquireSRWLockExclusive(&spy_lock);
    const int ok = out_len == expect_len && memcmp(out, expect, expect_len) == 0;
    ReleaseSRWLockExclusive(&spy_lock);
    return ok;
}

/* (a hang ends as a failure: the watchdog, stopped and joined before the case checks what went out) */
static LONG watch_over;
static DWORD WINAPI watchdog(void *p) {
    (void)p;
    const ULONGLONG end = GetTickCount64() + 10000;
    while (!__atomic_load_n(&watch_over, __ATOMIC_ACQUIRE) && GetTickCount64() < end) Sleep(10);
    if (!__atomic_load_n(&watch_over, __ATOMIC_ACQUIRE)) {
        puts("FAIL: the log case hung");
        fflush(stdout);
        _exit(1);
    }
    return 0;
}
static int unwatch(HANDLE dog) {
    __atomic_store_n(&watch_over, 1, __ATOMIC_RELEASE);
    const int ok = WaitForSingleObject(dog, INFINITE) == WAIT_OBJECT_0;
    CloseHandle(dog);
    return ok;
}

#if LOG_CRASH
static DWORD WINAPI pipe_flusher(void *p) {
    (void)p;
    log_flush();
    return 0;
}

/* Keep the reader open and unread for the lifetime of the case. Restore a blocking write end before using it. */
static int full_stderr_pipe(void) {
    static const char fill[4096];
#ifdef _WIN32
    HANDLE reader, writer;
    DWORD capacity, written;
    return CreatePipe(&reader, &writer, NULL, sizeof fill) &&
           GetNamedPipeInfo(reader, NULL, NULL, &capacity, NULL) &&
           capacity && capacity <= sizeof fill &&
           WriteFile(writer, fill, capacity, &written, NULL) && written == capacity &&
           SetStdHandle(STD_ERROR_HANDLE, writer);
#else
    int fd[2];
    if (pipe(fd) != 0) return 0;
    const int flags = fcntl(fd[1], F_GETFL);
    if (flags == -1 || fcntl(fd[1], F_SETFL, flags | O_NONBLOCK) == -1) return 0;
    while (write(fd[1], fill, sizeof fill) > 0) {}
    while (write(fd[1], fill, 1) > 0) {}
    if (errno != EAGAIN || fcntl(fd[1], F_SETFL, flags) == -1 || dup2(fd[1], STDERR_FILENO) == -1) return 0;
    close(fd[1]);
    return 1;
#endif
}
#endif

/* (the close and exit cases: a thread that logs while the last batch is written; it says when its line was taken) */
static DWORD WINAPI late_producer(void *p) {
    (void)p;
    while (!__atomic_load_n(&producer_go, __ATOMIC_ACQUIRE)) Sleep(1);
    char line[] = "[hos test] late\n";
    const int taken = log_queue(line);
    if (taken && __atomic_load_n(&passthrough, __ATOMIC_ACQUIRE) && write(2, "taken\n", 6) != 6) return 1;
    __atomic_store_n(&producer_done, taken ? 1 : 2, __ATOMIC_RELEASE);
    return 0;
}
#ifndef _WIN32   /* (the shim's ExitProcess calls the host's, weak there) */
void hos_log_flush(void);
void hos_log_flush(void) { log_flush(); }
#if LOG_CLOSE
void hos_log_close(void);
void hos_log_close(void) { log_close(); }
#endif
#endif

/* (the race case: a way out flushing over and over while the writer takes its batches) */
static LONG race_stop;
static DWORD WINAPI race_flusher(void *p) {
    (void)p;
    while (!__atomic_load_n(&race_stop, __ATOMIC_ACQUIRE)) log_flush();
    return 0;
}

static int run(const char *name) {
    if (!strcmp(name, "order")) {   /* (HOS_LOG_BATCH_MS=0: a flush holds the write lock as the writer goes for it with a batch) */
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        is_flusher = 1;
        __atomic_store_n(&gate_armed, 1, __ATOMIC_RELEASE);
        CHECK(queue(0));
        log_flush();
        CHECK(__atomic_load_n(&writer_at, __ATOMIC_ACQUIRE) && __atomic_load_n(&flusher_has, __ATOMIC_ACQUIRE));   /* (it did interleave) */
        CHECK(unwatch(dog));
        Sleep(50);   /* (the writer's turn after the flush: nothing left) */
        CHECK(same() && writes_now() == 1);
    } else if (!strcmp(name, "race")) {   /* (HOS_LOG_BATCH_MS=0: a flush while the writer takes its batches: no hang, every line once, in order) */
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        CHECK(queue(0));
        HANDLE flusher = CreateThread(NULL, 0, race_flusher, NULL, 0, NULL);
        CHECK(flusher);
        for (int i = 1; i < 200000; i++) {
            char line[64];
            const int n = snprintf(line, sizeof line, "[hos test] line %d\n", i);
            if (expect_len + (size_t)n > sizeof expect / 2) break;   /* (room in the spy's buffer for a line written twice) */
            memcpy(expect + expect_len, line, (size_t)n);
            expect_len += (size_t)n;
            if (!log_queue(line)) spy_append(line, (size_t)n);   /* (a full queue: the line is the caller's, after the queue's) */
        }
        __atomic_store_n(&race_stop, 1, __ATOMIC_RELEASE);
        CHECK(WaitForSingleObject(flusher, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(flusher);
        log_flush();
        CHECK(unwatch(dog));
        CHECK(same());
    } else if (!strcmp(name, "batch")) {   /* (HOS_LOG_BATCH_MS=1000: the lines of that time in one write) */
        CHECK(queue(0));
        Sleep(20);
        for (int i = 1; i < 50; i++) CHECK(queue(i));
        Sleep(100);
        CHECK(out_size() == 0);   /* (still waiting for more) */
        CHECK(wait_for(expect_len, 4000) && same());
        CHECK(writes_now() == 1);
        Sleep(400);
        CHECK(queue(50));   /* (the next batch: the writer back to waiting for a line) */
        CHECK(wait_for(expect_len, 4000) && same() && writes_now() == 2);
    } else if (!strcmp(name, "default")) {   /* (no setting: a line waits its 250 ms, then goes out) */
        const ULONGLONG t0 = GetTickCount64();
        CHECK(queue(0));
        CHECK(wait_for(expect_len, 3000) && same());
        CHECK(GetTickCount64() - t0 >= 200);   /* (GetTickCount64 steps in 10-16 ms) */
    } else if (!strcmp(name, "off")) {   /* (HOS_LOG_BATCH_MS=0: each wake's lines at once, as before) */
        /* (the fastest of three deliveries: a loaded CI runner stalled one past 200 ms now and then, and the default's
           250 ms batch never delivers that fast, so the fastest still tells the two apart) */
        ULONGLONG best = ~0ULL;
        for (int i = 0; i < 3; i++) {
            const ULONGLONG t0 = GetTickCount64();
            CHECK(queue(i));
            CHECK(wait_for(expect_len, 3000) && same());
            const ULONGLONG took = GetTickCount64() - t0;
            if (took < best) best = took;
        }
        CHECK(best < 200);
    } else if (!strcmp(name, "burst")) {   /* (HOS_LOG_BATCH_MS=2000: a queue half full goes out without the wait) */
        size_t half = 0;
        for (int i = 0; i < 1500; i++) {
            CHECK(queue(i));   /* (every line queued: none written by this thread) */
            if (i == 1023) half = expect_len;
        }
        CHECK(wait_for(half, 1000));
        CHECK(wait_for(expect_len, 4000) && same());
    } else if (!strcmp(name, "flush")) {   /* (HOS_LOG_BATCH_MS=2000: a way out writes what waits, once) */
        for (int i = 0; i < 10; i++) CHECK(queue(i));
        Sleep(50);
        CHECK(out_size() == 0);
        __atomic_store_n(&tids, 0, __ATOMIC_RELEASE);
        log_flush();   /* (as atexit, hos_fatal and the window's close do) */
        CHECK(same());
        CHECK(__atomic_load_n(&tids, __ATOMIC_ACQUIRE) == 0);   /* (the thread's id not asked: on Linux the window's close is SDL's thread) */
        Sleep(2500);   /* (the writer's wait ends with nothing left to write) */
        CHECK(same());
    } else if (!strcmp(name, "crash")) {
#if LOG_CRASH
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
#if LOG_CRASH_INIT
        log_crash_init();
#endif
        static const char report[] = "[hos test] CRASH: exception\n";
        memcpy(expect, report, sizeof report - 1);
        expect_len = sizeof report - 1;
        for (int i = 0; i < 5; i++) CHECK(queue_expected(i, pre_crash));
        CHECK(log_queue("[hos test] multi\ncontinued\n"));
        expect_len += (size_t)snprintf(expect + expect_len, sizeof expect - expect_len,
                                      "%s[hos test] multi\n%scontinued\n", pre_crash, pre_crash);
        __atomic_store_n(&allocs, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&tids, 0, __ATOMIC_RELEASE);
        const ULONGLONG t0 = GetTickCount64();
        log_crash_begin();   /* (report_crash's first step) */
        CHECK(out_size() == 0);
        CHECK(log_queue(report));
        CHECK(out_size() == sizeof report - 1);
        finish_crash_report();
        CHECK(same());
        CHECK(__atomic_load_n(&allocs, __ATOMIC_ACQUIRE) == 0 && __atomic_load_n(&tids, __ATOMIC_ACQUIRE) == 0);
        CHECK(GetTickCount64() - t0 < 5000);
        CHECK(unwatch(dog));
#else
        CHECK(!"this hos_thread.c has no crash report mode (log_crash_begin)");
#endif
    } else if (!strcmp(name, "crash-late") || !strcmp(name, "crash-admission")) {
#if LOG_CRASH
        const int admission = !strcmp(name, "crash-admission");
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
#if LOG_CRASH_INIT
        log_crash_init();
#endif
        CHECK(queue_expected(0, admission ? "" : pre_crash));
        if (admission) log_flush();
        __atomic_store_n(admission ? &pause_enqueue : &pause_copy, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&producer_go, 1, __ATOMIC_RELEASE);
        HANDLE late = CreateThread(NULL, 0, late_producer, NULL, 0, NULL);
        CHECK(late);
        gate_wait(&producer_at);
        CHECK(__atomic_load_n(&producer_at, __ATOMIC_ACQUIRE));
        log_crash_begin();
        finish_crash_report();   /* (the report finishes before the producer can commit its enqueue) */
        CHECK(same());
        memcpy(expect + expect_len, "[hos test] late\n", 16), expect_len += 16;
        __atomic_store_n(&producer_resume, 1, __ATOMIC_RELEASE);
        CHECK(WaitForSingleObject(late, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(late);
        CHECK(__atomic_load_n(&producer_done, __ATOMIC_ACQUIRE) == 1 && log_count == 0 && same());
        CHECK(unwatch(dog));
#else
        CHECK(!"this hos_thread.c has no crash report mode (log_crash_begin)");
#endif
    } else if (!strcmp(name, "crash-deadline")) {
#if LOG_CRASH_INIT
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&slow_raw, 1, __ATOMIC_RELEASE);
        log_crash_init();
        static const char exception[] = "[hos test] CRASH: exception\n";
        static const char backtrace[] = "[hos test] CRASH: host backtrace\n";
        expect_len = (size_t)snprintf(expect, sizeof expect, "%s%s", exception, backtrace);
        for (int i = 0; i < 18; i++) CHECK(queue_expected(i, pre_crash));
        /* Two more queued lines would spend the report's share of the deadline if the queue went first. */
        CHECK(log_queue("[hos test] routine 18\n"));
        CHECK(log_queue("[hos test] routine 19\n"));
        log_crash_begin();
        CHECK(writes_now() == 0);
        CHECK(log_queue(exception));
        log_flush();   /* (an ordinary flush cannot spend the report's budget) */
        CHECK(writes_now() == 1);
        CHECK(log_queue(backtrace));
        CHECK(writes_now() == 2);
        finish_crash_report();
        CHECK(same() && writes_now() == 20);
        log_flush();
        log_crash_begin();
        for (int i = 0; i < 5; i++) CHECK(log_queue("[hos test] past deadline\n"));
        CHECK(same() && writes_now() == 20);
        CHECK(unwatch(dog));
#else
        CHECK(!"this hos_thread.c has no bounded crash writer (log_crash_init)");
#endif
    } else if (!strcmp(name, "crash-pipe") || !strcmp(name, "crash-stalled")) {
#if LOG_CRASH
        const int stalled = !strcmp(name, "crash-stalled");
        HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        CHECK(dog);
        CHECK(full_stderr_pipe());
        __atomic_store_n(&pipe_stderr, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
#if LOG_CRASH_INIT
        log_crash_init();
#endif
        CHECK(queue(0));
        if (stalled) {
            HANDLE blocked = CreateThread(NULL, 0, pipe_flusher, NULL, 0, NULL);
            CHECK(blocked);
            CloseHandle(blocked);
            gate_wait(&pipe_writer_at);
            CHECK(__atomic_load_n(&pipe_writer_at, __ATOMIC_ACQUIRE));
            CHECK(queue(1));   /* (queued behind the batch stuck on the full pipe) */
        }
        const ULONGLONG t0 = GetTickCount64();
        log_crash_begin();
        CHECK(log_queue("[hos test] CRASH\n"));
        if (!stalled) finish_crash_report();
        else log_flush();
        CHECK(GetTickCount64() - t0 < 5000);
        CHECK(__atomic_load_n(&pipe_raw_writes, __ATOMIC_ACQUIRE) == (stalled ? 0 : 1));
        CHECK(unwatch(dog));
        printf("PASS: %s\n", name);
        fflush(stdout);
        _exit(0);   /* (leave the blocked write and its pipe in place until process exit) */
#else
        CHECK(!"this hos_thread.c has no crash report mode (log_crash_begin)");
#endif
    } else if (!strcmp(name, "close")) {   /* (HOS_LOG_BATCH_MS=2000: the last flush, a thread logging as its batch is written) */
#if LOG_CLOSE
        for (int i = 0; i < 10; i++) CHECK(queue(i));
        HANDLE late = CreateThread(NULL, 0, late_producer, NULL, 0, NULL);
        CHECK(late);
        memcpy(expect + expect_len, "[hos test] late\n", 16), expect_len += 16;
        __atomic_store_n(&close_gate, 1, __ATOMIC_RELEASE);
        log_close();
        CHECK(WaitForSingleObject(late, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(late);
        AcquireSRWLockExclusive(&log_lock);
        const int left = log_count;
        ReleaseSRWLockExclusive(&log_lock);
        CHECK(__atomic_load_n(&producer_done, __ATOMIC_ACQUIRE) == 1);   /* (its line taken) */
        CHECK(left == 0 && same());   /* (and out, after the batch: none left in a queue no one writes any more) */
#else
        CHECK(!"this hos_thread.c has no last flush that closes the queue (log_close)");
#endif
    } else if (!strcmp(name, "exit")) {   /* (Linux, HOS_LOG_BATCH_MS=2000: the shim's ExitProcess; the parent reads stdout) */
        __atomic_store_n(&passthrough, 1, __ATOMIC_RELEASE);
        for (int i = 0; i < 10; i++) CHECK(queue(i));
        CHECK(CreateThread(NULL, 0, late_producer, NULL, 0, NULL));
        __atomic_store_n(&close_gate, 1, __ATOMIC_RELEASE);
        ExitProcess(7);
    } else if (!strcmp(name, "env")) {   /* (HOS_LOG_BATCH_MS=2000 when the queue starts, 0 by the time its writer runs) */
        __atomic_store_n(&hold_writer, 1, __ATOMIC_RELEASE);
        CHECK(queue(0));
        set_env("HOS_LOG_BATCH_MS", "0");   /* (as game_main's setenv may, once the first line has started the writer) */
        __atomic_store_n(&writer_go, 1, __ATOMIC_RELEASE);
        Sleep(500);
        CHECK(out_size() == 0);   /* (the 2 s read as the queue started) */
        CHECK(wait_for(expect_len, 4000) && same());
        CHECK(__atomic_load_n(&writer_closed, __ATOMIC_ACQUIRE));   /* (the writer's handle, never waited for, closed) */
    } else if (!strcmp(name, "parse")) {   /* (HOS_LOG_BATCH_MS as read: 250 unset, empty or not a number; 0 to 2000 else) */
        static const struct { const char *value; DWORD ms; } want[] = {
            {NULL, 250}, {"", 250}, {"abc", 250}, {"300", 300}, {"-5", 0}, {"0", 0},
            {"4294967297", 2000},   /* (a 1 through int on Linux) */
            {"99999999999999999999999", 2000}, {"-99999999999999999999999", 0},
        };
        for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
            set_env("HOS_LOG_BATCH_MS", want[i].value);
            if (log_batch_ms() != want[i].ms) {
                fprintf(stderr, "FAIL: HOS_LOG_BATCH_MS=%s read as %lu, not %lu\n", want[i].value ? want[i].value : "(unset)",
                        (unsigned long)log_batch_ms(), (unsigned long)want[i].ms);
                return 1;
            }
        }
    } else if (!strcmp(name, "wakes")) {   /* (HOS_LOG_BATCH_MS=2000: one wake for a batch's start, one for half full) */
        for (int i = 0; i < 100; i++) CHECK(queue(i));
        CHECK(__atomic_load_n(&wakes, __ATOMIC_ACQUIRE) == 1 && out_size() == 0);
        for (int i = 100; i < 1100; i++) CHECK(queue(i));
        CHECK(wait_for(expect_len, 4000) && same());   /* (the 1 024th line's wake ended the wait: the rest came in a batch after it) */
        const LONG n = __atomic_load_n(&wakes, __ATOMIC_ACQUIRE);
        CHECK(n == 2 || n == 3);   /* (and the first line after it, if the writer had taken the batch by then) */
    } else if (!strcmp(name, "sync")) {   /* (HOS_LOG_SYNC=1: the caller writes its line at once, and no writer starts) */
        char line[] = "[hos test] line 0\n";
        CHECK(!log_queue(line));
        CHECK(!log_queue(line));
        log_flush();
        CHECK(__atomic_load_n(&threads_started, __ATOMIC_ACQUIRE) == 0 && out_size() == 0);
    } else {
        CHECK(0);
    }
    CHECK(!spy_overflow);
    printf("PASS: %s\n", name);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    return run(argv[1]);
}
