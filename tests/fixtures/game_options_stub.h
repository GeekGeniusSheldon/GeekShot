/* The game's lines for a host fixture (host/options_path.h: game_setting_line, game_setting_by_run, game_options_has,
   game_options_key, game_options_value), from the file hos_options_file() names, standing in for the game that reads
   settings.toml (game/crates/longshot-game/src/settings_file.rs): each `key=text` or `key = "text"` line, the last of a
   key's its value; table headers and notes skipped. No run's values (--set, LONGSHOT_SET). Included once, after
   hos_options_file is declared. */
#include <stdio.h>
#include <string.h>

static char game_stub_keys[256][64];
static int game_stub_count;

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
int game_options_has(const char *key) {
    char t[8];
    return game_stub_line(key, t, sizeof t);
}
void game_options_value(const char *key, char *out, size_t cap) {
    if (cap) out[0] = 0;
    (void)game_stub_line(key, out, cap);
}
const char *game_options_key(int i) {
    if (i == 0) {   /* (a new list) */
        game_stub_count = 0;
        const char *path = hos_options_file();
        FILE *f = path && *path ? fopen(path, "r") : NULL;
        char line[4096], *k, *t;
        while (f && fgets(line, sizeof line, f)) {
            if (!game_stub_split(line, &k, &t) || strlen(k) >= sizeof game_stub_keys[0]) continue;
            int seen = 0;
            for (int j = 0; j < game_stub_count; j++) seen |= !strcmp(game_stub_keys[j], k);
            if (!seen && game_stub_count < 256) memcpy(game_stub_keys[game_stub_count++], k, strlen(k) + 1);
        }
        if (f) fclose(f);
    }
    return i >= 0 && i < game_stub_count ? game_stub_keys[i] : NULL;
}
