/* A start with no window loads the renderer on a thread with the process's affinity, as a windowed one (host/posix/
   display_sdl.c hos_display_start): rx_start on the game's thread, pinned off the reserved core, made the module count
   the process without it (a Steam Deck: "CPUs 8 (6 usable, 3 cores)"). Linux; skips past 64 processors or under 2. */
#include <windows.h>
#include <dlfcn.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
static unsigned long long mask_of_this_thread(void) {
    cpu_set_t s;
    CPU_ZERO(&s);
    unsigned long long m = 0;
    if (sched_getaffinity(0, sizeof s, &s) == 0)
        for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &s)) m |= 1ull << i;
    return m;
}
static const char *module_path;
static unsigned long long seen_module, seen_loader;
static int starts;
/* (the stand-in renderer start: it loads the module as rx_backend.c load_vulkan does, and asks it) */
int rx_start(void *hwnd) {
    (void)hwnd;
    starts++;
    seen_loader = mask_of_this_thread();
    void *m = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    if (!m) { printf("dlopen: %s\n", dlerror()); exit(3); }
    unsigned long long (*ask)(void) = (unsigned long long (*)(void))dlsym(m, "module_mask");
    if (!ask) { printf("no module_mask\n"); exit(3); }
    seen_module = ask();
    return 1;
}
/* (host/posix/prof.c's ask to the all-thread sampler: none runs here) */
void hos_prof_relist(void) {}
/* (display_sdl.c's state hos_display_start reads) */
static int sdl_ready = 1;
static HANDLE renderer_up;
static volatile int start_asked;
#include "cut/headless_start.inc"
int main(void) {
    module_path = HEADLESS_MOD;
    cpu_set_t start;
    CPU_ZERO(&start);
    if (sched_getaffinity(0, sizeof start, &start) != 0) { printf("FAIL: sched_getaffinity\n"); return 4; }
    unsigned long long all = 0;   /* (from the one read above: a later failed read is never taken for a mask) */
    for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &start)) all |= 1ull << i;
    /* (win32_posix.c's masks are 64 bits: a process with processors above 63 is not what this checks) */
    if (CPU_COUNT(&start) != __builtin_popcountll(all)) { printf("SKIP: processors above 63\n"); return 0; }
    if (__builtin_popcountll(all) < 2) { printf("SKIP: fewer than 2 logical processors\n"); return 0; }
    const unsigned long long reserved = 1ull << (63 - __builtin_clzll(all));   /* (the highest: the "reserved" one) */
    /* (the game's thread, pinned off the reserved processor as hos_thread_pin does) */
    if (!SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)(all & ~reserved))) { printf("the pin failed\n"); return 4; }
    if (mask_of_this_thread() != (all & ~reserved)) { printf("the pin did not take\n"); return 4; }
    setenv("HOS_HEADLESS", "1", 1);
    hos_display_start();
    printf("process %#llx, game thread %#llx, loader %#llx, module %#llx, starts %d, start_asked %d, renderer_up %p\n", all,
           all & ~reserved, seen_loader, seen_module, starts, start_asked, (void *)renderer_up);
    if (starts != 1 || start_asked || renderer_up) { printf("FAIL: not one headless start\n"); return 1; }
    if (mask_of_this_thread() != (all & ~reserved)) { printf("FAIL: the game's thread lost its pin\n"); return 1; }
    if (seen_loader != all) {
        /* (the expected failure of the base and the broken copy only when the module counts the pinned thread's mask too) */
        if (seen_loader == (all & ~reserved) && seen_module == (all & ~reserved)) {
            printf("FAIL: the module was loaded on a thread kept off the reserved processor\n");
            return 1;
        }
        printf("FAIL: the loader's and the module's masks are neither both the process's nor both the pinned thread's\n");
        return 1;
    }
    if (seen_module != all) { printf("FAIL: the module counts the process without the reserved processor\n"); return 1; }
    printf("ok: the module sees the process's mask\n");
    return 0;
}
