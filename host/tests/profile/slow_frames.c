/* host/slow_frames.c (HOS_SLOW_FRAMES) over a fake clock: a late present writes its frame and the 250 ms before it, one
   time a sweep, a long sample cut at a whole frame; on-time frames write nothing. And prof.c's relist ask. */
#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#ifdef _WIN32
static int setenv(const char *n, const char *v, int o) { (void)o; return _putenv_s(n, v); }
#endif
static int64_t fake_now;
static int64_t hos_now_ns(void) { return fake_now; }
static void hos_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); fputc('\n', stderr); }
#include "cut/slow_frames.inc"
#include "cut/prof_relist.inc"

static void sweep(int64_t t, const char *a, const char *b) {
    fake_now = t;
    hos_slow_sample(t, a);
    fake_now = t + 1500000;   /* (the second thread 1.5 ms into the sweep: the line keeps the sweep's time) */
    hos_slow_sample(t, b);
    hos_slow_sweep_done();
}

int slow_frames_run(const char *base) {
    setenv("HOS_SLOW_FRAMES", base, 1);
    CHECK(hos_slow_frames_path() && !strcmp(hos_slow_frames_path(), base));
    char longest[800] = "Long|";   /* (40 frames, 684 bytes: past the ring's 232) */
    for (int i = 0; i < 40; i++) strcat(longest, i ? ";longshot+1234567" : "longshot+1234567");
    int64_t t = 1000000000;
    for (int i = 0; i < 100; i++, t += 4000000) {   /* (400 ms of sweeps 4 ms apart, a present every 16 ms) */
        sweep(t, "sead::MainThread|longshot+10;longshot+20", i == 50 ? longest : "Worker|longshot+30");
        if (i % 4 == 0) { fake_now = t; hos_slow_frame_present(); }
    }
    char name[512];
    snprintf(name, sizeof name, "%s-1.txt", base);
    CHECK(!fopen(name, "r"));
    fake_now = t + 80000000;   /* (80 ms after the last present: slow) */
    hos_slow_frame_present();
    sweep(t + 80000000, "sead::MainThread|longshot+40", "Worker|longshot+50");
    FILE *f = fopen(name, "r");
    CHECK(f);
    if (!f) return 1;
    char line[1024];
    int lines = 0, header = 0, same_ms = 0, long_ok = 0;
    long last_ms = -1;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') { header++; continue; }
        const long ms = atol(line);
        same_ms += ms == last_ms;
        last_ms = ms;
        lines++;
        if (strstr(line, " Long|")) {
            const size_t n = strlen(line);
            long_ok = n < 240 && line[n - 2] == '7' && line[n - 1] == '\n';
        }
        CHECK(strchr(line, '|'));
    }
    fclose(f);
    CHECK(header == 2);
    CHECK(lines >= 126 && lines <= 140);   /* (66 sweeps of two, and the slow present's own) */
    CHECK(same_ms * 2 >= lines - 2);
    CHECK(long_ok);
    snprintf(name, sizeof name, "%s-2.txt", base);
    CHECK(!fopen(name, "r"));
    const unsigned a = relist_gen;   /* (each ask moves the sampler's generation by one) */
    hos_prof_relist();
    hos_prof_relist();
    CHECK(relist_gen == a + 2);
    return ls_failed;
}
