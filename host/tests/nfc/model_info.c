/* GetModelInfo (host/nn_nfp.c, cut) gives the tag's model in the SDK's field order (#2489: the figure's type was read as the
   series): character id, series, the big-endian number as a native u16, the type; reserved bytes zero, nothing written
   outside, the tag unchanged, refused when not mounted, a null output. Made-up models, no tag dumps. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[8]; } Ctx;
#define HLE(name) static void name(Ctx *c)
#define ARG(n) (c->x[n])
#define GP(a) ((void *)(uintptr_t)(a))
#define RET(v) (c->x[0] = (uint64_t)(v))
#define ST_MOUNTED 4
#define NFP_WRONG_STATE (115u | (73u << 9))
static int nfc_lk, dev_state, acquired, released;
static uint8_t tag[540];
static void AcquireSRWLockShared(int *lock) { (void)lock; acquired++; }
static void ReleaseSRWLockShared(int *lock) { (void)lock; released++; }
#include "cut/nfc_model_info.inc"
static uint64_t call(uint8_t *out) {
    Ctx c = {{(uint64_t)(uintptr_t)out}};
    acquired = released = 0;
    _ZN2nn3nfp12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE(&c);
    return c.x[0];
}
int main(void) {
    const uint8_t cases[][7] = {
        {0x12, 0x34, 0x56, 0x01, 0x12, 0x34, 0x09},
        {0x78, 0x9a, 0xbc, 0x02, 0xab, 0x01, 0x05},
        {0xde, 0xf0, 0x01, 0x00, 0x00, 0xff, 0x04},
        {0x23, 0x45, 0x67, 0x01, 0xff, 0x00, 0x03},
        {0x89, 0xab, 0xcd, 0x02, 0x7e, 0x7e, 0x01},
        {0xef, 0x01, 0x23, 0x00, 0x00, 0x00, 0x00},
        {0x01, 0x00, 0x00, 0x00, 0x03, 0x53, 0x09},   /* (Link (Archer), Yunobo, a card: type and series differ, #2489) */
        {0x01, 0x0c, 0x00, 0x00, 0xa6, 0x04, 0x09},
        {0x01, 0x41, 0x00, 0x01, 0x5c, 0x03, 0x09}
    };
    int fails = 0;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t guarded[80], original[540];
        uint8_t *out = guarded + 8;
        memset(tag, 0x5a, sizeof tag);
        memcpy(tag + 0x54, cases[i], 7);
        memcpy(original, tag, sizeof tag);
        memset(guarded, 0xa5, sizeof guarded);
        dev_state = ST_MOUNTED;
        const uint64_t result = call(out);
        uint16_t number;
        memcpy(&number, out + 4, sizeof number);
        const unsigned expected = (unsigned)cases[i][4] * 256 + cases[i][5];
        if (number != expected) {
            printf("FAIL case %u: model number 0x%04x, expected 0x%04x\n", i, number, expected);
            fails++;
        }
        if (result || acquired != 1 || released != 1) fails++;
        if (memcmp(out, cases[i], 3) || out[3] != cases[i][6] || out[4] != cases[i][5] || out[5] != cases[i][4] ||
            out[6] != cases[i][3]) {
            printf("FAIL case %u: ModelInfo %02x %02x %02x %02x %02x %02x %02x, expected character %02x %02x %02x,"
                   " series %02x, number %02x %02x, type %02x\n",
                   i, out[0], out[1], out[2], out[3], out[4], out[5], out[6],
                   cases[i][0], cases[i][1], cases[i][2], cases[i][6], cases[i][5], cases[i][4], cases[i][3]);
            fails++;
        }
        for (unsigned k = 7; k < 64; k++) if (out[k]) fails++;
        for (unsigned k = 0; k < sizeof guarded; k++)
            if ((k < 8 || k >= 72) && guarded[k] != 0xa5) fails++;
        if (memcmp(tag, original, sizeof tag)) fails++;
        for (int state = 0; state <= 5; state++) if (state != ST_MOUNTED) {
            dev_state = state;
            memset(guarded, 0xa5, sizeof guarded);
            if (call(out) != NFP_WRONG_STATE || acquired != 1 || released != 1) fails++;
            for (unsigned k = 0; k < sizeof guarded; k++) if (guarded[k] != 0xa5) fails++;
        }
    }
    dev_state = ST_MOUNTED;
    if (call(NULL) || acquired != 1 || released != 1) fails++;
    return fails != 0;
}
