/* The player's settings file, settings.toml (host/options_path.c): the profile's settings/settings.toml (LONGSHOT_PROFILE, which
   longshot-builder's play sets), else beside the game. The game alone reads and writes it; the host's C and the renderer read
   its lines from the game (game_options_value, game/game.h). Paths are UTF-8. */
#pragma once
#include <stddef.h>
#include <stdlib.h>
/* Chooses the file from LONGSHOT_PROFILE: at the very start of main, before anything reads it (the crash window's helper,
   the Discord status, the renderer). Nothing is moved or made; once a process */
void hos_options_choose(void);
/* The file's path: "" before hos_options_choose or when none could be chosen (no file: every setting at its default) */
const char *hos_options_file(void);
/* The file's path into the log ("options: the settings file is <path>"), and the game folder's longshot_options.ini, a build's
   from before, copied into the profile's settings/settings.ini once (which the game reads into settings.toml): when the profile
   has no settings and it holds a setting (not only longshot-builder's compile_shaders=). Once the log is open */
void hos_options_carry(void);
/* A line of the game's settings, as longshot_options.ini held it (key=text: the game's lines, game/game.h; the game reads
   settings.toml for them at the first ask), the run's value over the file's: its text into out, whether there is one. Any
   thread, from the start on (after hos_options_choose) */
int game_options_has(const char *key);
const char *game_options_key(int i);   /* (each key in turn, NULL past the last: index 0 takes a new list) */
void game_options_value(const char *key, char *out, size_t cap);
/* (the run's value: the game's --set and LONGSHOT_SET over the file's, game/crates/longshot-game/src/options.rs) */
int game_setting_line(const char *key, char *out, size_t cap);
int game_setting_by_run(const char *key);
static inline int hos_options_line(const char *key, char *out, size_t cap) {
    if (!cap) return 0;
    return game_setting_line(key, out, cap);
}
/* Whether the run sets key over the file (the game's --set, --settings, LONGSHOT_SET) */
static inline int hos_options_run_set(const char *key) { return game_setting_by_run(key); }
/* hos_options_line's whole number (C's atoi), otherwise when there is no line */
static inline int hos_options_int(const char *key, int otherwise) {
    char t[64];
    return hos_options_line(key, t, sizeof t) ? atoi(t) : otherwise;
}
