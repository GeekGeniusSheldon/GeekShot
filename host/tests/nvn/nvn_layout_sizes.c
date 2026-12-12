/* host/nvn_layout.c's sizes cover what the renderer makes of a texture: widths whose bytes wrapped 32 bits, a level
   count near 2^32 (looped for minutes), a linear stride; the ordinary sizes as before. */
#include "gpu/render/rx_nvn.h"
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    nvn_texdesc d = {0};
    nvn_texlayout L;
    d.target = 1, d.height = 1, d.depth = 1, d.levels = 1;
    const struct { int format; uint32_t width, height, bpb; } wide[] = {
        {0x25, 0x40000001u, 1, 4}, {0x2E, 0x10000004u, 1, 16}, {0x25, 0x40000001u, 0x40000001u, 4}, {0x25, 0xFFFFFFFFu, 8, 4}};
    for (size_t i = 0; i < sizeof wide / sizeof *wide; i++) {
        d.format = wide[i].format, d.width = wide[i].width, d.height = wide[i].height;
        nvn_tex_layout(&d, &L);
        CHECK(L.bpb == wide[i].bpb);
        CHECK(L.size >= (uint64_t)wide[i].width * wide[i].bpb * (wide[i].height / 8 ? wide[i].height : 1));
    }
    d.format = 0x25, d.width = 256, d.height = 256, d.levels = 32;
    nvn_tex_layout(&d, &L);
    const uint64_t at32 = L.size;
    d.levels = 0xFFFFFFFFu;
    nvn_tex_layout(&d, &L);
    CHECK(L.size == at32 && nvn_tex_level_offset(&d, 0xFFFFFFFFu) == nvn_tex_level_offset(&d, 32));
    d.flags = 0x10, d.levels = 1, d.width = 0x40000001u, d.stride = 0;
    CHECK(nvn_tex_linear_stride(&d) >= 0xFFFFFF00u);
    d.flags = 0, d.width = 1920, d.height = 1080, d.levels = 1;
    nvn_tex_layout(&d, &L);
    CHECK(L.size == 8847360);
    return 0;
}
