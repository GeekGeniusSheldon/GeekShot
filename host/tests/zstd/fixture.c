/* host/hos_zstd.c over the stand-in hos.h, for native_zstd.cpp: the pages it changes marked (a page as it was at its last
   mark: the GPU mirror may copy it then), the core given up and taken back counted, the renderer's status. */
#include <stdio.h>
#include "hos.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/vk_api.h"
#define SIZE (4u << 20)
uint8_t *zs_mem, *zs_shadow, zs_marks[SIZE >> 12];
int zs_aways, zs_backs;
void zs_mark(const void *p, size_t n) {
    const size_t a = (size_t)((const uint8_t *)p - zs_mem);
    if (n && a < SIZE)
        for (size_t q = a >> 12; q <= (a + n - 1) >> 12 && q < (SIZE >> 12); q++)
            zs_marks[q] = 1, memcpy(zs_shadow + (q << 12), zs_mem + (q << 12), 4096);
}
int hos_vcore_away(void) { return zs_aways++, 1; }
void hos_vcore_back(void) { zs_backs++; }
void hos_log(const char *fmt, ...) { (void)fmt; }
#include "cut/zstd_host.inc"
const LsRendererStatus *rx_status(void) {   /* (ZS_RENDERER_ZSTD: its native_zstd; unset: no renderer) */
    static LsRendererStatus st;
    const char *e = getenv("ZS_RENDERER_ZSTD");
    if (!e) return NULL;
    st.native_zstd = (uint8_t)atoi(e);
    return &st;
}
