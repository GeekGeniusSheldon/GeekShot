/* The player's settings file, settings.toml (options_path.h; written by the game alone, which hands the host and the renderer
   its lines: game_options_value, game/game.h). Where it is:
   - the profile's settings/settings.toml (LONGSHOT_PROFILE, which longshot-builder's play sets: host/longshot_profile.h), the file
     every build the profile plays reads, so an update, a new build or another channel keeps the Insert menu's choices
     and the controls. The profile is the one place: no switch and no command line names another file (a developer's or a
     test's run plays a throwaway profile of its own, scripts/longshot_bridge.py);
   - without a profile (a developer's game folder, a test), the game folder's settings/settings.toml: a folder of its own, as a
     profile's, which the sandbox grants so the file is written beside itself and moved over (never in place). A settings.toml
     or settings.ini beside the game, from before the folder, is moved in once; the game folder's longshot_options.ini is copied
     into it once as into a profile (hos_options_carry: it stays for compile_shaders=).
   Under the builder the profile's settings/ is read alone by the confined game (docs/dev/reference/sandbox.md): the builder
   writes settings.toml (its channel's settings_write) and keeps an unreadable one, and makes the moves and the carry below
   itself before the start (build_core::settings_folder), so the game's own find them done.
   Chosen with no side effect, before anything reads it. The build's own choice stays in the game folder's file: compile_shaders=,
   which longshot-builder writes there (gpu/vk/vk_draw.cpp compile_all). A game folder's file from before is copied once into the
   profile's settings/settings.ini when that has no settings (hos_options_carry), whole or not at all (host/hos_atomic_file.h): a
   kill in the copy leaves no file there, and the next start copies again; the game reads it into settings.toml. */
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

static const char options_name[] = "longshot_options.ini";   /* (the game folder's, from before; compile_shaders= there) */
static const char settings_name[] = "settings.toml";          /* (in the game folder's settings/ without a profile) */
static const char settings_folder[] = "settings";              /* (the game folder's, without a profile: host/longshot_profile.h's name) */
static char old_file[HOS_PATH_CAP];   /* (the profile's settings/settings.ini: where hos_options_carry copies an old file) */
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

/* Without a profile: the game folder's settings/settings.toml (config/settings.toml in an organized build) into file, the folder made, and old_file its longshot_options.ini
   (hos_options_carry copies the game folder's there). move: a settings.toml or settings.ini beside the game, from before the
   folder, moved in when the folder has none */
static void game_settings(const char *game, int move) {
    char dir[HOS_PATH_CAP];
    file[0] = old_file[0] = 0;
    /* (an organized build, #2708: its config/ folder, where longshot-builder's crash store reads it) */
    const char *folder = hos_organized_build() ? "config" : settings_folder;
    if (snprintf(dir, sizeof dir, "%s%s", game, folder) >= (int)sizeof dir) return;
    CreateDirectoryA(dir, NULL);
    static const char *const before[] = {settings_name, "settings.ini"};
    for (size_t i = 0; move && i < sizeof before / sizeof *before; i++) {
        char from[HOS_PATH_CAP], to[HOS_PATH_CAP];
        if (snprintf(from, sizeof from, "%s%s", game, before[i]) >= (int)sizeof from ||
            snprintf(to, sizeof to, "%s%c%s", dir, SEP, before[i]) >= (int)sizeof to)
            continue;
        if (GetFileAttributesA(to) == INVALID_FILE_ATTRIBUTES && GetFileAttributesA(from) != INVALID_FILE_ATTRIBUTES)
            /* (moved; where the confinement lets the game write the new folder alone, not the old file's, copied and the
               old one kept: the new one is read from now on either way) */
            if (!MoveFileExA(from, to, 0)) (void)hos_atomic_copy_file(from, to);
    }
    if (snprintf(old_file, sizeof old_file, "%s%c%s", dir, SEP, options_name) >= (int)sizeof old_file) old_file[0] = 0;
    char name[64];
    snprintf(name, sizeof name, "%s%c%s", folder, SEP, settings_name);
    put(game, name, NULL);
}

void hos_options_choose(void) {
    if (chosen) return;
    chosen = 1;
    file[0] = 0;
    char settings[HOS_PATH_CAP], game[HOS_PATH_CAP];
    if (longshot_profile_settings(getenv(LONGSHOT_PROFILE), SEP, settings, sizeof settings)) {
        /* (the profile's settings/ folder, its own: the confined game writes in it alone, the file beside itself then moved
           over, never left cut short. Made here, before the sandbox grants it; a settings.ini at the profile's top, from
           before the folder, moved in once) */
        char dir[HOS_PATH_CAP], old[HOS_PATH_CAP], ini[HOS_PATH_CAP];
        if (longshot_profile_settings_dir(getenv(LONGSHOT_PROFILE), SEP, dir, sizeof dir)) CreateDirectoryA(dir, NULL);
        if (!longshot_profile_settings_ini(getenv(LONGSHOT_PROFILE), SEP, ini, sizeof ini)) ini[0] = 0;
        if (ini[0] && longshot_profile_settings_old(getenv(LONGSHOT_PROFILE), SEP, old, sizeof old) &&
            GetFileAttributesA(settings) == INVALID_FILE_ATTRIBUTES && GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesA(old) != INVALID_FILE_ATTRIBUTES)
            /* (read into settings.toml by the game, settings_file::OLD_FILES; copied, the old one kept, where it cannot move) */
            if (!MoveFileExA(old, ini, 0)) (void)hos_atomic_copy_file(old, ini);
        snprintf(old_file, sizeof old_file, "%s", ini);
        put("", settings, NULL);   /* (absolute: the builder gives it so) */
        return;
    }
    if (game_folder(game, sizeof game)) game_settings(game, 1);   /* (the game folder's settings/, its longshot_options.ini copied in once) */
}

const char *hos_options_file(void) { return file; }

/* Whether the file at path has a setting of the player's: a key=value line other than compile_shaders= (longshot-builder writes
   that one into a new folder before the game has started) and game_language= (a build or the launcher's Game language puts that
   one in the settings, maybe before the game has ever started with them, #2794) */
static int has_settings(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        const char *eq = strchr(line, '=');
        found = eq && eq != line && strncmp(line, "compile_shaders=", 16) && strncmp(line, "game_language=", 14);
    }
    fclose(f);
    return found;
}

/* The file at path's last game_language= line, its line end cut, into out ("" when it has none or cannot be read) */
static void language_line(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "game_language=", 14)) snprintf(out, cap, "%.*s", (int)strcspn(line, "\r\n"), line);
    fclose(f);
}

/* from copied to to with line added after it, whole or not at all (host/hos_atomic_file.h): whether it is there */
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
    const size_t k = strlen(line);
    char *whole = text && !failed ? (char *)realloc(text, n + k + 2) : NULL;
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

/* Whether the file at path holds no settings: none there, or blanks alone (the sandbox makes the file empty before the game
   starts, host/sandbox_linux.c; the game reads it as none) */
static int no_settings(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 1;
    int c;
    while ((c = fgetc(f)) == ' ' || c == '\t' || c == '\r' || c == '\n') {}
    fclose(f);
    return c == EOF;
}

/* (a profile that cannot be written: this run's settings in the game folder's settings/, its longshot_options.ini copied in when
   that has none, as without a profile) */
static void keep_game_folder(const char *from) {
    char game[HOS_PATH_CAP];
    if (!game_folder(game, sizeof game)) return;
    game_settings(game, 0);
    if (file[0] && old_file[0] && no_settings(file) && GetFileAttributesA(old_file) == INVALID_FILE_ATTRIBUTES &&
        hos_atomic_copy_file(from, old_file))
        hos_log("options: the settings in %s were copied to %s, which the game reads into %s", from, old_file, file);
}

void hos_options_carry(void) {
    static int done;
    if (done) return;
    done = 1;
    /* (where it is, for a report: longshot-builder share reads it from this line) */
    hos_log("options: the settings file is %s", file[0] ? file : "none (every setting at its default, nothing saved)");
    /* (only into a profile with no settings of either form; beside the game the game reads the old file itself. An old file
       with only the game's language, which a build puts there before the game ever started (#2794), is none: the copy comes,
       and the line is kept in it) */
    char chosen[256] = "";
    if (!file[0] || !old_file[0] || !no_settings(file)) return;
    if (GetFileAttributesA(old_file) != INVALID_FILE_ATTRIBUTES) {
        if (has_settings(old_file)) return;
        language_line(old_file, chosen, sizeof chosen);
        if (!chosen[0]) return;
    }
    char from[HOS_PATH_CAP];
    const size_t g = game_folder(from, sizeof from);
    if (!g || snprintf(from + g, sizeof from - g, "%s", hos_organized_build() ? "config/settings.ini" : options_name) >= (int)(sizeof from - g)) return;
    if (!has_settings(from)) return;
    char folder[HOS_PATH_CAP];
    snprintf(folder, sizeof folder, "%s", file);
    char *slash = folder + strlen(folder);
    while (slash > folder && !is_sep(slash[-1])) slash--;
    if (slash > folder) {   /* (the builder made the profile: in case; its settings/ folder in it) */
        slash[-1] = 0;
        char up[HOS_PATH_CAP];
        snprintf(up, sizeof up, "%s", folder);
        char *s = up + strlen(up);
        while (s > up && !is_sep(s[-1])) s--;
        if (s > up) s[-1] = 0, CreateDirectoryA(up, NULL);
        if (!CreateDirectoryA(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            /* (a profile that takes no new folder: said by its own error, as a failed copy's) */
            hos_log("options: %s could not be copied to %s (error %lu): this run keeps the game folder's", from, old_file,
                    (unsigned long)GetLastError());
            keep_game_folder(from);
            return;
        }
    }
    if (chosen[0] ? copy_adding(from, old_file, chosen) : hos_atomic_copy_file(from, old_file)) {
        hos_log("options: the settings in %s were copied to %s, which the game reads into %s, where every build the profile "
                "plays reads them now (the game folder's copy is no longer read, but for compile_shaders=)", from, old_file, file);
        return;
    }
    /* (a profile that cannot be written: this run reads and saves the game folder's, as before, and the next one tries again) */
    hos_log("options: %s could not be copied to %s (error %lu): this run keeps the game folder's", from, old_file,
            (unsigned long)GetLastError());
    keep_game_folder(from);
}
