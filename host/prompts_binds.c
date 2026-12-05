/* (longshot) The controls the button prompts follow (host/prompts.c), from the published control table (game_binds_read). tests/test_prompt_current_binds.py compiles this file. */
#include "prompts_parts.h"

_Static_assert(BINDS == GAME_PROMPTS_BINDS, "game.h's controls for the prompts are these");

/* the first key bound to Switch button b (a Windows key code, the second slot's when the first is clear), 0 none */
static int first_key(const GameBinds *binds, int b) {
    const int key = binds->key[b][0];
    return key != 0 ? key : binds->key[b][1];
}

/* one published binding table: the pad input and first key of each Switch button, then the first movement keys */
void hos_prompts_current_binds(int *bind) {
    GameBinds binds = {0};
    game_binds_read(&binds);
    for (int b = 0; b < HOS_SW_N; b++) {
        bind[b] = binds.pad[b][0];
        bind[HOS_SW_N + b] = first_key(&binds, b);
    }
    for (int m = 0; m < 4; m++) bind[BUTTON_BINDS + m] = first_key(&binds, HOS_KEY_MOVE_UP + m);
}
