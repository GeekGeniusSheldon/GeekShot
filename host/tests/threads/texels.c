/* rx_backend.c's texel reads and writes give the virtual core up while the back end waits for the GPU (Vulkan and the
   fallback), and take it again; HOS_TEXELS_KEEP_CORE=1 keeps it. */
#include "longshot_env.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct nvn_desc { int format; };
typedef struct { struct nvn_desc d; } nvn_tex;
typedef struct { int xoffset, yoffset, zoffset, width, height, depth; } NVNcopyRegion;
typedef struct { int kind, done; nvn_tex t; unsigned level, layer0; NVNcopyRegion r; size_t row, img; uint8_t *data; } early_call;
static int started = 1;
static int keep_early(early_call *c) { (void)c; return 0; }
static int nvn_fmt_bpb(int f, int *bw, int *bh) { (void)f; *bw = *bh = 1; return 4; }
static int held = 1, during = -1, calls;
int hos_vcore_away(void) { if (!held) return 0; held = 0; return 1; }
void hos_vcore_back(void) { held = 1; }
#define TEXELS_ARGS const nvn_tex *t, unsigned l, unsigned l0, const NVNcopyRegion *r
static void seen(void) { during = held; calls++; }
static void vk_read(TEXELS_ARGS, uint8_t *d, size_t a, size_t b) { (void)t, (void)l, (void)l0, (void)r, (void)d, (void)a, (void)b; seen(); }
static void vk_write(TEXELS_ARGS, const uint8_t *d, size_t a, size_t b) { (void)t, (void)l, (void)l0, (void)r, (void)d, (void)a, (void)b; seen(); }
#define wgr_nvn_read_texels vk_read
#define wgr_nvn_write_texels vk_write
struct Api {
    void (*nvn_read_texels)(TEXELS_ARGS, uint8_t *, size_t, size_t);
    void (*nvn_write_texels)(TEXELS_ARGS, const uint8_t *, size_t, size_t);
};
static struct Api api = {vk_read, vk_write};
static struct Api *vk = &api;
#include "cut/texels_vcore.inc"
int texels_case(int fallback, int keep) {
    if (fallback) vk = NULL;
    nvn_tex t = {{1}};
    NVNcopyRegion r = {0, 0, 0, 4, 4, 1};
    uint8_t buf[64] = {0};
    for (int write = 0; write < 2; write++) {
        during = -1, calls = 0, held = 1;
        if (write) rx_nvn_write_texels(&t, 0, 0, &r, buf, 16, 64);
        else rx_nvn_read_texels(&t, 0, 0, &r, buf, 16, 64);
        if (calls != 1 || during != keep || held != 1) {
            printf("%s: back end called %d times, core held during it %d (want %d), held after %d\n", write ? "write" : "read",
                   calls, during, keep, held);
            return 1;
        }
    }
    return 0;
}
