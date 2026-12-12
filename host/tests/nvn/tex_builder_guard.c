/* nvnTextureBuilderSetSwizzle given no builder (issue 500: guest 0x5c after a long freeze) works on a zeroed scratch
   builder and says so once; a real builder keeps its swizzle (host/nvn_native.c, cut, at -O2). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef volatile long LONG;
static LONG InterlockedIncrement(volatile LONG *p) { return __sync_add_and_fetch(p, 1); }
typedef struct { uint64_t x[32]; } Ctx;
typedef struct { uint32_t swizzle_r, swizzle_g, swizzle_b, swizzle_a; } nvn_texdesc;
typedef struct { nvn_texdesc d; } nvn_tex_builder;
#define GP(a) ((void *)(uintptr_t)(a))
#define P(i) ((void *)(c->x[i] ? GP(c->x[i]) : NULL))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define U32(i) ((uint32_t)c->x[i])
#define NV(name) __attribute__((noinline)) static void n_##name(Ctx *c, void *u_)
static int logs;
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void die(const char *fmt, ...) { (void)fmt; }
#define TB(p) tb_or_scratch((p), c->x[30])
#include "cut/nvn_tex_builder.inc"
int main(void) {
    Ctx c = {{0, 1, 2, 3, 4}};
    n_nvnTextureBuilderSetSwizzle(&c, NULL);
    if (logs != 1) return fprintf(stderr, "FAIL: a null texture builder logged %d times\n", logs), 1;
    nvn_tex_builder b = {{0, 0, 0, 0}};
    c.x[0] = (uint64_t)(uintptr_t)&b;
    n_nvnTextureBuilderSetSwizzle(&c, NULL);
    if (b.d.swizzle_r != 1 || b.d.swizzle_g != 2 || b.d.swizzle_b != 3 || b.d.swizzle_a != 4 || logs != 1)
        return fprintf(stderr, "FAIL: a real builder's swizzle %u %u %u %u, %d logs\n", b.d.swizzle_r, b.d.swizzle_g,
                       b.d.swizzle_b, b.d.swizzle_a, logs), 1;
    return 0;
}
