/* Software occlusion heightfield rasterizer and Hi-Z mip pyramid kernel (f_808226e0 +0x48c..+0x117c).
   Bit-for-bit equivalent to the lifted AArch64 routine: 8-corner projection (AVX2+FMA when available),
   O(tiles) bit-parallel tile span rasterization (replacing the per-pixel division loop), and Hi-Z mip reduction. */
#ifndef OCC_RASTER_H
#define OCC_RASTER_H

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__AVX2__) && defined(__FMA__)
#include <immintrin.h>
#define OCC_AVX2_FMA 1
#else
#define OCC_AVX2_FMA 0
#endif

#if defined(__FAST_MATH__)
#error "occ_raster.h must not be built with -ffast-math"
#endif
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

typedef struct {
    float depth;
    uint16_t mask;
    uint8_t pad;
    uint8_t status;
} OccTile;

#pragma pack(push, 1)
typedef struct {
    float min_d;
    float max_d;
    uint8_t flags;
    uint8_t pad[3];
} OccMip;

typedef struct {
    uint16_t w;
    uint16_t h;
    uint16_t offset;
} OccMipDesc;
#pragma pack(pop)

_Static_assert(sizeof(OccTile) == 8, "OccTile size");
_Static_assert(sizeof(OccMip) == 12, "OccMip size");
_Static_assert(sizeof(OccMipDesc) == 6, "OccMipDesc size");

typedef struct {
    /* Dimensions & tile settings */
    int32_t grid_w;
    int32_t grid_h;
    int32_t tile_w;
    int32_t tile_h;
    int32_t screen_w;
    int32_t screen_h;
    uint8_t tile_dim;
    uint8_t n_mips;
    uint8_t max_mip_cfg;
    uint8_t use_interior_fastpath;

    uint32_t full_tile_mask;
    uint32_t flag_mask;
    uint32_t flag_hi_bit;
    uint32_t x_cnt;
    uint32_t z_cnt;
    uint32_t mip_cap;
    uint32_t mip_desc_cnt;

    /* Floating-point parameters */
    float y_min;
    float y_range;
    float height_step;
    float far_depth;
    float cull_min_z;
    float clamp_depth_min;
    float flag_depth_thresh;
    float bias;
    float sw;
    float sw_m1;
    float sh;
    float sh_m1;

    /* Transform rows at +0x48c */
    float vx[4];
    float vy[4];
    float vz[4];
    float vw[4];

    /* Guest pointers (already range-checked) */
    const float *heights;          /* float[grid_w * grid_h] */
    const uint8_t *cell_flags;     /* uint8_t[grid_w * grid_h] */
    const uint8_t *x_bounds;       /* 48-byte stride structs, first 4 floats read */
    const uint8_t *z_bounds;       /* 48-byte stride structs, first 4 floats read */
    const OccMipDesc *mip_descs;   /* OccMipDesc[max(mip_desc_cnt, 1)] */
    OccTile *tiles;                /* OccTile[tile_w * tile_h] */
    OccMip *mips;                  /* OccMip[mip_cap] */
} OccRasterArgs;

typedef struct {
    uint32_t pixel_count;          /* return value in w8 at +0x117c */
    float stats[4];                /* self+0x690..0x69c */
    float global_min;              /* self+0x6a0 */
    float global_max;              /* self+0x6a4 */
    uint8_t global_flags;          /* self+0x6a8 */
    uint8_t max_mip_out;           /* self+0x6da */
} OccRasterOut;

static inline uint32_t occ_f2u(float x) {
    uint32_t u;
    memcpy(&u, &x, 4);
    return u;
}

static inline float occ_u2f(uint32_t u) {
    float x;
    memcpy(&x, &u, 4);
    return x;
}

static inline float occ_neg(float x) {
    return occ_u2f(occ_f2u(x) ^ 0x80000000u);
}

static inline int occ_is_qnan(uint32_t u) {
    return (u & 0x7fc00000u) == 0x7fc00000u && (u & 0x007fffffu) != 0;
}

/* Arm FPMinNum(a, b) / FPMaxNum(a, b) for corner 0 in h >= 1.0f */
static inline float occ_arm_fminnm(float a, float b) {
    const uint32_t au = occ_f2u(a), bu = occ_f2u(b);
    const int a_qnan = occ_is_qnan(au), b_qnan = occ_is_qnan(bu);
    if (a_qnan && !b_qnan) return b;
    if (b_qnan && !a_qnan) return a;
    if (((au | bu) & 0x7fffffffu) == 0) return occ_u2f((au | bu) & 0x80000000u);
    if (isnan(a) || isnan(b)) {
        if ((au & 0x7fffffffu) > 0x7f800000u && !(au & 0x00400000u)) return occ_u2f(au | 0x00400000u);
        if ((bu & 0x7fffffffu) > 0x7f800000u && !(bu & 0x00400000u)) return occ_u2f(bu | 0x00400000u);
        return occ_u2f(au | 0x00400000u);
    }
    return a < b ? a : b;
}

static inline float occ_arm_fmaxnm(float a, float b) {
    const uint32_t au = occ_f2u(a), bu = occ_f2u(b);
    const int a_qnan = occ_is_qnan(au), b_qnan = occ_is_qnan(bu);
    if (a_qnan && !b_qnan) return b;
    if (b_qnan && !a_qnan) return a;
    if (((au | bu) & 0x7fffffffu) == 0) return occ_u2f((au & bu) & 0x80000000u);
    if (isnan(a) || isnan(b)) {
        if ((au & 0x7fffffffu) > 0x7f800000u && !(au & 0x00400000u)) return occ_u2f(au | 0x00400000u);
        if ((bu & 0x7fffffffu) > 0x7f800000u && !(bu & 0x00400000u)) return occ_u2f(bu | 0x00400000u);
        return occ_u2f(au | 0x00400000u);
    }
    return a > b ? a : b;
}

static inline int32_t occ_fcvtzs(float v) {
    if (isnan(v)) return 0;
    if (v >= 2147483648.0f) return INT32_MAX;
    if (v < -2147483648.0f) return INT32_MIN;
    return (int32_t)v;
}

static inline int32_t occ_clamp_screen_coord(float v, float max_v) {
    float c = v;
    if (c > max_v) c = max_v;
    if (v < 0.0f) c = 0.0f;
    return occ_fcvtzs(c);
}

static void occ_project_8(const OccRasterArgs *a, float h, const float *xb, const float *zb,
                          int need_z, float *out_min_x, float *out_max_x,
                          float *out_min_y, float *out_max_y,
                          float *out_min_z, float *out_max_z) {
    const float h2 = a->height_step + h;
    const float dx0 = xb[2] - xb[0], dx1 = xb[3] - xb[1];
    const float dz0 = zb[2] - zb[0], dz1 = zb[3] - zb[1];
    const float x00 = fmaf(dx0, h, xb[0]),  x10 = fmaf(dx1, h, xb[1]);
    const float z00 = fmaf(dz0, h, zb[0]),  z10 = fmaf(dz1, h, zb[1]);
    const float y0  = fmaf(a->y_range, h, a->y_min);
    const float x01 = fmaf(dx0, h2, xb[0]), x11 = fmaf(dx1, h2, xb[1]);
    const float z01 = fmaf(dz0, h2, zb[0]), z11 = fmaf(dz1, h2, zb[1]);
    const float y1  = fmaf(a->y_range, h2, a->y_min);

    float ndc_x[8], ndc_y[8], cz[8];

#if OCC_AVX2_FMA
    const __m256 px = _mm256_setr_ps(x00, x00, x10, x10, x01, x01, x11, x11);
    const __m256 pz = _mm256_setr_ps(z00, z10, z00, z10, z01, z11, z01, z11);
    const __m256 py = _mm256_setr_ps(y0,  y0,  y0,  y0,  y1,  y1,  y1,  y1);
    const __m256 ones = _mm256_set1_ps(1.0f);

    const __m256 wy = _mm256_fnmadd_ps(_mm256_set1_ps(a->vw[2]), py, _mm256_set1_ps(a->vw[3]));
    const __m256 xy = _mm256_fnmadd_ps(_mm256_set1_ps(a->vx[2]), py, _mm256_set1_ps(a->vx[3]));
    const __m256 yy = _mm256_fnmadd_ps(_mm256_set1_ps(a->vy[2]), py, _mm256_set1_ps(a->vy[3]));

    const __m256 wxy = _mm256_fmadd_ps(_mm256_set1_ps(a->vw[0]), px, wy);
    const __m256 xxy = _mm256_fmadd_ps(_mm256_set1_ps(a->vx[0]), px, xy);
    const __m256 yxy = _mm256_fmadd_ps(_mm256_set1_ps(a->vy[0]), px, yy);

    const __m256 w = _mm256_fmadd_ps(_mm256_set1_ps(a->vw[1]), pz, wxy);
    const __m256 x = _mm256_fmadd_ps(_mm256_set1_ps(a->vx[1]), pz, xxy);
    const __m256 y = _mm256_fmadd_ps(_mm256_set1_ps(a->vy[1]), pz, yxy);

    const __m256 inv_w = _mm256_div_ps(ones, w);
    _mm256_storeu_ps(ndc_x, _mm256_mul_ps(x, inv_w));
    _mm256_storeu_ps(ndc_y, _mm256_mul_ps(y, inv_w));

    if (need_z) {
        const __m256 zy = _mm256_fnmadd_ps(_mm256_set1_ps(a->vz[2]), py, _mm256_set1_ps(a->vz[3]));
        const __m256 zxy = _mm256_fmadd_ps(_mm256_set1_ps(a->vz[0]), px, zy);
        const __m256 z = _mm256_fnmsub_ps(_mm256_set1_ps(a->vz[1]), pz, zxy);
        _mm256_storeu_ps(cz, z);
    }
#else
    const float px[8] = {x00, x00, x10, x10, x01, x01, x11, x11};
    const float pz[8] = {z00, z10, z00, z10, z01, z11, z01, z11};
    const float py[8] = {y0,  y0,  y0,  y0,  y1,  y1,  y1,  y1};
    for (int i = 0; i < 8; i++) {
        const float wy = fmaf(-a->vw[2], py[i], a->vw[3]);
        const float xy = fmaf(-a->vx[2], py[i], a->vx[3]);
        const float yy = fmaf(-a->vy[2], py[i], a->vy[3]);
        const float wxy = fmaf(a->vw[0], px[i], wy);
        const float xxy = fmaf(a->vx[0], px[i], xy);
        const float yxy = fmaf(a->vy[0], px[i], yy);
        const float w = fmaf(a->vw[1], pz[i], wxy);
        const float inv_w = 1.0f / w;
        ndc_x[i] = fmaf(a->vx[1], pz[i], xxy) * inv_w;
        ndc_y[i] = fmaf(a->vy[1], pz[i], yxy) * inv_w;
        if (need_z) {
            const float zy = fmaf(-a->vz[2], py[i], a->vz[3]);
            const float zxy = fmaf(a->vz[0], px[i], zy);
            cz[i] = fmaf(-a->vz[1], pz[i], occ_neg(zxy));
        }
    }
#endif

    float min_x, max_x, min_y, max_y, min_z, max_z;
    if (need_z) {
        min_x = FLT_MAX;  max_x = -FLT_MAX;
        min_y = FLT_MAX;  max_y = -FLT_MAX;
        min_z = FLT_MAX;  max_z = -FLT_MAX;
        for (int i = 0; i < 8; i++) {
            if (min_x > ndc_x[i]) min_x = ndc_x[i];
            if (min_y > ndc_y[i]) min_y = ndc_y[i];
            if (min_z > cz[i])    min_z = cz[i];
            if (max_x < ndc_x[i]) max_x = ndc_x[i];
            if (max_y < ndc_y[i]) max_y = ndc_y[i];
            if (max_z < cz[i])    max_z = cz[i];
        }
    } else {
        min_x = occ_arm_fminnm(ndc_x[0], FLT_MAX);
        max_x = occ_arm_fmaxnm(ndc_x[0], -FLT_MAX);
        min_y = occ_arm_fminnm(ndc_y[0], FLT_MAX);
        max_y = occ_arm_fmaxnm(ndc_y[0], -FLT_MAX);
        for (int i = 1; i < 8; i++) {
            if (min_x > ndc_x[i]) min_x = ndc_x[i];
            if (min_y > ndc_y[i]) min_y = ndc_y[i];
            if (max_x < ndc_x[i]) max_x = ndc_x[i];
            if (max_y < ndc_y[i]) max_y = ndc_y[i];
        }
        min_z = occ_arm_fminnm(a->far_depth, FLT_MAX);
        max_z = occ_arm_fmaxnm(a->far_depth, -FLT_MAX);
    }

    *out_min_x = min_x;
    *out_max_x = max_x;
    *out_min_y = min_y;
    *out_max_y = max_y;
    *out_min_z = min_z;
    *out_max_z = max_z;
}

static void occ_raster_run(const OccRasterArgs *a, OccRasterOut *out) {
    uint32_t pixel_count = 0;
    const uint8_t td = a->tile_dim;
    const int32_t tile_w = a->tile_w;
    const uint16_t full_mask16 = (uint16_t)a->full_tile_mask;

    /* Precomputed row bit-spread tables for D=4: bit (4*r) set for r in [ly0..ly1] */
    static const uint16_t Y_SPREAD4[4][4] = {
        {0x0001, 0x0011, 0x0111, 0x1111},
        {0x0000, 0x0010, 0x0110, 0x1110},
        {0x0000, 0x0000, 0x0100, 0x1100},
        {0x0000, 0x0000, 0x0000, 0x1000},
    };

    for (int32_t iy = 0; iy < a->grid_h; iy++) {
        const uint64_t row_base = (uint64_t)(uint32_t)iy * (uint64_t)(uint32_t)a->grid_w;
        const float *zb = (const float *)(a->z_bounds + ((uint64_t)(uint32_t)iy < a->z_cnt ? (uint64_t)(uint32_t)iy * 48ull : 0ull));

        for (int32_t ix = 0; ix < a->grid_w; ix++) {
            const uint64_t idx = row_base + (uint64_t)(uint32_t)ix;
            const float h = a->heights[idx];
            const uint8_t raw_flag = a->cell_flags[idx];
            const float *xb = (const float *)(a->x_bounds + ((uint64_t)(uint32_t)ix < a->x_cnt ? (uint64_t)(uint32_t)ix * 48ull : 0ull));

            float min_x, max_x, min_y, max_y, min_z, max_z;
            occ_project_8(a, h, xb, zb, !(h >= 1.0f), &min_x, &max_x, &min_y, &max_y, &min_z, &max_z);

            if (min_z < a->cull_min_z) continue;

            const uint32_t flag_hi = (min_z > a->flag_depth_thresh) ? 0u : a->flag_hi_bit;
            const uint8_t cell_flag = (uint8_t)(flag_hi | (raw_flag & a->flag_mask));
            const float cell_depth = (a->clamp_depth_min > max_z) ? a->clamp_depth_min : max_z;

            const float sx0 = fmaf((min_x + 1.0f) * 0.5f, a->sw, a->bias);
            const float sy0 = fmaf((max_y + 1.0f) * 0.5f, a->sh, occ_neg(a->bias));
            const float sx1 = fmaf((max_x + 1.0f) * 0.5f, a->sw, occ_neg(a->bias));
            const float sy1 = fmaf((min_y + 1.0f) * 0.5f, a->sh, a->bias);

            const int32_t x0 = occ_clamp_screen_coord(sx0, a->sw_m1);
            const int32_t x1 = occ_clamp_screen_coord(sx1, a->sw_m1);
            const int32_t y0 = a->screen_h - 1 - occ_clamp_screen_coord(sy0, a->sh_m1);
            const int32_t y1 = a->screen_h - 1 - occ_clamp_screen_coord(sy1, a->sh_m1);

            if (x0 > x1 || y0 > y1) continue;

            const uint32_t rect_pixels = (uint32_t)(x1 - x0 + 1) * (uint32_t)(y1 - y0 + 1);
            if (a->use_interior_fastpath) {
                const int32_t tx_in_lo = (x0 + td - 1) / td;
                const int32_t tx_in_hi = (x1 + 1) / td;
                const int32_t ty_in_lo = (y0 + td - 1) / td;
                const int32_t ty_in_hi = (y1 + 1) / td;
                if (ty_in_lo < ty_in_hi && tx_in_lo < tx_in_hi) {
                    const uint32_t int_tiles = (uint32_t)(tx_in_hi - tx_in_lo) * (uint32_t)(ty_in_hi - ty_in_lo);
                    pixel_count += rect_pixels - int_tiles * ((uint32_t)td * (uint32_t)td - 1u);
                } else {
                    pixel_count += rect_pixels;
                }
            } else {
                pixel_count += rect_pixels;
            }

            if (td == 4) {
                const int32_t tx0 = x0 >> 2, tx1 = x1 >> 2;
                const int32_t ty0 = y0 >> 2, ty1 = y1 >> 2;
                if (tx0 == tx1 && ty0 == ty1) {
                    OccTile *t = &a->tiles[(size_t)ty0 * (size_t)tile_w + (size_t)tx0];
                    const uint16_t lx = (uint16_t)((1u << ((x1 & 3) + 1)) - (1u << (x0 & 3)));
                    t->mask |= (uint16_t)(lx * Y_SPREAD4[y0 & 3][y1 & 3]);
                    t->status |= cell_flag;
                    if (t->depth < cell_depth) t->depth = cell_depth;
                } else {
                    for (int32_t ty = ty0; ty <= ty1; ty++) {
                        const int32_t ly0 = (ty == ty0) ? (y0 & 3) : 0;
                        const int32_t ly1 = (ty == ty1) ? (y1 & 3) : 3;
                        const uint16_t y_spread = Y_SPREAD4[ly0][ly1];
                        OccTile *row = &a->tiles[(size_t)ty * (size_t)tile_w];

                        if (tx0 == tx1) {
                            const uint16_t lx = (uint16_t)((1u << ((x1 & 3) + 1)) - (1u << (x0 & 3)));
                            OccTile *t = &row[tx0];
                            t->mask |= (uint16_t)(lx * y_spread);
                            t->status |= cell_flag;
                            if (t->depth < cell_depth) t->depth = cell_depth;
                        } else {
                            /* Left edge tile */
                            const uint16_t lx_left = (uint16_t)(0x10u - (1u << (x0 & 3)));
                            row[tx0].mask |= (uint16_t)(lx_left * y_spread);
                            row[tx0].status |= cell_flag;
                            if (row[tx0].depth < cell_depth) row[tx0].depth = cell_depth;

                            /* Full horizontal spans (may still have partial Y if ty == ty0 or ty1) */
                            const uint16_t mid_mask = (uint16_t)(0xfu * y_spread);
                            for (int32_t tx = tx0 + 1; tx < tx1; tx++) {
                                row[tx].mask |= mid_mask;
                                row[tx].status |= cell_flag;
                                if (row[tx].depth < cell_depth) row[tx].depth = cell_depth;
                            }

                            /* Right edge tile */
                            const uint16_t lx_right = (uint16_t)((1u << ((x1 & 3) + 1)) - 1u);
                            row[tx1].mask |= (uint16_t)(lx_right * y_spread);
                            row[tx1].status |= cell_flag;
                            if (row[tx1].depth < cell_depth) row[tx1].depth = cell_depth;
                        }
                    }
                }
            } else {
                const int32_t tx0 = x0 / td, tx1 = x1 / td;
                const int32_t ty0 = y0 / td, ty1 = y1 / td;
                for (int32_t ty = ty0; ty <= ty1; ty++) {
                    const int32_t ly0 = (ty == ty0) ? (y0 - ty * td) : 0;
                    const int32_t ly1 = (ty == ty1) ? (y1 - ty * td) : (td - 1);
                    uint16_t y_spread = 0;
                    for (int32_t ly = ly0; ly <= ly1; ly++) y_spread |= (uint16_t)(1u << (ly * td));
                    OccTile *row = &a->tiles[(size_t)ty * (size_t)tile_w];
                    for (int32_t tx = tx0; tx <= tx1; tx++) {
                        const int32_t lx0 = (tx == tx0) ? (x0 - tx * td) : 0;
                        const int32_t lx1 = (tx == tx1) ? (x1 - tx * td) : (td - 1);
                        const uint16_t lx = (uint16_t)((1u << (lx1 + 1)) - (1u << lx0));
                        row[tx].mask |= (uint16_t)(lx * y_spread);
                        row[tx].status |= cell_flag;
                        if (row[tx].depth < cell_depth) row[tx].depth = cell_depth;
                    }
                }
            }
        }
    }

    (void)full_mask16;

    /* Phase 3: Tile classification, stats, and Hi-Z pyramid (+0x0dd0..+0x117c) */
    const uint32_t not_full_mask = (~0u) << ((uint32_t)td * (uint32_t)td);
    const float far_thresh = a->far_depth * 0.9990000128746033f;

    uint32_t far_cnt = 0;
    uint32_t unfilled_cnt = 0;
    uint32_t unflagged_cnt = 0;
    float g_min = -1.0f;
    float g_max = -1.0f;
    uint8_t g_flags = 0;

    const uint16_t mip0_w = (a->n_mips != 0) ? a->mip_descs[0].w : 0;

    for (int32_t ty = 0; ty < a->tile_h; ty++) {
        OccTile *row = &a->tiles[(size_t)ty * (size_t)tile_w];
        const uint32_t my_base = (uint32_t)(ty >> 1) * (uint32_t)mip0_w;
        for (int32_t tx = 0; tx < tile_w; tx++) {
            OccTile *t = &row[tx];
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
                if ((t->status & 3u) == 0u) {
                    unflagged_cnt++;
                }
            }

            const uint8_t tf = t->status;
            const int g_valid = (g_min >= 0.0f) && (g_max >= 0.0f);
            if (!g_valid || !(g_min < d)) g_min = d;
            if (!g_valid || !(g_max > d)) g_max = d;
            g_flags |= tf;

            if (a->n_mips != 0) {
                uint32_t mi = my_base + (uint32_t)(tx >> 1);
                if (mi >= a->mip_cap) mi = 0;
                OccMip *m = &a->mips[mi];
                const int m_valid = (m->min_d >= 0.0f) && (m->max_d >= 0.0f);
                if (!m_valid || !(m->min_d < d)) m->min_d = d;
                if (!m_valid || !(m->max_d > d)) m->max_d = d;
                m->flags |= tf;
            }
        }
    }

    const float inv_total = 1.0f / (float)(tile_w * a->tile_h);
    out->stats[0] = (float)far_cnt * inv_total;
    out->stats[1] = (float)unfilled_cnt * inv_total;
    out->stats[2] = inv_total * 0.0f;
    out->stats[3] = (float)unflagged_cnt * inv_total;
    out->global_min = g_min;
    out->global_max = g_max;
    out->global_flags = g_flags;

    if (a->n_mips >= 2) {
        for (uint8_t k = 0; k < a->n_mips - 1; k++) {
            const uint32_t src_idx = (k < a->mip_desc_cnt) ? (uint32_t)k : 0u;
            const uint32_t dst_idx = ((uint32_t)(k + 1) < a->mip_desc_cnt) ? (uint32_t)(k + 1) : 0u;
            const OccMipDesc src_desc = a->mip_descs[src_idx];
            const OccMipDesc dst_desc = a->mip_descs[dst_idx];
            if (src_desc.h == 0 || src_desc.w == 0) continue;

            for (uint16_t sy = 0; sy < src_desc.h; sy++) {
                const uint32_t dy_base = (uint32_t)dst_desc.offset + (uint32_t)(sy >> 1) * (uint32_t)dst_desc.w;
                const uint32_t sy_base = (uint32_t)src_desc.offset + (uint32_t)sy * (uint32_t)src_desc.w;
                for (uint16_t sx = 0; sx < src_desc.w; sx++) {
                    uint32_t d_off = dy_base + (uint32_t)(sx >> 1);
                    if (d_off >= a->mip_cap) d_off = 0;
                    uint32_t s_off = sy_base + (uint32_t)sx;
                    if (s_off >= a->mip_cap) s_off = 0;

                    OccMip *dm = &a->mips[d_off];
                    if (((sy | sx) & 1u) == 0u) {
                        dm->min_d = -1.0f;
                        dm->max_d = -1.0f;
                        dm->flags = 0;
                    }
                    const OccMip *sm = &a->mips[s_off];
                    if (!(sm->min_d >= 0.0f && sm->max_d >= 0.0f)) continue;

                    const int dm_valid = (dm->min_d >= 0.0f) && (dm->max_d >= 0.0f);
                    if (!dm_valid || !(dm->min_d < sm->min_d)) dm->min_d = sm->min_d;
                    if (!dm_valid || !(dm->max_d > sm->max_d)) dm->max_d = sm->max_d;
                    dm->flags |= sm->flags;
                }
            }
        }
    }

    const uint8_t c_max = a->max_mip_cfg;
    const uint8_t n_m = a->n_mips;
    out->max_mip_out = (uint8_t)(((c_max < n_m) ? c_max : n_m) - 1u);
    out->pixel_count = pixel_count;
}

#endif /* OCC_RASTER_H */
