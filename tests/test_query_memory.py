"""svcQueryMemory answers for the image module by module, as the kernel does (host/hos_svc.c query_memory).

The whole image used to be one executable region. A mod's code module finds the game's main the way it does on a
console: it asks for the region of its own address and walks down, region by region, to the executable one that is
long enough and starts with main's header. With one region for everything that walk meets the image's first module
and gives up. The lift writes each module's regions into gen/image.c (builder/crates/lift image_c, from the image's
modules): .text (code, r-x), .rodata (code, r--), .data with the .bss (mutable code, rw-). The runtime copies that
table at load (host/game_module.c) and query_memory answers from it.

The fixture runs the real code cut from the source (image_region, query_memory) over a made-up image of three modules
(a loader, a "main" and a mod's module after it) and a table as the lift writes it:
- every address of the image gets its own module's segment: start, size, state and permission;
- the walk a module does (from its own address down, at most 96 regions) ends at main's .text;
- an address of the image no region holds, and every address with HOS_QUERY_MEMORY_OLD=1, gets the whole image as before;
- the stack, the heap, the system region and free memory answer as before.
Broken variants (one region for everything, .data reported as code, a region one byte short, only the first region
looked at) must fail.

python -I tests/test_query_memory.py [--cc COMPILER]   (--cc, else CC, else gcc or clang)
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))  # (python -I leaves the check's own folder off the path)
from srccut import block  # noqa: E402
from compiler_command import compiler_command, parse_compiler  # noqa: E402

REGION = "static int image_region(uint64_t addr, uint64_t *base, uint64_t *size, uint32_t *state, uint32_t *perm) {"
QUERY = "static void query_memory(uint64_t out, uint64_t addr) {"


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


FIXTURE = r'''#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
/* a made-up image: a loader, "main" and a mod's module after it, each .text, .rodata, .data with .bss; then a hole */
#define BASE 0x80000000ULL
#define MAIN (BASE + 0x3000)
#define MOD (BASE + 0x23000)
static const uint64_t hos_image_base = BASE, hos_image_end = BASE + 0x27000;
static const int hos_region_count = 9;
static const uint64_t hos_region_addr[] = {BASE, BASE + 0x1000, BASE + 0x2000, MAIN, MAIN + 0x10000, MAIN + 0x18000, MOD, MOD + 0x1000, MOD + 0x2000};
static const uint64_t hos_region_size[] = {0x1000, 0x1000, 0x1000, 0x10000, 0x8000, 0x8000, 0x1000, 0x1000, 0x1000};
static const unsigned char hos_region_perm[] = {5, 1, 3, 5, 1, 3, 5, 1, 3};
#define HOS_HEAP_BASE 0x1000000000ULL
#define HOS_SYSTEM_BASE 0x01000000ULL
#define HOS_SYSTEM_END 0x07000000ULL
#define HOS_GUEST_SPACE (1ULL << 39)
static uint64_t hos_heap_size = 0x200000;
typedef struct HosThread HosThread;
static HosThread *hos_self(void) { return NULL; }
static void hos_thread_stack(HosThread *t, uint64_t *base, uint64_t *size) { (void)t; *base = 0x02000000; *size = 0x100000; }
static void hos_output_boot_region(uint64_t *addr, uint64_t *size) { *addr = 0; *size = 0; }
static uint8_t info[0x28], image[0x27000];   /* (the answer; the image's bytes, for the header word a module reads) */
#define OUT 0x10ULL
static void *guest(uint64_t a) { return a >= BASE ? (void *)(image + (a - BASE)) : (void *)(info + (a - OUT)); }
#define GP(a) guest(a)
#define G64(a) (*(uint64_t *)GP(a))
#define G32(a) (*(uint32_t *)GP(a))

@REGION@
@QUERY@

static void ask(uint64_t addr, uint64_t base, uint64_t size, uint32_t state, uint32_t perm) {
    memset(info, 0xEE, sizeof info);
    query_memory(OUT, addr);
    uint64_t b, s;
    uint32_t st, at, pm;
    memcpy(&b, info, 8); memcpy(&s, info + 8, 8); memcpy(&st, info + 16, 4); memcpy(&at, info + 20, 4); memcpy(&pm, info + 24, 4);
    if (b != base || s != size || st != state || pm != perm || at != 0) {
        fprintf(stderr, "FAIL: %#llx -> %#llx +%#llx state %u perm %u, expected %#llx +%#llx state %u perm %u\n", (unsigned long long)addr,
                (unsigned long long)b, (unsigned long long)s, st, pm, (unsigned long long)base, (unsigned long long)size, state, perm);
        exit(1);
    }
}

/* what a mod's module does at its start: from its own address down, to the executable region of at least `least` bytes
   whose word at +4 is main's (the offset of its MOD0 header); the region's start, or 0 after 96 regions */
static uint64_t find_main(uint64_t from, uint64_t least, uint32_t word) {
    uint64_t at = from;
    for (int i = 0; i < 96; i++) {
        query_memory(OUT, at);
        uint64_t b, s;
        uint32_t pm;
        memcpy(&b, info, 8); memcpy(&s, info + 8, 8); memcpy(&pm, info + 24, 4);
        if (pm == 5 && s >= least && b >= BASE && G32(b + 4) == word) return b;
        if (!b) return 0;
        at = b - 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    const int whole = atoi(argv[1]);   /* 1: HOS_QUERY_MEMORY_OLD is set for this run */
    const uint32_t word = 0x1005c;
    memcpy(image + (MAIN - BASE) + 4, &word, 4);
    const uint32_t other = 0x2020;
    memcpy(image + 4, &other, 4);
    memcpy(image + (MOD - BASE) + 4, &other, 4);
    if (whole) {
        ask(MAIN + 0x40, BASE, 0x27000, 3, 5);
        ask(MOD + 0x2800, BASE, 0x27000, 3, 5);
        CHECK(find_main(MOD + 0x20, 0x10000, word) == 0);   /* (the walk meets the loader and gives up: why this changed) */
    } else {
        ask(BASE, BASE, 0x1000, 3, 5);
        ask(BASE + 0x1fff, BASE + 0x1000, 0x1000, 3, 1);
        ask(BASE + 0x2000, BASE + 0x2000, 0x1000, 4, 3);
        ask(MAIN, MAIN, 0x10000, 3, 5);
        ask(MAIN + 0xffff, MAIN, 0x10000, 3, 5);
        ask(MAIN + 0x10000, MAIN + 0x10000, 0x8000, 3, 1);
        ask(MAIN + 0x1ffff, MAIN + 0x18000, 0x8000, 4, 3);
        ask(MOD + 0x20, MOD, 0x1000, 3, 5);
        ask(MOD + 0x2fff, MOD + 0x2000, 0x1000, 4, 3);
        ask(MOD + 0x3000, BASE, 0x27000, 3, 5);   /* (in the image, in no region: the whole image, as before) */
        CHECK(find_main(MOD + 0x20, 0x10000, word) == MAIN);
        CHECK(find_main(MOD + 0x20, 0x10001, word) == 0);    /* (no executable region that long) */
        CHECK(find_main(MOD + 0x20, 0x10000, word + 4) == 0);   /* (another game version's header) */
    }
    /* outside the image: as before, whatever the switch */
    ask(0x02000010, 0x02000000, 0x100000, 0x0B, 3);          /* the thread's stack */
    ask(HOS_HEAP_BASE + 0x1234, HOS_HEAP_BASE, 0x200000, 5, 3);
    ask(HOS_SYSTEM_BASE + 0x400000, HOS_SYSTEM_BASE, HOS_SYSTEM_END - HOS_SYSTEM_BASE, 5, 3);
    ask(BASE - 1, HOS_SYSTEM_END, BASE - HOS_SYSTEM_END, 0, 0);   /* free: the whole gap (tests/test_query_memory_free.py) */
    ask(BASE + 0x27000, BASE + 0x27000, HOS_HEAP_BASE - (BASE + 0x27000), 0, 0);
    ask(0, 0, HOS_SYSTEM_BASE, 0, 0);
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
    src = (ROOT / "host" / "hos_svc.c").read_text(encoding="utf-8")
    parts = {"@REGION@": block(src, REGION), "@QUERY@": block(src, QUERY)}
    check("query_memory(c->x[0], c->x[2]);" in src, "svc 6 no longer answers through query_memory")
    # (the table is the lift's, copied at load: the names here are the ones image_c writes and game_module.c keeps)
    gen = (ROOT / "builder" / "crates" / "lift" / "src" / "whole" / "files.rs").read_text(encoding="utf-8")
    for name in (".region_count", "region_addr", "region_size", "region_perm"):
        check(name in gen, "image_c no longer writes '%s'" % name)
    copied = (ROOT / "host" / "game_module.c").read_text(encoding="utf-8")
    check("hos_region_count = im->region_count" in copied, "the runtime no longer copies the image's regions at load")
    env = {k: v for k, v in os.environ.items() if not k.startswith("HOS_")}

    def build(tmp, name, **changed):
        text = FIXTURE
        for key, part in parts.items():
            text = text.replace(key, changed.get(key.strip("@").lower(), part))
        c, exe = Path(tmp) / (name + ".c"), Path(tmp) / (name + ".exe")
        c.write_text(text, encoding="utf-8")
        subprocess.run(
            cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I",
             str(ROOT / "gpu" / "vk" / "compat"), str(c), "-o", str(exe)],
            check=True,
        )
        return exe

    def run(exe, old):
        e = dict(env) if old is None else dict(env, HOS_QUERY_MEMORY_OLD=old)
        return subprocess.run([str(exe), "1" if old not in (None, "0", "") else "0"], env=e, capture_output=True,
                              text=True)

    def broken(tmp, name, part, was, now, what):
        check(was in parts[part], "%s no longer has the line the broken variant '%s' changes" % (part, name))
        r = run(build(tmp, name, **{part.strip("@").lower(): parts[part].replace(was, now, 1)}), None)
        check(r.returncode != 0 and "FAIL" in r.stderr, what)

    with tempfile.TemporaryDirectory(prefix="query-memory-") as tmp:
        exe = build(tmp, "fixture")
        for old in (None, "0", "", "1", "on"):
            r = run(exe, old)
            check(r.returncode == 0, "HOS_QUERY_MEMORY_OLD %r: the image's regions are not as expected\n%s" % (old, r.stderr))
        # (and the fixture tells the two apart: the per-module answer does not pass as the old one, nor the old one as it)
        r = subprocess.run([str(exe), "1"], env=env, capture_output=True, text=True)
        check(r.returncode != 0 and "FAIL" in r.stderr, "the per-module answer passes as the whole image too: the checks prove nothing")
        r = subprocess.run([str(exe), "0"], env=dict(env, HOS_QUERY_MEMORY_OLD="1"), capture_output=True, text=True)
        check(r.returncode != 0 and "FAIL" in r.stderr, "the whole image passes as the per-module answer too")
        broken(tmp, "one-region", "@QUERY@", "whole || !image_region(addr, &base, &size, &state, &perm)", "1",
               "one region for the whole image passes: a module's walk to main is not checked")
        broken(tmp, "data-as-code", "@REGION@", "hos_region_perm[i] == 3 ? 0x04 : 0x03", "0x03",
               ".data reported as static code passes")
        broken(tmp, "short", "@REGION@", "addr - hos_region_addr[i] >= hos_region_size[i]",
               "addr - hos_region_addr[i] >= hos_region_size[i] - 1", "a region one byte short passes")
        broken(tmp, "first-only", "@REGION@", "for (int i = 0; i < hos_region_count; i++) {",
               "for (int i = 0; i < hos_region_count && i < 1; i++) {", "only the first region looked at passes")
    print("PASS: svcQueryMemory: the image module by module, a mod module's walk down to main, the old answer by its switch")


if __name__ == "__main__":
    main()
