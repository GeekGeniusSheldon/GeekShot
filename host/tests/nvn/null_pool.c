/* Every NVN memory-pool accessor (host/nvn_native.c, cut, built at -O2) answers 0 for no pool instead of reading through
   it (nvnMemoryPoolGetFlags(NULL) read guest 0x4 while Kakariko turned to night), and a real pool still answers. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
typedef struct { uint32_t magic, flags; uint8_t *mem; uint64_t size, gpu; void *vmap; } nvn_pool;
#define GP(a) ((void *)(uintptr_t)(a))
#define P(i) ((void *)(c->x[i] ? GP(c->x[i]) : NULL))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define NV(name) __attribute__((noinline)) static void n_##name(Ctx *c, void *u_)
#define NVN_MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS 0x1
static int logs;
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void die(const char *fmt, ...) { (void)fmt; }
static uint64_t h2g(void *p) { return (uint64_t)(uintptr_t)p; }
#define RETP(p) RET(h2g(p))
#define U64(i) (c->x[i])
static void rx_nvn_invalidate(uint64_t a, uint64_t b) { (void)a; (void)b; }
#include "cut/nvn_null_pool.inc"
typedef void (*Fn)(Ctx *, void *);
int main(void) {
    static const Fn fns[] = {n_nvnMemoryPoolGetFlags, n_nvnMemoryPoolGetSize, n_nvnMemoryPoolMap, n_nvnMemoryPoolGetBufferAddress,
                             n_nvnMemoryPoolInvalidateMappedRange};
    static const uint64_t real[] = {0x40, 0x2000, 0x1234, 0x5678};   /* (flags, size, the CPU mapping, the GPU address) */
    nvn_pool pool = {NVN_MAGIC('P', 'O', 'O', 'L'), 0x40, (uint8_t *)(uintptr_t)0x1234, 0x2000, 0x5678, NULL};
    for (int i = 0; i < 5; i++) {
        Ctx c;
        memset(&c, 0, sizeof c);
        fns[i](&c, NULL);
        if (i < 4 && c.x[0]) return fprintf(stderr, "FAIL: accessor %d of no pool = %#llx\n", i, (unsigned long long)c.x[0]), 1;
        c.x[0] = (uint64_t)(uintptr_t)&pool;
        fns[i](&c, NULL);
        if (i < 4 && c.x[0] != real[i]) return fprintf(stderr, "FAIL: accessor %d of a real pool = %#llx\n", i, (unsigned long long)c.x[0]), 1;
    }
    return 0;
}
