// The software matrix multiplies' self-test (vk_coopmat.cpp) on the CPU: its inputs tell the loop's words from a driver that
// folds the f16 conversion into the FMA before it; its comparison (software_words_compare) calls 65504 against infinity,
// a NaN or an infinity against a number and the other sign far, 1 or 2 f16 ulps near; and the Dot2 form's arithmetic (a K
// pair's dot product rounded once) differs from the loop's on the warps built for it, never far.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include "check.h"

#include "cut/mma_test_lanes.inc"
#include "cut/mma_test_input.inc"
#include "cut/mma_words_compare.inc"

// (the loop's arithmetic and the folded one, lane by lane: PTX mma.m16n8k16's fragments, lane t, g = t/4, i = t%4)
static float h2f(uint32_t h) {
    const uint32_t sign = (h & 0x8000) << 16, exp = (h >> 10) & 0x1f, man = h & 0x3ff;
    if (!exp) { const float f = std::ldexp((float)man, -24); return sign ? -f : f; }
    uint32_t x = exp == 31 ? sign | 0x7f800000 | man << 13 : sign | (exp - 15 + 127) << 23 | man << 13;
    float f; std::memcpy(&f, &x, 4); return f;
}
static uint32_t f2h(double v) {   // (round to nearest even, f16 subnormals kept, overflow to infinity)
    if (std::isnan(v)) return 0x7e00;
    const uint32_t sign = std::signbit(v) ? 0x8000 : 0;
    double a = std::fabs(v);
    if (a >= 65520.0) return sign | 0x7c00;
    if (a < 0x1p-14) return sign | (uint32_t)std::nearbyint(a * 0x1p24);
    int e; std::frexp(a, &e);
    const double q = std::nearbyint(std::ldexp(a, 11 - e));
    if (q >= 2048.0) { e++; }
    const uint32_t bits = (uint32_t)(e - 1 + 15) << 10 | ((uint32_t)(q >= 2048.0 ? q / 2 : q) & 0x3ff);
    return sign | bits;
}
// one lane's D: folded = the last FMA of each group of 8 K rounded to f16 once (a driver folding the conversion into it)
static void lane_d(const uint32_t* warp, int t, bool folded, uint32_t out[2]) {
    const int i = t % 4;
    float acc[4];
    for (int row = 0; row < 2; row++)
        for (int col = 0; col < 2; col++) acc[row * 2 + col] = h2f(warp[t * 8 + 6 + row] >> 16 * col & 0xffff);
    for (int upper = 0; upper < 2; upper++) {
        double last[4];
        for (int component = 0; component < 4; component++)
            for (int row = 0; row < 2; row++)
                for (int col = 0; col < 2; col++) {
                    const uint32_t a = warp[((t & ~3) + component) * 8 + upper * 2 + row];
                    const uint32_t b = warp[(i * 8 + component + col * 4) * 8 + 4 + upper];
                    for (int half = 0; half < 2; half++) {
                        const float x = h2f(a >> 16 * half & 0xffff), y = h2f(b >> 16 * half & 0xffff);
                        float& s = acc[row * 2 + col];
                        if (component == 3 && half == 1) last[row * 2 + col] = (double)x * y + s;
                        s = std::fma(x, y, s);
                    }
                }
        for (int k = 0; k < 4; k++) acc[k] = h2f(f2h(folded ? last[k] : (double)acc[k]));
    }
    for (int row = 0; row < 2; row++) out[row] = f2h(acc[row * 2]) | f2h(acc[row * 2 + 1]) << 16;
}
// the Dot2 form's: each K pair's two products and the sum rounded to f32 once, the sum to f16 after every 8 K
static void lane_dot2(const uint32_t* warp, int t, uint32_t out[2]) {
    const int i = t % 4;
    float acc[4];
    for (int row = 0; row < 2; row++)
        for (int col = 0; col < 2; col++) acc[row * 2 + col] = h2f(warp[t * 8 + 6 + row] >> 16 * col & 0xffff);
    for (int upper = 0; upper < 2; upper++) {
        for (int component = 0; component < 4; component++)
            for (int row = 0; row < 2; row++)
                for (int col = 0; col < 2; col++) {
                    const uint32_t a = warp[((t & ~3) + component) * 8 + upper * 2 + row];
                    const uint32_t b = warp[(i * 8 + component + col * 4) * 8 + 4 + upper];
                    long double sum = acc[row * 2 + col];
                    for (int half = 0; half < 2; half++)
                        sum += (long double)h2f(a >> 16 * half & 0xffff) * (long double)h2f(b >> 16 * half & 0xffff);
                    acc[row * 2 + col] = (float)sum;
                }
        for (int k = 0; k < 4; k++) acc[k] = h2f(f2h((double)acc[k]));
    }
    for (int row = 0; row < 2; row++) out[row] = f2h(acc[row * 2]) | f2h(acc[row * 2 + 1]) << 16;
}

TEST_CASE("the self-test's inputs tell a folding driver from the loop") {
    const std::vector<uint32_t> data = software_test_input();
    // (every eighth warp: 3*683 + 2^-16, 3*683 - 2^-16, 48*1365 + 2^-16, 48*1365 - 2^-16)
    const uint32_t want_loop[4] = {0x6800, 0x6800, 0x7c00, 0x7c00}, want_folded[4] = {0x6801, 0x6800, 0x7c00, 0x7bff};
    int folded_differ = 0;
    for (uint32_t warp = 0; warp < kSoftwareTestLanes / 32; warp += 8) {
        const uint32_t kind = warp / 8 % 4;
        for (int t = 0; t < 32; t++) {
            uint32_t loop[2], folded[2];
            lane_d(&data[warp * 32 * 8], t, false, loop);
            lane_d(&data[warp * 32 * 8], t, true, folded);
            for (int w = 0; w < 2; w++) {
                CAPTURE(warp); CAPTURE(t); CAPTURE(w);
                REQUIRE(loop[w] == (want_loop[kind] | want_loop[kind] << 16));
                REQUIRE(folded[w] == (want_folded[kind] | want_folded[kind] << 16));
                folded_differ += loop[w] != folded[w];
            }
        }
    }
    CHECK(folded_differ >= 512);
}

TEST_CASE("the self-test's comparison: near within 2 f16 ulps, far otherwise") {
    struct Pair { uint32_t got, want; size_t differ, off; };
    for (const Pair& p : {Pair{0x3c00, 0x3c00, 0, 0}, Pair{0x3c00, 0x3c01, 1, 0}, Pair{0x3c00, 0x3c02, 1, 0}, Pair{0x3c00, 0x3c03, 1, 1},
                          Pair{0x7bff, 0x7c00, 1, 1}, Pair{0x7c00, 0x7bff, 1, 1}, Pair{0x7bfe, 0x7c00, 1, 1}, Pair{0xfbff, 0xfc00, 1, 1},
                          Pair{0x7c00, 0x7c00, 0, 0}, Pair{0xfc00, 0xfc00, 0, 0}, Pair{0x7c00, 0xfc00, 1, 1}, Pair{0x7e00, 0x7c01, 0, 0},
                          Pair{0x7e00, 0x7c00, 1, 1}, Pair{0x7e00, 0x7bff, 1, 1}, Pair{0x0000, 0x8000, 1, 0}, Pair{0x0001, 0x8001, 1, 1},
                          Pair{0x0001, 0x0000, 1, 0}, Pair{0x3c00, 0xbc00, 1, 1}}) {
        for (const int high : {0, 1}) {   // (either half of a word, in the middle of the results)
            CAPTURE(p.got); CAPTURE(p.want); CAPTURE(high);
            std::vector<uint32_t> got(10 * kSoftwareTestLanes, 0x3c003c00u), want = got;
            const uint32_t at = 9 * kSoftwareTestLanes + 7, keep = high ? 0x3c00u : 0x3c00u << 16;
            got[at] = high ? p.got << 16 | keep : p.got | keep;
            want[at] = high ? p.want << 16 | keep : p.want | keep;
            const SoftwareWords r = software_words_compare(got, want);
            CHECK(r.differ == p.differ);
            CHECK(r.off == p.off);
        }
    }
}

TEST_CASE("the Dot2 form's arithmetic differs from the loop's on the warps built for it, none far") {
    const std::vector<uint32_t> data = software_test_input();
    const uint32_t want_loop[3] = {0x6800, 0x6800, 0x6802}, want_dot2[3] = {0x6801, 0x6801, 0x6801};
    std::vector<uint32_t> loops(data.size() + 2 * kSoftwareTestLanes), dot2s(loops.size());
    size_t built = 0;
    for (uint32_t warp = 0; warp < kSoftwareTestLanes / 32; warp++)
        for (int t = 0; t < 32; t++) {
            uint32_t loop[2], dot2[2];
            lane_d(&data[warp * 32 * 8], t, false, loop);
            lane_dot2(&data[warp * 32 * 8], t, dot2);
            for (int w = 0; w < 2; w++) {
                if (warp % 8 == 4) {
                    const uint32_t kind = warp / 8 % 3;
                    CAPTURE(warp); CAPTURE(t); CAPTURE(w);
                    REQUIRE(loop[w] == want_loop[kind] * 0x10001u);
                    REQUIRE(dot2[w] == want_dot2[kind] * 0x10001u);
                    built++;
                }
                loops[8 * kSoftwareTestLanes + 2 * (warp * 32 + t) + w] = loop[w];
                dot2s[8 * kSoftwareTestLanes + 2 * (warp * 32 + t) + w] = dot2[w];
            }
        }
    const SoftwareWords r = software_words_compare(dot2s, loops);
    CHECK_MESSAGE(r.off == 0, "the self-test would refuse a correct Dot2 form");
    CHECK(r.differ >= built);
}
