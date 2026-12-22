/* host/slow_stretch.h (issue 4440): which seconds of the game are a slow stretch, its one log line, and the limits on it;
   and host/pc_state.c's reading of this PC, as it is. */
#include "host/slow_stretch.h"
#include "host/pc_state.c"
#include "c_check.h"
#include <stdlib.h>
#ifndef _WIN32
#include <time.h>
#endif

int64_t hos_now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER at, hz;
    QueryPerformanceCounter(&at), QueryPerformanceFrequency(&hz);
    return (int64_t)(at.QuadPart * 1e9 / hz.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
#endif
}

static SlowStretch S;
static char line[1024];
static SlowSecond second(int fps, double speed) {
    SlowSecond x = {.ns = 1000000000LL, .frames = fps, .cap = 60, .play = 1};
    for (int i = 0; i < PC_VALUES; i++) x.pc.v[i] = PC_UNKNOWN;
    x.pc.v[PC_SPEED] = speed, x.pc.plugged_in = 1, x.pc.power_mode = 2;
    return x;
}
/* (n such seconds: how many lines they wrote; line is the last) */
static int run(int n, int fps, double speed) {
    int said = 0;
    for (int i = 0; i < n; i++) {
        const SlowSecond x = second(fps, speed);
        said += slow_stretch_second(&S, &x, line, sizeof line);
    }
    return said;
}
/* (the same, the renderer building pipelines in each) */
static int building(int n, int fps) {
    int said = 0;
    for (int i = 0; i < n; i++) {
        SlowSecond x = second(fps, 110);
        x.building = 1;
        said += slow_stretch_second(&S, &x, line, sizeof line);
    }
    return said;
}
static void fresh(void) {
    memset(&S, 0, sizeof S), line[0] = 0;
    run(1, 60, 110);   /* (the first second: the cap seen) */
}
static int has(const char *text) { return strstr(line, text) != NULL; }

static void stretches(void) {
    /* (the case of the issue: 60, then 28 for four seconds, the processor at 46 %, then 60 again: one line, at its end) */
    fresh();
    CHECK(run(8, 60, 112) == 0);
    CHECK(run(4, 28, 46) + run(1, 60, 112) == 0);
    CHECK(run(1, 60, 112) == 1);
    CHECK(has("vi: slow for 4.0 s: 28 fps, 60 before."));
    CHECK(has("the processor's speed 46 % of nominal (112)"));
    CHECK(has("all processors busy not known, by the game not known"));   /* (what the system does not say) */
    CHECK(has("; plugged in, power mode balanced") && !has("balanced ("));
    CHECK(run(20, 60, 112) == 0);

    /* (one slow second is not a stretch; nor is a rate a little lower) */
    fresh(), run(8, 60, 110);
    CHECK(run(1, 20, 50) + run(5, 60, 110) == 0);
    CHECK(run(20, 50, 110) == 0);
    fresh(), run(8, 60, 110);
    CHECK(run(3, 42, 80) + run(2, 60, 110) == 1);   /* (42 of 60 is under three quarters) */

    /* (a PC that is always at 30 of its cap of 60 is measured against its 30) */
    fresh();
    CHECK(run(30, 30, 110) == 0);
    CHECK(run(3, 14, 40) + run(2, 30, 110) == 1);
    CHECK(has("14 fps, 30 before"));

    /* (a longer one is said after ten seconds; the rate that stays is then the usual one) */
    fresh(), run(8, 60, 110);
    CHECK(run(9, 25, 50) == 0);
    CHECK(run(1, 25, 50) == 1 && has("slow for 10.0 s so far: 25 fps"));
    CHECK(run(60, 25, 50) == 0);

    /* (a processor that swings: one better second is inside the stretch, two end it) */
    fresh(), run(8, 60, 110);
    int said = 0;
    for (int i = 0; i < 5; i++) said += run(1, 25, 50) + run(1, 48, 90);
    CHECK(said + run(1, 25, 50) == 1 && has("slow for 11.0 s so far: 35 fps, 60 before"));
    /* (the last one, seconds long, is in it too) */
    fresh(), run(8, 60, 110);
    said = 0;
    for (int i = 0; i < 5; i++) said += run(1, 25, 50) + run(1, 48, 90);
    SlowSecond last = second(70, 50);
    last.ns = 7000000000LL;
    CHECK(said + slow_stretch_second(&S, &last, line, sizeof line) == 1 && has("slow for 17.0 s so far: 26 fps, 60 before"));
    /* (a better reading of some seconds is no single second: it ends the stretch, and two short dips around it are none) */
    SlowSecond good = second(540, 110);
    good.ns = 9000000000LL;
    fresh(), run(8, 60, 110);
    CHECK(run(1, 10, 50) + slow_stretch_second(&S, &good, line, sizeof line) + run(1, 10, 50) + run(2, 60, 110) == 0);
    CHECK(run(3, 10, 50) == 0 && slow_stretch_second(&S, &good, line, sizeof line) == 1 && has("slow for 3.0 s: 10 fps, 60 before"));
    fresh(), run(8, 60, 110);
    CHECK(run(2, 25, 50) + run(1, 48, 90) + run(6, 25, 50) + run(1, 58, 110) == 0);
    CHECK(run(1, 60, 110) == 1 && has("slow for 9.0 s: 28 fps, 60 before"));
    CHECK(S.nbefore == SLOW_BEFORE && S.before[(S.next + SLOW_BEFORE - 2) % SLOW_BEFORE].frames == 58);

    /* (over the cap for a moment: measured against the cap) */
    memset(&S, 0, sizeof S);
    SlowSecond x = second(90, 110);
    x.cap = 40;
    for (int i = 0; i < 8; i++) slow_stretch_second(&S, &x, line, sizeof line);
    x.frames = 35;
    slow_stretch_second(&S, &x, line, sizeof line);
    CHECK(S.nbefore == SLOW_BEFORE && S.nslow == 0);

    /* (uncapped: a heavier view at 130 after 200 is not slow, and leaves the lines for the drop that is) */
    memset(&S, 0, sizeof S);
    said = 0;
    for (int i = 0; i < 400; i++) {
        x = second(i % 8 < 5 ? 200 : 130, 110), x.cap = 1000;
        said += slow_stretch_second(&S, &x, line, sizeof line);
    }
    CHECK(said == 0);
    for (int i = 0; i < 5; i++) {
        x = second(i < 3 ? 25 : 200, 50), x.cap = 1000;
        said += slow_stretch_second(&S, &x, line, sizeof line);
    }
    CHECK(said == 1 && has("slow for 3.0 s: 25 fps"));
}

static void drop_inside_a_second(void) {
    /* (a processor held back at an unchanged load, the drop beginning and ending inside a second: the line has the seconds wholly
       in it, and the seconds before without the partly slow one) */
    static const struct { int fps; double speed, busy; } rows[] = {{60, 150, 30}, {60, 150, 30}, {60, 150, 30}, {50, 110, 35},
        {30, 70, 35}, {30, 70, 35}, {30, 70, 35}, {30, 70, 35}, {45, 100, 35}, {60, 150, 30}, {60, 150, 30}};
    int said = 0;
    fresh(), run(8, 60, 150);
    for (int i = 0; i < (int)(sizeof rows / sizeof rows[0]); i++) {
        SlowSecond x = second(rows[i].fps, rows[i].speed);
        x.pc.v[PC_BUSY] = rows[i].busy;
        said += slow_stretch_second(&S, &x, line, sizeof line);
    }
    CHECK(said == 1 && has("slow for 4.0 s: 30 fps, 60 before"));
    CHECK(has("the processor's speed 70 % of nominal (150), all processors busy 35 % (30)"));
    /* (partly slow at both ends of the seconds before) */
    fresh(), run(8, 60, 150);
    CHECK(run(1, 47, 100) + run(3, 60, 150) + run(1, 46, 100) + run(4, 28, 46) + run(2, 60, 150) == 1);
    CHECK(has("28 fps, 60 before") && has("46 % of nominal (150)"));
    /* (one quicker second does not make the others partly slow) */
    fresh(), run(4, 50, 110), run(1, 58, 110);
    CHECK(run(3, 20, 50) + run(2, 50, 110) == 1 && has("20 fps, 52 before"));
    /* (a lasting change to a heavier place: once, not again and again) */
    fresh(), run(8, 60, 110);
    CHECK(run(600, 40, 110) == 1);
}

static void shaders(void) {
    /* (an empty shader cache, a run of our own: 9 fps as play begins, 1 for two seconds, 50 and then 60. The shaders' rate is not
       the game's own: no stretch, and the lines are left for the drop that is one) */
    memset(&S, 0, sizeof S);
    CHECK(building(6, 9) + building(2, 1) + building(2, 50) + run(8, 60, 110) == 0 && S.unsaid == 0);
    CHECK(run(3, 25, 50) + run(2, 60, 110) == 1 && has("25 fps, 60 before"));
    /* (a PC that is always at 12 has its own line, and says so once its shaders are done) */
    memset(&S, 0, sizeof S);
    CHECK(building(6, 5) + run(20, 12, 110) == 0);
    CHECK(run(3, 4, 50) + run(2, 12, 110) == 1 && has("4 fps, 12 before"));
    /* (three seconds in a row: one with a build starts them again) */
    memset(&S, 0, sizeof S);
    run(3, 60, 110), building(1, 60);   /* (the first only shows the cap) */
    CHECK(S.nbefore == 0);
    run(3, 60, 110);
    CHECK(S.nbefore == SLOW_KNOWN);
    /* (seconds without a frame teach nothing either: a build holds the drawing thread; a PC that keeps freezing learns after the minute) */
    memset(&S, 0, sizeof S);
    run(5, 0, 110);
    CHECK(S.nbefore == 0);
    run(2, 60, 110), run(1, 0, 110);
    CHECK(S.nbefore == 0);
    memset(&S, 0, sizeof S);
    for (int i = 0; i < 20; i++) run(2, 60, 110), run(1, 0, 110);
    CHECK(S.nbefore == 0);
    run(2, 60, 110), run(1, 0, 110);
    CHECK(S.nbefore == SLOW_KNOWN);
    memset(&S, 0, sizeof S);
    run(4, 60, 110);
    /* (known, builds change nothing: neither the rate nor the drop with them) */
    CHECK(building(5, 60) == 0 && S.nbefore == SLOW_BEFORE);
    CHECK(building(3, 20) + run(2, 60, 110) == 1 && has("20 fps, 60 before"));
    /* (work that never ends: learned all the same after a minute of play) */
    memset(&S, 0, sizeof S);
    building(1 + 60, 60);
    CHECK(S.nbefore == 0);
    CHECK(building(SLOW_KNOWN, 60) == 0 && S.nbefore == SLOW_KNOWN);
    CHECK(building(3, 20) + building(2, 60) == 1);
    /* (a load after a known rate: held for a minute again) */
    SlowSecond menu = second(60, 110);
    menu.play = 0;
    slow_stretch_second(&S, &menu, line, sizeof line);
    building(60, 60);
    CHECK(S.nbefore == 0 && building(SLOW_KNOWN, 60) == 0 && S.nbefore == SLOW_KNOWN);
    /* (but menus opened every twenty seconds do not put it off for ever: the same minute goes on) */
    slow_stretch_second(&S, &menu, line, sizeof line);
    for (int i = 0; i < 3; i++) {
        building(20, 60);
        CHECK(S.nbefore == 0);
        slow_stretch_second(&S, &menu, line, sizeof line);
    }
    CHECK(building(SLOW_KNOWN, 60) == 0 && S.nbefore == SLOW_KNOWN);
    /* (by the clock: ten readings of seven seconds are more than a minute) */
    slow_stretch_second(&S, &menu, line, sizeof line);
    SlowSecond late = second(420, 110);
    late.ns = 7000000000LL, late.building = 1;
    for (int i = 0; i < 8; i++) slow_stretch_second(&S, &late, line, sizeof line);
    CHECK(S.nbefore == 0);
    for (int i = 0; i < 3; i++) slow_stretch_second(&S, &late, line, sizeof line);
    CHECK(S.nbefore == SLOW_KNOWN);
    /* (after a stretch said "so far", the slower rate is learned the same way) */
    fresh(), run(8, 60, 110);
    CHECK(run(10, 25, 50) == 1 && has("so far"));
    building(3, 9);
    CHECK(S.nbefore == 0 && run(3, 25, 50) == 0 && S.nbefore == SLOW_KNOWN);
}

static void not_play(void) {
    /* (a menu, a load or a movie: no stretch in it, none right after it, and one that was going on is said) */
    fresh(), run(8, 60, 110);
    SlowSecond x = second(10, 50);
    x.play = 0;
    int said = 0;
    for (int i = 0; i < 6; i++) said += slow_stretch_second(&S, &x, line, sizeof line);
    CHECK(said == 0 && run(2, 20, 50) == 0 && run(5, 60, 110) == 0);
    CHECK(run(3, 20, 50) == 0);
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) == 1 && has("slow for 3.0 s: 20 fps"));

    /* (another cap: the rate before is learned again, so 40 fps, slow after 60, is this cap's own) */
    fresh(), run(8, 60, 110);
    x = second(40, 110), x.cap = 120;
    for (int i = 0; i < 20; i++) CHECK(slow_stretch_second(&S, &x, line, sizeof line) == 0 && S.nslow == 0);

    /* (the PC slept: no second) */
    fresh(), run(8, 60, 110);
    x = second(60, 110), x.ns = 600000000000LL;
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) == 0 && S.nbefore == 0 && S.nslow == 0);
    /* (a second without a frame, in play, is a slow one) */
    fresh(), run(8, 60, 110);
    CHECK(run(2, 0, 50) + run(2, 60, 110) == 1 && has("slow for 2.0 s: 0 fps"));
    /* (the watching thread held up by a PC that slow: a slow second too, and the ten seconds go by the clock) */
    fresh(), run(8, 60, 110);
    x = second(90, 50), x.ns = 9000000000LL;
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) == 0 && S.nslow == 1);
    CHECK(run(2, 60, 110) == 1 && has("slow for 9.0 s: 10 fps"));
    fresh(), run(8, 60, 110);
    x = second(30, 50), x.ns = 3000000000LL;
    int late = 0;
    for (int i = 0; i < 3; i++) late += slow_stretch_second(&S, &x, line, sizeof line);
    CHECK(late == 0);
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) == 1 && has("slow for 12.0 s so far: 10 fps, 60 before"));
    CHECK(S.nslow == 0 && S.nbefore == 0);
    /* (each reading counts for as long as it covers: eight seconds at 30 % and one at 100 % are 38 %, not 65) */
    fresh(), run(4, 60, 100);
    x = second(480, 130), x.ns = 8000000000LL;
    slow_stretch_second(&S, &x, line, sizeof line);
    x = second(160, 30), x.ns = 8000000000LL;
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) + run(1, 20, 100) + run(2, 60, 110) == 1);
    CHECK(has("slow for 9.0 s: 20 fps, 60 before") && has("the processor's speed 38 % of nominal (120)"));
    /* (longer than the last one said goes by the clock too, and by more than a reading's own few ms) */
    CHECK(run(3, 60, 110) + run(3, 20, 50) + run(2, 60, 110) == 0 && S.unsaid == 1);   /* (3 s after the 9 s one) */
    fresh(), run(8, 60, 110);
    CHECK(run(2, 20, 50) + run(5, 60, 110) == 1);
    x = second(20, 50), x.ns += 5000000;
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) + run(1, 20, 50) + run(5, 60, 110) == 0 && S.unsaid == 1);
    x.ns = 10000000000LL, x.frames = 100;
    CHECK(slow_stretch_second(&S, &x, line, sizeof line) + run(2, 60, 110) == 1);
    /* (the usual rate is known from three seconds on) */
    fresh(), run(2, 60, 110), run(1, 20, 50);
    CHECK(S.nslow == 0 && S.nbefore == 3);
}

static void limits(void) {
    /* (half a minute apart, the next line counting the one left out) */
    fresh(), run(8, 60, 110);
    CHECK(run(3, 20, 50) + run(2, 60, 110) == 1 && !has("more since"));
    CHECK(run(8, 60, 110) + run(3, 20, 50) + run(2, 60, 110) == 0);
    CHECK(run(30, 60, 110) + run(3, 20, 50) + run(2, 60, 110) == 1 && has("; 1 more since the last such line"));
    CHECK(run(40, 60, 110) + run(3, 20, 50) + run(2, 60, 110) == 1 && !has("more since"));
    /* (but a longer one right after a short one is said) */
    fresh(), run(8, 60, 110);
    CHECK(run(2, 30, 50) + run(6, 60, 110) == 1);
    CHECK(run(9, 25, 50) + run(2, 60, 110) == 1 && has("slow for 9.0 s: 25 fps"));
    /* (twenty a run, the last one saying so) */
    fresh(), run(8, 60, 110);
    int said = 0;
    for (int i = 0; i < 60; i++) {
        const int now = run(40, 60, 110) + run(3, 20, 50) + run(2, 60, 110);
        said += now;
        if (now) CHECK(has("the last of these lines") == (said == SLOW_LINES));
    }
    CHECK(said == SLOW_LINES);
}

static void power_and_length(void) {
    /* (the plug pulled: battery and the power mode before are in the line; every value there, the line whole) */
    fresh();
    SlowSecond x = second(60, 110);
    for (int i = 0; i < PC_VALUES; i++) x.pc.v[i] = 1234567;
    x.pc.power_mode = 4;
    for (int i = 0; i < 7; i++) {
        if (i == 6) x.pc.power_mode = 2;   /* (before: the last good second's) */
        slow_stretch_second(&S, &x, line, sizeof line);
    }
    x.frames = 20, x.pc.plugged_in = 0, x.pc.power_mode = 0;
    for (int i = 0; i < 3; i++) slow_stretch_second(&S, &x, line, sizeof line);
    CHECK(run(2, 60, 110) == 1);
    CHECK(has("; on battery (plugged in), power mode battery saver (balanced)"));
    CHECK(strlen(line) < 700 && has("the game's memory in RAM 1234567 MB (1234567)"));
    char small[40];   /* (a line too long for its place is cut, never past it) */
    fresh(), run(8, 60, 110), run(3, 20, 50), run(1, 60, 110);
    x = second(60, 110);
    CHECK(slow_stretch_second(&S, &x, small, sizeof small) == 1 && strlen(small) == sizeof small - 1);
    CHECK(!strcmp(pc_power_mode_name(-1), "not known") && !strcmp(pc_power_mode_name(99), "not known"));
}

static void this_pc(void) {
    /* (this PC: what is known is in its range, and a first reading has no rates) */
    PcReader reader = {0};
    PcReading a, b;
    pc_state_read(&reader, &a);   /* (opens the counters: a slow one) */
    pc_state_read(&reader, &b);
    CHECK(b.v[PC_GAME] >= 0);
    const int64_t from = hos_now_ns();
    CHECK(a.v[PC_GAME] == PC_UNKNOWN && a.v[PC_BUSY] == PC_UNKNOWN && a.v[PC_FAULTS] == PC_UNKNOWN && a.v[PC_SPEED] == PC_UNKNOWN);
    const int64_t until = hos_now_ns() + 300000000LL;
    char *volatile touched = malloc(32 << 20);
    CHECK(touched != NULL);
    for (int i = 0; touched && i < 32 << 20; i += 4096) touched[i] = 1;
    while (hos_now_ns() < until) {}   /* (one thread busy for the third of a second) */
    pc_state_read(&reader, &b);
    const double s = (hos_now_ns() - from) / 1e9;
    free(touched);
    (void)s;
    CHECK(b.game_cpu_ns > a.game_cpu_ns);
    CHECK(b.v[PC_BUSY] <= 100 && b.v[PC_GAME] <= 101 && b.plugged_in >= -1 && b.plugged_in <= 1);
#if defined(_WIN32) || defined(__linux__)
    CHECK(b.v[PC_GAME] > 0 && b.v[PC_GAME_MB] > 0 && b.v[PC_FREE_MB] > 0);
#endif
#ifdef _WIN32
    const double game = (b.game_cpu_ns - a.game_cpu_ns) / 1e7 / s / GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    CHECK(b.v[PC_GAME] < game * 2 + 1 && b.v[PC_GAME] > game / 2 - 1);
    MEMORYSTATUSEX ms = {.dwLength = sizeof ms};
    CHECK(GlobalMemoryStatusEx(&ms) && b.v[PC_FREE_MB] <= ms.ullTotalPhys / 1048576.0);
    CHECK(b.v[PC_SPEED] == PC_UNKNOWN || (b.v[PC_SPEED] > 5 && b.v[PC_SPEED] < 1000));
    CHECK(b.v[PC_FAULTS] * s > 6000);   /* (the 8192 pages above; s a little longer than the reading's own) */
#endif
    for (int i = 0; i < PC_VALUES; i++) printf("%d: %.1f\n", i, b.v[i]);
    printf("plugged in %d, power mode %s\n", b.plugged_in, pc_power_mode_name(b.power_mode));
}

int main(void) {
    stretches();
    drop_inside_a_second();
    shaders();
    not_play();
    limits();
    power_and_length();
    this_pc();
    return LS_DONE();
}
