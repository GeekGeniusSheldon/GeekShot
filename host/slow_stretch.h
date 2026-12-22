/* (longshot, issue 4440) A slow stretch: when the game in play falls well under its own frame rate for a few seconds, one log
   line with what the PC did in it, next to the seconds before it. A processor held back by power or heat, another program
   using it, and memory read back from the disk all look the same from inside the game: every part of the frame takes longer.
   This header is the rule and the line; host/slow_stretch.c watches the game, a second at a time, on a thread of its own.

   A second is slow under three quarters of the rate before it (the last good seconds' mean, the cap and 60 at most): a PC that
   never reaches the cap is measured against itself, and a heavier view at 130 fps after one at 200 is not slow. The rate is
   learned from three seconds in a row with frames in which the renderer made no pipeline and none was under way at the end
   (shaders compiling as play begins, at 9 fps or holding the drawing thread, are not the game's own rate), or from any three
   after a minute of play without a rate, menus and loads left out: some work goes on for longer. A stretch is two slow seconds
   or more, a single better one between them included (a processor held back often swings; one reading of two seconds or more
   is no single second). It ends at two better seconds in a row, or once it is ten seconds long: the slower rate is then what
   the next seconds are measured against. A second with a menu, a movie, the title, a load or the game held in the background
   in it is not play: it ends a stretch, and the rate before is learned again. The seconds before are given without those that
   were partly slow already (under nine tenths of the usual rate): the drop mostly starts inside one.

   Twenty lines a run at most, half a minute apart but for a stretch longer than the last one said; a line counts those left
   out since the one before it. */
#ifndef HOS_SLOW_STRETCH_H
#define HOS_SLOW_STRETCH_H
#include "pc_state.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { SLOW_BEFORE = 5, SLOW_KNOWN = 3, SLOW_LEAST = 2, SLOW_MOST = 10, SLOW_LINES = 20, SLOW_RATE = 60 };   /* (seconds, lines, fps) */
#define SLOW_HELD_NS 60000000000LL
#define SLOW_APART_NS 30000000000LL
#define SLOW_GAP_NS 15000000000LL   /* (a "second" this long: the PC slept. A shorter one: the watching thread ran late, on a PC that slow) */

/* One second of the game: its length (some seconds, when the watching thread ran late), the frames presented in it, the cap,
   whether all of it was play, whether the renderer made a pipeline in it or had one under way at its end, and the PC's reading */
typedef struct SlowSecond {
    int64_t ns;
    int frames, cap, play, building;
    PcReading pc;
} SlowSecond;
typedef struct SlowStretch {
    SlowSecond before[SLOW_BEFORE], slow[SLOW_MOST + 1];   /* (before: a ring, next its oldest once full; slow: two can come at once) */
    SlowSecond better;   /* (has_better: the better second after the slow ones, the stretch's if the next is slow again) */
    int has_better, nbefore, next, nslow, cap;
    int lines, unsaid;                    /* (the lines so far, the stretches left out since the last) */
    int64_t clock_ns, line_ns, said_ns;   /* (the seconds' own clock, its time at the last line, that line's stretch) */
    int64_t unknown_ns;                   /* (the play since the rate was last known) */
} SlowStretch;

static inline int64_t slow_ns(const SlowSecond *s, int n) {
    int64_t ns = 0;
    for (int i = 0; i < n; i++) ns += s[i].ns;
    return ns;
}
static inline double slow_fps(const SlowSecond *s, int n) {
    const int64_t ns = slow_ns(s, n);
    double frames = 0;
    for (int i = 0; i < n; i++) frames += s[i].frames;
    return ns > 0 ? frames * 1e9 / (double)ns : 0;
}
/* (the mean of a value over the seconds that have it, each for as long as it is) */
static inline double slow_mean(const SlowSecond *s, int n, int value) {
    double sum = 0, known = 0;
    for (int i = 0; i < n; i++)
        if (s[i].pc.v[value] >= 0) sum += s[i].pc.v[value] * (double)s[i].ns, known += (double)s[i].ns;
    return known > 0 ? sum / known : PC_UNKNOWN;
}
/* (the stretch is as long as one gets: ten seconds by the clock, or ten readings) */
static inline int slow_full(const SlowStretch *s) {
    return s->nslow >= SLOW_MOST || slow_ns(s->slow, s->nslow) >= SLOW_MOST * 1000000000LL;
}

/* (the usual rate for the seconds before: their second best, the cap and 60 at most) */
static inline double slow_usual(const SlowStretch *s) {
    double best = 0, second = 0;
    for (int i = 0; i < s->nbefore; i++) {
        const double fps = slow_fps(&s->before[i], 1);
        if (fps > best) second = best, best = fps;
        else if (fps > second) second = fps;
    }
    const double top = s->cap < SLOW_RATE ? s->cap : SLOW_RATE;
    return second < top ? second : top;
}

typedef struct SlowText {
    char *at;
    size_t left;
} SlowText;
static inline void slow_put(SlowText *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(t->at, t->left, fmt, ap);
    va_end(ap);
    const size_t used = n < 0 ? 0 : (size_t)n < t->left ? (size_t)n : t->left - 1;
    t->at += used, t->left -= used;
}
static inline const char *slow_plugged(int plugged_in) {
    return plugged_in < 0 ? "battery or plugged in not known" : plugged_in ? "plugged in" : "on battery";
}
static inline void slow_line(const SlowStretch *s, char *line, size_t cap) {
    static const struct { const char *what, *unit; } values[PC_VALUES] = {
        [PC_SPEED] = {"the processor's speed", " % of nominal"}, [PC_BUSY] = {"all processors busy", " %"},
        [PC_GAME] = {"by the game", " %"}, [PC_FAULTS] = {"the game's page faults", " a second"},
        [PC_DISK_IN] = {"read into memory from the disk", " MB a second"}, [PC_FREE_MB] = {"free memory", " MB"},
        [PC_GAME_MB] = {"the game's memory in RAM", " MB"}};
    SlowText t = {line, cap};
    SlowSecond good[SLOW_BEFORE];   /* (oldest first; at least two of the three or more there are) */
    int ngood = 0;
    for (int i = SLOW_BEFORE - s->nbefore; i < SLOW_BEFORE; i++) {
        const SlowSecond *b = &s->before[(s->next + i) % SLOW_BEFORE];
        if (slow_fps(b, 1) >= 0.9 * slow_usual(s)) good[ngood++] = *b;
    }
    slow_put(&t, "vi: slow for %.1f s%s: %.0f fps, %.0f before. The PC in it (and before it):", slow_ns(s->slow, s->nslow) / 1e9,
             slow_full(s) ? " so far" : "", slow_fps(s->slow, s->nslow), slow_fps(good, ngood));
    for (int i = 0; i < PC_VALUES; i++) {
        const double in = slow_mean(s->slow, s->nslow, i), was = slow_mean(good, ngood, i);
        slow_put(&t, "%s %s ", i ? "," : "", values[i].what);
        if (in < 0) slow_put(&t, "not known");
        else if (was < 0) slow_put(&t, "%.0f%s", in, values[i].unit);
        else slow_put(&t, "%.0f%s (%.0f)", in, values[i].unit, was);
    }
    const PcReading *in = &s->slow[s->nslow - 1].pc, *was = &good[ngood - 1].pc;
    slow_put(&t, "; %s", slow_plugged(in->plugged_in));
    if (was->plugged_in != in->plugged_in) slow_put(&t, " (%s)", slow_plugged(was->plugged_in));
    slow_put(&t, ", power mode %s", pc_power_mode_name(in->power_mode));
    if (was->power_mode != in->power_mode) slow_put(&t, " (%s)", pc_power_mode_name(was->power_mode));
    if (s->unsaid) slow_put(&t, "; %d more since the last such line", s->unsaid);
    if (s->lines + 1 == SLOW_LINES) slow_put(&t, " (the last of these lines in this run)");
}
/* (the stretch over: its line, when it is long enough and one may be written) */
static inline int slow_end(SlowStretch *s, char *line, size_t cap) {
    const int64_t ns = slow_ns(s->slow, s->nslow);   /* (by the clock: on a PC that slow one reading may be for some seconds) */
    const int long_enough = s->nslow >= SLOW_LEAST || ns >= SLOW_LEAST * 1000000000LL;
    const int say = long_enough && s->lines < SLOW_LINES &&
                    (!s->lines || s->clock_ns - s->line_ns >= SLOW_APART_NS || ns - s->said_ns >= 500000000LL);
    if (say) slow_line(s, line, cap), s->lines++, s->line_ns = s->clock_ns, s->said_ns = ns, s->unsaid = 0;
    else if (long_enough) s->unsaid++;
    s->nslow = s->has_better = 0;
    return say;
}
static inline void slow_good(SlowStretch *s, const SlowSecond *x) {
    s->before[s->next] = *x;
    s->next = (s->next + 1) % SLOW_BEFORE;
    if (s->nbefore < SLOW_BEFORE) s->nbefore++;
    if (s->nbefore >= SLOW_KNOWN) s->unknown_ns = 0;
}
/* The game's next second. 1: a stretch ended with it, and line is its log line */
static inline int slow_stretch_second(SlowStretch *s, const SlowSecond *x, char *line, size_t cap) {
    s->clock_ns += x->ns > 0 ? x->ns : 0;
    if (!x->play || x->ns <= 0 || x->ns >= SLOW_GAP_NS || x->cap != s->cap) {
        const int said = slow_end(s, line, cap);
        s->nbefore = s->next = 0, s->cap = x->cap;
        return said;
    }
    if (s->nbefore < SLOW_KNOWN) {   /* (no stretch is open: one needs the rate known) */
        s->unknown_ns += x->ns;
        if ((x->building || !x->frames) && s->unknown_ns <= SLOW_HELD_NS) return s->nbefore = s->next = 0;
    }
    const double was = slow_fps(s->before, s->nbefore), top = x->cap < SLOW_RATE ? x->cap : SLOW_RATE, usual = was < top ? was : top;
    if (s->nbefore >= SLOW_KNOWN && slow_fps(x, 1) < 0.75 * usual) {
        if (s->has_better) s->slow[s->nslow++] = s->better, s->has_better = 0;
        s->slow[s->nslow++] = *x;
        if (!slow_full(s)) return 0;
        const int said = slow_end(s, line, cap);
        s->nbefore = s->next = 0;
        return said;
    }
    if (s->nslow && !s->has_better && x->ns < SLOW_LEAST * 1000000000LL) return s->better = *x, s->has_better = 1, 0;
    const SlowSecond better = s->better;
    const int two = s->has_better, said = slow_end(s, line, cap);
    if (two) slow_good(s, &better);
    slow_good(s, x);
    return said;
}

/* The game's presenting thread, at each present (host/nn_vi.c): the cap, and whether play is on screen. A few relaxed stores */
void hos_slow_stretch_present(int cap, int play);
/* The watching thread started (host/hos_main.c), once */
void hos_slow_stretch_start(void);
#endif
