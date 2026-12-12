/* nvnDeviceGetTextureHandle (host/nvn_native.c, cut) on the SDK's boundary values: Castle Town's guard house passes texture
   -1 and sampler 264, which the SDK answers UINT64_MAX (a range check stopped the game); texture 0 is 0 whatever the
   sampler; only x0 changes. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
#define I(i) ((int)c->x[i])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define NV(name) static void n_##name(Ctx *c, void *unused)
static void die(const char *fmt, ...) { (void)fmt; exit(86); }
#include "cut/nvn_texture_handle.inc"
int main(void) {
    static const struct { uint64_t texture, sampler, expected; } cases[] = {
        {0xffffffff, 264, UINT64_MAX}, {0, 264, 0}, {0, 0xffffffff, 0}, {1, 264, 0x10800001}, {0xfffff, 0xfff, 0xffffffff},
        {0x100000, 264, 0x10900000}, {0xfffffffe, 264, UINT64_MAX - 1}, {1, 0xffffffff, UINT64_C(0xfffffffffff00001)},
        {0x80000000, 0, UINT64_C(0xffffffff80000000)}, {1, 0x80000000, UINT64_C(0xfff8000000000001)},
        {0xfeedface00000000, 264, 0}, {0x12345678ffffffff, 264, UINT64_MAX}, {1, 0xfeedface00000108, 0x10800001}};
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        Ctx c, before;
        memset(&c, 0xa5, sizeof c);
        c.x[1] = cases[i].texture, c.x[2] = cases[i].sampler, before = c;
        n_nvnDeviceGetTextureHandle(&c, NULL);
        if (c.x[0] != cases[i].expected || memcmp(c.x + 1, before.x + 1, sizeof c.x - sizeof c.x[0]))
            return fprintf(stderr, "FAIL: case %u: %016llx\n", i, (unsigned long long)c.x[0]), 1;
    }
    return 0;
}
