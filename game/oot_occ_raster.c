/* (longshot) HOS_NATIVE_OCC_RASTER: software occlusion heightfield tile rasterizer + Hi-Z pyramid
   on host code (f_808226e0 +0x48c..+0x117c), bit-for-bit equivalent to the lifted code.

   HOS_NATIVE_OCC_RASTER unset / 1 : enabled (default)
   HOS_NATIVE_OCC_RASTER=0         : disabled (runs lifted)
   HOS_NATIVE_OCC_RASTER=check     : runs native into shadow copies, lets lifted run for real, and compares every byte
                                     of tiles, mips, stats (self+0x690..0x6a8, +0x6da), and w8 at occ.rasterEnd (+0x117c).
   HOS_AB may also toggle HOS_NATIVE_OCC_RASTER between 0 and 1. */
#include "game_host.h"
#include "sites.h"
#include "occ_raster.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* FPCR mask matching cloth kernels: allow default RMode and optional FZ (bit 24).
   Note: if any intermediate produces subnormals under FZ=1, check mode catches it. */
#define OCC_FPCR_MASK (UINT64_C(0x06C8FF07) | (UINT64_C(1) << 32))

enum { OCC_OFF = 0, OCC_ON = 1, OCC_CHECK = 2 };
static int occ_mode_now = -1;
static int occ_end_missing = 0;

static int occ_mode_read(void) {
    const char *v = getenv("HOS_NATIVE_OCC_RASTER");
    return !env_on_or("HOS_NATIVE_OCC_RASTER", 1) ? OCC_OFF : (v && (v[0] | 0x20) == 'c') ? OCC_CHECK : OCC_ON;
}

static int occ_mode(void) {
    int m = __atomic_load_n(&occ_mode_now, __ATOMIC_RELAXED);
    if (m < 0) {
        int unset = -1;
        m = occ_mode_read();
        if (__atomic_compare_exchange_n(&occ_mode_now, &unset, m, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) && m) {
            hos_log("oot: occ_raster: host occlusion rasterizer f_808226e0 (HOS_NATIVE_OCC_RASTER%s)",
                    m == OCC_CHECK ? "=check: each call compared with the lifted code, which is kept"
                                   : ", on by default; =0 runs it lifted");
            if (m == OCC_CHECK && occ_end_missing)
                hos_log("oot: occ_raster: occ.rasterEnd site missing; check compares disabled");
        }
        m = __atomic_load_n(&occ_mode_now, __ATOMIC_RELAXED);
    }
    return m;
}

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline float rdf32(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
static inline void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void wrf32(uint8_t *p, float v) { memcpy(p, &v, 4); }

static inline float vreg_f32(const Ctx *c, int r, int lane) {
    const uint64_t w = c->vreg[r][lane >> 1];
    const uint32_t u = (uint32_t)(lane & 1 ? (w >> 32) : w);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static int occ_readable(const void *p, size_t n) {
    if (!n) return 1;
    uintptr_t cur = (uintptr_t)p, end = cur + n;
    if (end < cur) return 0;
#ifdef _WIN32
    while (cur < end) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery((const void *)cur, &m, sizeof m) || m.State != MEM_COMMIT ||
            (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(m.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                           PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return 0;
        uintptr_t next = (uintptr_t)m.BaseAddress + m.RegionSize;
        if (next <= cur) return 0;
        cur = next;
    }
    return 1;
#else
    (void)p;
    return 1;
#endif
}

/* Counters & periodic check reporting */
static long occ_total_calls;
static long occ_total_native;
static long occ_total_declined;
static long occ_total_checked;
static long occ_total_unchecked;
static long occ_total_mismatch;
static int occ_reported;
static int64_t occ_last_log;
#define OCC_LOG_NS 10000000000LL

static void occ_log_stats(const char *prefix) {
    hos_log("oot: occ_raster%s: calls %ld (native %ld, lifted %ld), compared %ld, not compared %ld, MISMATCHES %ld",
            prefix,
            __atomic_load_n(&occ_total_calls, __ATOMIC_RELAXED),
            __atomic_load_n(&occ_total_native, __ATOMIC_RELAXED),
            __atomic_load_n(&occ_total_declined, __ATOMIC_RELAXED),
            __atomic_load_n(&occ_total_checked, __ATOMIC_RELAXED),
            __atomic_load_n(&occ_total_unchecked, __ATOMIC_RELAXED),
            __atomic_load_n(&occ_total_mismatch, __ATOMIC_RELAXED));
}

typedef struct {
    int pending;
    uint8_t *real_tiles;
    uint8_t *copy_tiles;
    size_t tiles_bytes;
    uint8_t *real_mips;
    uint8_t *copy_mips;
    size_t mips_bytes;
    uint8_t *real_self;
    OccRasterOut expected;
    int32_t grid_w, grid_h, tile_w, tile_h;
} OccCheckState;

static _Thread_local OccCheckState occ_chk;
static _Thread_local uint8_t *occ_scratch;
static _Thread_local size_t occ_scratch_cap;

static int occ_ensure_scratch(size_t need) {
    if (occ_scratch_cap >= need) return 1;
    uint8_t *p = (uint8_t *)realloc(occ_scratch, need);
    if (!p) return 0;
    occ_scratch = p;
    occ_scratch_cap = need;
    return 1;
}

static int occ_extract_and_validate(const Ctx *c, OccRasterArgs *args, uint8_t **out_self_host,
                                    size_t *out_tiles_bytes, size_t *out_mips_bytes) {
    if (c->fpcr & OCC_FPCR_MASK) return 0;

    const uint64_t self_va = c->x[19];
    const uint64_t tiles_va = c->x[20];
    const uint64_t sp_va = c->x[31];

    uint8_t *const self = (uint8_t *)hos_guest_range(self_va, 0x700);
    const uint8_t *const sp = (const uint8_t *)hos_guest_range(sp_va, 0xb0);
    if (!self || !sp) return 0;

    /* Debug AABB-dump mode (+0x14ac) is kept lifted */
    if (self[1] & 2u) return 0;

    const int32_t grid_w = (int32_t)rd32(self + 0x510);
    const int32_t grid_h = (int32_t)rd32(self + 0x514);
    const int32_t tile_w = (int32_t)rd32(self + 0x5c0);
    const int32_t tile_h = (int32_t)rd32(self + 0x5c4);
    const uint8_t tile_dim = self[0x6dd];

    if (grid_w < 1 || grid_h < 1 || tile_w < 1 || tile_h < 1) return 0;
    if (tile_dim == 0 || tile_dim > 4) return 0;

    const uint64_t heights_va = rd64(self + 0x650);
    const uint64_t flags_va = rd64(self + 0x658);
    const uint64_t x_bounds_va = rd64(self + 0x4f8);
    const uint64_t z_bounds_va = rd64(self + 0x508);
    const uint32_t x_cnt = rd32(self + 0x4f0);
    const uint32_t z_cnt = rd32(self + 0x500);
    const uint32_t mip_cap = rd32(self + 0x6b0);
    const uint64_t mips_va = rd64(self + 0x6b8);
    const uint32_t mip_desc_cnt = rd32(self + 0x6c0);
    const uint64_t mip_descs_va = rd64(self + 0x6c8);
    const uint8_t n_mips = self[0x6d8];

    const uint64_t grid_n = (uint64_t)(uint32_t)grid_w * (uint64_t)(uint32_t)grid_h;
    const uint64_t tile_n = (uint64_t)(uint32_t)tile_w * (uint64_t)(uint32_t)tile_h;
    if (grid_n > (1ull << 24) || tile_n > (1ull << 22) || mip_cap > (1u << 22)) return 0;

    const uint64_t x_max_idx = (x_cnt > 0 && (uint32_t)grid_w > 0)
        ? (((uint32_t)grid_w < x_cnt ? (uint64_t)(uint32_t)grid_w : (uint64_t)x_cnt) - 1ull) : 0ull;
    const uint64_t z_max_idx = (z_cnt > 0 && (uint32_t)grid_h > 0)
        ? (((uint32_t)grid_h < z_cnt ? (uint64_t)(uint32_t)grid_h : (uint64_t)z_cnt) - 1ull) : 0ull;
    const uint64_t md_count = n_mips > 0
        ? (mip_desc_cnt > 0 ? (n_mips < mip_desc_cnt ? (uint64_t)n_mips : (uint64_t)mip_desc_cnt) : 1ull)
        : 0ull;

    const size_t tiles_bytes = (size_t)tile_n * 8u;
    const size_t mips_bytes = n_mips > 0 ? (size_t)mip_cap * 12u : 0u;
    if (n_mips > 0 && mip_cap == 0) return 0;

    const float *heights = (const float *)hos_guest_range(heights_va, (size_t)grid_n * 4u);
    const uint8_t *cell_flags = (const uint8_t *)hos_guest_range(flags_va, (size_t)grid_n);
    const uint8_t *x_bounds = (const uint8_t *)hos_guest_range(x_bounds_va, (size_t)(x_max_idx * 48ull + 16ull));
    const uint8_t *z_bounds = (const uint8_t *)hos_guest_range(z_bounds_va, (size_t)(z_max_idx * 48ull + 16ull));
    OccTile *tiles = (OccTile *)hos_guest_range(tiles_va, tiles_bytes);
    const OccMipDesc *mip_descs = md_count > 0
        ? (const OccMipDesc *)hos_guest_range(mip_descs_va, (size_t)(md_count * 6ull)) : NULL;
    OccMip *mips = mips_bytes > 0 ? (OccMip *)hos_guest_range(mips_va, mips_bytes) : NULL;

    if (!heights || !cell_flags || !x_bounds || !z_bounds || !tiles) return 0;
    if (n_mips > 0 && (!mip_descs || !mips)) return 0;

    memset(args, 0, sizeof *args);
    args->grid_w = grid_w;
    args->grid_h = grid_h;
    args->tile_w = tile_w;
    args->tile_h = tile_h;
    args->screen_w = (int32_t)c->x[15];
    args->screen_h = (int32_t)c->x[10];
    args->tile_dim = tile_dim;
    args->n_mips = n_mips;
    args->max_mip_cfg = self[0x6d9];
    args->use_interior_fastpath = (uint8_t)(c->x[13] & 1u);
    args->full_tile_mask = (uint32_t)c->x[12];
    args->flag_mask = rd32(sp + 0x0c);
    args->flag_hi_bit = rd32(sp + 0x10);
    args->x_cnt = x_cnt;
    args->z_cnt = z_cnt;
    args->mip_cap = mip_cap;
    args->mip_desc_cnt = mip_desc_cnt;

    args->y_min = rdf32(self + 0x1d8);
    args->y_range = rdf32(self + 0x1dc) - args->y_min;
    args->height_step = rdf32(sp + 0x1c);
    args->far_depth = rdf32(self + 0x44c);
    args->cull_min_z = rdf32(sp + 0x20);
    args->clamp_depth_min = rdf32(sp + 0x14);
    args->flag_depth_thresh = rdf32(sp + 0x18);
    args->bias = rdf32(self + 0x67c);
    args->sw = rdf32(sp + 0x58);
    args->sw_m1 = rdf32(sp + 0x54);
    args->sh = rdf32(sp + 0x50);
    args->sh_m1 = rdf32(sp + 0x4c);

    args->vx[0] = vreg_f32(c, 7, 0);
    args->vx[1] = vreg_f32(c, 25, 0);
    args->vx[2] = rdf32(sp + 0xa0);
    args->vx[3] = rdf32(sp + 0x90);

    args->vy[0] = vreg_f32(c, 12, 0);
    args->vy[1] = vreg_f32(c, 26, 0);
    args->vy[2] = rdf32(sp + 0x80);
    args->vy[3] = rdf32(sp + 0x70);

    args->vz[0] = vreg_f32(c, 31, 0);
    args->vz[1] = rdf32(sp + 0x24);
    args->vz[2] = rdf32(sp + 0x2c);
    args->vz[3] = rdf32(sp + 0x28);

    args->vw[0] = vreg_f32(c, 9, 0);
    args->vw[1] = vreg_f32(c, 24, 0);
    args->vw[2] = rdf32(sp + 0x60);
    args->vw[3] = rdf32(sp + 0x5c);

    args->heights = heights;
    args->cell_flags = cell_flags;
    args->x_bounds = x_bounds;
    args->z_bounds = z_bounds;
    args->mip_descs = mip_descs;
    args->tiles = tiles;
    args->mips = mips;

    *out_self_host = self;
    *out_tiles_bytes = tiles_bytes;
    *out_mips_bytes = mips_bytes;
    return 1;
}

int hos_site_occ_raster(Ctx *A64_NOESC c) {
    if (c->x[9] != 0) return 0;
    const int base_mode = occ_mode();
    if (!base_mode) return 0;

    if (base_mode != OCC_CHECK) {
        if (!hos_ab_value("HOS_NATIVE_OCC_RASTER", 1)) return 0;
        OccRasterArgs args;
        uint8_t *self = NULL;
        size_t tiles_bytes = 0, mips_bytes = 0;
        if (!occ_extract_and_validate(c, &args, &self, &tiles_bytes, &mips_bytes)) return 0;

        OccRasterOut out;
        occ_raster_run(&args, &out);

        for (int i = 0; i < 4; i++) wrf32(self + 0x690 + i * 4, out.stats[i]);
        wrf32(self + 0x6a0, out.global_min);
        wrf32(self + 0x6a4, out.global_max);
        self[0x6a8] = out.global_flags;
        self[0x6da] = out.max_mip_out;
        c->x[8] = (uint64_t)out.pixel_count;

        HOS_WRITTEN(args.tiles, tiles_bytes);
        if (mips_bytes) HOS_WRITTEN(args.mips, mips_bytes);
        HOS_WRITTEN(self + 0x690, 0x6db - 0x690);
        return 1;
    }

    /* Check mode: snapshot outputs, run native on copies, let lifted run */
    __atomic_fetch_add(&occ_total_calls, 1, __ATOMIC_RELAXED);
    OccRasterArgs args;
    uint8_t *self = NULL;
    size_t tiles_bytes = 0, mips_bytes = 0;
    if (!occ_extract_and_validate(c, &args, &self, &tiles_bytes, &mips_bytes)) {
        __atomic_fetch_add(&occ_total_declined, 1, __ATOMIC_RELAXED);
        occ_chk.pending = 0;
        return 0;
    }
    if (occ_end_missing || !occ_readable(args.tiles, tiles_bytes) ||
        (mips_bytes && !occ_readable(args.mips, mips_bytes)) ||
        !occ_readable(args.heights, (size_t)args.grid_w * (size_t)args.grid_h * 4u) ||
        !occ_ensure_scratch(tiles_bytes + mips_bytes)) {
        __atomic_fetch_add(&occ_total_unchecked, 1, __ATOMIC_RELAXED);
        occ_chk.pending = 0;
        return 0;
    }

    uint8_t *copy_tiles = occ_scratch;
    uint8_t *copy_mips = occ_scratch + tiles_bytes;
    memcpy(copy_tiles, args.tiles, tiles_bytes);
    if (mips_bytes) memcpy(copy_mips, args.mips, mips_bytes);

    OccRasterArgs shadow = args;
    shadow.tiles = (OccTile *)copy_tiles;
    shadow.mips = mips_bytes ? (OccMip *)copy_mips : NULL;
    occ_raster_run(&shadow, &occ_chk.expected);

    occ_chk.pending = 1;
    occ_chk.real_tiles = (uint8_t *)args.tiles;
    occ_chk.copy_tiles = copy_tiles;
    occ_chk.tiles_bytes = tiles_bytes;
    occ_chk.real_mips = (uint8_t *)args.mips;
    occ_chk.copy_mips = copy_mips;
    occ_chk.mips_bytes = mips_bytes;
    occ_chk.real_self = self;
    occ_chk.grid_w = args.grid_w;
    occ_chk.grid_h = args.grid_h;
    occ_chk.tile_w = args.tile_w;
    occ_chk.tile_h = args.tile_h;
    __atomic_fetch_add(&occ_total_native, 1, __ATOMIC_RELAXED);
    return 0;
}

static int occ_raster_end(Ctx *A64_NOESC c) {
    if (!occ_chk.pending) return 0;
    occ_chk.pending = 0;

    char what[200] = "";
    int diff = 0;

    if ((uint32_t)c->x[8] != occ_chk.expected.pixel_count) {
        snprintf(what, sizeof what, "w8 host %u lifted %u",
                 occ_chk.expected.pixel_count, (uint32_t)c->x[8]);
        diff = 1;
    }
    if (!diff) {
        for (int i = 0; i < 4; i++) {
            const uint32_t got = rd32(occ_chk.real_self + 0x690 + i * 4);
            const uint32_t want = occ_f2u(occ_chk.expected.stats[i]);
            if (got != want) {
                snprintf(what, sizeof what, "stat[%d] host %08x (%g) lifted %08x (%g)",
                         i, want, occ_chk.expected.stats[i], got, rdf32(occ_chk.real_self + 0x690 + i * 4));
                diff = 1;
                break;
            }
        }
    }
    if (!diff) {
        const uint32_t g_min = rd32(occ_chk.real_self + 0x6a0), w_min = occ_f2u(occ_chk.expected.global_min);
        const uint32_t g_max = rd32(occ_chk.real_self + 0x6a4), w_max = occ_f2u(occ_chk.expected.global_max);
        if (g_min != w_min || g_max != w_max || occ_chk.real_self[0x6a8] != occ_chk.expected.global_flags ||
            occ_chk.real_self[0x6da] != occ_chk.expected.max_mip_out) {
            snprintf(what, sizeof what, "global min/max/flags host (%08x,%08x,%02x,%02x) lifted (%08x,%08x,%02x,%02x)",
                     w_min, w_max, occ_chk.expected.global_flags, occ_chk.expected.max_mip_out,
                     g_min, g_max, occ_chk.real_self[0x6a8], occ_chk.real_self[0x6da]);
            diff = 1;
        }
    }
    if (!diff && memcmp(occ_chk.copy_tiles, occ_chk.real_tiles, occ_chk.tiles_bytes) != 0) {
        size_t i = 0;
        while (occ_chk.copy_tiles[i] == occ_chk.real_tiles[i]) i++;
        snprintf(what, sizeof what, "tile %zu byte %zu host %02x lifted %02x",
                 i / 8, i % 8, occ_chk.copy_tiles[i], occ_chk.real_tiles[i]);
        diff = 1;
    }
    if (!diff && occ_chk.mips_bytes && memcmp(occ_chk.copy_mips, occ_chk.real_mips, occ_chk.mips_bytes) != 0) {
        size_t i = 0;
        while (occ_chk.copy_mips[i] == occ_chk.real_mips[i]) i++;
        snprintf(what, sizeof what, "mip %zu byte %zu host %02x lifted %02x",
                 i / 12, i % 12, occ_chk.copy_mips[i], occ_chk.real_mips[i]);
        diff = 1;
    }

    __atomic_fetch_add(&occ_total_checked, 1, __ATOMIC_RELAXED);
    if (diff) {
        __atomic_fetch_add(&occ_total_mismatch, 1, __ATOMIC_RELAXED);
        int no = 0;
        if (__atomic_compare_exchange_n(&occ_reported, &no, 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            hos_log("oot: occ_raster: MISMATCH (grid %dx%d tile %dx%d): %s",
                    occ_chk.grid_w, occ_chk.grid_h, occ_chk.tile_w, occ_chk.tile_h, what);
    }

    const int64_t now = hos_now_ns();
    int64_t last = __atomic_load_n(&occ_last_log, __ATOMIC_RELAXED);
    if (!last) {
        __atomic_compare_exchange_n(&occ_last_log, &last, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    } else if (now - last >= OCC_LOG_NS &&
               __atomic_compare_exchange_n(&occ_last_log, &last, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        occ_log_stats(" (HOS_NATIVE_OCC_RASTER=check)");
    }
    return 0;
}

void hos_oot_occ_raster_init(void) {
    if (occ_mode_read() != OCC_CHECK) return;
    if (!hos_site_set("occ.rasterEnd", occ_raster_end)) occ_end_missing = 1;
}

void hos_oot_occ_raster_end(void) {
    if (__atomic_load_n(&occ_mode_now, __ATOMIC_RELAXED) == OCC_CHECK)
        occ_log_stats(" (HOS_NATIVE_OCC_RASTER=check final)");
}
