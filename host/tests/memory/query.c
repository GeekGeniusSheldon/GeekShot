/* svcQueryMemory (host/hos_svc.c query_memory) answers the image module by module (the lift's table): a mod's walk from
   its own address down reaches main's .text; with HOS_QUERY_MEMORY_OLD (argv[1] 1) the whole image, as before. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "longshot_env.h"
#define BASE 0x80000000ULL   /* (a loader, "main" and a mod's module, each .text, .rodata, .data with .bss; then a hole) */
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
static uint8_t info[0x28], image[0x27000];
#define OUT 0x10ULL
static void *guest(uint64_t a) { return a >= BASE ? (void *)(image + (a - BASE)) : (void *)(info + (a - OUT)); }
#define GP(a) guest(a)
#define G64(a) (*(uint64_t *)GP(a))
#define G32(a) (*(uint32_t *)GP(a))
#ifdef LS_WHOLE
#include "cut/memory_image_region_plain.inc"
#include "cut/memory_query_plain.inc"
#else
#include "cut/memory_image_region.inc"
#include "cut/memory_query.inc"
#endif
static void ask(uint64_t addr, uint64_t base, uint64_t size, uint32_t state, uint32_t perm) {
    memset(info, 0xEE, sizeof info);
    query_memory(OUT, addr);
    uint64_t b, s;
    uint32_t st, at, pm;
    memcpy(&b, info, 8), memcpy(&s, info + 8, 8), memcpy(&st, info + 16, 4), memcpy(&at, info + 20, 4), memcpy(&pm, info + 24, 4);
    if (b != base || s != size || st != state || pm != perm || at != 0) {
        fprintf(stderr, "%#llx -> %#llx +%#llx state %u perm %u: ", (unsigned long long)addr, (unsigned long long)b, (unsigned long long)s, st, pm);
        CHECK(0);
    }
}
/* a mod's start: from its own address down to the executable region of at least `least` bytes whose word at +4 is
   main's MOD0 offset; 0 after 96 regions */
static uint64_t find_main(uint64_t from, uint64_t least, uint32_t word) {
    uint64_t at = from;
    for (int i = 0; i < 96; i++) {
        query_memory(OUT, at);
        uint64_t b, s;
        uint32_t pm;
        memcpy(&b, info, 8), memcpy(&s, info + 8, 8), memcpy(&pm, info + 24, 4);
        if (pm == 5 && s >= least && b >= BASE && G32(b + 4) == word) return b;
        if (!b) return 0;
        at = b - 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const uint32_t word = 0x1005c, other = 0x2020;
    memcpy(image + (MAIN - BASE) + 4, &word, 4), memcpy(image + 4, &other, 4), memcpy(image + (MOD - BASE) + 4, &other, 4);
    if (atoi(argv[1])) {
        ask(MAIN + 0x40, BASE, 0x27000, 3, 5);
        ask(MOD + 0x2800, BASE, 0x27000, 3, 5);
        CHECK(find_main(MOD + 0x20, 0x10000, word) == 0);   /* (the walk meets the loader and gives up) */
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
        ask(MOD + 0x3000, BASE, 0x27000, 3, 5);   /* (in the image, in no region: the whole image) */
        CHECK(find_main(MOD + 0x20, 0x10000, word) == MAIN);
        CHECK(find_main(MOD + 0x20, 0x10001, word) == 0);
        CHECK(find_main(MOD + 0x20, 0x10000, word + 4) == 0);   /* (another version's header) */
    }
    ask(0x02000010, 0x02000000, 0x100000, 0x0B, 3);   /* outside the image: as before */
    ask(HOS_HEAP_BASE + 0x1234, HOS_HEAP_BASE, 0x200000, 5, 3);
    ask(HOS_SYSTEM_BASE + 0x400000, HOS_SYSTEM_BASE, HOS_SYSTEM_END - HOS_SYSTEM_BASE, 5, 3);
    ask(BASE - 1, HOS_SYSTEM_END, BASE - HOS_SYSTEM_END, 0, 0);
    ask(BASE + 0x27000, BASE + 0x27000, HOS_HEAP_BASE - (BASE + 0x27000), 0, 0);
    ask(0, 0, HOS_SYSTEM_BASE, 0, 0);
    return LS_DONE();
}
