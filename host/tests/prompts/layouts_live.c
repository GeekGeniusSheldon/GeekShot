/* host/prompts.c hos_prompts_live: with the layouts found and the textures and font a mod's, a new face or binding still
   rewrites the layouts; the start-up Guide holds every part back. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define MAX_PATH 260
typedef long LONG;
enum { PART_TEXTURES, PART_LAYOUTS, PART_FONT, PARTS, BINDS = 4, BUTTON_BINDS = 4 };
enum { HOS_PROMPTS_LIVE_TEXTURES = 1, HOS_PROMPTS_LIVE_LAYOUTS = 2, HOS_PROMPTS_LIVE_TEXTS = 4, HOS_PROMPTS_LIVE_ALL = 7 };
static struct { uint32_t found; } tex;
static uint64_t layout_at;
static uint64_t game_prompts_layouts_at(void) { return layout_at; }
static uint64_t game_prompts_font_at(void) { return 0; }
static int game_prompts_textures_found(uint32_t *found) { if (found) *found = 0; return 0; }
static void game_prompts_now(int face, const int *bind) { (void)face; (void)bind; }
static uint64_t lay_n;
static volatile LONG romfs_state[3] = {3, 3, 2};
static const void *startup_guide;
static int live_face_now, live_bind_now[BINDS], part_face[PARTS], part_bind[PARTS][BINDS];
static int served_face[PARTS], served_bind[PARTS][BINDS];
static int chosen_face = 1, written_face = -1, chosen_binding, written_binding = -1;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG expected) { LONG old = *p; if (old == expected) *p = v; return old; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG old = *p; *p = v; return old; }
static int64_t hos_now_ns(void) { static int64_t now; return now += 200000000; }
static void find_layouts(void) {}
static void hos_prompts_current_binds(int *bind) {
    memset(bind, 0, BINDS * sizeof *bind); bind[0] = chosen_binding;
}
static int live_face(void) { return chosen_face; }
static int setup(char *dir, size_t n, int *start) { (void)dir; (void)n; (void)start; return 1; }
static void texture_bin(const char *dir, int face) { (void)dir; (void)face; }
static void live_textures(const char *dir, int face, const int *bind, int n64) { (void)dir; (void)face; (void)bind; (void)n64; }
static int tex_n64_part, tex_n64_served, font_n64_live, lay_n64_part;   /* (the Ocarina controls row the textures and the layouts show: Switch 2 here) */
static int ocarina_n64(void) { return 0; }
static void live_layouts(const char *dir, int face, const int *bind) {
    (void)dir; written_face = face; written_binding = bind[0];
}
static int live_font(const char *dir, int face, const int *bind) { (void)dir; (void)face; (void)bind; return 1; }
#include "cut/prompts_live.inc"
int main(void) {
    layout_at = 0x10000; /* found, search closed; textures and font supplied by a mod */
    if (hos_prompts_live_parts() != HOS_PROMPTS_LIVE_ALL) return 1;
    hos_prompts_live();
    if (written_face != 1 || part_face[PART_LAYOUTS] != 1) return 1;
    chosen_face = 2;
    hos_prompts_live();
    if (written_face != 2 || part_face[PART_LAYOUTS] != 2) return 1;
    startup_guide = &layout_at;
    if (hos_prompts_live_parts() != 0) return 1;
    chosen_binding = 3;
    hos_prompts_live();
    if (written_face != 2 || written_binding != 3) return 1;
    puts("ok");
    return 0;
}
