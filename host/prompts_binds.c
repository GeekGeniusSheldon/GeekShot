/* (longshot) The controls the button prompts follow (host/prompts.c), from the published control table (game_binds_read). host/tests/prompts/current_binds.c compiles this file. */
#include "prompts_parts.h"
#include "game_settings.h"   /* (HOS_SETTING: N64 ocarina button prompts) */

_Static_assert(BINDS == GAME_PROMPTS_BINDS, "game.h's controls for the prompts are these");

/* the first key bound to Switch button b (a Windows key code, the second slot's when the first is clear), 0 none */
static int first_key(const GameBinds *binds, int b) {
    const int key = binds->key[b][0];
    return key != 0 ? key : binds->key[b][1];
}

/* the Ocarina note rows' pad inputs as N64 ocarina button prompts (the Controls page's General row) draw the notes, L R A
   Y X: the low D the N64's A (HOS_PAD_N64_A, a picture), F, A, B and the high D the C buttons' arrows (the right stick's
   down, right, left and up discs), as the N64 played them, whatever plays them now (host/nn_hid.c oc_notes reads the
   game's own table). Pad faces only: the keyboard face still shows keys. A runtime over a base without the A's picture
   (hos_prompts_n64_a: made before it, or with no notes' textures) shows all five as bound, in the texts, on the staff and
   in the hint's room alike */
static const int n64_rows[5] = {HOS_PAD_N64_A, HOS_PAD_RS_DOWN, HOS_PAD_RS_RIGHT, HOS_PAD_RS_LEFT, HOS_PAD_RS_UP};

static void current_binds(int *bind, int *guide_pads) {
    GameBinds binds = {0};
    game_binds_read(&binds);
    const int n64 = HOS_SETTING(ocarina_n64_prompts, 0) != 0 && hos_prompts_n64_a();
    for (int b = 0; b < HOS_SW_N; b++) {
        bind[b] = binds.pad[b][0];
        bind[HOS_SW_N + b] = first_key(&binds, b);
    }
    for (int m = 0; m < 4; m++) bind[BUTTON_BINDS + m] = first_key(&binds, HOS_KEY_MOVE_UP + m);
    for (int r = 0; r < 5; r++) {   /* (either slot plays the note: the second's when the first is clear) */
        const int row = HOS_KEY_OC_NOTE_L + r;
        const int own = binds.pad[row][0] >= 0 ? binds.pad[row][0] : binds.pad[row][1];
        bind[NOTE_ROW_PAD + r] = n64 ? n64_rows[r] : own;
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
