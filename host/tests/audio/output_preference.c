/* The start's Output device comes from the settings file the builder said (TEST_SAID stands in for its hello), never
   from a second reader beside the game: not HOS_OPTIONS_FILE, not LONGSHOT_PROFILE alone; none said, none read. Each
   case a fresh process (the choice is made once); the files are never changed. */
#include "ls_paths.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "options_path.h"
#include "audio_output_devices.h"
#include "game_options_stub.h"
void hos_log(const char *fmt, ...) { (void)fmt; }
int game_builder_said(const char *key, char *out, size_t cap) {
    const char *v = !strcmp(key, "settings") ? getenv("TEST_SAID") : NULL;
    if (!v || !*v || strlen(v) >= cap) return -1;
    snprintf(out, cap, "%s", v);
    return (int)strlen(out);
}

static char dir[512], exe[1024];
static int failed;
static void put(const char *rel, const char *text) {
    char p[700];
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    FILE *f = fopen(p, "wb");
    if (f) fputs(text, f), fclose(f);
}
static char *at(const char *rel) {
    static char b[4][700];
    static int k;
    snprintf(b[k & 3], 700, "%s/%s", dir, rel);
    return b[k++ & 3];
}
/* one case: TEST_SAID, one other variable (name=value or NULL), and the id the child must read */
static void run(const char *said, const char *var, const char *value, const char *want) {
    unsetenv("HOS_OPTIONS_FILE"), unsetenv("LONGSHOT_PROFILE"), unsetenv("TEST_NO_PATH");
    if (said) setenv("TEST_SAID", said, 1); else unsetenv("TEST_SAID");
    if (var) setenv(var, value, 1);
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "\"%s\" child \"%s\"", exe, want);
    if (system(cmd) != 0) printf("FAIL: said %s, %s=%s: not \"%s\"\n", said ? said : "none", var ? var : "-", value ? value : "", want), failed = 1;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "child")) {
        if (!getenv("TEST_NO_PATH")) hos_options_choose();
        char id[HOS_OUTPUT_ID_CAP] = "not initialized";
        unsigned generation = 0;
        hos_audio_output_preference(id, sizeof id, &generation);
        return generation == 0 || strcmp(id, argv[2]);
    }
    snprintf(dir, sizeof dir, "%s/tmp/output_preference", LS_BUILD);
    snprintf(exe, sizeof exe, "%s/game/fixture", dir);   /* (in a game folder with its own settings: a reader beside it would find them) */
    char cmd[3000];
    snprintf(cmd, sizeof cmd, "rm -rf \"%s\" && mkdir -p \"%s/game/settings\" \"%s/profile/settings\" \"%s/other\" && cp \"%s\" \"%s\"",
             dir, dir, dir, dir, argv[0], exe);
    if (system(cmd)) return 2;
    static const char *files[][2] = {
        {"game/settings/settings.toml", "[\"system/audio\"]\naudio_output_device_id = \"from-game\"\n"},
        {"profile/settings/settings.toml", "[\"system/audio\"]\naudio_output_device_id = \"from-profile\"\n"},
        {"other/settings.toml", "[\"system/audio\"]\naudio_output_device_id = \"from-user\"\n"},
        {"override.ini", "audio_output_device_id=from-override\n"}};
    for (int i = 0; i < 4; i++) put(files[i][0], files[i][1]);
    const char *said = at("profile/settings/settings.toml");
    run(said, NULL, NULL, "from-profile");
    run(said, "HOS_OPTIONS_FILE", at("override.ini"), "from-profile");   /* (a gone switch) */
    run(said, "LONGSHOT_PROFILE", at("other"), "from-profile");        /* (the builder's word, not the profile's) */
    run(NULL, "LONGSHOT_PROFILE", at("profile"), "");                 /* (none said: no file worked out) */
    run(at("missing-profile/settings/settings.toml"), NULL, NULL, "");
    run(said, "TEST_NO_PATH", "1", "");
    run(at("game/settings/settings.toml"), NULL, NULL, "from-game");
    for (int i = 0; i < 4; i++) {   /* (the lookup changes no file) */
        char got[256] = {0};
        FILE *f = fopen(at(files[i][0]), "rb");
        if (f) fread(got, 1, sizeof got - 1, f), fclose(f);
        if (strcmp(got, files[i][1])) printf("FAIL: %s changed\n", files[i][0]), failed = 1;
    }
    struct stat st;
    if (stat(at("missing-profile"), &st) == 0) puts("FAIL: the missing profile's folder was made"), failed = 1;
    return failed;
}
