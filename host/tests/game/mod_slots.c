/* host/mod_slots.h: which import slots of the game a mod changed as the game starts, of those the lift follows as it builds. */
#include <stdint.h>
#include <stdio.h>
static uint64_t memory[8];
#define G64(a) (memory[(a) / 8])
#include "host/mod_slots.h"

static int failed;
#define CHECK(x) ((x) ? (void)0 : (void)(failed++, printf("%s:%d: %s\n", __FILE__, __LINE__, #x)))

int main(void) {
    static const uint64_t slot[] = {8, 24, 40};   /* (memory[1], [3] and [5]) */
    uint64_t was[3], first = 0;
    for (int i = 0; i < 8; i++) memory[i] = 0x100u + (unsigned)i;
    hos_mod_slots_keep(slot, 3, was);
    CHECK(hos_mod_slots_changed(slot, 3, was, &first) == 0 && first == 0);
    memory[2] = 0x999;   /* a slot the lifted code reads as it runs: not in the list, the mod's to change */
    CHECK(hos_mod_slots_changed(slot, 3, was, &first) == 0);
    memory[3] = memory[5] = 0x999;
    CHECK(hos_mod_slots_changed(slot, 3, was, &first) == 2 && first == 24);
    CHECK(hos_mod_slots_changed(slot, 0, was, &first) == 0);
    return failed ? 1 : 0;
}
