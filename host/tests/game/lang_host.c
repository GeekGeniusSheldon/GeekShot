/* host/nn_applet.c desired_language over stand-ins: HOS_LANGUAGE, else the settings' game_language (the start's
   snapshot), else language.txt beside the game, else English (US); a mod's language played in its base. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef unsigned long DWORD;
#define _stricmp strcasecmp
static char exe[1024];
static DWORD hos_game_path_a(char *out, DWORD cap) { snprintf(out, cap, "%s", exe); return (DWORD)strlen(out); }
static int hos_organized_build(void) { return 0; }
const char *hos_options_file(void) { const char *p = getenv("T_OPTIONS"); return p ? p : ""; }
/* (the settings file's last key= line; 0 with no file, as a host with no game: no snapshot) */
static int settings_line(const char *key, char *out, size_t cap) {
    FILE *f = fopen(hos_options_file(), "r");
    if (!f || !cap) { if (f) fclose(f); return 0; }
    char line[256];
    const size_t k = strlen(key);
    out[0] = 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, k) && line[k] == '=') snprintf(out, cap, "%.*s", (int)strcspn(line + k + 1, "\r\n"), line + k + 1);
    fclose(f);
    return 1;
}
/* (a line of the settings, as host/options_path.h hos_options_line gives it: the file's last key= line, 0 with none) */
static int hos_options_line(const char *key, char *out, size_t cap) {
    char text[256];
    if (!settings_line(key, text, sizeof text) || !text[0]) return 0;
    return snprintf(out, cap, "%s", text), 1;
}
#include "game/settings_abi.h"
/* (the start's snapshot as the game makes it from the settings, host/game_settings.h HOS_SETTING_START: game_language its
   line's code, any case, as its place in the game's languages plus one, 0 none or a code it does not have; options_store.rs
   language_value. Defined after the cut, whose languages it reads) */
const LsSettings *game_settings_at_start(void);
#define HOS_SETTING_START(field, otherwise) (game_settings_at_start() ? game_settings_at_start()->field : (otherwise))
void hos_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
static int hos_atomic_write(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    const int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
/* (the game side's game languages, game/crates/longshot-game game_language.rs: a mod on adds en-US-x-retold, played in
   en-US, and sv, played in en-GB; any other code whose first part is the game's falls back to that) */
static int hos_mod_language(const char *code, char *out, size_t cap) {
    if (!strcasecmp(code, "en-US-x-retold")) return snprintf(out, cap, "en-US"), 1;
    if (!strcasecmp(code, "sv")) return snprintf(out, cap, "en-GB"), 1;
    if (!strncasecmp(code, "fr-", 3)) return snprintf(out, cap, "fr"), 2;
    return 0;
}
typedef int SRWLOCK;   /* (one thread here: the language's lock does nothing) */
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
#include "cut/lang_ini_text.inc"
#include "cut/lang_desired.inc"
const LsSettings *game_settings_at_start(void) {
    static LsSettings s;
    char text[64] = "";
    if (!settings_line("game_language", text, sizeof text)) return NULL;
    text[strcspn(text, " \t")] = 0;
    for (size_t i = 0; i < sizeof languages / sizeof *languages; i++)
        if (!_stricmp(languages[i].code, text)) s.game_language = (int32_t)i + 1;
    return &s;
}
int fixture_main(void) {
    snprintf(exe, sizeof exe, "%s", getenv("T_EXE"));
    printf("language: %s\n", desired_language());
    printf("id: %s\n", hos_game_language_id());
    return 0;
}
