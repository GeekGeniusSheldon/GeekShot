/* host/prompts_binds.c hos_prompts_current_binds, the controls the prompts follow: each button's pad input, its first key
   (the second slot's when the first is clear), then the first key of each way the keys move, then each Ocarina note row's
   pad input and first key (each the second slot's when the first is clear); one snapshot read a call. */
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "host/prompts_parts.h"
static int move_key[4][2], reads;
static const int pads[3][2] = {{0, 0}, {1, 10}, {3, 17}};   /* (button, pad input; the rest unbound) */
static const int keys[5][3] = {{0, 0x45, 0}, {1, 0, 0x01}, {2, 0x07, 0}, {4, 0, 0x46}, {5, 0, 0}};   /* (button, slots) */
/* (the note rows L R A Y X: pad slots, key slots; L on a pad input, R on its second slot's and a key, A on a key's second
   slot, Y and X unset) */
static const int rows[5][4] = {{11, -1, 0, 0}, {-1, 13, 0x4B, 0}, {-1, -1, 0, 0x4A}, {-1, -1, 0, 0}, {-1, -1, 0, 0}};
void game_binds_read(GameBinds *out) {
    reads++;
    *out = (GameBinds){0};
    for (int b = 0; b < HOS_SW_N; b++) out->pad[b][0] = -1;
    for (int i = 0; i < 3; i++) out->pad[pads[i][0]][0] = pads[i][1];
    for (int i = 0; i < 5; i++) out->key[keys[i][0]][0] = keys[i][1], out->key[keys[i][0]][1] = keys[i][2];
    for (int m = 0; m < 4; m++)
        out->key[HOS_KEY_MOVE_UP + m][0] = (uint8_t)move_key[m][0], out->key[HOS_KEY_MOVE_UP + m][1] = (uint8_t)move_key[m][1];
    for (int r = 0; r < 5; r++) {
        const int row = HOS_KEY_OC_NOTE_L + r;
        out->pad[row][0] = (int8_t)rows[r][0], out->pad[row][1] = (int8_t)rows[r][1];
        out->key[row][0] = (uint8_t)rows[r][2], out->key[row][1] = (uint8_t)rows[r][3];
    }
}
static int first(int a, int b) { if (a <= 0 || a > 0xFF) a = b; return a > 0 && a <= 0xFF ? a : 0; }

int main(void) {
    static const int moves[5][4][2] = {   /* W A S D; up on I; up on I's second slot; up unbound; down on K */
        {{0x57, 0}, {0x53, 0}, {0x41, 0}, {0x44, 0}}, {{0x49, 0}, {0x53, 0}, {0x41, 0}, {0x44, 0}},
        {{0, 0x49}, {0x53, 0}, {0x41, 0}, {0x44, 0}}, {{0, 0}, {0x53, 0}, {0x41, 0}, {0x44, 0}},
        {{0x57, 0}, {0x4B, 0}, {0x41, 0}, {0x44, 0}}};
    int got[5][BINDS];
    CHECK(BINDS == 2 * HOS_SW_N + 4 + 2 * 5);
    CHECK(NOTE_ROW_PAD == 2 * HOS_SW_N + 4 && NOTE_ROW_KEY == NOTE_ROW_PAD + 5);
    for (int s = 0; s < 5; s++) {
        memcpy(move_key, moves[s], sizeof move_key);
        reads = 0;
        hos_prompts_current_binds(got[s]);
        CHECK(reads == 1);
        int want[BINDS];
        for (int b = 0; b < HOS_SW_N; b++) want[b] = -1, want[HOS_SW_N + b] = 0;
        for (int i = 0; i < 3; i++) want[pads[i][0]] = pads[i][1];
        for (int i = 0; i < 5; i++) want[HOS_SW_N + keys[i][0]] = first(keys[i][1], keys[i][2]);
        for (int m = 0; m < 4; m++) want[2 * HOS_SW_N + m] = first(moves[s][m][0], moves[s][m][1]);
        for (int r = 0; r < 5; r++)
            want[NOTE_ROW_PAD + r] = rows[r][0] >= 0 ? rows[r][0] : rows[r][1], want[NOTE_ROW_KEY + r] = first(rows[r][2], rows[r][3]);
        CHECK(!memcmp(got[s], want, sizeof want));
    }
    return LS_DONE();
}
