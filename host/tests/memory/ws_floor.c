/* host/ws_floor.h: the game's soft working-set minimum (HOS_WS_FLOOR_MB): a quarter of the RAM, at most 4096 MB, never
   over half; the switch's MB or off. On Windows the call too: the minimum Windows reports is the rule's, soft. */
#include "host/ws_floor.h"
#include <stdio.h>
#include "c_check.h"
int main(void) {
    /* (the default: a quarter of the RAM, at most 4096 MB) */
    CHECK(ws_floor_mb(32768, NULL) == 4096);
    CHECK(ws_floor_mb(65536, "") == 4096);
    CHECK(ws_floor_mb(16384, NULL) == 4096);
    CHECK(ws_floor_mb(12288, NULL) == 3072);
    CHECK(ws_floor_mb(8192, NULL) == 2048);
    CHECK(ws_floor_mb(0, NULL) == 0);
    /* (the switch: a number of MB, at most half the RAM; 0 and the words for off: none; anything else the default) */
    CHECK(ws_floor_mb(32768, "6000") == 6000);
    CHECK(ws_floor_mb(32768, "20000") == 16384);
    CHECK(ws_floor_mb(8192, "4096") == 4096);
    CHECK(ws_floor_mb(8192, "5000") == 4096);
    CHECK(ws_floor_mb(32768, "0") == 0);
    CHECK(ws_floor_mb(32768, "off") == 0);
    CHECK(ws_floor_mb(32768, "no") == 0);
    CHECK(ws_floor_mb(32768, "false") == 0);
    CHECK(ws_floor_mb(32768, "on") == 4096);
    CHECK(ws_floor_mb(32768, "lots") == 4096);
#ifdef _WIN32
    {   /* (the call, in this process: the minimum Windows reports is the rule's, soft; the maximum soft and above it) */
        uint64_t mb = 0, ram = 0;
        unsigned long err = 0;
        SIZE_T lo0 = 0, hi0 = 0, lo = 0, hi = 0;
        DWORD fl = 0;
        GetProcessWorkingSetSizeEx(GetCurrentProcess(), &lo0, &hi0, &fl);
        CHECK(ws_floor_apply("0", &mb, &ram, &err) == 0 && mb == 0 && ram > 0);
        GetProcessWorkingSetSizeEx(GetCurrentProcess(), &lo, &hi, &fl);
        CHECK(lo == lo0);   /* (0: nothing asked for) */
        const int r = ws_floor_apply("512", &mb, &ram, &err);
        if (r < 0) printf("refused, error %lu\n", err);
        CHECK(r == 1 && mb == 512);
        GetProcessWorkingSetSizeEx(GetCurrentProcess(), &lo, &hi, &fl);
        CHECK(lo == ((SIZE_T)512 << 20));
        CHECK(hi >= lo);
        CHECK(fl & QUOTA_LIMITS_HARDWS_MIN_DISABLE);
        CHECK(fl & QUOTA_LIMITS_HARDWS_MAX_DISABLE);
        CHECK(ws_floor_apply(NULL, &mb, &ram, &err) == 1 && mb == ws_floor_mb(ram, NULL));
        GetProcessWorkingSetSizeEx(GetCurrentProcess(), &lo, &hi, &fl);
        CHECK(lo == ((SIZE_T)mb << 20));
    }
#endif
    return LS_DONE();
}
