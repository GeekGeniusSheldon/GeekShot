"""The Linux samplers name a frame's module and offset (host/posix/prof.c module_of) from a table of the loaded objects'
segments, read once: the same module and load base as dladdr gives, for the executable, libc and a library loaded later, with
no dladdr and no new read for the frames after the first (the work counted, not timed: dladdr for every frame took the
loader's lock and walked the object's exported symbols, the slow-frame recorder 13.9% of the process's CPU samples). An
address in no object reads the segments again at most once a second (a fake clock), and a library loaded since is named after it.
A library unloaded is not named for its old span once the loader's counts say so, and one loaded where it was gets its own
name and slot. With 70 objects loaded a frame in the last is named: slots go to the modules sampled, never slot 63 ("?").

python -I -B tests/test_prof_modules.py [--cc cc]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from srccut import between  # noqa: E402
from compiler_command import parse_compiler  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]
RUN_ALL_SKIP = {"windows": "the Linux samplers: dl_iterate_phdr and the ELF loader's tables"}

PREFIX = r"""
#include <assert.h>
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int64_t now_ns;
__attribute__((unused)) static int64_t hos_now_ns(void) { return now_ns; }
static int reads, dladdrs;
__attribute__((unused)) static int counted_iterate(int (*cb)(struct dl_phdr_info *, size_t, void *), void *p) { reads++; return dl_iterate_phdr(cb, p); }
__attribute__((unused)) static int counted_dladdr(const void *a, Dl_info *d) { dladdrs++; return dladdr(a, d); }
#define dl_iterate_phdr counted_iterate
#define dladdr counted_dladdr
"""

MAIN = r"""
#undef dladdr
__attribute__((noinline)) int probe_in_exe(int x) { return x * 3 + 1; }
static void same_as_dladdr(uintptr_t pc) {
    Dl_info d;
    assert(dladdr((void *)pc, &d) && d.dli_fbase);
    uintptr_t base = 1;
    const int mi = module_of(pc, &base);
    assert(mi >= 0 && base == (uintptr_t)d.dli_fbase);
    const char *n = d.dli_fname && d.dli_fname[0] ? d.dli_fname : "longshot";
    const char *b = strrchr(n, '/');
    if (strcmp(mods[mi].name, b ? b + 1 : n)) { fprintf(stderr, "%s against %s\n", mods[mi].name, b ? b + 1 : n); abort(); }
}
int main(int argc, char **argv) {
    (void)argc;
    now_ns = 5000000000LL;
    const uintptr_t exe = (uintptr_t)&probe_in_exe + 4, libc = (uintptr_t)&strlen + 2;
    same_as_dladdr(exe);
    same_as_dladdr(libc);
    /* every frame after the first: no dladdr, no new read */
    reads = dladdrs = 0;
    uintptr_t base;
    for (int i = 0; i < 10000; i++) {
        assert(module_of(i & 1 ? exe : libc, &base) >= 0);
        assert(base);
    }
    assert(dladdrs == 0 && reads == 0);
    /* an address in no object: "?" and base 0; read again at most once a second */
    assert(module_of(16, &base) == -1 && base == 0);
    assert(reads == 0);
    now_ns += 1000000000LL;
    assert(module_of(16, &base) == -1);
    assert(reads == 1);
    for (int i = 0; i < 100; i++) assert(module_of(16, &base) == -1);
    assert(reads == 1);
    /* a library loaded since: "?" within the second, named after it, with its own base */
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    assert(h);
    const uintptr_t late = (uintptr_t)dlsym(h, "late_probe") + 1;
    assert(late > 1);
    assert(module_of(late, &base) == -1);
    now_ns += 1000000000LL;
    same_as_dladdr(late);
    assert(!strcmp(mods[module_of(late, &base)].name, "liblate.so"));
    /* unloaded, and another loaded (perhaps where it was): a hit on its old span finds the loader's counts changed and reads
       again (a look at the counts, then the read); its address is named for what is there now, in a slot of its own */
    const int late_mod = module_of(late, &base);
    assert(dlclose(h) == 0);
    void *h2 = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    assert(h2);
    const uintptr_t other = (uintptr_t)dlsym(h2, "other_probe") + 1;
    assert(other > 1);
    now_ns += 1000000000LL;
    reads = 0;
    const int at_late = module_of(late, &base);
    assert(reads == 2);
    Dl_info d;
    if (dladdr((void *)late, &d) && d.dli_fbase) {
        assert(at_late >= 0 && at_late != late_mod && !strcmp(mods[at_late].name, "libother.so"));
        puts("(libother.so mapped where liblate.so was)");
    } else
        assert(at_late == -1 && base == 0);
    same_as_dladdr(other);
    assert(!strcmp(mods[module_of(other, &base)].name, "libother.so"));
    /* 70 objects loaded: a frame in the last is named; the slots go to the modules sampled until they run out, never 63 */
    uintptr_t probe[70];
    for (int i = 0; i < 70; i++) {
        char path[4096];
        snprintf(path, sizeof path, "%s/many%02d.so", argv[3], i);
        void *m = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        assert(m);
        probe[i] = (uintptr_t)dlsym(m, "many_probe") + 1;
        assert(probe[i] > 1);
    }
    now_ns += 1000000000LL;
    const int m69 = module_of(probe[69], &base);
    assert(m69 >= 0 && !strcmp(mods[m69].name, "many69.so"));
    int named = 0, full = 0;
    for (int i = 0; i < 69; i++) {
        const int mi = module_of(probe[i], &base);
        assert(mi < 63);
        if (mi < 0) {
            full++;
            continue;
        }
        char want[32];
        snprintf(want, sizeof want, "many%02d.so", i);
        assert(!strcmp(mods[mi].name, want));
        named++;
    }
    assert(nmods == 63 && full > 0 && named + full == 69);
    puts("PASS: frames named from the segments read once, as dladdr names them; misses read again at most once a second; "
         "an unloaded library read again by the loader's counts; 70 objects, the slots to the modules sampled, never 63");
    return 0;
}
"""

LATE = "int late_probe(int x) { return x + 7; }\n"
OTHER = "int other_probe(int x) { return x + 7; }\n"
MANY = "int many_probe(int x) { return x + 7; }\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC") or "cc")
    args = parser.parse_args()
    if sys.platform != "linux":
        print("skip: the Linux samplers: dl_iterate_phdr and the ELF loader's tables")
        return
    cc = parse_compiler(args.cc) or [args.cc]
    source = (ROOT / "host/posix/prof.c").read_text(encoding="utf-8")
    body = between(source, "/* a code address as module + offset", "static uintptr_t exe_base(void)")
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        for name, src in (("liblate.so", LATE), ("libother.so", OTHER), ("many00.so", MANY)):
            (t / (name + ".c")).write_text(src, encoding="utf-8")
            subprocess.run([*cc, "-shared", "-fPIC", "-o", str(t / name), str(t / (name + ".c"))], check=True)
        (t / "many").mkdir()
        for i in range(70):   # (copies of one object: each file is an object of its own to the loader)
            shutil.copy(t / "many00.so", t / "many" / ("many%02d.so" % i))
        (t / "mods.c").write_text(PREFIX + body + MAIN, encoding="utf-8")
        exe = t / "longshot"
        subprocess.run([*cc, "-std=gnu11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror", "-fPIE", "-pie", "-O1",
                        str(t / "mods.c"), "-o", str(exe), "-ldl", "-lpthread"], check=True)
        subprocess.run([str(exe), str(t / "liblate.so"), str(t / "libother.so"), str(t / "many")], check=True)


if __name__ == "__main__":
    main()
