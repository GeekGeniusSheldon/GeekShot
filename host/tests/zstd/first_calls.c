/* First calls of host/hos_zstd.c from two threads at once: the switch and each fallback logged once, outside zs_lock.
   Held: the second call runs start to end while the first is in its first log line, so a switch published after its
   log line, or a line written under zs_lock, shows. Cold (a process of its own): a stand-in env_on holds each caller
   that reads a switch until two have, so both go on to publish it and only one may log. */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <time.h>
#include "c_check.h"
#include "hos.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/vk_api.h"
uint8_t *zs_mem;
void zs_mark(const void *p, size_t n) { (void)p, (void)n; }
int hos_vcore_away(void) { return 1; }
void hos_vcore_back(void) {}
static int armed, b_done, stuck, n_on, n_note, meet, met;
static int (*fn)(Ctx *);
static Ctx cb;
static pthread_t tb;
static void *second(void *p) {
    (void)p;
    fn(&cb);
    __atomic_store_n(&b_done, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
void hos_log(const char *fmt, ...) {
    __atomic_fetch_add(strstr(fmt, "runs lifted") ? &n_note : &n_on, 1, __ATOMIC_SEQ_CST);
    if (!__atomic_exchange_n(&armed, 0, __ATOMIC_SEQ_CST)) return;
    pthread_create(&tb, NULL, second, NULL);
    const time_t t0 = time(NULL);
    while (!__atomic_load_n(&b_done, __ATOMIC_SEQ_CST) && time(NULL) - t0 < 3) sched_yield();
    stuck = !__atomic_load_n(&b_done, __ATOMIC_SEQ_CST);
}
static int cold_env_on(const char *name) {
    if (__atomic_load_n(&meet, __ATOMIC_SEQ_CST)) {
        __atomic_fetch_add(&met, 1, __ATOMIC_SEQ_CST);
        const time_t t0 = time(NULL);
        while (__atomic_load_n(&met, __ATOMIC_SEQ_CST) < 2 && time(NULL) - t0 < 10) sched_yield();
    }
    return env_on(name);
}
#define env_on cold_env_on
#include "cut/zstd_host_first.inc"
#undef env_on
const LsRendererStatus *rx_status(void) { return NULL; }
static void *call(void *p) { return fn((Ctx *)p), NULL; }
/* (got: second call made or switch read unset by, switch lines, fallback lines, second call held) */
static void expect(const char *name, const int got[4], const int want[4]) {
    printf("%s %d %d %d %d\n", name, got[0], got[1], got[2], got[3]);
    for (int i = 0; i < 4; i++) CHECK(got[i] == want[i]);
}
static void cold(const char *name, int (*f)(Ctx *), Ctx a, const int want[4]) {
    Ctx b = a;
    pthread_t t1, t2;
    fn = f, n_on = n_note = met = 0, meet = 1;
    pthread_create(&t1, NULL, call, &a), pthread_create(&t2, NULL, call, &b);
    pthread_join(t1, NULL), pthread_join(t2, NULL);
    meet = 0;
    expect(name, (int[4]){met, n_on, n_note, 0}, want);
}
static void held(const char *name, int (*f)(Ctx *), Ctx a, const int want[4]) {
    fn = f, cb = a, n_on = n_note = b_done = stuck = 0, armed = 1;
    f(&a);
    const int started = !armed;
    if (started) pthread_join(tb, NULL);
    expect(name, (int[4]){started, n_on, n_note, stuck}, want);
}
int main(int argc, char **argv) {
    zs_mem = calloc(1, 0x10000);
    Ctx s = {{0}}, raw = {{0}}, fmt = {{0}};
    s.x[0] = ZS_BASE + 0x100;                                        /* a stream the host has no entry for */
    raw.x[0] = ZS_BASE, raw.x[5] = ZS_BASE + 0x400, raw.x[6] = 16;   /* a raw dictionary */
    fmt.x[0] = ZS_BASE + 0x8000, G32(ZS_BASE + 0x8000 + 0x7110) = 1;  /* another frame format */
    if (argc > 1) {
        cold("cold-stream", hos_zstd_stream, s, (int[4]){2, 1, 0, 0});
        cold("cold-raw", hos_zstd_frames, raw, (int[4]){2, 1, 1, 0});
        return LS_DONE();
    }
    held("stream", hos_zstd_stream, s, (int[4]){1, 1, 0, 0});
    held("raw", hos_zstd_frames, raw, (int[4]){1, 1, 1, 0});
    held("format", hos_zstd_frames, fmt, (int[4]){1, 0, 1, 0});
    char cmd[4096];
    snprintf(cmd, sizeof cmd, "\"%s\" cold", argv[0]);
    CHECK(system(cmd) == 0);
    return LS_DONE();
}
