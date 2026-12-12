// The cloth kernels' checks' shared pieces: a seeded xorshift (KIT_SEED), bit casts, CHECK, and the digest of what the
// specs define, which every build of a check must agree on (tests.cmake: the reference build writes it, the others read it).
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s (trial %d)\n", __LINE__, #x, trial); exit(1); } } while (0)
static int trial;
static uint64_t rs = KIT_SEED;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static float unit(void) { return (float)(rnd() & 0xffffff) / 16777216.0f; }   /* [0, 1) */
static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint64_t digest = 1469598103934665603ull;
static void dig(const void *p, size_t n) { for (size_t i = 0; i < n; i++) digest = (digest ^ ((const uint8_t *)p)[i]) * 1099511628211ull; }

/* CLOTH_DIGEST: write this build's digest there; CLOTH_REF: the reference build's, which this one must equal */
static int kit_finish(void) {
    const char *out = getenv("CLOTH_DIGEST"), *ref = getenv("CLOTH_REF");
    printf("digest %016llx\n", (unsigned long long)digest);
    FILE *f = out ? fopen(out, "w") : NULL;
    if (f) fprintf(f, "%016llx\n", (unsigned long long)digest), fclose(f);
    if (!ref) return out && !f;
    unsigned long long want = 0;
    f = fopen(ref, "r");
    const int got = f && fscanf(f, "%llx", &want) == 1;
    if (f) fclose(f);
    if (got && want == digest) return 0;
    fprintf(stderr, "FAIL: this build's digest is not the reference build's (%016llx, %s)\n", want, ref);
    return 1;
}
