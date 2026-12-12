/* nvnDeviceGetWindowOriginMode and GetDepthMode (host/nvn_native.c, cut) answer what the game set, NVN's defaults before
   (they were missing from the proc table: the stub's 0 drew a mod's overlay upside down). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef long LONG;
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static void hos_log(const char *f, ...) { (void)f; }
typedef struct { uint64_t x[32]; } Ctx;
#define NVN_MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define NVN_DEPTH_MODE_NEAR_IS_MINUS_W 0
typedef struct { uint32_t magic, flags, origin, depth_mode; } nvn_dev;
typedef struct { uint32_t flags; } nvn_dev_builder;
static volatile LONG depth_minus_w;
static uint8_t mem[256];
#define P(i) ((void *)(mem + c->x[i]))
#define U32(i) ((uint32_t)c->x[i])
#define U64(i) (c->x[i])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define NV(name) static void n_##name(Ctx *c)
#include "cut/nvn_device_modes.inc"
#define CALL(fn, a1) (c = (Ctx){{0x10, (a1)}}, fn(&c), c.x[0])
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    memset(mem, 0xa5, sizeof mem);
    Ctx c = {{0x10, 0x80}};
    ((nvn_dev_builder *)(mem + 0x80))->flags = 0;
    n_nvnDeviceInitialize(&c);
    CHECK(CALL(n_nvnDeviceGetWindowOriginMode, 0) == 0 && CALL(n_nvnDeviceGetDepthMode, 0) == 0);
    CALL(n_nvnDeviceSetWindowOriginMode, 1);   /* (upper left, as the game sets it) */
    CALL(n_nvnDeviceSetDepthMode, 1);          /* (near = 0) */
    CHECK(CALL(n_nvnDeviceGetWindowOriginMode, 0) == 1 && CALL(n_nvnDeviceGetDepthMode, 0) == 1);
    CALL(n_nvnDeviceSetDepthMode, 0);
    CHECK(CALL(n_nvnDeviceGetDepthMode, 0) == 0);
    return 0;
}
