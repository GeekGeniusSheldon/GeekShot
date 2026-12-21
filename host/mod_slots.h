/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* A mod's code module that replaces the game's functions where the build cannot follow it. The game reaches a function
   of another module through an import slot, which a module may point at a function of its own as it starts. The lift
   follows a slot as it builds the game wherever the stub that reads it is a function of its own (a BL's target), so the
   game would go on calling the old function there and the mod would run half on: one that sends the saves elsewhere
   would show its own and write over the player's. Such a mod is stopped before nnMain, so before any save is read
   (hos_main.c). A slot only read as the game runs is not in the build's list (gen/image.c `bound_slot`), so a mod may
   replace that one. The slots are compared after each module's start routine with what they held before the game's first
   instruction, since a mod's patch may have the game's own start routines call its module. A slot rewritten after the
   last of them has returned is not caught.
   G64 reads the guest's memory (hos.h). */
#include <stdint.h>

/* What the slots hold, before the game's first instruction */
static inline void hos_mod_slots_keep(const uint64_t *slot, int32_t count, uint64_t *was) {
    for (int32_t i = 0; i < count; i++) was[i] = G64(slot[i]);
}

/* How many of them hold something else now, the first in *first */
static inline int32_t hos_mod_slots_changed(const uint64_t *slot, int32_t count, const uint64_t *was, uint64_t *first) {
    int32_t n = 0;
    for (int32_t i = 0; i < count; i++)
        if (G64(slot[i]) != was[i] && !n++) *first = slot[i];
    return n;
}
