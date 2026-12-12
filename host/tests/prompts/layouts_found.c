/* Where the prompts find the game's layouts while it runs (host/prompts.c find_layouts): a copy is taken once unpacked whole
   (its last bytes there) at two looks in a row, with the most runs served, as the second look finds them; a header alone
   not, while tries remain; once out, the copy with the header. Found once, not searched again. argv[1]: the case. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
static char said[256];
static void hos_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vsnprintf(said, sizeof said, fmt, ap); va_end(ap); }
enum { WINDOW = 1 << 22 };
static uint8_t window[WINDOW];   /* (guest addresses: offsets into it, from 0x1000) */
static void *hos_guest_range(uint64_t a, uint64_t n) {
    return a >= 0x1000 && a < WINDOW && n <= WINDOW - a ? window + a : NULL;
}
static int64_t clock_ns;
static int64_t hos_now_ns(void) { return clock_ns; }
static int hos_regions(uint64_t (*out)[2], int cap) {   /* (two regions: 0x10000.. and 0x200000..) */
    (void)cap;
    out[0][0] = 0x10000, out[0][1] = 0x100000;
    out[1][0] = 0x200000, out[1][1] = 0x300000;
    return 2;
}
static struct { int known; } tex;
static const void *lay_src;
static int game_prompts_textures_found(uint32_t *found) { if (found) *found = 0; return 0; }
static struct { uint64_t base, size; size_t nranges; } published;
static void game_prompts_layouts_found(const void *src, uint64_t base, uint64_t n, const uint32_t (*ranges)[2], size_t kept) {
    if (!src || (kept && (!ranges || ranges[0][0] != 100 || ranges[0][1] != 2))) abort();
    published.base = base;
    published.size = n;
    published.nranges = kept;
}
#include "cut/prompts_run_type.inc"
 GamePromptsRun;
typedef GamePromptsRun Run;
#include "cut/prompts_layout_type.inc"
} Layout;
static Layout lay_start;
static uint8_t lay_head[32];
static uint64_t lay_n;
static uint8_t lay_tail[64];
static size_t lay_tail_n;
#include "cut/prompts_find_layouts.inc"
#include "c_check.h"
enum { N = 4096, EARLY = 0x10000, LATE = 0x200000 };
static uint8_t file[N];
static const uint8_t ring[2] = {0xa0, 0x42};
/* the runs served: runs of them, at 100, 200, 300 */
static void serve(int runs) {
    lay_src = file;
    memset(&published, 0, sizeof published);
    lay_start.n = (size_t)runs;
    lay_start.runs = (Run *)calloc(3, sizeof(Run));
    for (int r = 0; r < runs; r++) lay_start.runs[r].off = 100 * (r + 1), lay_start.runs[r].len = 2, lay_start.runs[r].data = ring;
    memcpy(lay_head, file, sizeof lay_head);
    memcpy(lay_tail, file + N - sizeof lay_tail, sizeof lay_tail);
    lay_tail_n = sizeof lay_tail;
    (void)lay_tail_n;   /* stock discovery does not read a tail sample */
    lay_n = N;
    said[0] = 0;
}
/* a copy of the file at a: whole (with the runs served) or its header alone (the game still unpacking it) */
static void copy(uint64_t a, int whole, int runs) {
    memset(window + a, 0, N);
    memcpy(window + a, file, whole ? N : sizeof lay_head);
    if (whole)
        for (int r = 0; r < runs; r++) memcpy(window + a + 100 * (r + 1), ring, 2);
}
static void tick(void) { clock_ns += 2000000001; find_layouts(); }
static void case_found(void) {

    /* 1: the header alone at the first look: not taken; the copy whole at the next: taken, every run kept */
    serve(3);
    copy(EARLY, 0, 3);
    tick();
    CHECK(published.base == 0);
    copy(EARLY, 1, 3);
    tick();
    CHECK(published.base == 0);   /* (unpacked just now, maybe: at the next look) */
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 3);
    CHECK(published.size == N);
    /* found: the runs served let go, and not searched again when live_layouts lets the layouts go */
    CHECK(lay_n == 0 && lay_start.runs == NULL && lay_start.n == 0);
    published.base = 0;
    tick();
    CHECK(published.base == 0);
}
static void case_later(void) {

    /* 2: the header alone in the first region, the copy whole in a later one: the whole one */
    serve(3);
    copy(EARLY, 0, 3);
    copy(LATE, 1, 3);
    tick();
    tick();
    CHECK(published.base == LATE);
    CHECK(published.nranges == 3);
}
static void case_changed(void) {

    /* 3: unpacked whole, one run changed by the game since: taken at the second look, with the two runs still served */
    serve(3);
    copy(EARLY, 1, 3);
    window[EARLY + 300] = 0x11;
    tick();
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 2);
    CHECK(strstr(said, "1 of the layouts' 3 runs served") != NULL);
}
static void case_none(void) {

    /* 4: no run served (the Switch face, the default controls), the header alone: not taken; unpacked: taken */
    serve(0);
    copy(EARLY, 0, 0);
    tick();
    CHECK(published.base == 0);
    copy(EARLY, 1, 0);
    tick();
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 0);
}
static void case_tries(void) {

    /* 5: never unpacked whole: the tries run out, then the copy with the header is taken with no run kept */
    serve(3);
    copy(EARLY, 0, 3);
    for (int i = 0; i < 29; i++) tick();
    CHECK(published.base == 0);
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 0);
    CHECK(strstr(said, "3 of the layouts' 3 runs served are no longer as served") != NULL);
}
static void case_missed_look(void) {

    serve(3);
    copy(EARLY, 1, 3);
    tick();
    CHECK(published.base == 0);
    copy(EARLY, 0, 3);   /* the first copy vanished and the address is reused */
    tick();
    CHECK(published.base == 0);
    copy(EARLY, 1, 3);
    tick();
    CHECK(published.base == 0);   /* the replacement copy needs its own second look */
    window[EARLY + 200] = 0x55;
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 2);
}
static void case_moved(void) {

    /* 6: unpacked whole at a look, a run made a pointer by the game before the next: taken without that run */
    serve(3);
    copy(EARLY, 1, 3);
    tick();
    CHECK(published.base == 0);
    window[EARLY + 200] = 0x55;
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 2);
}
static void case_no_tail(void) {

    /* 7: no last bytes to go by (a run over them, or padding): with no run served, no copy is known whole, so the one with
       the header is taken once the tries are out; with runs served, the copy with every one of them is */
    serve(0);
    lay_tail_n = 0;
    copy(EARLY, 1, 0);
    for (int i = 0; i < 29; i++) tick();
    CHECK(published.base == 0);
    tick();
    CHECK(published.base == EARLY);
}
static void case_no_tail_runs(void) {

    serve(3);
    lay_tail_n = 0;
    copy(EARLY, 0, 3);
    tick();
    tick();
    CHECK(published.base == 0);
    copy(EARLY, 1, 3);
    tick();
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 3);
}
int main(int argc, char **argv) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "found")) case_found();
    if (!strcmp(argv[1], "later")) case_later();
    if (!strcmp(argv[1], "changed")) case_changed();
    if (!strcmp(argv[1], "none")) case_none();
    if (!strcmp(argv[1], "tries")) case_tries();
    if (!strcmp(argv[1], "missed_look")) case_missed_look();
    if (!strcmp(argv[1], "moved")) case_moved();
    if (!strcmp(argv[1], "no_tail")) case_no_tail();
    if (!strcmp(argv[1], "no_tail_runs")) case_no_tail_runs();
    return LS_DONE();
}
