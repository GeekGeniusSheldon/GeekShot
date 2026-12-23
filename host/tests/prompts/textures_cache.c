/* An update keeps the player's cache/prompts/: host/prompts.c's build_textures_for (cut) with host/prompts_cache.c's own
   writer, over a staff file and its key as a build before the default buttons left them, for the same Xbox prompts, controls
   and textures.bin (a note and a letter on a paddle: neither had a picture chosen). The start writes the file again, with
   the default buttons' pictures; the next start keeps it. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "c_check.h"
#include "host/prompts_parts.h"
#ifndef _WIN32
#include <unistd.h>
DWORD GetFileAttributesA(LPCSTR p) { return access(p, F_OK) ? INVALID_FILE_ATTRIBUTES : 0; }
BOOL DeleteFileA(LPCSTR p) { return unlink(p) == 0; }
BOOL MoveFileExA(LPCSTR a, LPCSTR b, DWORD flags) { (void)flags; return rename(a, b) == 0; }
#endif
#define TEXTURES_ROMFS "Common.bntx.zs"
enum { PART_TEXTURES };
static const char *const faces[] = {"switch", "xbox", "ps5", "ps4", "steamdeck", "keyboard"};
const unsigned char hos_prompt_switch_pad[HOS_SW_N] = {
    [HOS_SW_A] = HOS_PAD_EAST, [HOS_SW_B] = HOS_PAD_SOUTH, [HOS_SW_X] = HOS_PAD_NORTH, [HOS_SW_Y] = HOS_PAD_WEST,
    [HOS_SW_L] = HOS_PAD_LSHOULDER, [HOS_SW_R] = HOS_PAD_RSHOULDER};
static int keyboard_textures = 1;
static const void *tex_base;
static const char *folder;
static int binds[BINDS], patched;
/* (the L note's picture on LB, X's letter on Y, the controller, X's line to Y on it: each one byte of the game's file) */
static const uint8_t bin[] = {'H', 'P', 'T', 'X', 4, 0, 0, 0,
                              HOS_SW_L, HOS_PAD_LSHOULDER, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 'L',
                              HOS_SW_X, HOS_PAD_NORTH, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 'Y',
                              0xff, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 'c',
                              HOS_SW_X, HOS_PAD_NORTH, 0, 0, 1, 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, '-'};
/* (pre-#4358 textures.bin: carries a legacy TEX_N64_NOTE (flags == 2, sw == 0xff) arrow run over offset 0) */
static const uint8_t legacy_bin[] = {'H', 'P', 'T', 'X', 5, 0, 0, 0,
                                     HOS_SW_L, HOS_PAD_LSHOULDER, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 'L',
                                     0xff, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, '^',
                                     HOS_SW_X, HOS_PAD_NORTH, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 'Y',
                                     0xff, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 'c',
                                     HOS_SW_X, HOS_PAD_NORTH, 0, 0, 1, 0, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, '-'};
static int use_legacy;

void hos_log(const char *f, ...) { (void)f; }
void hos_prompts_current_binds(int face, int *bind) { (void)face, memcpy(bind, binds, sizeof binds); }
static int setup(char *dir, size_t cap, int *face) {
    *face = HOS_PROMPT_XBOX;
    return snprintf(dir, cap, "game/") > 0;
}
static int made_dir(char *out, size_t cap) { return snprintf(out, cap, "%s/", folder) > 0; }
static int game_base(const char *dir, const char *name, const char *rel, const void **b) {
    (void)dir, (void)name, (void)rel;
    *b = bin;
    return 1;
}
static uint8_t *read_all(const char *path, const char *magic, long *n) {
    const uint8_t *src = use_legacy ? legacy_bin : bin;
    const size_t sz = use_legacy ? sizeof legacy_bin : sizeof bin;
    if (!strstr(path, "xbox/textures.bin") || memcmp(src, magic, 4)) return NULL;
    uint8_t *b = malloc(sz);
    if (b) memcpy(b, src, sz), *n = (long)sz;
    return b;
}
static void live_textures_start(const void *base, const Run *runs, size_t nruns) { (void)base, (void)runs, (void)nruns; }
static void part_served(int p, int face, const int *bind) { (void)p, (void)face, (void)bind; }
static void exclude_guide(const void *guide, int layout, Run *runs, size_t *n) { (void)guide, (void)layout, (void)runs, (void)n; }
static int append_guide(const void *guide, int layout, Run **runs, size_t *n, uint64_t *hash) {
    (void)guide, (void)layout, (void)runs, (void)n, (void)hash;
    return 1;
}
/* the game's file, "....", with the runs over it */
int game_prompts_patch(const char *rel, const void *base, const GamePromptsRun *runs, size_t n, const char *out) {
    char file[] = "....";
    CHECK(!strcmp(rel, TEXTURES_ROMFS) && base == bin);
    for (size_t r = 0; r < n; r++) memcpy(file + runs[r].off, runs[r].data, runs[r].len);
    FILE *f = fopen(out, "wb");
    patched++;
    return f && fputs(file, f) >= 0 && !fclose(f);
}
#include "cut/prompts_textures_file.inc"

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    CHECK(f && fputs(text, f) >= 0 && !fclose(f));
}
static int holds(const char *path, const char *text) {
    char got[64] = "";
    FILE *f = fopen(path, "rb");
    const size_t n = f ? fread(got, 1, sizeof got - 1, f) : 0;
    if (f) fclose(f);
    return n == strlen(text) && !strcmp(got, text);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    folder = argv[1];
    char file[MAX_PATH], key[MAX_PATH], out[MAX_PATH], was[32];
    snprintf(file, sizeof file, "%s/Common.bntx.zs", folder);
    snprintf(key, sizeof key, "%s/Common.key", folder);
    for (int b = 0; b < HOS_SW_N; b++) binds[b] = hos_prompt_switch_pad[b];
    for (int r = 0; r < 5; r++) binds[NOTE_ROW_PAD + r] = -1;
    binds[HOS_SW_X] = HOS_PAD_RPADDLE1, binds[NOTE_ROW_PAD] = HOS_PAD_RPADDLE1 + 1;   /* (X, and the L note's row) */
    /* (the key before: the face, the buttons' and the rows' inputs, the face's textures.bin) */
    const int face = HOS_PROMPT_XBOX;
    uint64_t h = fnv(0xcbf29ce484222325ull, &face, sizeof face);
    h = fnv(h, binds, BUTTON_BINDS * sizeof *binds);
    h = fnv(h, binds + NOTE_ROW_PAD, (BINDS - NOTE_ROW_PAD) * sizeof *binds);
    h = fnv(h, bin, sizeof bin);
    snprintf(was, sizeof was, "%016llx", (unsigned long long)h);
    put(file, "..c."), put(key, was);
    CHECK(build_textures_for(out, sizeof out, NULL) && !strcmp(out, file));
    CHECK(patched == 1 && holds(file, "LYc.") && !holds(key, was));   /* (LB, Y; no line for X on the picture) */
    CHECK(build_textures_for(out, sizeof out, NULL) && patched == 1 && holds(file, "LYc."));   /* (kept) */
    /* (a file of the build that had the notes' default buttons alone: its key takes in the notes, X's letter the game's) */
    int notes[HOS_SW_N];
    for (int b = 0; b < HOS_SW_N; b++) notes[b] = hos_prompt_switch_pad[b];
    char notes_alone[32];
    snprintf(notes_alone, sizeof notes_alone, "%016llx", (unsigned long long)fnv(h, notes, sizeof notes));
    put(file, "L.c."), put(key, notes_alone);
    CHECK(build_textures_for(out, sizeof out, NULL) && patched == 2 && holds(file, "LYc."));
    /* (the System Guide's file of the start, by the same rule) */
    snprintf(file, sizeof file, "%s/Common.guide.bntx.zs", folder);
    snprintf(key, sizeof key, "%s/Common.guide.key", folder);
    put(file, "..c."), put(key, was);
    GuideStart guide = {0};
    guide.face = face;
    memcpy(guide.bindings, binds, sizeof binds);
    CHECK(build_textures_for(out, sizeof out, &guide) && !strcmp(out, file) && patched == 3 && holds(file, "LYc."));
    free(guide.texture_runs);
    free(guide.texture_data);
    /* (current post-#4358 textures.bin previously cached by #4415 keeps its exact key and is reused without re-patching) */
    snprintf(file, sizeof file, "%s/Common.bntx.zs", folder);
    snprintf(key, sizeof key, "%s/Common.key", folder);
    int mnotes[HOS_SW_N], mletters[HOS_SW_N];
    for (int b = 0; b < HOS_SW_N; b++) mnotes[b] = mletters[b] = hos_prompt_switch_pad[b];
    mletters[HOS_SW_X] = 3;   /* (X on paddle -> Xbox/PC default Y=3? wait: default_pad with Switch defaults -> north=3) */
    uint64_t mh = fnv(fnv(h, mnotes, sizeof mnotes), mletters, sizeof mletters);
    char modern_key[32];
    snprintf(modern_key, sizeof modern_key, "%016llx", (unsigned long long)mh);
    put(file, "KEEP"), put(key, modern_key);
    CHECK(build_textures_for(out, sizeof out, NULL) && patched == 3 && holds(file, "KEEP") && holds(key, modern_key));
    /* (pre-#4358 textures.bin previously cached by #4415 with the arrow run baked in: its key is invalidated and rewritten cleanly) */
    use_legacy = 1;
    snprintf(file, sizeof file, "%s/Common.bntx.zs", folder);
    snprintf(key, sizeof key, "%s/Common.key", folder);
    for (int b = 0; b < HOS_SW_N; b++) binds[b] = hos_prompt_switch_pad[b];
    for (int r = 0; r < 5; r++) binds[NOTE_ROW_PAD + r] = -1;
    uint64_t lh = fnv(0xcbf29ce484222325ull, &face, sizeof face);
    lh = fnv(lh, binds, BUTTON_BINDS * sizeof *binds);
    lh = fnv(lh, binds + NOTE_ROW_PAD, (BINDS - NOTE_ROW_PAD) * sizeof *binds);
    lh = fnv(lh, legacy_bin, sizeof legacy_bin);
    lh = fnv(fnv(lh, binds, HOS_SW_N * sizeof *binds), binds, HOS_SW_N * sizeof *binds);
    char poisoned[32];
    snprintf(poisoned, sizeof poisoned, "%016llx", (unsigned long long)lh);
    put(file, "^Yc-"), put(key, poisoned);
    CHECK(build_textures_for(out, sizeof out, NULL) && patched == 4 && holds(file, "LYc-") && !holds(key, poisoned));
    CHECK(build_textures_for(out, sizeof out, NULL) && patched == 4 && holds(file, "LYc-"));   /* (kept) */
    use_legacy = 0;
    return LS_DONE();
}
