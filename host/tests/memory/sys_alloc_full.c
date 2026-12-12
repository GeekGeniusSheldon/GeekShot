/* The system region full (host/hos_mem.c, whole, over free_marks_stub/hos.h): hos_sys_alloc answers 0, as game_host.h
   and host_sys::mem::sys_alloc promise the game side, and the run goes on; the region is as it was, so what still fits
   is given. hos_sys_xalloc, the host's own callers', still ends the run. The system region here is the window's first
   64 KiB. */
#define HOS_SYSTEM_BASE 0x7FFFF00000ULL   /* (the stub's WIN_BASE) */
#define HOS_SYSTEM_END (HOS_SYSTEM_BASE + 0x10000ULL)
#include "free_marks.h"
#include <setjmp.h>
#include <stdarg.h>
const uint64_t hos_image_base = 0x80000000ULL, hos_image_end = 0x80001000ULL;
int hos_large_pages;
int hos_posix_guest_discard(void *p, size_t n) { (void)p, (void)n; return 0; }
int hos_commit(uint64_t addr, uint64_t size) { (void)addr, (void)size; return 1; }
static int logs;
void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static jmp_buf fatal_at;   /* (where an expected fatal goes back to) */
static int fatal_expected, fatals;
void hos_fatal(Ctx *c, const char *fmt, ...) {
    (void)c;
    if (fatal_expected && strstr(fmt, "system region exhausted")) {
        fatals++;
        longjmp(fatal_at, 1);
    }
    fprintf(stderr, "FAIL: the run ended (hos_fatal): %s\n", fmt);
    exit(1);
}
int64_t hos_now_ns(void) { return 0; }
int hos_vcore_away(void) { return 1; }
void hos_vcore_back(void) {}
const char hos_main_build_id[] = "test";
uint32_t hos_output_size(int height) { return height ? 720 : 1280; }
static void test_given(uint64_t a, uint64_t n, int back) { (void)a, (void)n, (void)back; }   /* (the cut's hook) */
#include "cut/memory_hos_mem.inc"
int main(void) {
    const uint64_t B = HOS_SYSTEM_BASE, E = HOS_SYSTEM_END;

    /* what fits: zeroed, marked written */
    memset(GP(B), 0xAB, (size_t)(E - B));
    const uint64_t a = hos_sys_alloc(0x100, 16);
    CHECK(a == B && bytes_are(a, 0x100, 0) && marked_in(B, 0x1000) == 1);

    /* more than is left: 0, no fatal, and the region as it was */
    CHECK(hos_sys_alloc(E - B, 16) == 0);
    CHECK(hos_sys_alloc(0x100, E - B) == 0);                 /* (an alignment past the end) */
    CHECK(hos_sys_alloc(UINT64_MAX - 0x80, 16) == 0);        /* (a size that wraps the address) */
    CHECK(bytes_are(B + 0x100, E - B - 0x100, 0xAB) && hos_mem_region(B + 0x100, 1) == 0);
    CHECK(logs == 1);   /* (said once) */
    const uint64_t b = hos_sys_xalloc(0x100, 0x100);   /* (the host's own: what fits, as hos_sys_alloc gives it) */
    CHECK(b == B + 0x100 && bytes_are(b, 0x100, 0) && hos_mem_region(b, 0x100) == HOS_MEM_SYSTEM);

    /* the rest exactly, then nothing */
    const uint64_t rest = E - (b + 0x100);
    const uint64_t c = hos_sys_alloc(rest, 16);
    CHECK(c == b + 0x100 && bytes_are(c, rest, 0) && hos_mem_region(B, E - B) == HOS_MEM_SYSTEM);
    CHECK(hos_sys_alloc(16, 16) == 0 && hos_sys_alloc(1, 1) == 0 && logs == 1);

    /* the host's own callers, which cannot go on without the block: the run ends, as before */
    if (!setjmp(fatal_at)) {
        fatal_expected = 1;
        const uint64_t x = hos_sys_xalloc(16, 16);
        fatal_expected = 0;
        fprintf(stderr, "FAIL: hos_sys_xalloc answered %#llx on a full region\n", (unsigned long long)x);
        return 1;
    }
    fatal_expected = 0;
    CHECK(fatals == 1);
    return 0;
}
