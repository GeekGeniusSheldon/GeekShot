"""Game-free check of the Guide's startup file selection and its all-or-nothing fallback, a data folder whose path
leaves no room for the Guide's files among them: nothing is read at a path cut short, and the stock Guide stays."""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import compiler_command, parse_compiler
from srccut import block

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/prompts_parts.h"

typedef long LONG;
#define MAX_PATH 260
#define FONT_PATH "font2/scalable/external.nin_ounce_nvn2.bfotf.zs"
#define TEXTURES_PATH "ui/layout2archive/common.product.100.nin_ounce_nvn2.bntx.zs"
#define LAYOUTS_PATH "ui/layout2archive/common.product.100.nin_ounce_nvn2.blarc.zs"
#define TEXTURES_ROMFS TEXTURES_PATH
#define LAYOUTS_ROMFS LAYOUTS_PATH
#define SIZES_PATH "system/resource/resourcesizetable."

static volatile LONG romfs_state[3];
static char opened_table[MAX_PATH];
static int starts, reject, replaced, input_two, reads, placed, labelled, file_reads;
static const char *setup_dir = "data/";
static const char *en = "mals/usen.product.110.sarc.zs";
static const char *fr = "mals/eufr.product.110.sarc.zs";
static const char *locale_file = "SystemGuide.sarc.zs";
static const char *const faces[HOS_PROMPT_N] = { [HOS_PROMPT_PS5] = "ps5" };
static const void *lay_base, *tex_base, *startup_guide;
static int startup_guide_face, tex_n64_served, tex_n64_part;
enum { PART_TEXTURES };

typedef struct {
    const void *page;
    int face;
    int bindings[BINDS];
    Run *texture_runs;
    size_t texture_count;
    uint8_t *texture_data;
    int n64;
} GuideStart;

static LONG InterlockedCompareExchange(volatile LONG *at, LONG new_value, LONG expected) {
    LONG previous = *at;
    if (previous == expected) *at = new_value;
    return previous;
}

static void InterlockedExchange(volatile LONG *at, LONG new_value) { *at = new_value; }
static void Sleep(int ms) { (void)ms; assert(!"unexpected wait in serial fixture"); }
static int setup(char *dir, size_t cap, int *face) {
    snprintf(dir, cap, "%s", setup_dir);
    *face = HOS_PROMPT_PS5;
    return 1;
}
static int sizes(const char *k, const char *m, char *out, size_t cap) {
    (void)k; (void)m; (void)out; (void)cap; return 0;
}
static int own_sizes(const char *k, char *out, size_t cap) {
    (void)k; (void)out; (void)cap; return 0;
}
int hos_mods_replaces_any(const char *const *paths, size_t count) {
    assert(count == 4 && !strcmp(paths[0], en) && !strcmp(paths[1], FONT_PATH) &&
           !strcmp(paths[2], TEXTURES_PATH) && !strcmp(paths[3], LAYOUTS_PATH));
    return replaced;
}
static int prepare_prompt(int which, char *out) {
    assert(which >= 0 && which <= 2);
    snprintf(out, MAX_PATH, "stock%d", which);
    return 1;
}
static int made_dir(char *directory, size_t cap) { snprintf(directory, cap, "%s", ""); return 1; }
static uint8_t *read_all(const char *path, const char *magic, long *size) {
    (void)magic;
    size_t n = strlen(path);   /* (a path cut short at MAX_PATH loses its end: never one to read) */
    assert(n + 1 < MAX_PATH && n >= 4 && !strcmp(path + n - 4, ".bin") && "a path cut short is read");
    ++file_reads;
    *size = 1;
    return malloc(1);
}
static int game_base(const char *dir, const char *name, const char *rel, const void **base) {
    (void)dir; (void)name; (void)rel;
    *base = &reads;
    return 1;
}
const int *texture_bind(int face, const int *bind, int *own) {
    (void)own;
    assert(face == HOS_PROMPT_PS5);
    return bind;
}
void game_binds_read(GameBinds *out) {
    ++reads;
    memset(out->pad, -1, sizeof out->pad);
    out->pad[HOS_SW_B][1] = HOS_PAD_UP;
    out->pad[HOS_SW_X][0] = HOS_PAD_SOUTH;
    out->pad[HOS_SW_X][1] = HOS_PAD_DOWN;
}
static void check_guide_pads(const int *bind) {
    assert(reads == 1);
    assert(bind[HOS_SW_B] == HOS_PAD_UP && "B's Input 2 must supply the Guide placement and icon");
    assert(bind[HOS_SW_X] == HOS_PAD_SOUTH);
    assert(bind[HOS_SW_Y] == -1);
}
const void *game_prompts_guide_prepare(const void *layout, const void *textures, const uint8_t *metadata,
    size_t metadata_size, const uint8_t *geometry, size_t geometry_size, const int32_t *bind, const char *lock) {
    (void)layout; (void)textures; (void)metadata; (void)metadata_size; (void)geometry; (void)geometry_size; (void)lock;
    ++starts;
    if (input_two) check_guide_pads(bind);
    ++placed;
    return &placed;
}
int game_prompts_guide_texts(const char *key, const char *out, int face, const int *bind) {
    assert(!strcmp(key, en) && !strcmp(out, locale_file) && face == HOS_PROMPT_PS5);
    if (input_two) check_guide_pads(bind);
    ++labelled;
    return !reject;
}
void game_prompts_guide_free(const void *page) { assert(page == &placed); }
static int build_textures_for(char *out, size_t cap, GuideStart *guide) {
    assert(guide->bindings[HOS_SW_B] == -1 && guide->bindings[HOS_SW_X] == HOS_PAD_SOUTH);
    snprintf(out, cap, "texture");
    return 1;
}
static int build_layouts_for(char *out, size_t cap, const GuideStart *guide) {
    assert(guide->page == &placed);
    snprintf(out, cap, "layout");
    return 1;
}
static void live_textures_start(const void *base, const Run *runs, size_t count) {
    assert(base == &reads && !runs && !count);
}
static void part_served(int part, int face, const int *bind) { (void)part; (void)face; (void)bind; }
void hos_log(const char *format, ...) { (void)format; }
"""

CHECKS = r"""
static void open_as(const char *key, const char *mod, const char *expected) {
    char path[MAX_PATH] = "";
    assert(hos_prompts_romfs(key, mod, path, sizeof path) == (expected != NULL));
    if (expected) assert(!strcmp(path, expected));
}

int main(int count, char **values) {
    assert(count == 2);
    const char *scenario = values[1];
    /* (a data folder that fits a path alone, with no room for prompts/ps5/guide.bin after it) */
    static char long_dir[MAX_PATH];
    if (!strcmp(scenario, "long folder")) {
        memset(long_dir, 'd', MAX_PATH - 20);
        long_dir[MAX_PATH - 21] = '/';
        setup_dir = long_dir;
        assert(strlen(setup_dir) + strlen("prompts/guides.bin") < MAX_PATH &&
               strlen(setup_dir) + strlen("prompts/ps5/guide.bin") >= MAX_PATH);
    }
    input_two = !strcmp(scenario, "Input 2 only");
    if (!strcmp(scenario, "admit") || input_two) {
        open_as(en, NULL, locale_file);
        open_as(TEXTURES_PATH, NULL, "texture");
        open_as(LAYOUTS_PATH, NULL, "layout");
        open_as(FONT_PATH, NULL, "stock0");
        char pinned[MAX_PATH];
        assert(hos_prompts_startup_file(LAYOUTS_PATH, pinned, sizeof pinned) && !strcmp(pinned, "layout"));
        assert(hos_prompts_startup_file(FONT_PATH, pinned, sizeof pinned) && !strcmp(pinned, "stock0"));
        open_as(FONT_PATH, "new-font.bfotf.zs", "stock0");
        open_as(LAYOUTS_PATH, "new-layout.blarc", "layout");
        open_as(en, "new-locale.sarc.zs", locale_file);
        open_as(fr, NULL, NULL);
        open_as(en, NULL, locale_file);
        assert(starts == 1 && reads == 1 && placed == 1 && labelled == 1);
        assert(startup_guide_face == HOS_PROMPT_PS5 && tex_n64_served == 0);
    } else {
        if (!strcmp(scenario, "early archive")) open_as(LAYOUTS_PATH, NULL, "stock2");
        if (!strcmp(scenario, "early font override")) open_as(FONT_PATH, "custom.bfotf.zs", NULL);
        reject = !strcmp(scenario, "staging fails");
        replaced = !strcmp(scenario, "overridden resources");
        const char *mod_locale = !strcmp(scenario, "custom locale") ? "custom.sarc.zs" : NULL;
        open_as(en, mod_locale, NULL);
        open_as(TEXTURES_PATH, NULL, "stock1");
        open_as(LAYOUTS_PATH, NULL, "stock2");
        assert(starts == reject);
        if (setup_dir == long_dir) assert(file_reads == 0 && labelled == 0);
    }
    return 0;
}
"""

def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc")
    args = parser.parse_args()
    cc = parse_compiler(args.cc) if args.cc else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    source = (ROOT / "host" / "prompts.c").read_text(encoding="utf-8")
    startup = block(source, "static int startup_guide_files(")
    start = source.index("static char prompt_paths")
    end = source.index("\n}", source.index("int hos_prompts_romfs(", start)) + 2
    selector = source[start:end]
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        unit = folder / "guide_admission.c"
        tool = folder / ("guide_admission.exe" if sys.platform == "win32" else "guide_admission")
        unit.write_text(FIXTURE + startup + "\n" + selector + CHECKS, encoding="utf-8")
        subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(unit),
                             str(ROOT / "host" / "prompts_binds.c"), "-o", str(tool)], check=True)
        for case in ("admit", "Input 2 only", "early archive", "early font override", "staging fails",
                     "overridden resources", "custom locale", "filesystem overlay", "long folder"):
            env = os.environ.copy()
            env.pop("HOS_FS_OVERLAY", None)
            if case == "filesystem overlay":
                env["HOS_FS_OVERLAY"] = "disposable-test-overlay"
            subprocess.run([str(tool), case], env=env, check=True)
            print(f"Guide startup: {case} passed")


if __name__ == "__main__":
    main()
