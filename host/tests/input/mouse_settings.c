/* - and = set the game's mouse_sensitivity (host/nn_hid.c mouse_sens_keys, cut) to 80% and 125% on its steps of 10 to 500,
   once a press; HOS_MOUSE_SENS wins and keeps <user>/mouse_sens.txt; an old file moves into the game once. A case an arg. */
#include "ls_paths.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)   /* (no mode on Windows) */
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
enum { VK_ADD = 0x6B, VK_SUBTRACT = 0x6D, VK_OEM_PLUS = 0xBB, VK_OEM_MINUS = 0xBD };
static int held[256];
static int key(int vk) { return held[vk & 255]; }
/* the game: its mouse_sensitivity (percent), and each game_setting_set it is handed */
static int sensitivity = 100, sets, set_value = -1;
static char set_key[64];
static void game_setting_set(const char *key, int value) {
    snprintf(set_key, sizeof set_key, "%s", key);
    set_value = value, sets++;
    /* (as the game keeps it: a value off the declaration's range or steps, 10 to 500 in tens, is refused) */
    if (!strcmp(key, "mouse_sensitivity") && value >= 10 && value <= 500 && value % 10 == 0) sensitivity = value;
}
int setting_value(const char *field, int otherwise) { return !strcmp(field, "mouse_sensitivity") ? sensitivity : otherwise; }
#include "host_settings.h"
/* <user>/mouse_sens.txt, as host/hos_atomic_file.h writes it */
static char written[64];
static int writes;
static int hos_atomic_write(const char *path, const void *data, size_t size) {
    (void)path;
    CHECK(size < sizeof written);
    memcpy(written, data, size), written[size] = 0, writes++;
    return 0;
}
static void hos_log(const char *fmt, ...) { (void)fmt; }
const char *hos_user_dir;
#include "cut/mouse_sens_keys.inc"
/* a press of vk, let go at the next read */
static void press(int vk) {
    held[vk] = 1, mouse_sens_keys();
    held[vk] = 0, mouse_sens_keys();
}
static void sets_to(int vk, int want) {
    const int before = sets;
    press(vk);
    CHECK(sets == before + 1 && !strcmp(set_key, "mouse_sensitivity") && set_value == want && sensitivity == want);
}
static int exists(const char *folder, const char *name) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *f = fopen(path, "r");
    const int there = f != NULL;
    if (f) fclose(f);
    return there;
}
int main(int argc, char **argv) {
    CHECK(argc >= 2);
    char user[600];   /* (moved, kept: a <user> with a mouse_sens.txt from before) */
    snprintf(user, sizeof user, "%s/mouse_sens_%s", LS_BUILD, argv[1]);
    if (argc == 2 && (!strcmp(argv[1], "moved") || !strcmp(argv[1], "kept"))) {
        mkdir(user, 0700);
        remove(strcat(strcpy((char[700]){0}, user), "/mouse_sens.txt.moved"));
        FILE *f = fopen(strcat(strcpy((char[700]){0}, user), "/mouse_sens.txt"), "w");
        CHECK(f && fputs("1.5\n", f) >= 0 && !fclose(f));
        argv[2] = user, argc = 3;
    }
    if (!strcmp(argv[1], "keys")) {   /* (no HOS_MOUSE_SENS, no mouse_sens.txt) */
        mouse_sens_keys();
        CHECK(sets == 0 && hos_mouse_sens == 1.0);   /* (read from the game, nothing set) */
        sets_to(VK_OEM_MINUS, 80);
        sets_to(VK_OEM_PLUS, 100);
        sets_to(VK_ADD, 130);        /* (125% of 100, on the setting's step) */
        sets_to(VK_SUBTRACT, 100);   /* (80% of 130, likewise) */
        /* held: one change, not one a read */
        held[VK_OEM_MINUS] = 1;
        for (int i = 0; i < 5; i++) mouse_sens_keys();
        held[VK_OEM_MINUS] = 0;
        mouse_sens_keys();
        CHECK(sets == 5 && sensitivity == 80);
        /* the game's own change (its row) is what the next press starts from, and the ends hold */
        sensitivity = 480;
        sets_to(VK_OEM_PLUS, 500);
        sets_to(VK_OEM_PLUS, 500);
        sensitivity = 10;
        sets_to(VK_OEM_MINUS, 10);
        /* a press not at its end moves at least one step, where 125% or 80% would round back to the same value */
        sets_to(VK_OEM_PLUS, 20);    /* (12.5 rounds to 10) */
        sets_to(VK_OEM_MINUS, 10);   /* (16 rounds to 20) */
        sensitivity = 490;
        sets_to(VK_OEM_PLUS, 500);
        CHECK(writes == 0);   /* (the file is HOS_MOUSE_SENS's alone) */
    } else if (!strcmp(argv[1], "env")) {   /* (HOS_MOUSE_SENS=2 set by the check) */
        hos_mouse_sens = 2;   /* (as mouse_setup reads it) */
        press(VK_OEM_PLUS);
        CHECK(sets == 0 && fabs(hos_mouse_sens - 2.5) < 1e-9 && writes == 1 && !strcmp(written, "2.500\n"));
        press(VK_OEM_MINUS);
        CHECK(sets == 0 && fabs(hos_mouse_sens - 2.0) < 1e-9 && writes == 2 && !strcmp(written, "2.000\n"));
    } else if (!strcmp(argv[1], "moved") || !strcmp(argv[1], "kept")) {   /* (argv[2]: a <user> with a mouse_sens.txt) */
        CHECK(argc == 3);
        const int moved = !strcmp(argv[1], "moved");
        hos_user_dir = argv[2];
        sens_from_file = 1, hos_mouse_sens = 1.37;   /* (as mouse_setup read the file) */
        if (!moved) sensitivity = 120;   /* (the player's own value: not replaced) */
        mouse_sens_keys();
        if (moved) CHECK(sets == 1 && !strcmp(set_key, "mouse_sensitivity") && set_value == 140 && sensitivity == 140);
        else CHECK(sets == 0 && sensitivity == 120 && fabs(hos_mouse_sens - 1.2) < 1e-9);
        CHECK(!exists(argv[2], "mouse_sens.txt") && exists(argv[2], "mouse_sens.txt.moved"));
        mouse_sens_keys();
        CHECK(sets == moved);   /* (once) */
    } else {
        CHECK(!"no such case");
    }
    return 0;
}
