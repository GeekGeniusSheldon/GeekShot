/* hos_svc.c's svcSetThreadCoreMask: a null handle is InvalidHandle, an empty mask InvalidCombination (0xE801) and changes
   nothing, a valid one passes the ideal core and mask through. */
#include <stdint.h>
#include <stddef.h>
#include "c_check.h"
#define R_OK 0
#define R_INVALID_COMBINATION 0xE801
typedef struct { uint64_t core_mask; int mask_set; } HosThread;
static HosThread *seen;
static int seen_ideal;
static uint64_t seen_mask;
static void hos_thread_affinity(HosThread *t, int ideal, uint64_t mask) { seen = t, seen_ideal = ideal, seen_mask = mask; }
#include "cut/svc_core_mask.inc"
int main(void) {
    HosThread t = {2, 1};
    CHECK(hos_svc_set_thread_core_mask(NULL, 0, 1) == 0xE401);
    CHECK(hos_svc_set_thread_core_mask(&t, 1, 0) == R_INVALID_COMBINATION);
    CHECK(seen == NULL && t.core_mask == 2 && t.mask_set == 1);
    CHECK(hos_svc_set_thread_core_mask(&t, 3, 0x7) == R_OK);
    CHECK(seen == &t && seen_ideal == 3 && seen_mask == 0x7);
    return LS_DONE();
}
