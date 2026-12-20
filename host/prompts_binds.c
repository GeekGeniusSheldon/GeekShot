/* (longshot) The controls the button prompts follow (host/prompts.c), from the published control table (game_binds_read). host/tests/prompts/current_binds.c compiles this file. */
#include "prompts_parts.h"

_Static_assert(BINDS == GAME_PROMPTS_BINDS, "game.h's controls for the prompts are these");

/* the first key bound to Switch button b (a Windows key code, the second slot's when the first is clear), 0 none */
static int first_key(const GameBinds *binds, int b) {
    const int key = binds->key[b][0];
    return key != 0 ? key : binds->key[b][1];
}

static void current_binds(int *bind, int *guide_pads) {
    GameBinds binds = {0};
    game_binds_read(&binds);
    for (int b = 0; b < HOS_SW_N; b++) {
        bind[b] = binds.pad[b][0];
        bind[HOS_SW_N + b] = first_key(&binds, b);
    }
    for (int m = 0; m < 4; m++) bind[BUTTON_BINDS + m] = first_key(&binds, HOS_KEY_MOVE_UP + m);
    for (int r = 0; r < 5; r++) {   /* (either slot plays the note: the second's when the first is clear) */
        const int row = HOS_KEY_OC_NOTE_L + r;
        bind[NOTE_ROW_PAD + r] = binds.pad[row][0] >= 0 ? binds.pad[row][0] : binds.pad[row][1];
        bind[NOTE_ROW_KEY + r] = first_key(&binds, row);
    }
    if (guide_pads) {
        for (int b = 0; b < HOS_SW_N; b++)
            guide_pads[b] = bind[b] >= 0 ? bind[b] : binds.pad[b][1];
    }
}

/* the pad input and first key of each Switch button, then the first movement keys, then the Ocarina note rows' pad inputs
   and first keys */
void hos_prompts_current_binds(int *bind) {
    current_binds(bind, NULL);
}

void hos_prompts_guide_binds(int *bind, int *guide_pads) {
    current_binds(bind, guide_pads);
}
