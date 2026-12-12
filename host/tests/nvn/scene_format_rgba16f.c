/* The scene's light in RGBA16F under PsychoV35 (host/scene_format.h; nvn_native.c made_desc, cut; nvn_layout.c): an R11G11B10F
   target is made RGBX16F, twice the storage, only where the game uses it as colour alone, as answered from size to texture. */
#include <stdio.h>
#include <stdint.h>
#include "gpu/render/rx_nvn.h"
#include "host/scene_format.h"
#include <string.h>
#include <stdlib.h>
static int fails;
static volatile int hos_scene_rgba16f;
static int env_on_or(const char *name, int otherwise) { (void)name; return otherwise; }
#include "cut/scene_made_desc.inc"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); fails++; } } while (0)
static uint64_t size_of(int format, uint32_t w, uint32_t h) {
    nvn_texdesc d = {0};
    d.target = 1, d.format = format, d.flags = 0x8, d.width = w, d.height = h, d.depth = 1, d.levels = 1;
    nvn_texlayout L;
    nvn_tex_layout(&d, &L);
    return L.size;
}
int main(void) {
    const int R11 = 0x3F, RGBX16F = 0x71;
    CHECK(hos_scene_format(1, R11, 1, 0x8, 0, 1, 1, 0) == RGBX16F);
    CHECK(hos_scene_format(1, R11, 1, 0x8, 1, 1, 0, 0) == RGBX16F);   /* (one sample, depth 0: as the game sets them) */
    CHECK(hos_scene_format(0, R11, 1, 0x8, 0, 1, 1, 0) == R11);       /* (off: Vanilla, or the switch) */
    CHECK(hos_scene_format(1, R11, 1, 0x8, 0, 1, 1, 1) == R11);       /* (packaged: its data is R11G11B10F's) */
    CHECK(hos_scene_format(1, 0x29, 1, 0x8, 0, 1, 1, 0) == 0x29);     /* (another format) */
    CHECK(hos_scene_format(1, 0x40, 1, 0x8, 0, 1, 1, 0) == 0x40);     /* (RGB9E5: the Vanilla picture's alias) */
    CHECK(hos_scene_format(1, R11, 2, 0x8, 0, 1, 1, 0) == R11);       /* (not 2D) */
    CHECK(hos_scene_format(1, R11, 1, 0x0, 0, 1, 1, 0) == R11);       /* (not compressible) */
    CHECK(hos_scene_format(1, R11, 1, 0x18, 0, 1, 1, 0) == R11);      /* (another flag too) */
    CHECK(hos_scene_format(1, R11, 1, 0x8, 4, 1, 1, 0) == R11);       /* (multisampled) */
    CHECK(hos_scene_format(1, R11, 1, 0x8, 0, 3, 1, 0) == R11);       /* (mipmapped) */
    CHECK(hos_scene_format(1, R11, 1, 0x8, 0, 1, 4, 0) == R11);       /* (more than one slice) */
    const uint64_t r11 = size_of(R11, 2560, 1440), rgbx = size_of(RGBX16F, 2560, 1440), rgba = size_of(0x29, 2560, 1440);
    CHECK(r11 == 0xf00000 && rgbx == 0x1e00000 && rgbx == rgba);
    /* (made_desc, nvn_native.c's: a builder's answer kept from the size asked to the texture made) */
    nvn_tex_builder b;
    memset(&b, 0, sizeof b);
    b.d.target = 1, b.d.format = R11, b.d.flags = 0x8, b.d.width = 2560, b.d.height = 1440, b.d.depth = 1, b.d.levels = 1;
    hos_scene_rgba16f = 0;
    CHECK(made_desc(&b).format == R11);              /* (the size asked: R11G11B10F's) */
    hos_scene_rgba16f = 1;                           /* (the tone mapper changed before the texture is made) */
    CHECK(made_desc(&b).format == R11);              /* (made as answered) */
    b.scene_set = 0;                                 /* (made: nvnTextureInitialize forgets it) */
    CHECK(made_desc(&b).format == RGBX16F);          /* (the next one: answered again) */
    hos_scene_rgba16f = 0;
    CHECK(made_desc(&b).format == RGBX16F);          /* (still that answer, until made) */
    b.d.width = 1280;                                /* (another description: answered again) */
    CHECK(made_desc(&b).format == R11);
    b.has_layout = 1, b.scene_set = 0, hos_scene_rgba16f = 1;
    CHECK(made_desc(&b).format == R11);              /* (packaged: never) */
    if (!fails) printf("PASS: the scene's targets in RGBX16F with PsychoV35\n");
    return fails != 0;
}
