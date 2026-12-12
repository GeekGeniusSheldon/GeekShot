/* The A/B within one run (host/hos_ab.c, HOS_AB) over a stub hos.h and windows.h: the parser and its refusals, the schedule
   on a fake clock, hos_ab_frame's sides and transitions, the cheap path, the wired HOS_COLLECT_WIDE flipping with the side,
   and the host's sums. hos_ab.cpp runs it a process a mode; the cut's mutants break each rule. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
#include "hos.h"
#include "cut/hos_ab_c.inc"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s (%s)\n", __LINE__, #x, step); exit(1); } } while (0)
static const char *step = "start";
static char logbuf[1 << 16];
static size_t loglen, last_at;   /* (last_at: where the last line starts) */
static int loglines;
static void vlog(const char *fmt, va_list a) {
    last_at = loglen;
    if (loglen < sizeof logbuf - 1) loglen += (size_t)vsnprintf(logbuf + loglen, sizeof logbuf - loglen - 1, fmt, a);
    if (loglen > sizeof logbuf - 2) loglen = sizeof logbuf - 2;
    logbuf[loglen++] = '\n', logbuf[loglen] = 0;
    loglines++;
}
void hos_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vlog(fmt, a); va_end(a); }
void hos_log_at(int level, const char *fmt, ...) { (void)level; va_list a; va_start(a, fmt); vlog(fmt, a); va_end(a); }
static int64_t fake_now;
int64_t hos_now_ns(void) { return fake_now; }
void hos_host_thread_register_self(const char *name) { (void)name; }

/* ---- the wired readers, cut from their sources */
static int collect_wide(void) {
#include "cut/hos_ab_collect_wide.inc"
    return wide;
}

#define T0 5000000000LL
#define S(x) ((int64_t)((x) * 1e9 + 0.5))
static void ab_reset(void) {
    memset(&ab, 0, sizeof ab), memset(ab_seen, 0, sizeof ab_seen), memset(ab_frames, 0, sizeof ab_frames);
    memset(ab_ns, 0, sizeof ab_ns);
    ab_read = 0, ab_last_present = 0, ab_ended = 0, hos_ab_side_now = -1;
}
static int seen_any(void) {
    for (int i = 0; i < 16; i++)
        if (ab_seen[i]) return 1;
    return 0;
}
static void at(double s) { fake_now = T0 + S(s), hos_ab_tick(fake_now); }
static int expected_side(double s, double warm, double period) {
    if (s < warm - 1e-9) return -1;
    return (int)((s - warm + 1e-9) / period) & 1;
}

static void parser(void) {
    step = "the parser";
    AbPlan p;
    CHECK(ab_parse("HOS_COLLECT_WIDE=0", &p) && !strcmp(p.name, "HOS_COLLECT_WIDE") && p.value == 0);
    CHECK(p.period == S(3) && p.warm == S(20));
    CHECK(ab_parse("HOS_X2_Y=-2,2.5,0", &p) && p.value == -2 && p.period == S(2.5) && p.warm == 0);
    CHECK(ab_parse("HOS_X1=0,1,5", &p) && p.value == 0 && p.period == S(1) && p.warm == S(5));
    static const char *const bad[] = {
        "HOS_COLLECT_WIDE", "=1", "hos_x=1", "HOS-X=1", "1HOS=1", "HOS_X=", "HOS_X=check", "HOS_X=1.5", "HOS_X=1 ", "HOS_X=0x10",
        "HOS_X=99999999999", "HOS_X=1,", "HOS_X=1,0", "HOS_X=1,0.5", "HOS_X=1,3601", "HOS_X=1,abc", "HOS_X=1,nan", "HOS_X=1,3,-1",
        "HOS_X=1,3,", "HOS_X=1,3,20,4", "HOS_X=1,,20",
        "HOS_A_NAME_FAR_TOO_LONG_FOR_ANY_SWITCH_OF_THIS_BUILD_AT_ALL_REALLY_X=1"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const int lines = loglines;
        CHECK(!ab_parse(bad[i], &p));
        CHECK(loglines == lines + 1 && strstr(logbuf + last_at, "no A/B in this run"));
    }
    ab_reset();
    const int lines = loglines;
    CHECK(!hos_ab_setup(NULL, T0) && !hos_ab_setup("", T0) && loglines == lines);   /* (unset: nothing said) */
    CHECK(!hos_ab_setup("HOS_X=1,0", T0) && hos_ab_side() == -1 && hos_ab_frame(T0, T0 + S(30)) == -1);
    CHECK(!hos_ab_setup("HOS_X=off", T0) && !hos_ab_names("HOS_X", 0));   /* (a plan refused names nothing) */
    CHECK(hos_ab_tick(T0 + S(30)) == INT64_MAX && hos_ab_side() == -1);
}

static void schedule(void) {
    step = "the schedule";
    ab_reset();
    CHECK(hos_ab_setup("HOS_COLLECT_WIDE=0,3,20", T0) && strstr(logbuf, "HOS_COLLECT_WIDE alternates every 3.0 s"));
    CHECK(hos_ab_side() == -1);
    int named_value = -1;
    CHECK(hos_ab_names("HOS_COLLECT_WIDE", &named_value) && named_value == 0 && !hos_ab_names("HOS_COLLECT_WID", 0) &&
          !hos_ab_names("HOS_COLLECT_WIDER", 0));
    /* (the plan kept, its thread not started: hos_ab_start clears on, and no A/B runs) */
    __atomic_store_n(&ab.on, 0, __ATOMIC_RELEASE);
    CHECK(!hos_ab_names("HOS_COLLECT_WIDE", 0));
    __atomic_store_n(&ab.on, 1, __ATOMIC_RELEASE);
    fake_now = T0;
    CHECK(hos_ab_tick(T0) == T0 + S(20));
    CHECK(hos_ab_tick(T0 + S(19.999)) == T0 + S(20) && hos_ab_side() == -1);
    CHECK(hos_ab_tick(T0 + S(20)) == T0 + S(23) && hos_ab_side() == 0);
    CHECK(hos_ab_tick(T0 + S(23)) == T0 + S(26) && hos_ab_side() == 1);
    CHECK(hos_ab_tick(T0 + S(25.99)) == T0 + S(26) && hos_ab_side() == 1);
    for (int ms = 0; ms <= 60000; ms += 10) {
        at(ms / 1000.0);
        CHECK(hos_ab_side() == expected_side(ms / 1000.0, 20, 3));
    }
    CHECK(threads_started == 0);   /* (only hos_ab_start starts one) */
    /* (another plan: 1.5 s periods, no warm-up) */
    ab_reset();
    CHECK(hos_ab_setup("HOS_COLLECT_WIDE=0,1.5,0", T0));
    for (int ms = 0; ms <= 20000; ms += 10) {
        at(ms / 1000.0);
        CHECK(hos_ab_side() == expected_side(ms / 1000.0, 0, 1.5));
    }
}

static void frames(void) {
    step = "hos_ab_frame";
    ab_reset();
    CHECK(hos_ab_setup("HOS_COLLECT_WIDE=0,3,20", T0));
    CHECK(hos_ab_frame(T0 + S(5), T0 + S(5.016)) == -1);            /* (the warm-up) */
    CHECK(hos_ab_frame(T0 + S(19.99), T0 + S(20.006)) == 2);         /* (across the warm-up's end) */
    CHECK(hos_ab_frame(T0 + S(20.1), T0 + S(20.116)) == 2);          /* (the first 0.3 s) */
    CHECK(hos_ab_frame(T0 + S(20.284), T0 + S(20.299)) == 2);
    CHECK(hos_ab_frame(T0 + S(20.29), T0 + S(20.306)) == 0);         /* (ends past the settle) */
    CHECK(hos_ab_frame(T0 + S(22.99), T0 + S(23.006)) == 3);         /* (across a flip) */
    CHECK(hos_ab_frame(T0 + S(23.31), T0 + S(23.326)) == 1);
    CHECK(hos_ab_frame(T0 + S(25.97), T0 + S(25.986)) == 1);
    CHECK(hos_ab_frame(0, T0 + S(21)) == 2);                          /* (its start not known) */
    CHECK(hos_ab_frame(T0 + S(22), T0 + S(26.5)) == 2);              /* (a stall over a whole period) */
    CHECK(hos_ab_frame(T0 + S(26.4), T0 + S(26.5)) == 0);
}

static void values(void) {
    step = "hos_ab_value";
    ab_reset();
    /* (no A/B: the normal value, no name looked at) */
    for (int i = 0; i < 1000; i++) CHECK(hos_ab_value("HOS_COLLECT_WIDE", 0) == 0 && hos_ab_value("HOS_COLLECT_WIDE", 5) == 5);
    CHECK(!seen_any() && !ab_read);
    CHECK(hos_ab_setup("HOS_COLLECT_WIDE=7,3,20", T0));
    at(10);   /* (the warm-up: the same) */
    for (int i = 0; i < 1000; i++) CHECK(hos_ab_value("HOS_COLLECT_WIDE", 0) == 0);
    CHECK(!seen_any() && !ab_read);
    at(21);   /* (side 0: the name looked up as on side 1, the normal value) */
    CHECK(hos_ab_value("HOS_COLLECT_WIDE", 0) == 0 && seen_any() && ab_read);
    CHECK(hos_ab_value("HOS_OTHER", 3) == 3);
    at(24);   /* (side 1) */
    CHECK(hos_ab_value("HOS_COLLECT_WIDE", 0) == 7 && hos_ab_value("HOS_OTHER", 3) == 3);
    static char copy[32], other[32];   /* (the name at other addresses; a name's text never changes at its address) */
    strcpy(copy, "HOS_COLLECT_WIDE");
    CHECK(hos_ab_value(copy, 0) == 7);
    strcpy(other, "HOS_COLLECT_WIDE2");
    CHECK(hos_ab_value(other, 0) == 0);
    /* (40 names, 2 of them the switch's, over the 16 slots, asked in turn: each answer right) */
    static char names[40][24];
    for (int i = 0; i < 40; i++)
        if (i % 20) snprintf(names[i], sizeof names[i], "HOS_N%d", i);
        else strcpy(names[i], "HOS_COLLECT_WIDE");
    for (int round = 0; round < 50; round++)
        for (int i = 0; i < 40; i++) CHECK(hos_ab_value(names[(i * 7 + round) % 40], 1) == ((i * 7 + round) % 40 % 20 ? 1 : 7));
    at(27);
    CHECK(hos_ab_value("HOS_COLLECT_WIDE", 0) == 0);
}

static void wired(const char *mode) {
    step = "the wired switches";
    ab_reset();
    const int inverse = !strcmp(mode, "inverse");
    /* (the normal values, cached by each reader at its first call: before any A/B) */
    const int wide0 = !inverse;
    CHECK(collect_wide() == wide0);
    /* (a row a wired switch: its plan, its reader, its two sides) */
    struct { const char *plan; int (*read)(void); int side0, side1; } w[] = {
        {inverse ? "HOS_COLLECT_WIDE=1" : "HOS_COLLECT_WIDE=0", collect_wide, wide0, !wide0},
    };
    const int nw = (int)(sizeof w / sizeof w[0]);
    for (int k = 0; k < nw; k++) {
        ab_reset();
        CHECK(hos_ab_setup(w[k].plan, T0));
        for (int ms = 0; ms <= 40000; ms += 250) {
            at(ms / 1000.0);
            const int side = expected_side(ms / 1000.0, 20, 3);
            CHECK(w[k].read() == (side == 1 ? w[k].side1 : w[k].side0));
            for (int o = 0; o < nw; o++)   /* (the other switches stay) */
                if (o != k) CHECK(w[o].read() == w[o].side0);
        }
    }
}

static void sums(void) {
    step = "the host's sums";
    ab_reset();
    CHECK(hos_ab_setup("HOS_COLLECT_WIDE=0,3,20", T0));
    for (fake_now = T0; fake_now < T0 + S(50);) {   /* (16 ms frames on side 0 and in the warm-up, 18 ms on side 1) */
        fake_now += ab_side_at(&ab, fake_now) == 1 ? S(0.018) : S(0.016);
        hos_ab_present();
    }
    CHECK(ab_frames[0] && ab_frames[1] && ab_frames[2] && ab_frames[3]);
    char line[768];
    hos_ab_summary(line, sizeof line);
    printf("%s\n", line);
    CHECK(strstr(line, "ab: HOS_COLLECT_WIDE=0 against its normal value, 3.0 s periods after 20 s: "));
    CHECK(strstr(line, "16.000 ms a frame (62.5 fps)") && strstr(line, "18.000 ms a frame (55.6 fps)"));
    CHECK(strstr(line, "side 1 +12.50 % frame time"));
    CHECK(strstr(line, "was never read during the A/B"));
    char want[64];
    snprintf(want, sizeof want, "%lld frames in transitions", (long long)(ab_frames[2] + ab_frames[3]));
    CHECK(strstr(line, want));
    at(24);
    CHECK(collect_wide() == 0);   /* (a reader named it) */
    hos_ab_summary(line, sizeof line);
    CHECK(!strstr(line, "never read"));
    const char *before = logbuf + loglen;
    hos_ab_end();
    hos_ab_end();
    const char *first = strstr(before, "ab: HOS_COLLECT_WIDE=0 against");
    CHECK(first && !strstr(first + 1, "ab: HOS_COLLECT_WIDE=0 against"));
}

int hos_ab_case(const char *mode) {
    if (!strcmp(mode, "main")) {
        parser();
        schedule();
        frames();
        values();
        sums();
    }
    wired(mode);
    printf("hos_ab %s: all passed\n", mode);
    return 0;
}
