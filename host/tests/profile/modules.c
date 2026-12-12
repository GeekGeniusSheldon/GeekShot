/* host/posix/prof.c module_of names a frame's module and base from the loaded segments read once: as dladdr does, with no
   dladdr and no read after the first; a miss reads again at most once a second; an unloaded library is not named for
   its old span; with 70 objects the last is named and slot 63 ("?") never handed out. argv: late.so other.so many.so dir */
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "c_check.h"
static int64_t now_ns;
__attribute__((unused)) static int64_t hos_now_ns(void) { return now_ns; }
static int reads, dladdrs;
__attribute__((unused)) static int counted_iterate(int (*cb)(struct dl_phdr_info *, size_t, void *), void *p) { reads++; return dl_iterate_phdr(cb, p); }
__attribute__((unused)) static int counted_dladdr(const void *a, Dl_info *d) { dladdrs++; return dladdr(a, d); }
#define dl_iterate_phdr counted_iterate
#define dladdr counted_dladdr
#include "cut/prof_modules.inc"
#undef dladdr
__attribute__((noinline)) int probe_in_exe(int x) { return x * 3 + 1; }
static void same_as_dladdr(uintptr_t pc, const char *want) {   /* (want: the name expected, else dladdr's file's) */
    Dl_info d;
    uintptr_t base = 1;
    CHECK(dladdr((void *)pc, &d) && d.dli_fbase);
    const int mi = module_of(pc, &base);
    CHECK(mi >= 0 && base == (uintptr_t)d.dli_fbase);
    const char *n = d.dli_fname && d.dli_fname[0] ? d.dli_fname : "longshot", *b = strrchr(n, '/');
    if (mi >= 0) CHECK(!strcmp(mods[mi].name, want ? want : b ? b + 1 : n));
}
static uintptr_t probe(void *h, const char *sym) { return h ? (uintptr_t)dlsym(h, sym) + 1 : 1; }
static void copy(const char *from, const char *to) {   /* (each file an object of its own to the loader) */
    FILE *in = fopen(from, "rb"), *out = fopen(to, "wb");
    char buf[65536];
    size_t n;
    while (in && out && (n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
    if (in) fclose(in);
    if (out) fclose(out);
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    now_ns = 5000000000LL;
    const uintptr_t exe = (uintptr_t)&probe_in_exe + 4, libc = (uintptr_t)&strlen + 2;
    same_as_dladdr(exe, "longshot"), same_as_dladdr(libc, NULL);   /* (the program: "longshot") */
    reads = dladdrs = 0;
    uintptr_t base;
    for (int i = 0; i < 10000; i++) if (module_of(i & 1 ? exe : libc, &base) < 0 || !base) { CHECK(0); break; }
    CHECK(dladdrs == 0 && reads == 0);
    CHECK(module_of(16, &base) == -1 && base == 0 && reads == 0);   /* in no object: "?", read again a second on */
    now_ns += 1000000000LL;
    CHECK(module_of(16, &base) == -1 && reads == 1);
    for (int i = 0; i < 100; i++) module_of(16, &base);
    CHECK(reads == 1);
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);   /* loaded since: "?" within the second, then named */
    const uintptr_t late = probe(h, "late_probe");
    CHECK(h && late > 1 && module_of(late, &base) == -1);
    now_ns += 1000000000LL;
    same_as_dladdr(late, NULL);
    const int late_mod = module_of(late, &base);
    CHECK(late_mod >= 0 && !strcmp(mods[late_mod].name, "late.so"));
    CHECK(dlclose(h) == 0);   /* unloaded, another loaded: the loader's counts changed, read again, its own slot */
    void *h2 = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    const uintptr_t other = probe(h2, "other_probe");
    CHECK(h2 && other > 1);
    now_ns += 1000000000LL;
    reads = 0;
    const int at_late = module_of(late, &base);
    CHECK(reads == 2);
    Dl_info d;
    if (dladdr((void *)late, &d) && d.dli_fbase) CHECK(at_late >= 0 && at_late != late_mod && !strcmp(mods[at_late].name, "other.so"));
    else CHECK(at_late == -1 && base == 0);
    same_as_dladdr(other, NULL);
    CHECK(!strcmp(mods[module_of(other, &base)].name, "other.so"));
    uintptr_t probes[70];
    mkdir(argv[4], 0755);
    for (int i = 0; i < 70; i++) {
        char path[4096];
        snprintf(path, sizeof path, "%s/many%02d.so", argv[4], i);
        copy(argv[3], path);
        probes[i] = probe(dlopen(path, RTLD_NOW | RTLD_LOCAL), "many_probe");
        CHECK(probes[i] > 1);
    }
    now_ns += 1000000000LL;
    const int m69 = module_of(probes[69], &base);
    CHECK(m69 >= 0 && !strcmp(mods[m69].name, "many69.so"));
    int named = 0, full = 0;
    for (int i = 0; i < 69; i++) {
        const int mi = module_of(probes[i], &base);
        char want[32];
        snprintf(want, sizeof want, "many%02d.so", i);
        CHECK(mi < 63 && (mi < 0 || !strcmp(mods[mi].name, want)));
        if (mi < 0) full++; else named++;
    }
    CHECK(nmods == 63 && full > 0 && named + full == 69);
    return LS_DONE();
}
