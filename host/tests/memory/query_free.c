/* svcQueryMemory (host/hos_svc.c query_memory) answers a free address with the whole free gap around it and past the
   address space one Inaccessible block to 2^64, as the kernel does: a walk over the space takes a few steps. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#define HOS_SYSTEM_BASE 0x01000000ULL
#define HOS_SYSTEM_END 0x07000000ULL
#define HOS_HEAP_BASE 0x1000000000ULL
#define HOS_GUEST_SPACE (1ULL << 39)
typedef struct HosThread HosThread;
static uint8_t outbuf[0x28];
#define GP(a) ((void *)(outbuf + (a)))
#define G64(a) (*(uint64_t *)GP(a))
#define G32(a) (*(uint32_t *)GP(a))
static uint64_t hos_image_base, hos_image_end, hos_heap_size, t_stack, t_stack_size, t_output, t_output_size;
static void hos_output_boot_region(uint64_t *addr, uint64_t *size) { *addr = t_output; *size = t_output_size; }
static int env_on(const char *name) { (void)name; return 0; }
static int image_region(uint64_t addr, uint64_t *base, uint64_t *size, uint32_t *state, uint32_t *perm) {   /* (one region: query.c's) */
    (void)addr, (void)base, (void)size, (void)state, (void)perm;
    return 0;
}
static HosThread *hos_self(void) { return 0; }
static void hos_thread_stack(HosThread *t, uint64_t *addr, uint64_t *size) { (void)t; *addr = t_stack; *size = t_stack_size; }
#include "cut/memory_query_plain.inc"
static uint64_t qb, qs;
static uint32_t qst, qp;
static void q(uint64_t addr) { memset(outbuf, 0xa5, sizeof outbuf); query_memory(0, addr); qb = G64(0), qs = G64(8), qst = G32(16), qp = G32(24); }
#define FREE(addr, b, e) do { q(addr); CHECK(qb == (b) && qs == (e) - (b) && qst == 0 && qp == 0); } while (0)
#define IS(addr, b, s, st, p) do { q(addr); CHECK(qb == (b) && qs == (s) && qst == (st) && qp == (p)); } while (0)
static void walk(int want_regions) {   /* from 0, base + size a step, to the Inaccessible block */
    uint64_t a = 0;
    int steps = 0, mapped = 0;
    for (;;) {
        q(a);
        mapped += qst != 0 && qst != 0x10;
        if (++steps, qst == 0x10 || steps > 64) break;
        CHECK(qb <= a && qs > 0 && qb + qs > a);
        a = qb + qs;
    }
    CHECK(qst == 0x10 && qb == HOS_GUEST_SPACE && qb + qs == 0 && mapped == want_regions && steps <= 2 * want_regions + 2);
}
int main(void) {
    const uint64_t img = 0x08000000, img_end = 0x0C000000, heap = 0x40000000, stk = 0x2000000000ULL, stk_n = 0x100000;
    hos_image_base = img, hos_image_end = img_end, hos_heap_size = heap, t_stack = stk, t_stack_size = stk_n;
    FREE(0, 0, HOS_SYSTEM_BASE);
    FREE(0xFFF000, 0, HOS_SYSTEM_BASE);
    FREE(HOS_SYSTEM_END, HOS_SYSTEM_END, img);
    FREE(0x07654321, HOS_SYSTEM_END, img);
    FREE(img_end, img_end, HOS_HEAP_BASE);
    FREE(0x800000000ULL, img_end, HOS_HEAP_BASE);
    FREE(HOS_HEAP_BASE + heap, HOS_HEAP_BASE + heap, stk);
    FREE(stk + stk_n, stk + stk_n, HOS_GUEST_SPACE);
    FREE(HOS_GUEST_SPACE - 1, stk + stk_n, HOS_GUEST_SPACE);
    IS(HOS_GUEST_SPACE, HOS_GUEST_SPACE, 0 - HOS_GUEST_SPACE, 0x10, 0);
    q(~0ULL);
    CHECK(qb == HOS_GUEST_SPACE && qst == 0x10);
    IS(HOS_SYSTEM_BASE + 5, HOS_SYSTEM_BASE, HOS_SYSTEM_END - HOS_SYSTEM_BASE, 0x05, 3);
    IS(img + 0x1234, img, img_end - img, 0x03, 5);
    IS(HOS_HEAP_BASE, HOS_HEAP_BASE, heap, 0x05, 3);
    IS(stk + 8, stk, stk_n, 0x0B, 3);
    walk(4);
    t_output = stk + stk_n + 0x10000, t_output_size = 0x790000;   /* the output's boot region */
    FREE(stk + stk_n, stk + stk_n, t_output);
    IS(t_output + 0x1000, t_output, t_output_size, 0x05, 3);
    FREE(t_output + t_output_size, t_output + t_output_size, HOS_GUEST_SPACE);
    walk(5);
    t_output = t_output_size = 0;
    t_stack = HOS_HEAP_BASE + 0x1000, t_stack_size = 0x10000;   /* a stack inside the heap */
    FREE(img_end, img_end, HOS_HEAP_BASE);
    FREE(HOS_HEAP_BASE + heap, HOS_HEAP_BASE + heap, HOS_GUEST_SPACE);
    walk(3);
    hos_heap_size = 0;   /* no heap yet: the gap ends at the stack */
    FREE(img_end, img_end, t_stack);
    FREE(HOS_HEAP_BASE, img_end, t_stack);
    return LS_DONE();
}
