"""Game-free: where the button prompts find the game's layouts (host/prompts.c find_layouts), for a change while it runs. The
layouts are served before the textures, so the search can run while the game is still unpacking them: their header is there
before the rest. A copy is taken once it is unpacked whole (the file's last bytes there) at two looks in a row (the game
makes its offsets pointers once it has unpacked them): the one with the most runs served, the runs as the second look finds
them, also when the game changed some of them since; one with the header alone is not, while tries remain (looked at again
in 2 s), also with no run served at all (the Switch face, the default controls), nor one whose last bytes tell nothing with
no run served; once the tries are out, the copy with the header with the most runs served, with the runs still there. Once
found it is not searched again (the runs served let go) when the game lets the layouts go. Before, the first copy with the header was taken and every run served
dropped: a new face or new controls changed the Talk ring and the ocarina hint only at the next start.

python -I -B tests/test_prompt_layouts_found.py [--cc gcc]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import compiler_command, parse_compiler
from srccut import block

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


HARNESS = r'''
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
%(run)s
%(layout)s
%(free)s
static Layout lay_start;
static uint8_t lay_head[32];
static uint64_t lay_n;
static uint8_t lay_tail[64];
static size_t lay_tail_n;
%(as_served)s
%(run_here)s
%(runs_as_served)s
%(unpacked)s
%(find)s
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%%d %%s\n", __LINE__, #x); return 1; } } while (0)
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
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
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
    printf("ok\n");
    return 0;
}
'''

LATER = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    /* 2: the header alone in the first region, the copy whole in a later one: the whole one */
    serve(3);
    copy(EARLY, 0, 3);
    copy(LATE, 1, 3);
    tick();
    tick();
    CHECK(published.base == LATE);
    CHECK(published.nranges == 3);
    printf("ok\n");
    return 0;
}
'''

CHANGED = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    /* 3: unpacked whole, one run changed by the game since: taken at the second look, with the two runs still served */
    serve(3);
    copy(EARLY, 1, 3);
    window[EARLY + 300] = 0x11;
    tick();
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 2);
    CHECK(strstr(said, "1 of the layouts' 3 runs served") != NULL);
    printf("ok\n");
    return 0;
}
'''

NONE = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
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
    printf("ok\n");
    return 0;
}
'''

LAST = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    /* 5: never unpacked whole: the tries run out, then the copy with the header is taken with no run kept */
    serve(3);
    copy(EARLY, 0, 3);
    for (int i = 0; i < 29; i++) tick();
    CHECK(published.base == 0);
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 0);
    CHECK(strstr(said, "3 of the layouts' 3 runs served are no longer as served") != NULL);
    printf("ok\n");
    return 0;
}
'''

MISSED_LOOK = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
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
    printf("ok\n");
    return 0;
}
'''


MOVED = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    /* 6: unpacked whole at a look, a run made a pointer by the game before the next: taken without that run */
    serve(3);
    copy(EARLY, 1, 3);
    tick();
    CHECK(published.base == 0);
    window[EARLY + 200] = 0x55;
    tick();
    CHECK(published.base == EARLY);
    CHECK(published.nranges == 2);
    printf("ok\n");
    return 0;
}
'''

NOTAIL = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
    /* 7: no last bytes to go by (a run over them, or padding): with no run served, no copy is known whole, so the one with
       the header is taken once the tries are out; with runs served, the copy with every one of them is */
    serve(0);
    lay_tail_n = 0;
    copy(EARLY, 1, 0);
    for (int i = 0; i < 29; i++) tick();
    CHECK(published.base == 0);
    tick();
    CHECK(published.base == EARLY);
    printf("ok\n");
    return 0;
}
'''

NOTAIL_RUNS = r'''
int main(void) {
    for (int i = 0; i < N; i++) file[i] = (uint8_t)(i * 7 + 1);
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
    printf("ok\n");
    return 0;
}
'''

LIVE_ONLY = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define MAX_PATH 260
typedef long LONG;
enum { PART_TEXTURES, PART_LAYOUTS, PART_FONT, PARTS, BINDS = 4, BUTTON_BINDS = 4 };
enum { HOS_PROMPTS_LIVE_TEXTURES = 1, HOS_PROMPTS_LIVE_LAYOUTS = 2, HOS_PROMPTS_LIVE_TEXTS = 4, HOS_PROMPTS_LIVE_ALL = 7 };
static struct { uint32_t found; } tex;
static uint64_t layout_at;
static uint64_t game_prompts_layouts_at(void) { return layout_at; }
static uint64_t game_prompts_font_at(void) { return 0; }
static int game_prompts_textures_found(uint32_t *found) { if (found) *found = 0; return 0; }
static void game_prompts_now(int face, const int *bind) { (void)face; (void)bind; }
static uint64_t lay_n;
static volatile LONG romfs_state[3] = {3, 3, 2};
static const void *startup_guide;
static int live_face_now, live_bind_now[BINDS], part_face[PARTS], part_bind[PARTS][BINDS];
static int served_face[PARTS], served_bind[PARTS][BINDS];
static int chosen_face = 1, written_face = -1, chosen_binding, written_binding = -1;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG expected) { LONG old = *p; if (old == expected) *p = v; return old; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG old = *p; *p = v; return old; }
static int64_t hos_now_ns(void) { static int64_t now; return now += 200000000; }
static void find_layouts(void) {}
static void hos_prompts_current_binds(int *bind) {
    memset(bind, 0, BINDS * sizeof *bind); bind[0] = chosen_binding;
}
static int live_face(void) { return chosen_face; }
static int setup(char *dir, size_t n, int *start) { (void)dir; (void)n; (void)start; return 1; }
static void texture_bin(const char *dir, int face) { (void)dir; (void)face; }
static void live_textures(const char *dir, int face, const int *bind, int n64) { (void)dir; (void)face; (void)bind; (void)n64; }
static int tex_n64_part, tex_n64_served;   /* (the Ocarina controls row the textures show: Switch 2 here) */
static int ocarina_n64(void) { return 0; }
static void live_layouts(const char *dir, int face, const int *bind) {
    (void)dir; written_face = face; written_binding = bind[0];
}
static void live_font(const char *dir, int face, const int *bind) { (void)dir; (void)face; (void)bind; }
%(parts_live)s
%(live_update)s
int main(void) {
    layout_at = 0x10000; /* found, search closed; textures and font supplied by a mod */
    if (hos_prompts_live_parts() != HOS_PROMPTS_LIVE_ALL) return 1;
    hos_prompts_live();
    if (written_face != 1 || part_face[PART_LAYOUTS] != 1) return 1;
    chosen_face = 2;
    hos_prompts_live();
    if (written_face != 2 || part_face[PART_LAYOUTS] != 2) return 1;
    startup_guide = &layout_at;
    if (hos_prompts_live_parts() != 0) return 1;
    chosen_binding = 3;
    hos_prompts_live();
    if (written_face != 2 || written_binding != 3) return 1;
    puts("ok");
    return 0;
}
'''


STREAMED_TAIL = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
%(run)s
static uint8_t lay_head[32], lay_tail[64];
static size_t recorded;
static uint64_t game_prompts_base_size(const void *base) { (void)base; return 256; }
static int game_prompts_base_at(const void *base, uint64_t off, void *out, uint64_t n) {
    if (off != 192 || n > recorded) return 0;
    memcpy(out, base, (size_t)n);
    return 1;
}
%(in_runs)s
%(read_tail)s
int main(void) {
    uint8_t sample[64] = {0};
    recorded = sizeof sample;
    const Run overlaps = {.off = 203, .len = 4};
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == 0);  /* padding */
    sample[1] = 1;
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == sizeof lay_tail && lay_tail[1] == 1);
    assert(read_layout_tail(sample, &overlaps, 1, lay_tail) == 0);
    recorded = 0;  /* old base without the tail signature */
    assert(read_layout_tail(sample, NULL, 0, lay_tail) == 0);
    puts("ok");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc")
    a = p.parse_args()
    cc = parse_compiler(a.cc) if a.cc else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    src = (ROOT / "host" / "prompts.c").read_text(encoding="utf-8")
    header = (ROOT / "game" / "game.h").read_text(encoding="utf-8")
    run = block(header, "typedef struct GamePromptsRun ") + " GamePromptsRun;\ntypedef GamePromptsRun Run;"
    layout = src[src.index("typedef struct {\n    Run *runs;"):src.index("} Layout;") + len("} Layout;")]
    parts = {
        "run": run, "layout": layout,
        "free": block(src, "static void layout_free("),
        "as_served": block(src, "static int run_as_served("),
        "run_here": block(src, "static int run_here(") if "static int run_here(" in src else "",
        "runs_as_served": block(src, "static size_t runs_as_served(") if "static size_t runs_as_served(" in src else "",
        "unpacked": block(src, "static int unpacked(") if "static int unpacked(" in src else "",
        "find": block(src, "static void find_layouts("),
        "parts_live": "\n".join((block(src, "static int live_parts(void) {"),
                                  block(src, "int hos_prompts_live_parts(void) {"))),
        "live_update": block(src, "void hos_prompts_live(void) {"),
    }
    first = HARNESS % parts
    head = first[:first.index("int main(void) {")]
    cases = (("found", first), ("later", head + LATER), ("changed", head + CHANGED), ("none", head + NONE), ("tries", head + LAST),
             ("missed look", head + MISSED_LOOK), ("moved", head + MOVED),
             ("no tail", head + NOTAIL), ("no tail, runs", head + NOTAIL_RUNS),
             ("layouts only", LIVE_ONLY % parts))
    if "static size_t read_layout_tail(" in src:
        cases += (("streamed tail", STREAMED_TAIL % {
            "run": run,
            "in_runs": block(src, "static int in_runs("),
            "read_tail": block(src, "static size_t read_layout_tail("),
        }),)
    with tempfile.TemporaryDirectory() as tmp:
        for name, text in cases:
            c, exe = Path(tmp) / (name.replace(" ", "_").replace(",", "") + ".c"), Path(tmp) / (name.replace(" ", "_").replace(",", "") + ".exe")
            c.write_text(text, encoding="utf-8")
            subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(ROOT / "host"), str(c), "-o", str(exe)],
                           check=True)
            out = subprocess.run([str(exe)], capture_output=True, text=True)
            check(out.returncode == 0 and out.stdout.strip() == "ok", "%s: %s" % (name, (out.stderr or out.stdout).strip()))
    print("ok: a copy still being unpacked is not taken (also with no run served), the whole one is at the next look, also in "
          "a later region and with a run the game changed, before or between the looks; with no last bytes to go by, by its "
          "runs; once the tries are out, the copy with the header, the runs still there; found once, not searched again")


if __name__ == "__main__":
    main()
