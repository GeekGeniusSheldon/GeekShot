/* The game's lines for a host fixture (host/options_path.h: game_setting_line, game_setting_by_run; game.h game_settings_at_start, the start's snapshot, with HOS_SETTING_START where the fixture has
   none), from the file hos_options_file() names, standing in for the game that reads
   settings.toml (game/crates/longshot-game/src/settings_file.rs): each `key=text` or `key = "text"` line, the last of a
   key's its value; table headers and notes skipped. No run's values (--set, LONGSHOT_SET). Included once, after
   hos_options_file is declared. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../game/settings_abi.h"

/* line's key and text, cut in place; 0 for a line that is neither */
static int game_stub_split(char *line, char **key, char **text) {
    line[strcspn(line, "\r\n")] = 0;
    char *eq = strchr(line, '=');
    if (!eq || line[0] == '[' || line[0] == '#') return 0;
    char *end = eq;
    while (end > line && end[-1] == ' ') end--;
    *end = 0;
    char *t = eq + 1;
    while (*t == ' ') t++;
    size_t n = strlen(t);
    if (n >= 2 && t[0] == '"' && t[n - 1] == '"') t[n - 1] = 0, t++;
    *key = line;
    *text = t;
    return line[0] != 0;
}

static int game_stub_line(const char *key, char *out, size_t cap) {
    const char *path = hos_options_file();
    FILE *f = path && *path ? fopen(path, "r") : NULL;
    if (!f) return 0;
    char line[4096], *k, *t;
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        if (!game_stub_split(line, &k, &t) || strcmp(k, key)) continue;
        if (cap) snprintf(out, cap, "%s", t);
        found = 1;
    }
    fclose(f);
    return found;
}

int game_setting_line(const char *key, char *out, size_t cap) { return game_stub_line(key, out, cap); }
int game_setting_by_run(const char *key) { (void)key; return 0; }
/* The start's snapshot (game.h game_settings_at_start) as the game makes it from the file: the host's start-time fields a
   fixture sets, each from its line (a device's id from the line the game keeps it in, service.rs device_keys); NULL with
   no file, as a host with no game has */
const LsSettings *game_settings_at_start(void) {
    static LsSettings s;
    const char *path = hos_options_file();
    FILE *f = path && *path ? fopen(path, "r") : NULL;
    if (!f) return NULL;
    fclose(f);
    memset(&s, 0, sizeof s);
    static const struct { const char *key; int32_t *field; } ints[] = {
        {"audio_output", &s.audio_output}, {"output_device", &s.output_device}, {"microphone", &s.microphone},
        {"fullscreen", &s.fullscreen}, {"fullscreen_monitor", &s.fullscreen_monitor}, {"game_language", &s.game_language},
        {"handheld_profile", &s.handheld_profile}, {"button_prompts", &s.button_prompts},
    };
    static const struct { const char *key; char *field; } ids[] = {
        {"audio_output_device_id", s.output_device_id}, {"microphone_device", s.microphone_id},
        {"fullscreen_monitor_id", s.fullscreen_monitor_id},
    };
    char text[LS_SETTINGS_ID_BYTES];
    for (size_t i = 0; i < sizeof ints / sizeof ints[0]; i++)
        if (game_stub_line(ints[i].key, text, sizeof text)) *ints[i].field = atoi(text);
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++)
        if (game_stub_line(ids[i].key, text, sizeof text)) snprintf(ids[i].field, LS_SETTINGS_ID_BYTES, "%s", text);
    return &s;
}
#ifndef HOS_SETTING_START   /* (host/game_settings.h's, where the fixture has not included it) */
#define HOS_SETTING_START(field, otherwise) (game_settings_at_start() ? game_settings_at_start()->field : (otherwise))
#endif
