"""Unit tests for game/occ_raster.h: bit-for-bit parity between AVX2+FMA / scalar kernel and literal pixel-by-pixel reference."""
import ctypes
import math
import platform
import random
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import compiler_command  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent

# The compiler's CPU detection also checks that the OS enables AVX register state.
CPU_PROBE_C = r"""
int main(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") ? 0 : 1;
#else
    return 1;
#endif
}
"""


TEST_BIN_C = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

#pragma clang fp contract(off)
#include "occ_raster.h"

/* Exact pixel-by-pixel reference model matching the AArch64 disassembly instruction for instruction */
static void occ_raster_ref(const OccRasterArgs *a, OccRasterOut *out) {
    uint32_t pixel_count = 0;
    const uint8_t td = a->tile_dim;
    const uint32_t full_mask = a->full_tile_mask;

    for (int32_t iy = 0; iy < a->grid_h; iy++) {
        for (int32_t ix = 0; ix < a->grid_w; ix++) {
            const uint64_t idx = (uint64_t)(uint32_t)iy * (uint64_t)(uint32_t)a->grid_w + (uint64_t)(uint32_t)ix;
            const float h = a->heights[idx];
            const uint8_t raw_flag = a->cell_flags[idx];
            const float *xb = (const float *)(a->x_bounds + ((uint32_t)ix < a->x_cnt ? (size_t)(uint32_t)ix * 48u : 0u));
            const float *zb = (const float *)(a->z_bounds + ((uint32_t)iy < a->z_cnt ? (size_t)(uint32_t)iy * 48u : 0u));
            const float h2 = a->height_step + h;

            float min_x = FLT_MAX, max_x = -FLT_MAX;
            float min_y = FLT_MAX, max_y = -FLT_MAX;
            float min_z = FLT_MAX, max_z = -FLT_MAX;

            for (int k = 0; k < 2; k++) {
                const float th = (k == 0) ? h : h2;
                const float ty = fmaf(a->y_range, th, a->y_min);
                const float xs[2] = {fmaf(xb[2] - xb[0], th, xb[0]), fmaf(xb[3] - xb[1], th, xb[1])};
                const float zs[2] = {fmaf(zb[2] - zb[0], th, zb[0]), fmaf(zb[3] - zb[1], th, zb[1])};
                const float wy = fmaf(-a->vw[2], ty, a->vw[3]);
                const float xy = fmaf(-a->vx[2], ty, a->vx[3]);
                const float yy = fmaf(-a->vy[2], ty, a->vy[3]);
                const float zy = fmaf(-a->vz[2], ty, a->vz[3]);

                for (int cx = 0; cx < 2; cx++) {
                    const float wxy = fmaf(a->vw[0], xs[cx], wy);
                    const float xxy = fmaf(a->vx[0], xs[cx], xy);
                    const float yxy = fmaf(a->vy[0], xs[cx], yy);
                    const float zxy = fmaf(a->vz[0], xs[cx], zy);
                    for (int cz = 0; cz < 2; cz++) {
                        const float inv_w = 1.0f / fmaf(a->vw[1], zs[cz], wxy);
                        const float nx = fmaf(a->vx[1], zs[cz], xxy) * inv_w;
                        const float ny = fmaf(a->vy[1], zs[cz], yxy) * inv_w;
                        const float nz = fmaf(-a->vz[1], zs[cz], occ_neg(zxy));
                        if (!(h >= 1.0f) || !(k == 0 && cx == 0 && cz == 0)) {
                            if (min_x > nx) min_x = nx;
                            if (max_x < nx) max_x = nx;
                            if (min_y > ny) min_y = ny;
                            if (max_y < ny) max_y = ny;
                            if (!(h >= 1.0f)) {
                                if (min_z > nz) min_z = nz;
                                if (max_z < nz) max_z = nz;
                            }
                        } else {
                            min_x = occ_arm_fminnm(nx, FLT_MAX);
                            max_x = occ_arm_fmaxnm(nx, -FLT_MAX);
                            min_y = occ_arm_fminnm(ny, FLT_MAX);
                            max_y = occ_arm_fmaxnm(ny, -FLT_MAX);
                        }
                    }
                }
            }
            if (h >= 1.0f) {
                min_z = occ_arm_fminnm(a->far_depth, FLT_MAX);
                max_z = occ_arm_fmaxnm(a->far_depth, -FLT_MAX);
            }

            if (min_z < a->cull_min_z) continue;

            const uint32_t flag_hi = (min_z > a->flag_depth_thresh) ? 0u : a->flag_hi_bit;
            const uint8_t cell_flag = (uint8_t)(flag_hi | (raw_flag & a->flag_mask));
            const float cell_depth = (a->clamp_depth_min > max_z) ? a->clamp_depth_min : max_z;

            const int32_t x0 = occ_clamp_screen_coord(fmaf((min_x + 1.0f) * 0.5f, a->sw, a->bias), a->sw_m1);
            const int32_t x1 = occ_clamp_screen_coord(fmaf((max_x + 1.0f) * 0.5f, a->sw, occ_neg(a->bias)), a->sw_m1);
            const int32_t y0 = a->screen_h - 1 - occ_clamp_screen_coord(fmaf((max_y + 1.0f) * 0.5f, a->sh, occ_neg(a->bias)), a->sh_m1);
            const int32_t y1 = a->screen_h - 1 - occ_clamp_screen_coord(fmaf((min_y + 1.0f) * 0.5f, a->sh, a->bias), a->sh_m1);

            if (x0 > x1 || y0 > y1) continue;

            int32_t tx_in_lo = 0, tx_in_hi = 0, ty_in_lo = 0, ty_in_hi = 0;
            int has_int = 0;
            if (a->use_interior_fastpath) {
                tx_in_lo = (x0 + td - 1) / td;
                tx_in_hi = (x1 + 1) / td;
                ty_in_lo = (y0 + td - 1) / td;
                ty_in_hi = (y1 + 1) / td;
                has_int = (ty_in_lo < ty_in_hi) && (tx_in_lo < tx_in_hi);
                if (has_int) {
                    for (int32_t ty = ty_in_lo; ty < ty_in_hi; ty++) {
                        for (int32_t tx = tx_in_lo; tx < tx_in_hi; tx++) {
                            OccTile *t = &a->tiles[(size_t)ty * (size_t)a->tile_w + (size_t)tx];
                            t->mask |= (uint16_t)full_mask;
                            t->status |= cell_flag;
                            if (t->depth < cell_depth) t->depth = cell_depth;
                            pixel_count++;
                        }
                    }
                }
            }

            for (int32_t py = y0; py <= y1; py++) {
                const int32_t ty = py / td;
                const int32_t ly = py - ty * td;
                if (has_int && ty >= ty_in_lo && ty < ty_in_hi) {
                    for (int32_t px = x0; px <= x1; px++) {
                        const int32_t tx = px / td;
                        if (tx >= tx_in_lo && tx < tx_in_hi) continue;
                        const int32_t lx = px - tx * td;
                        OccTile *t = &a->tiles[(size_t)ty * (size_t)a->tile_w + (size_t)tx];
                        t->mask |= (uint16_t)(1u << (ly * td + lx));
                        t->status |= cell_flag;
                        if (t->depth < cell_depth) t->depth = cell_depth;
                        pixel_count++;
                    }
                } else {
                    for (int32_t px = x0; px <= x1; px++) {
                        const int32_t tx = px / td;
                        const int32_t lx = px - tx * td;
                        OccTile *t = &a->tiles[(size_t)ty * (size_t)a->tile_w + (size_t)tx];
                        t->mask |= (uint16_t)(1u << (ly * td + lx));
                        t->status |= cell_flag;
                        if (t->depth < cell_depth) t->depth = cell_depth;
                        pixel_count++;
                    }
                }
            }
        }
    }

    const uint32_t not_full_mask = (~0u) << ((uint32_t)td * (uint32_t)td);
    const float far_thresh = a->far_depth * 0.9990000128746033f;
    uint32_t far_cnt = 0, unfilled_cnt = 0, unflagged_cnt = 0;
    float g_min = -1.0f, g_max = -1.0f;
    uint8_t g_flags = 0;

    for (int32_t ty = 0; ty < a->tile_h; ty++) {
        for (int32_t tx = 0; tx < a->tile_w; tx++) {
            OccTile *t = &a->tiles[(size_t)ty * (size_t)a->tile_w + (size_t)tx];
            float d;
            if (((uint32_t)t->mask ^ not_full_mask) != 0xffffffffu) {
                t->pad |= 2u;
                d = a->far_depth;
                t->depth = d;
                unfilled_cnt++;
            } else {
                d = t->depth;
                if (far_thresh <= d) {
                    t->pad |= 1u;
                    far_cnt++;
                }
                if ((t->status & 3u) == 0u) unflagged_cnt++;
            }
            const uint8_t tf = t->status;
            const int g_valid = (g_min >= 0.0f) && (g_max >= 0.0f);
            if (!g_valid || !(g_min < d)) g_min = d;
            if (!g_valid || !(g_max > d)) g_max = d;
            g_flags |= tf;

            if (a->n_mips != 0) {
                uint32_t mi = (uint32_t)(ty >> 1) * (uint32_t)a->mip_descs[0].w + (uint32_t)(tx >> 1);
                if (mi >= a->mip_cap) mi = 0;
                OccMip *m = &a->mips[mi];
                const int m_valid = (m->min_d >= 0.0f) && (m->max_d >= 0.0f);
                if (!m_valid || !(m->min_d < d)) m->min_d = d;
                if (!m_valid || !(m->max_d > d)) m->max_d = d;
                m->flags |= tf;
            }
        }
    }
    const float inv_total = 1.0f / (float)(a->tile_w * a->tile_h);
    out->stats[0] = (float)far_cnt * inv_total;
    out->stats[1] = (float)unfilled_cnt * inv_total;
    out->stats[2] = inv_total * 0.0f;
    out->stats[3] = (float)unflagged_cnt * inv_total;
    out->global_min = g_min;
    out->global_max = g_max;
    out->global_flags = g_flags;

    if (a->n_mips >= 2) {
        for (uint8_t k = 0; k < a->n_mips - 1; k++) {
            const OccMipDesc sd = a->mip_descs[k < a->mip_desc_cnt ? k : 0];
            const OccMipDesc dd = a->mip_descs[(uint32_t)(k + 1) < a->mip_desc_cnt ? (k + 1) : 0];
            if (!sd.h || !sd.w) continue;
            for (uint16_t sy = 0; sy < sd.h; sy++) {
                for (uint16_t sx = 0; sx < sd.w; sx++) {
                    uint32_t doff = (uint32_t)dd.offset + (uint32_t)(sy >> 1) * (uint32_t)dd.w + (uint32_t)(sx >> 1);
                    if (doff >= a->mip_cap) doff = 0;
                    uint32_t soff = (uint32_t)sd.offset + (uint32_t)sy * (uint32_t)sd.w + (uint32_t)sx;
                    if (soff >= a->mip_cap) soff = 0;
                    OccMip *dm = &a->mips[doff];
                    if (((sy | sx) & 1u) == 0u) {
                        dm->min_d = -1.0f;
                        dm->max_d = -1.0f;
                        dm->flags = 0;
                    }
                    const OccMip *sm = &a->mips[soff];
                    if (!(sm->min_d >= 0.0f && sm->max_d >= 0.0f)) continue;
                    const int dv = (dm->min_d >= 0.0f) && (dm->max_d >= 0.0f);
                    if (!dv || !(dm->min_d < sm->min_d)) dm->min_d = sm->min_d;
                    if (!dv || !(dm->max_d > sm->max_d)) dm->max_d = sm->max_d;
                    dm->flags |= sm->flags;
                }
            }
        }
    }
    const uint8_t cmax = a->max_mip_cfg, nm = a->n_mips;
    out->max_mip_out = (uint8_t)(((cmax < nm) ? cmax : nm) - 1u);
    out->pixel_count = pixel_count;
}

static uint32_t rng_state;
static float frand(float lo, float hi) {
    rng_state = rng_state * 1664525u + 1013904223u;
    const float t = (float)(rng_state >> 8) * (1.0f / 16777216.0f);
    return lo + (hi - lo) * t;
}

static int run_case(uint32_t seed, int32_t gw, int32_t gh, int32_t tw, int32_t th, uint8_t td, uint8_t fastpath) {
    rng_state = seed;
    OccRasterArgs args;
    memset(&args, 0, sizeof args);
    args.grid_w = gw; args.grid_h = gh;
    args.tile_w = tw; args.tile_h = th;
    args.tile_dim = td;
    args.screen_w = tw * td;
    args.screen_h = th * td;
    args.use_interior_fastpath = fastpath;
    args.full_tile_mask = (uint32_t)((1u << (td * td)) - 1u);
    args.flag_mask = 3u;
    args.flag_hi_bit = (seed & 1u) ? 2u : 0u;
    args.x_cnt = (uint32_t)gw;
    args.z_cnt = (uint32_t)gh;

    /* Build mip chain down to 1x1 */
    OccMipDesc mds[8];
    uint32_t nm = 0, off = 0;
    uint32_t mw = (uint32_t)((tw + 1) / 2), mh = (uint32_t)((th + 1) / 2);
    while (nm < 8 && mw > 0 && mh > 0) {
        mds[nm].w = (uint16_t)mw;
        mds[nm].h = (uint16_t)mh;
        mds[nm].offset = (uint16_t)off;
        off += mw * mh;
        nm++;
        if (mw == 1 && mh == 1) break;
        mw = (mw > 1) ? ((mw + 1) / 2) : 1;
        mh = (mh > 1) ? ((mh + 1) / 2) : 1;
    }
    args.n_mips = (uint8_t)nm;
    args.max_mip_cfg = (uint8_t)(nm + 1);
    args.mip_desc_cnt = nm;
    args.mip_cap = off ? off : 1;
    args.mip_descs = mds;

    args.y_min = -50.0f;
    args.y_range = 100.0f;
    args.height_step = 0.08f;
    args.far_depth = 1000.0f;
    args.cull_min_z = 0.05f;
    args.clamp_depth_min = 0.2f;
    args.flag_depth_thresh = 250.0f;
    args.bias = 0.5f;
    args.sw = (float)args.screen_w;
    args.sw_m1 = args.sw - 1.0f;
    args.sh = (float)args.screen_h;
    args.sh_m1 = args.sh - 1.0f;

    /* Perspective-like projection coefficients */
    args.vx[0] = 1.4f;  args.vx[1] = 0.1f;  args.vx[2] = -0.05f; args.vx[3] = 0.0f;
    args.vy[0] = 0.05f; args.vy[1] = 1.6f;  args.vy[2] = 0.2f;   args.vy[3] = 0.0f;
    args.vz[0] = 0.1f;  args.vz[1] = -0.8f; args.vz[2] = 0.3f;   args.vz[3] = 120.0f;
    args.vw[0] = 0.02f; args.vw[1] = 0.9f;  args.vw[2] = -0.2f;  args.vw[3] = 100.0f;

    const size_t gn = (size_t)gw * (size_t)gh;
    const size_t tn = (size_t)tw * (size_t)th;
    const size_t mn = args.mip_cap;

    float *heights = (float *)malloc(gn * 4);
    uint8_t *cflags = (uint8_t *)malloc(gn);
    uint8_t *xbounds = (uint8_t *)malloc((size_t)gw * 48);
    uint8_t *zbounds = (uint8_t *)malloc((size_t)gh * 48);
    OccTile *t_ref = (OccTile *)calloc(tn, sizeof(OccTile));
    OccTile *t_opt = (OccTile *)calloc(tn, sizeof(OccTile));
    OccMip *m_ref = (OccMip *)malloc(mn * sizeof(OccMip));
    OccMip *m_opt = (OccMip *)malloc(mn * sizeof(OccMip));

    for (size_t i = 0; i < gn; i++) {
        heights[i] = (i % 7 == 0) ? 1.05f : frand(0.0f, 0.95f);
        cflags[i] = (uint8_t)(i & 3u);
    }
    for (int i = 0; i < gw; i++) {
        float *p = (float *)(xbounds + (size_t)i * 48);
        p[0] = -80.0f + i * 25.0f; p[1] = p[0] + 24.0f;
        p[2] = p[0] + 1.0f;        p[3] = p[1] - 1.0f;
    }
    for (int i = 0; i < gh; i++) {
        float *p = (float *)(zbounds + (size_t)i * 48);
        p[0] = -60.0f + i * 22.0f; p[1] = p[0] + 21.0f;
        p[2] = p[0] + 0.5f;        p[3] = p[1] - 0.5f;
    }
    for (size_t i = 0; i < mn; i++) {
        m_ref[i].min_d = m_opt[i].min_d = -1.0f;
        m_ref[i].max_d = m_opt[i].max_d = -1.0f;
        m_ref[i].flags = m_opt[i].flags = 0;
        m_ref[i].pad[0] = m_ref[i].pad[1] = m_ref[i].pad[2] = 0xa5;
        m_opt[i].pad[0] = m_opt[i].pad[1] = m_opt[i].pad[2] = 0xa5;
    }

    args.heights = heights;
    args.cell_flags = cflags;
    args.x_bounds = xbounds;
    args.z_bounds = zbounds;

    OccRasterArgs a_ref = args, a_opt = args;
    a_ref.tiles = t_ref; a_ref.mips = m_ref;
    a_opt.tiles = t_opt; a_opt.mips = m_opt;

    OccRasterOut o_ref, o_opt;
    memset(&o_ref, 0, sizeof o_ref);
    memset(&o_opt, 0, sizeof o_opt);
    occ_raster_ref(&a_ref, &o_ref);
    occ_raster_run(&a_opt, &o_opt);

    int err = 0;
    if (memcmp(&o_ref, &o_opt, sizeof o_ref) != 0) {
        fprintf(stderr, "FAIL seed=%u td=%u out mismatch: ref=(%u,%g,%g) opt=(%u,%g,%g)\n",
                seed, td, o_ref.pixel_count, o_ref.global_min, o_ref.global_max,
                o_opt.pixel_count, o_opt.global_min, o_opt.global_max);
        err = 1;
    }
    if (!err && memcmp(t_ref, t_opt, tn * sizeof(OccTile)) != 0) {
        for (size_t i = 0; i < tn; i++) {
            if (memcmp(&t_ref[i], &t_opt[i], sizeof(OccTile)) != 0) {
                fprintf(stderr, "FAIL seed=%u td=%u tile[%zu] ref=(%g,0x%04x,0x%02x,0x%02x) opt=(%g,0x%04x,0x%02x,0x%02x)\n",
                        seed, td, i, t_ref[i].depth, t_ref[i].mask, t_ref[i].pad, t_ref[i].status,
                        t_opt[i].depth, t_opt[i].mask, t_opt[i].pad, t_opt[i].status);
                break;
            }
        }
        err = 1;
    }
    if (!err && memcmp(m_ref, m_opt, mn * sizeof(OccMip)) != 0) {
        fprintf(stderr, "FAIL seed=%u td=%u mips mismatch\n", seed, td);
        err = 1;
    }

    free(heights); free(cflags); free(xbounds); free(zbounds);
    free(t_ref); free(t_opt); free(m_ref); free(m_opt);
    return err;
}

int main(void) {
    int fails = 0;
    for (uint8_t td = 1; td <= 4; td++) {
        for (uint8_t fp = 0; fp <= 1; fp++) {
            fails += run_case(100u + td * 10u + fp, 8, 8, 24, 16, td, fp);
            fails += run_case(200u + td * 10u + fp, 16, 12, 32, 18, td, fp);
            fails += run_case(300u + td * 10u + fp, 1, 1, 8, 8, td, fp);
        }
    }
    if (fails) return 1;
    printf("OK: OCC_AVX2_FMA=%d all 24 randomized cases matched bit-for-bit\n", OCC_AVX2_FMA);
    return 0;
}
"""


class OccRasterTests(unittest.TestCase):
    def test_bit_exact_avx2_and_scalar(self):
        cc = compiler_command("CC", "clang", "gcc", "cc")
        self.assertTrue(cc and cc[0], "C compiler not found (set CC or install clang/gcc)")
        with tempfile.TemporaryDirectory() as td:
            baseline = (["-mno-avx", "-mno-avx2", "-mno-fma"]
                        if platform.machine().lower() in ("x86_64", "amd64", "i386", "i686") else [])
            src = Path(td) / "test_occ.c"
            src.write_text(TEST_BIN_C, encoding="utf-8")
            probe_src = Path(td) / "cpu_probe.c"
            probe_exe = Path(td) / "cpu_probe.exe"
            probe_src.write_text(CPU_PROBE_C, encoding="utf-8")
            for extra in ([], ["-mavx2", "-mfma"]):
                if extra:
                    r = subprocess.run([*cc, *baseline, str(probe_src), "-o", str(probe_exe)], capture_output=True, text=True)
                    self.assertEqual(r.returncode, 0, f"CPU probe compile failed: {r.stderr}")
                    r = subprocess.run([str(probe_exe)], capture_output=True, text=True)
                    self.assertIn(r.returncode, (0, 1), f"CPU probe failed: {r.stderr}")
                    if r.returncode == 1:
                        print("AVX2/FMA test skipped: CPU or OS support unavailable")
                        continue
                exe = Path(td) / ("test_avx2.exe" if extra else "test_scalar.exe")
                cmd = [*cc, "-O2", "-I", str(ROOT / "game"), *(extra or baseline), str(src), "-o", str(exe)]
                r = subprocess.run(cmd, capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, f"compile failed ({extra}): {r.stderr}")
                rr = subprocess.run([str(exe)], capture_output=True, text=True)
                self.assertEqual(rr.returncode, 0, f"test failed ({extra}): {rr.stdout} {rr.stderr}")


if __name__ == "__main__":
    unittest.main()
