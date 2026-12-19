/* host/prompts.c hos_prompts_live, the Ocarina controls row changed in play, the face and the controls as served:
   - N64 / GameCube writes the font where the game keeps it, once, so the game side rewrites the ocarina's note line (game-core
     prompts.rs note_box) and follows the row both ways; on Switch 2 the font stays as served. A write that failed is tried
     again at the row's next turn to N64 / GameCube, not at every pass;
   - the layouts are written again for the hint's spacing (hint_shift) once the texts show N64 / GameCube's icons, and at
     each change of the row after: never spaced for icons the texts don't show (a failed write of another face's font
     leaves the texts on the font written before). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define MAX_PATH 260
typedef long LONG;
enum { PART_TEXTURES, PART_LAYOUTS, PART_FONT, PARTS, BINDS = 4, BUTTON_BINDS = 4 };
enum { HOS_PROMPTS_LIVE_TEXTURES = 1, HOS_PROMPTS_LIVE_LAYOUTS = 2, HOS_PROMPTS_LIVE_TEXTS = 4, HOS_PROMPTS_LIVE_ALL = 7 };
static struct { uint32_t found; } tex;
static uint64_t game_prompts_layouts_at(void) { return 0x10000; }   /* (the layouts found where the game keeps them) */
static uint64_t game_prompts_font_at(void) { return 0x20000; }      /* (and the font) */
static int game_prompts_textures_found(uint32_t *found) { if (found) *found = 0; return 0; }
static uint64_t lay_n;
static volatile LONG romfs_state[3] = {2, 3, 2};   /* (the font and the layouts served; the textures a mod's) */
static const void *startup_guide;
static int live_face_now = 1, live_bind_now[BINDS], part_face[PARTS] = {1, 1, 1}, part_bind[PARTS][BINDS];
static int served_face[PARTS], served_bind[PARTS][BINDS];
static int row, fonts_written, layouts_written, font_fails, face_now = 1, spaced_n64;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG expected) { LONG old = *p; if (old == expected) *p = v; return old; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG old = *p; *p = v; return old; }
static int64_t hos_now_ns(void) { static int64_t now; return now += 200000000; }
static void find_layouts(void) {}
static void hos_prompts_current_binds(int *bind) { memset(bind, 0, BINDS * sizeof *bind); }
static int live_face(void) { return face_now; }   /* (the face as served, 1, unless changed) */
static int setup(char *dir, size_t n, int *start) { (void)dir; (void)n; (void)start; return 1; }
static void texture_bin(const char *dir, int face) { (void)dir; (void)face; }
static void live_textures(const char *dir, int face, const int *bind, int n64) { (void)dir; (void)face; (void)bind; (void)n64; }
static int tex_n64_part, tex_n64_served, font_n64_live, lay_n64_part;   /* (as served: Switch 2) */
static int ocarina_n64(void) { return row == 1; }
static int hint_n64(void);
static void live_layouts(const char *dir, int face, const int *bind) {
    (void)dir, (void)face, (void)bind;
    layouts_written++;
    spaced_n64 = hint_n64();   /* (as layout_runs spaces the hint) */
}
static int live_font(const char *dir, int face, const int *bind) {
    (void)dir, (void)face, (void)bind;
    fonts_written++;
    return !font_fails;
}
#include "cut/prompts_live.inc"
static int fail(const char *what, int got) {
    printf("%s (%d)\n", what, got);
    return 1;
}
int main(void) {
    hos_prompts_live();
    if (fonts_written || layouts_written) return fail("Switch 2, nothing changed: the font and the layouts as served", fonts_written);
    /* (the font can't be written: the hint stays spaced for the buttons the texts show, the write not tried at each pass) */
    font_fails = 1, row = 1;
    hos_prompts_live();
    hos_prompts_live();
    if (fonts_written != 1) return fail("N64 / GameCube, the font not written: tried once", fonts_written);
    if (layouts_written) return fail("N64 / GameCube, the font not written: the hint as served", layouts_written);
    /* (the row back on Switch 2, then on N64 / GameCube again: tried again and written; then the hint spaced for it) */
    font_fails = 0, row = 0;
    hos_prompts_live();
    row = 1;
    hos_prompts_live();
    if (fonts_written != 2) return fail("the row on N64 / GameCube again: the font tried again", fonts_written);
    if (layouts_written != 1) return fail("the font written live: the layouts spaced for its icons, in that pass", layouts_written);
    hos_prompts_live();
    if (layouts_written != 1) return fail("the row unchanged: nothing written", layouts_written);
    row = 0;
    hos_prompts_live();
    if (layouts_written != 2) return fail("back to Switch 2: the layouts written again", layouts_written);
    row = 1;
    hos_prompts_live();
    if (layouts_written != 3) return fail("N64 / GameCube again: the layouts written again", layouts_written);
    if (fonts_written != 2) return fail("the font written once: the game side follows the row", fonts_written);
    if (!spaced_n64) return fail("N64 / GameCube: the hint spaced for the stick", spaced_n64);
    /* (another face whose font can't be written: the texts keep the font written before, the stick, and so the hint) */
    font_fails = 1, face_now = 2;
    hos_prompts_live();
    if (fonts_written != 3 || layouts_written != 4) return fail("another face: the font and the layouts written", fonts_written);
    if (!spaced_n64) return fail("another face's font not written: the hint still spaced for the stick", spaced_n64);
    puts("ok");
    return 0;
}
