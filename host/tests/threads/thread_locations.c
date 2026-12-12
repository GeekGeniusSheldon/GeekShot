/* hos_thread.c's thread wrapper and core-cache addresses come from the named locations thread.* (sites.toml): build
   e0f3ccfa's table gives the old addresses; a build that names none leaves them 0 and nothing matches. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
typedef struct { uint64_t entry, arg, guest_tt; } HosThread;
static uint8_t guest[0x200];
static void *hos_guest_range(uint64_t a, size_t n) { return a >= 0x1000 && a - 0x1000 + n <= sizeof guest ? guest + (a - 0x1000) : NULL; }
static const char *const *table_names;
static const uint64_t *table_at;
const char *const *hos_locations_resolved(const uint64_t **at) { *at = table_at; return table_names; }
#include "cut/thread_locations.inc"
int main(int argc, char **argv) {
    (void)argv;
    if (argc > 1) {   /* (none named) */
        HosThread t = {0, 0x1000, 0};
        CHECK(!hos_thread_wrapper_mask(&t, NULL));
        CHECK(!thread_loc.ready && !thread_loc.wrapper_entry && !thread_loc.core_tls_key && !thread_loc.core_tls_owner);
        static const char *const other[] = {"camera.viewInputs", 0};
        static const uint64_t other_at[] = {0x84c9ede0ULL};
        table_names = other, table_at = other_at;
        CHECK(!hos_thread_wrapper_mask(&t, NULL));
        CHECK(thread_loc.ready && !thread_loc.wrapper_entry && !thread_loc.core_tls_key && !thread_loc.core_tls_owner);
        return LS_DONE();
    }
    static const char *const names[] = {"camera.viewInputs", "thread.coreTlsKey", "thread.coreTlsOwner", "thread.wrapperEntry", 0};
    static const uint64_t at[] = {0x84c9ede0ULL, 0x84e9f7acULL, 0x84e9f668ULL, 0x834a2e50ULL};
    table_names = names, table_at = at;
    HosThread t = {0x834a2e50ULL, 0x1000, 0x55};
    memcpy(guest + 0xb8, &t.guest_tt, 8);
    const uint32_t mask = 0xb;
    memcpy(guest + 0xb0, &mask, 4);
    uint32_t got = 0;
    CHECK(hos_thread_wrapper_mask(&t, &got) && got == 0xb);
    CHECK(thread_loc.wrapper_entry == 0x834a2e50ULL && thread_loc.core_tls_key == 0x84e9f7acULL && thread_loc.core_tls_owner == 0x84e9f668ULL);
    t.entry = 0x834a2e54ULL;
    CHECK(!hos_thread_wrapper_mask(&t, NULL));
    return LS_DONE();
}
