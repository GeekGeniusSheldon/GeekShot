/* pad_sdl.c's trigger_pull (#2327): a trigger presses only once it has read let go for a second since its pad opened (a
   receiver whose triggers read held for good, or let go only now and then, never does), and the log says which, once. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "c_check.h"
#include "cut/pad_trigger.inc"   /* (HOS_PAD_TRIGGER_PRESSED: the press point the threshold case checks) */
#include "cut/pad_axes_enum.inc"
;
#define HOS_PAD_LTRIGGER 15
#define HOS_PAD_RTRIGGER 16
#define LT (1ULL << HOS_PAD_LTRIGGER)
#define RT (1ULL << HOS_PAD_RTRIGGER)
enum { HOS_LOG_ERROR, HOS_LOG_WARN, HOS_LOG_INFO, HOS_LOG_DEBUG, HOS_LOG_TRACE };
static struct {
    void *gc;
    unsigned rested;
    signed char held[4];
    int64_t opened_ns, trig_held_ns[2], trig_rest_ns[2];
    uint8_t trig_said, trig_changes[2];
} pads[1];
static int16_t axis[AX_RT + 1];
static int16_t hos_sdl_pad_axis(void *gc, int a) { (void)gc; return axis[a]; }
static const char *hos_sdl_pad_name(void *gc) { (void)gc; return "Retro Controller"; }
static char said[16][256], dbg[32][256];
static int said_n, dbg_n;
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (said_n < 16) vsnprintf(said[said_n], sizeof said[0], fmt, ap);
    said_n++;
    va_end(ap);
}
static void hos_log_at(int level, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (level == HOS_LOG_DEBUG && dbg_n < 32) vsnprintf(dbg[dbg_n], sizeof dbg[0], fmt, ap);
    dbg_n += level == HOS_LOG_DEBUG;
    va_end(ap);
}
#include "cut/trigger_pull.inc"
static int64_t clock_ns = 1000000000LL;
static uint64_t poll(int lt, int rt) {   /* (one poll, 4 ms after the last: the trigger bits) */
    const int i = 0;
    void *gc = NULL;
    uint64_t b = 0;
    const int64_t now = clock_ns;
    clock_ns += 4000000;
    axis[AX_LT] = (int16_t)lt, axis[AX_RT] = (int16_t)rt;
#include "cut/trigger_bits.inc"
    (void)i, (void)gc, (void)now;
    return b;
}
static uint64_t hold(int lt, int rt, int ms) {
    uint64_t b = 0;
    for (int n = 0; n < ms / 4; n++) b = poll(lt, rt);
    return b;
}
static void open_pad(void) {
    memset(pads, 0, sizeof pads);
    pads[0].opened_ns = clock_ns;
    said_n = dbg_n = 0;
}
#define SAID(k, text) (said_n > (k) && strstr(said[k], text) != NULL)
#define DBG(k, text) (dbg_n > (k) && strstr(dbg[k], text) != NULL)
int main(void) {
    open_pad(); CHECK(hold(16384, 16384, 10000) == 0);   /* (held from the start) */
    open_pad(); CHECK(hold(32767, 32767, 10000) == 0);
    open_pad(); CHECK(poll(0, 0) == 0); CHECK(hold(16384, 16384, 10000) == 0);   /* (#2327: let go a moment as it opens) */
    open_pad(); CHECK(hold(0, 0, 40) == 0); CHECK(hold(16447, 16447, 60000) == 0);   /* (the reporter's log) */
    open_pad();   /* (let go 4 ms every 2 s, then half a second once) */
    for (int k = 0; k < 10; k++) CHECK(poll(0, 0) == 0 && hold(16384, 16384, 2000) == 0);
    CHECK(hold(0, 0, 500) == 0);
    CHECK(hold(16384, 16384, 2000) == 0);
    open_pad();   /* (at rest as it opens: counts after a second) */
    CHECK(hold(0, 0, 1100) == 0);
    CHECK(poll(30000, 0) == LT && poll(0, 32767) == RT && poll(32767, 32767) == (LT | RT) && poll(0, 0) == 0);
    CHECK(hold(32767, 0, 60000) == LT);
    open_pad();   /* (a pull in the first second waits) */
    CHECK(hold(0, 0, 500) == 0 && poll(30000, 0) == 0 && hold(0, 0, 1100) == 0 && poll(30000, 0) == LT);
    open_pad();   /* (the threshold) */
    CHECK(hold(8000, 8000, 1100) == 0 && poll(8000, 8001) == RT && poll(8001, 8000) == LT);
    open_pad();   /* (held as it opens, then let go a second) */
    CHECK(hold(32767, 0, 2000) == 0 && hold(0, 0, 1100) == 0 && poll(32767, 0) == LT);
    open_pad();   /* (each trigger on its own; the sticks' rest bits untouched) */
    CHECK(hold(16384, 0, 1100) == 0 && poll(16384, 25000) == RT && hold(16384, 0, 10000) == 0);
    CHECK((pads[0].rested & 0xFu) == 0);
    open_pad(); CHECK(hold(16384, 16384, 2000) == 0);
    /* the log: not counting at 3 s, said once each with the name and reading */
    open_pad();
    CHECK(poll(0, 0) == 0 && hold(16384, 16384, 2900) == 0 && said_n == 0);
    CHECK(hold(16384, 16384, 200) == 0 && said_n == 2);
    CHECK(SAID(0, "\"Retro Controller\": its left trigger reads 16384 of 32767 and has not read let go for a second"));
    CHECK(SAID(1, "its right trigger reads 16384 of 32767"));
    CHECK(hold(16384, 16384, 60000) == 0 && said_n == 2);
    CHECK(hold(0, 16384, 996) == 0 && said_n == 2);
    CHECK(hold(0, 16384, 100) == 0 && said_n == 3);
    CHECK(SAID(2, "its left trigger has read let go for a second (0 of 32767): it counts from now"));
    CHECK(poll(30000, 16384) == LT && hold(0, 16384, 1000) == 0 && said_n == 3);
    open_pad();   /* (at rest, and pulls under 30 s: nothing) */
    CHECK(hold(0, 0, 5000) == 0 && hold(30000, 0, 10000) == LT && hold(0, 20000, 29000) == RT && hold(0, 0, 1000) == 0);
    CHECK(said_n == 0);
    CHECK(hold(0, 25000, 30100) == RT && said_n == 1);   /* (held 30 s: once) */
    CHECK(SAID(0, "its right trigger has read held (25000 of 32767) for 30 s without a break"));
    CHECK(hold(0, 25000, 60000) == RT && hold(0, 0, 100) == 0 && hold(0, 25000, 31000) == RT && said_n == 1);
    open_pad();   /* (debug: first readings, then changes, nine at most) */
    CHECK(poll(0, 0) == 0 && dbg_n == 2);
    CHECK(DBG(0, "\"Retro Controller\": its left trigger reads 0 of 32767 (let go), 0.000 s after it was opened"));
    CHECK(DBG(1, "its right trigger reads 0 of 32767 (let go), 0.000 s"));
    CHECK(poll(16384, 0) == 0 && dbg_n == 3 && DBG(2, "its left trigger reads 16384 of 32767 (held), 0.004 s after it was opened"));
    CHECK(hold(16384, 0, 1000) == 0 && dbg_n == 3);
    for (int k = 0; k < 20; k++) poll(0, 0), poll(16384, 0);
    CHECK(dbg_n == 10);
    return LS_DONE();
}
