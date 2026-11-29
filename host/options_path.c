/* The player's settings, longshot_options.ini's lines (options_path.h). Where they are:
   - the profile's settings.ini (LONGSHOT_PROFILE, which longshot-builder's play sets: host/longshot_profile.h), the file
     every build the profile plays reads, so an update, a new build or another channel keeps the Insert menu's choices,
     the game's language (game_language=, which the launcher's Game language writes too: host/nn_applet.c) and the controls. The profile is the one place: no switch and no command line names another file (a developer's or a
     test's run plays a throwaway profile of its own, scripts/longshot_bridge.py);
   - without a profile (a developer's game folder, a test), beside the game, as before.
   Chosen with no side effect, before anything reads it. The build's own choice stays in the game folder's file: compile_shaders=,
   which longshot-builder writes there (gpu/vk/vk_draw.cpp compile_all). A game folder's file from before is copied once into the
   profile when that has none (hos_options_carry; a file with only the launcher's game_language= is none, its line kept), whole
   or not at all (host/hos_atomic_file.h): a kill in the copy leaves no
   file there, and the next start copies again. A language.txt that a build from before left in the game folder (no build
   writes one now, and the game writes none) is moved into the settings once (hos_language_move). */
#include "hos_paths.h"   /* (first: windows.h, host/posix's on Linux) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "options_path.h"
#include "hos_atomic_file.h"
#include "longshot_profile.h"   /* (LONGSHOT_PROFILE: the profile's settings.ini) */

#ifdef _WIN32
#define SEP '\\'
#define SEP_S "\\"
#else
#define SEP '/'
#define SEP_S "/"
#endif

void hos_log(const char *fmt, ...);   /* (hos.h; declared here so a test builds this file alone) */

static const char options_name[] = "longshot_options.ini";
static char file[HOS_PATH_CAP];
static int chosen;

static int is_sep(char c) { return c == '/' || c == '\\'; }
static int absolute(const char *p) {
#ifdef _WIN32
    return is_sep(p[0]) || (p[0] && p[1] == ':');
#else
    return p[0] == '/';
#endif
}
/* the game folder, with its separator: 0 when not known */
static size_t game_folder(char *out, size_t cap) {
    DWORD n = hos_game_path_a(out, (DWORD)cap);
    if (!n || n >= cap) return 0;
    while (n && !is_sep(out[n - 1])) n--;
    out[n] = 0;
    return n;
}
/* folder/name (name NULL: folder itself) into file, made whole against base (with its separator; "" the working folder); file
   "" when too long */
static void put(const char *base, const char *folder, const char *name) {
    char whole[HOS_PATH_CAP];
    file[0] = 0;
    if (!absolute(folder)) {
        char cwd[HOS_PATH_CAP];
        if (!base[0]) {
            const DWORD n = GetCurrentDirectoryA(HOS_PATH_CAP, cwd);
            if (!n || n >= HOS_PATH_CAP - 1) return;
            if (!is_sep(cwd[n - 1])) cwd[n] = SEP, cwd[n + 1] = 0;
            base = cwd;
        }
        if (snprintf(whole, sizeof whole, "%s%s", base, folder) >= (int)sizeof whole) return;
        folder = whole;
    }
    const size_t n = strlen(folder);
    if (snprintf(file, sizeof file, "%s%s%s", folder, !name || (n && is_sep(folder[n - 1])) ? "" : SEP_S, name ? name : "") >=
        (int)sizeof file)
        file[0] = 0;
}

void hos_options_choose(void) {
    if (chosen) return;
    chosen = 1;
    file[0] = 0;
    char settings[HOS_PATH_CAP], game[HOS_PATH_CAP];
    if (longshot_profile_settings(getenv(LONGSHOT_PROFILE), SEP, settings, sizeof settings)) {
        put("", settings, NULL);   /* (absolute: the builder gives it so) */
        return;
    }
    if (game_folder(game, sizeof game)) put(game, hos_organized_build() ? "config/settings.ini" : options_name, NULL);   /* (beside the game, as before) */
}

const char *hos_options_file(void) { return file; }

/* Whether the file at path has a setting of the player's: a key=value line other than compile_shaders= (longshot-builder writes
   that one into a new folder before the game has started) and game_language= (the launcher's Game language writes that one into
   the profile, maybe before the game has ever started with it): 1 it has, 0 it has none, -1 it could not be read (not opened,
   or a read failed before one was found), which is never taken for a file with none */
static int has_settings(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[256];
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        const char *eq = strchr(line, '=');
        found = eq && eq != line && strncmp(line, "compile_shaders=", 16) && strncmp(line, "game_language=", 14);
    }
    const int failed = !found && ferror(f);
    fclose(f);
    return failed ? -1 : found;
}

/* The file at path's last game_language= line, its line end cut, into out ("" when it has none): whether it was read whole */
static int language_line(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "game_language=", 14)) snprintf(out, cap, "%.*s", (int)strcspn(line, "\r\n"), line);
    const int ok = !ferror(f);
    fclose(f);
    return ok;
}

/* from's settings into to with the line added after them, whole or not at all: whether they are there. A read that fails
   part way writes nothing (to is left as it was, and the next start copies again), never a cut copy */
static int copy_adding(const char *from, const char *to, const char *line) {
    FILE *f = fopen(from, "rb");
    if (!f) return 0;
    size_t cap = 1 << 16, n = 0;
    char *text = (char *)malloc(cap);
    for (size_t got; text && (got = fread(text + n, 1, cap - n, f)) > 0;) {
        n += got;
        if (n == cap) {
            char *more = (char *)realloc(text, cap * 2);
            if (!more) free(text), text = NULL;
            else text = more, cap *= 2;
        }
    }
    const int failed = ferror(f);
    fclose(f);
    if (failed) {
        free(text);
        return 0;
    }
    const size_t k = strlen(line);
    char *whole = text ? (char *)realloc(text, n + k + 2) : NULL;
    if (!whole) {
        free(text);
        return 0;
    }
    if (n && whole[n - 1] != '\n') whole[n++] = '\n';
    memcpy(whole + n, line, k), n += k, whole[n++] = '\n';
    const int ok = hos_atomic_write(to, whole, n);
    free(whole);
    return ok;
}

void hos_options_carry(void) {
    static int done;
    if (done) return;
    done = 1;
    /* (where it is, for a report: longshot-builder share reads it from this line) */
    hos_log("options: the settings file is %s", file[0] ? file : "none (every setting at its default, nothing saved)");
    if (!file[0]) return;
    /* (a profile's file with only the launcher's game_language= is not the player's settings yet: the copy comes, and the line
       is kept in it) */
    const int there = GetFileAttributesA(file) != INVALID_FILE_ATTRIBUTES;
    if (there) {
        const int has = has_settings(file);
        if (has < 0) hos_log("options: %s could not be read: left as it is, the game folder's settings not put over it", file);
        if (has) return;
    }
    char from[HOS_PATH_CAP];
    const size_t g = game_folder(from, sizeof from);
    if (!g || snprintf(from + g, sizeof from - g, "%s", hos_organized_build() ? "config/settings.ini" : options_name) >= (int)(sizeof from - g)) return;
#ifdef _WIN32
    if (!_stricmp(from, file)) return;   /* (beside the game: the file is already where it is read) */
#else
    if (!strcmp(from, file)) return;
#endif
    if (has_settings(from) <= 0) return;
    char chosen[256] = "";
    if (there && !language_line(file, chosen, sizeof chosen)) {
        hos_log("options: %s could not be read: left as it is, the game folder's settings not put over it", file);
        return;
    }
    char folder[HOS_PATH_CAP];
    snprintf(folder, sizeof folder, "%s", file);
    char *slash = folder + strlen(folder);
    while (slash > folder && !is_sep(slash[-1])) slash--;
    if (slash > folder) slash[-1] = 0, CreateDirectoryA(folder, NULL);   /* (the builder made the profile: in case) */
    if (chosen[0] ? copy_adding(from, file, chosen) : hos_atomic_copy_file(from, file)) {
        hos_log("options: the settings in %s were copied to %s, where every build the profile plays reads them now (the game "
                "folder's copy is no longer read, but for compile_shaders=)", from, file);
        return;
    }
    /* (a profile that cannot be written: this run reads and saves the game folder's, as before, and the next one tries again) */
    hos_log("options: %s could not be copied to %s (error %lu): this run keeps the game folder's", from, file,
            (unsigned long)GetLastError());
    snprintf(file, sizeof file, "%s", from);
}

/* The language code a language.txt holds (a build's from before, or one its game's menu wrote): its first line that is not blank
   or a comment, a BOM allowed, cut at the first blank, into out; "" when it has none */
static void leftover_code(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char text[4096];
    const size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    for (char *line = text; *line && !out[0];) {
        char *end = line + strcspn(line, "\r\n");
        const char next = *end;
        *end = 0;
        char *p = line;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#') snprintf(out, cap, "%.*s", (int)strcspn(p, " \t"), p);
        line = next ? end + 1 : end;
    }
}

void hos_language_move(void) {
    static int done;
    if (done) return;
    done = 1;
    char txt[HOS_PATH_CAP];
    const size_t g = game_folder(txt, sizeof txt);
    if (!g || snprintf(txt + g, sizeof txt - g, "%s", hos_organized_build() ? "config/language.txt" : "language.txt") >= (int)(sizeof txt - g))
        return;
    if (GetFileAttributesA(txt) == INVALID_FILE_ATTRIBUTES) return;
    /* (no settings file this run: the leftover stays, and host/nn_applet.c reads it as before) */
    if (!file[0]) return;
    char chosen[256] = "";
    const int there = GetFileAttributesA(file) != INVALID_FILE_ATTRIBUTES;
    if (there && !language_line(file, chosen, sizeof chosen)) {
        hos_log("options: %s could not be read: %s left where it is", file, txt);
        return;
    }
    if (!chosen[0]) {
        char code[32];
        leftover_code(txt, code, sizeof code);
        if (code[0]) {
            char line[64];
            snprintf(line, sizeof line, "game_language=%s", code);
            /* (the settings first, whole or not at all: a kill before the removal below leaves the line there, and the next start
               removes the leftover under it) */
            int added;
            if (there) {
                added = copy_adding(file, file, line);
            } else {
                char whole[72];
                const int k = snprintf(whole, sizeof whole, "%s\n", line);
                added = hos_atomic_write(file, whole, (size_t)k);
            }
            if (!added) {
                hos_log("options: %s's language could not be put in %s: it stays, and is read this run", txt, file);
                return;
            }
            hos_log("options: %s's language %s moved into %s (game_language=)", txt, code, file);
        }
    }
    if (!DeleteFileA(txt)) hos_log("options: %s could not be removed (error %lu): the settings' language is read over it", txt,
                                   (unsigned long)GetLastError());
}
