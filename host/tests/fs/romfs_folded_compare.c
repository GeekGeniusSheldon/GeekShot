/* The romfs index's compare of two names in folded case folds only from where the two names first differ (open sorts 186,583
   entries by it: 3.3 million compares of names sharing most of their bytes). Its sign is the whole-fold reference's, for
   random names of both cases, bytes between 'Z' and 'a' and past 0x7f, and pairs differing in case only or one past the
   other's end; two names sharing 47 bytes fold a few bytes, not 47. Not checked: the speed of passing 8 bytes at a time. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static long folds;   /* (hos_romfs_fold's calls) */
static int hos_romfs_fold(int c) { folds++; return c >= 'A' && c <= 'Z' ? c + 32 : c; }

#include "cut/romfs_compare_folded.inc"

static int sign(int x) { return (x > 0) - (x < 0); }
static int reference(const char *a, size_t an, const char *b, size_t bn) {
    for (size_t i = 0; i < an && i < bn; i++) {
        const int x = a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : (unsigned char)a[i];
        const int y = b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : (unsigned char)b[i];
        if (x != y) return x - y;
    }
    return (an > bn) - (an < bn);
}

static uint32_t seed = 12345;
static uint32_t rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

int main(void) {
    static const char alphabet[] = "aAbBzZ09/._[\\]^`yY\x80\xff\xc3";
    char a[64], b[64];
    for (int t = 0; t < 200000; t++) {
        const size_t an = rnd() % 41, bn = rnd() % 41, common = rnd() % 41;
        for (size_t i = 0; i < an; i++) a[i] = alphabet[rnd() % (sizeof alphabet - 1)];
        for (size_t i = 0; i < bn; i++) b[i] = i < common && i < an ? a[i] : alphabet[rnd() % (sizeof alphabet - 1)];
        if (t % 3 == 0)   /* (the same letters, some in the other case) */
            for (size_t i = 0; i < bn && i < an; i++) b[i] = (rnd() & 1) && a[i] >= 'a' && a[i] <= 'z' ? (char)(a[i] - 32) : a[i];
        CHECK(sign(compare_folded(a, an, b, bn)) == sign(reference(a, an, b, bn)));
        CHECK(sign(compare_folded(a, an, a, an)) == 0);
    }
    /* (two paths of the romfs's shape: a long shared folder, then the file names) */
    const char *x = "Model/Npc/Village/Character/Texture/Common_Mat_Alb.bntx.zs";
    const char *y = "Model/Npc/Village/Character/Texture/Common_Mat_Nrm.bntx.zs";
    folds = 0;
    CHECK(compare_folded(x, strlen(x), y, strlen(y)) < 0);
    CHECK(folds <= 4);   /* (only the bytes where they differ folded, not the 47 before) */
    if (folds > 4) fprintf(stderr, "folded %ld bytes for one compare of two names sharing 47\n", folds);
    folds = 0;
    CHECK(compare_folded(x, strlen(x), x, strlen(x)) == 0 && folds == 0);
    return fails ? 1 : 0;
}
