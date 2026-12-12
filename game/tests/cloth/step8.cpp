// Step 8: Prepare Matrices (f_81cdff40) and the Verlet loop (f_81c66a60): the same with the guest's FPSR and every flag
// set, nothing written past the output, plain models on plain values, and the Arm's NaN rules by hand.
#define KIT_SEED 0x2545f4914f6cdd1dull
#include "kit.h"
#include "cloth_matrices.h"
#include "cloth_verlet.h"
#include "cloth_wlane.hpp"
static const uint32_t ODD[] = {0x7fc00000u, 0xffc00000u, 0x7fc12345u, 0x7f800001u, 0xff812345u, 0x7f800000u, 0xff800000u,
                               0x00000001u, 0x807fffffu, 0x00800000u, 0x80000000u, 0x00000000u, 0x7f7fffffu, 0x5f800000u,
                               0x1f000000u, 0x0d000000u};
static uint32_t odd(void) { return ODD[rnd() % 16]; }
/* lane 3: 0 plain, 1 the game's (the default NaN, normal, huge), 2 garbage */
static uint32_t wval(int m) {
    if (m == 0) return fb(rnd() & 1 ? 1.0f : 0.0f);
    if (m == 1) { const uint32_t r = rnd() % 10; return r < 6 ? 0x7fc00000u : r < 8 ? fb(unit() * 50.0f - 25.0f) : 0x5e000000u + (rnd() & 0x1ffffff); }
    return rnd() % 3 ? odd() : rnd();
}
static uint32_t fpsr_in(void) { static const uint32_t F[] = {0x10u, 0x9fu, 0x0800009fu, 0x1du, 0x18u}; return F[rnd() % 5]; }
static void put(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
/* a value somewhere odd, or near 2^-126 */
static void spoil(uint8_t *p, size_t n4) {
    const size_t at = rnd() % n4;
    put(p + 4 * at, rnd() % 3 ? odd() : (rnd() & 0x80000000u) | (0x00700000u + (rnd() & 0x3fffffu)));
}

/* ---- Verlet ---- */
enum { VN = 70 };
static uint8_t vcur[2][16 * VN], vprev[2][16 * VN], vacc[16 * VN], vsab[16 * VN], vg[16];
static long vcalls[2], vparticles;
static void verlet_trial(int plain) {
    const uint32_t n4 = rnd() % 16, rest = rnd() % 4, n = 4 * n4 + rest;
    const int wm = plain ? 0 : (int)(rnd() % 3);
    const float c0 = unit() * 6000.0f - 3000.0f;
    for (uint32_t i = 0; i < n; i++) {
        for (int q = 0; q < 3; q++) {
            const float x = c0 + unit() * 40.0f - 20.0f;
            put(vcur[0] + 16 * i + 4 * q, fb(x)), put(vprev[0] + 16 * i + 4 * q, fb(x - (unit() - 0.5f) * 0.2f));
            put(vacc + 16 * i + 4 * q, fb((unit() - 0.5f) * 30.0f));
        }
        put(vcur[0] + 16 * i + 12, wval(wm)), put(vprev[0] + 16 * i + 12, wval(wm)), put(vacc + 16 * i + 12, wval(wm));
        put(vsab + 16 * i, fb(rnd() % 3 ? 1.0f : unit() * 4.0f)), put(vsab + 16 * i + 4, fb(rnd() % 4 ? unit() : 0.0f));
        put(vsab + 16 * i + 8, rnd()), put(vsab + 16 * i + 12, rnd());
    }
    put(vg, fb(0.0f)), put(vg + 4, fb(-9.8f)), put(vg + 8, fb(unit() - 0.5f)), put(vg + 12, wval(wm));
    ClothVerletArgs a, b;
    memset(&a, 0, sizeof a);
    a.dt2 = fb(1.0f / 3600.0f * (0.5f + unit()));
    for (int q = 0; q < 4; q++) a.damping[q] = fb(0.98f + 0.02f * unit());
    if (!plain) {
        if (rnd() % 8 == 0) a.damping[3] = wval(wm);
        for (int k = rnd() % 4; k > 0 && n; k--) {
            switch (rnd() % 6) {
            case 0: spoil(vcur[0], 4 * n); break;
            case 1: spoil(vprev[0], 4 * n); break;
            case 2: spoil(vacc, 4 * n); break;
            case 3: spoil(vsab, 4 * n); break;
            case 4: spoil(vg, 4); break;
            default: a.dt2 = odd();
            }
        }
    }
    a.fz = (int)(rnd() & 1);
    const uint32_t fin = plain ? 0x10u : fpsr_in();
    if (!n) return;   /* (the hook never calls the kernel with no particle) */
    memcpy(vcur[1], vcur[0], 16 * n), memcpy(vprev[1], vprev[0], 16 * n);
    /* the guest's FPSR, and every flag set (what the hook passes): the same bytes and the same values of the last particles
       (the fields a call does not write keep what they held) */
    ClothVerletLast la, lb;
    memset(&la, 0xa5, sizeof la), memset(&lb, 0xa5, sizeof lb);
    a.force = vacc, a.scale = vsab, a.gravity = vg, a.groups = n4, a.singles = rest;
    b = a;
    a.pos = vcur[0], a.prev = vprev[0], a.fpsr_in = fin, a.last = &la;
    b.pos = vcur[1], b.prev = vprev[1], b.fpsr_in = 0x9fu, b.last = &lb;
    const uint32_t fl = cloth_verlet_81c66a60(&a);
    (void)cloth_verlet_81c66a60(&b);
    CHECK(!memcmp(vcur[0], vcur[1], 16 * n) && !memcmp(vprev[0], vprev[1], 16 * n) && !memcmp(&la, &lb, sizeof la));
    const uint32_t raised = (fin | fl) & ~0x10u;   /* (the flags raised: IXC may be left out) */
    vcalls[n4 ? 1 : 0]++, vparticles += n;
    dig(vcur[0], 16 * n), dig(vprev[0], 16 * n), dig(&la, sizeof la), dig(&raised, 4);
}
/* the plain model, on its own arrays */
static void verlet_model(void) {
    enum { N = 23 };
    static uint8_t cur[16 * N], prev[16 * N], acc[16 * N], sab[16 * N], g[16], cur0[16 * N], prev0[16 * N];
    for (uint32_t i = 0; i < N; i++) {
        for (int q = 0; q < 4; q++)
            put(cur + 16 * i + 4 * q, fb(unit() * 200.0f - 100.0f)), put(prev + 16 * i + 4 * q, fb(unit() * 200.0f - 100.0f)),
            put(acc + 16 * i + 4 * q, fb(unit() * 10.0f - 5.0f));
        put(sab + 16 * i, fb(unit() + 0.5f)), put(sab + 16 * i + 4, fb(unit() + 0.25f));
    }
    for (int q = 0; q < 4; q++) put(g + 4 * q, fb(unit() * 20.0f - 10.0f));
    memcpy(cur0, cur, sizeof cur), memcpy(prev0, prev, sizeof prev);
    ClothVerletArgs a;
    ClothVerletLast last;
    memset(&a, 0, sizeof a);
    a.pos = cur, a.prev = prev, a.force = acc, a.scale = sab, a.gravity = g, a.groups = N / 4, a.singles = N % 4, a.last = &last;
    a.dt2 = fb(1.0f / 3600.0f);
    for (int q = 0; q < 4; q++) a.damping[q] = fb(0.9f + 0.1f * unit());
    a.fz = 1, a.fpsr_in = 0x10;
    const uint32_t fl = cloth_verlet_81c66a60(&a);
    CHECK((fl & ~0x10u) == 0);
    for (uint32_t i = 0; i < N; i++)
        for (int q = 0; q < 4; q++) {
            const float c = bf(get(cur0 + 16 * i + 4 * q)), p = bf(get(prev0 + 16 * i + 4 * q));
            const float gg = bf(get(g + 4 * q)) * bf(get(sab + 16 * i));
            const float t1 = bf(get(acc + 16 * i + 4 * q)) + gg, t2 = t1 * bf(get(sab + 16 * i + 4)), t3 = t2 * bf(a.dt2);
            const float d = c - p, e = bf(a.damping[q]) * d, nn = c + e, nw = nn + t3;
            CHECK(get(cur + 16 * i + 4 * q) == fb(nw) && get(prev + 16 * i + 4 * q) == fb(c));
        }
    /* the last single's values by meaning: its new position, its position before the step */
    CHECK(!memcmp(last.single_new, cur + 16 * (N - 1), 16) && !memcmp(last.single_old, prev + 16 * (N - 1), 16));
}

/* ---- Prepare Matrices ---- */
enum { PN = 70, NB = 24 };
static uint8_t pm_m[64], bones[64 * NB], pidx[2 * PN], pin[64 * PN], pout[64 * PN + 64], pleft[16 * CLOTH_MX_LEFT + 16];
static long pentries, pleft_groups, pleft_tails;
/* the values left for the caller, by meaning (cloth_matrices.h; the routine's spec, section 6): with no entry after the
   groups, the last group's stored column 3 of its entries 1, 12, 0, 11, 10, 9, 8; else the last entry's column 1 first
   and the model's column 2 as read fifth */
static void pm_left_check(uint32_t blocks, uint32_t rest) {
    const uint32_t n = 16 * blocks + rest;
    if (!rest) {
        static const int at[CLOTH_MX_LEFT] = {1, 12, 0, 11, 10, 9, 8};
        for (int k = 0; k < CLOTH_MX_LEFT; k++) CHECK(!memcmp(pleft + 16 * k, pout + 64 * (16 * (blocks - 1) + at[k]) + 48, 16));
        pleft_groups++;
    } else {
        CHECK(!memcmp(pleft, pout + 64 * (n - 1) + 16, 16) && !memcmp(pleft + 64, pm_m + 32, 16));
        pleft_tails++;
    }
}
static void matrix(uint8_t *p, int wm) {
    for (int j = 0; j < 4; j++)
        for (int q = 0; q < 4; q++)
            put(p + 16 * j + 4 * q, fb(j == 3 && q < 3 ? unit() * 4000.0f - 2000.0f : q == 3 ? (j == 3 ? 1.0f : 0.0f) : unit() * 2.0f - 1.0f));
    if (wm)
        for (int j = 0; j < 4; j++) put(p + 16 * j + 12, wval(wm));
}
static void pm_trial(int plain) {
    const uint32_t blocks = rnd() % 4, rest = rnd() % 16, n = 16 * blocks + rest;
    const int wm = plain ? 0 : (int)(rnd() % 3);
    matrix(pm_m, wm);
    for (int k = 0; k < NB; k++) matrix(bones + 64 * k, wm);
    for (uint32_t i = 0; i < n; i++) {
        matrix(pin + 64 * i, wm);
        const uint16_t k = (uint16_t)(rnd() % NB);
        memcpy(pidx + 2 * i, &k, 2);
    }
    if (!plain)
        for (int k = rnd() % 5; k > 0 && n; k--) {
            switch (rnd() % 3) {
            case 0: spoil(pm_m, 16); break;
            case 1: spoil(bones, 16 * NB); break;
            default: spoil(pin, 16 * n);
            }
        }
    if (!n) return;   /* (the hook never calls the kernel with no entry) */
    ClothMatricesArgs a;
    memset(&a, 0, sizeof a);
    a.model = pm_m, a.bones = bones, a.index = pidx, a.in = pin, a.out = pout, a.left = pleft;
    a.count_word = (blocks << 4 | rest) | (rnd() & 0xfff00000u);   /* (bits 20 and up: not the count's) */
    a.fz = (int)(rnd() & 1), a.fpsr_in = plain ? 0x10u : fpsr_in();
    memset(pout, 0x5a, sizeof pout), memset(pleft, 0xa5, sizeof pleft);
    const uint32_t fl = cloth_matrices_81cdff40(&a);
    for (size_t i = 64 * n; i < sizeof pout; i++) CHECK(pout[i] == 0x5a);   /* (nothing past the last entry) */
    for (size_t i = 16 * CLOTH_MX_LEFT; i < sizeof pleft; i++) CHECK(pleft[i] == 0xa5);
    pm_left_check(blocks, rest);
    pentries += n;
    if (plain)   /* the plain model: IEEE in the routine's operand order (the rest loop's) */
        for (uint32_t i = 0; i < n; i++) {
            uint16_t k;
            memcpy(&k, pidx + 2 * i, 2);
            float B[4][4], C[4][4], M[4][4], T[4][4], O[4][4];
            for (int j = 0; j < 4; j++)
                for (int q = 0; q < 4; q++)
                    B[j][q] = bf(get(bones + 64 * k + 16 * j + 4 * q)), C[j][q] = bf(get(pin + 64 * i + 16 * j + 4 * q)),
                    M[j][q] = bf(get(pm_m + 16 * j + 4 * q));
            for (int j = 0; j < 4; j++)
                for (int q = 0; q < 4; q++) {
                    if (j < 3) T[j][q] = (B[0][q] * C[j][0] + B[1][q] * C[j][1]) + B[2][q] * C[j][2];
                    else T[j][q] = B[2][q] * C[3][2] + (B[1][q] * C[3][1] + (B[3][q] + B[0][q] * C[3][0]));
                }
            for (int j = 0; j < 4; j++)
                for (int q = 0; q < 4; q++) {
                    if (j < 3) O[j][q] = (M[0][q] * T[j][0] + M[1][q] * T[j][1]) + M[2][q] * T[j][2];
                    else O[j][q] = M[2][q] * T[3][2] + (M[1][q] * T[3][1] + (M[3][q] + M[0][q] * T[3][0]));
                    CHECK(get(pout + 64 * i + 16 * j + 4 * q) == fb(O[j][q]));
                }
        }
    const uint32_t raised = a.fpsr_in | fl;   /* (bits already set may be reported or not) */
    dig(pout, 64 * n), dig(pleft, 16 * CLOTH_MX_LEFT), dig(&raised, 4);
}

static void by_hand(void) {
    trial = -1;
    /* Verlet: a quiet NaN with a payload in cur.x (FPSR without the fast way's flags): the Arm's NaN, the payload kept */
    {
        uint8_t cur[16], prev[16], acc[16], sab[16], g[16];
        memset(cur, 0, 16), memset(prev, 0, 16), memset(acc, 0, 16), memset(sab, 0, 16), memset(g, 0, 16);
        put(cur, 0x7fc12345u), put(sab, fb(1.0f)), put(sab + 4, fb(1.0f));
        ClothVerletArgs a;
        ClothVerletLast l;
        memset(&a, 0, sizeof a);
        a.pos = cur, a.prev = prev, a.force = acc, a.scale = sab, a.gravity = g, a.singles = 1, a.dt2 = fb(1.0f), a.fpsr_in = 0x10;
        a.last = &l;
        for (int q = 0; q < 4; q++) a.damping[q] = fb(1.0f);
        uint32_t fl = cloth_verlet_81c66a60(&a);
        CHECK(get(cur) == 0x7fc12345u && get(prev) == 0x7fc12345u && (fl & ~0x10u) == 0 && l.single_new[0] == 0x7fc12345u);
        /* lane 3 the default NaN, FZ, FPSR 0x9f: the default NaN kept */
        memset(cur, 0, 16), memset(prev, 0, 16);
        put(cur, fb(1.5f)), put(cur + 12, 0x7fc00000u), put(prev + 12, 0x7fc00000u);
        a.singles = 1, a.fz = 1, a.fpsr_in = 0x9f;
        fl = cloth_verlet_81c66a60(&a);
        CHECK(get(cur + 12) == 0x7fc00000u && get(cur) == fb(3.0f) && get(prev) == fb(1.5f) && (fl & ~0x9fu) == 0);
    }
    /* Prepare Matrices: M3 + M0 * T3[0] with a NaN in each (B0 lane 0 a NaN B, M3 lane 2 a NaN A): a group's entries
       0..14 add them the other way round (O3 lane 2 is NaN B), its entry 15 and an entry after the groups as written
       (NaN A); the seven values left: the last entry's (one after the group) */
    {
        static uint8_t m[64], bn[64], in[64 * 17], out[64 * 17], left[16 * CLOTH_MX_LEFT];
        for (int j = 0; j < 4; j++)
            for (int q = 0; q < 4; q++) put(m + 16 * j + 4 * q, fb(j == q ? 1.0f : 0.0f)), put(bn + 16 * j + 4 * q, fb(j == q ? 1.0f : 0.0f));
        put(m + 48 + 8, 0x7fc0000au);   /* M3 lane 2: NaN A */
        put(bn + 0, 0x7fc0000bu);       /* B0 lane 0: NaN B */
        for (int i = 0; i < 17; i++)
            for (int j = 0; j < 4; j++)
                for (int q = 0; q < 4; q++) put(in + 64 * i + 16 * j + 4 * q, fb(j == q ? 1.0f : 0.5f));
        uint8_t idx[34];
        memset(idx, 0, sizeof idx);
        ClothMatricesArgs a;
        memset(&a, 0, sizeof a);
        a.model = m, a.bones = bn, a.index = idx, a.in = in, a.out = out, a.count_word = 0x11, a.fpsr_in = 0x10, a.left = left;
        cloth_matrices_81cdff40(&a);
        for (int i = 0; i < 17; i++) CHECK(get(out + 64 * i + 48 + 8) == (i < 15 ? 0x7fc0000bu : 0x7fc0000au));
        CHECK(!memcmp(left, out + 64 * 16 + 16, 16) && !memcmp(left + 64, m + 32, 16));
    }
}

int main(int argc, char **argv) {
    const int trials = argc > 1 ? atoi(argv[1]) : 2000;
    by_hand();
    verlet_model();
    for (trial = 0; trial < trials; trial++) verlet_trial(trial % 4 == 0), pm_trial(trial % 4 == 1);
    printf("digest %016llx\nsimd %d\nverlet %ld %ld %ld\npm %ld %ld %ld\n", (unsigned long long)digest,
#if defined(__SSE4_1__)
           1,
#else
           0,
#endif
           vcalls[0], vcalls[1], vparticles, pentries, pleft_groups, pleft_tails);
    return kit_finish();
}
