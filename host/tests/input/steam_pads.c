/* host/steam_pads.h (#1897): Valve's pads out of Steam's SDL ignore list (the Deck's built-in controls kept), and a real
   Valve pad giving only its motion while Steam's stand-in pad is open. */
#include <stdio.h>
#include <string.h>
#include "host/steam_pads.h"
#include "c_check.h"
int main(void) {
    char out[256], small[16];
    const unsigned long long handle = 0xfa9962907718ULL;
    CHECK(steam_pads_without_valve("0x28de/0x1002,0x28de/0x1205,0x28de/0x1304,0x28DE/0x11E0,0x2dc8/0x6000,0x054c/0x0ce6", out, sizeof out) == 3);
    CHECK(!strcmp(out, "0x28de/0x1205,0x2dc8/0x6000,0x054c/0x0ce6"));
    CHECK(steam_pads_without_valve("0x28DE/0x1205", out, sizeof out) == 0 && !strcmp(out, "0x28DE/0x1205"));
    CHECK(steam_pads_without_valve("0x28de/0x1304", out, sizeof out) == 1 && !out[0]);
    CHECK(steam_pads_without_valve("0x2dc8/0x6000,0x054c/0x0ce6", out, sizeof out) == 0 && !strcmp(out, "0x2dc8/0x6000,0x054c/0x0ce6"));
    CHECK(steam_pads_without_valve("", out, sizeof out) == 0 && !out[0]);
    CHECK(steam_pads_without_valve(NULL, out, sizeof out) == 0 && !out[0]);
    CHECK(steam_pads_without_valve("0x054c/0x0ce6,,0x28de/0x1304,", out, sizeof out) == 1 && !strcmp(out, "0x054c/0x0ce6"));
    CHECK(steam_pads_without_valve(" @/tmp/list.txt", out, sizeof out) == -1 && !out[0]);   /* (a list from a file) */
    CHECK(steam_pads_without_valve("0x28de/0x1304,0x2dc8/0x6000,0x054c/0x0ce6", small, sizeof small) == -1 && !small[0]);
    CHECK(steam_pads_without_valve("0x28de/0x1304", small, 0) == -1);
    CHECK(steam_pads_motion_only(0x28de, 0x1304, 0, 1) == 1);
    CHECK(steam_pads_motion_only(0x28de, 0x1304, 0, 0) == 0);        /* (no stand-in open) */
    CHECK(steam_pads_motion_only(0x28de, 0x1304, handle, 1) == 0);   /* (the stand-in itself) */
    CHECK(steam_pads_motion_only(0x054c, 0x0ce6, 0, 1) == 0);
    CHECK(steam_pads_motion_only(0x28de, 0x11ff, 0, 1) == 0);        /* (a stand-in without its handle) */
    CHECK(steam_pads_stand_in(0x28de, 0x11ff, 0) == 1 && steam_pads_stand_in(0x28de, 0x1205, handle) == 1);
    CHECK(steam_pads_stand_in(0x28de, 0x1304, 0) == 0 && steam_pads_stand_in(0x054c, 0x11ff, 0) == 0);
    CHECK(steam_pads_deck_builtin(0x28de, 0x1205, 0) == 1 && steam_pads_deck_builtin(0x28de, 0x1205, handle) == 0);
    CHECK(steam_pads_deck_builtin(0x28de, 0x1002, 0) == 0 && steam_pads_deck_builtin(0x054c, 0x1205, 0) == 0);
    CHECK(steam_pads_deck_builtin(0, 0, 0) == 0);
    return LS_DONE();
}
