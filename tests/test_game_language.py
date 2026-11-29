"""The game's language is the player's, kept with their settings: game_language=<code> in the settings file (the profile's
settings.ini: host/options_path.c), which an update or a rebuild never writes. language.txt, which every build writes into its
game folder by a build from before (none writes it now: the maintainer's call), is moved into the settings once. A player's
report: "after an update the game is in English again", because the update wrote language.txt with the launcher's language over
the one chosen in the game's menu.

- host/nn_applet.c desired_language (what the game shows): HOS_LANGUAGE, else the settings' game_language, else language.txt,
  else English (US); a code any case, one the game does not have passed over;
- gpu/vk/vk_menu_i18n.cpp (the Insert menu's Game language row): the language the game started in by the same rule; the row's
  choice is the settings' game_language (set_game_language records it for the settings' next save, game_language_choice), and
  language.txt is left as the build wrote it;
- gpu/vk/vk_menu.cpp game_lang_tick (the row left): the choice saved with the settings, and when the save could not write it
  (a read-only file), the choice and the row put back, so the row never shows a language the next start would not have;
- host/options_path.c: a profile's settings.ini that holds only game_language= (the launcher's Game language, written before the
  game ever started with that profile) is not yet the player's settings: the game folder's file from before is still copied in
  once, and the choice is kept in it; a read of the game folder's file that fails part way writes nothing (copy_adding); a
  leftover language.txt (a folder built before) is moved into the settings once (hos_language_move): its language added as
  game_language= when they have none, then the file removed. No language.txt is written at the start.

Cut out of the real sources (tests/srccut.py) and compiled with stand-ins. No game: authored placeholder files only.

python -I -B tests/test_game_language.py [--cc cc] [--cxx c++]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from compiler_command import parse_compiler  # noqa: E402
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
WINDOWS = sys.platform == "win32"
EXE = "longshot.exe" if WINDOWS else "longshot"

TEMPLATE = ("# The game's language. Change the line below to one of the codes listed here, save, and start the game again.\n\n"
            "%s\n\n# en-US    English (US)\n# zh-Hans  Chinese (Simplified)\n")

HOST = r'''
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
void hos_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
static int hos_atomic_write(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    const int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
@INI_TEXT@
@DESIRED@
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(exe, sizeof exe, "%s", argv[1]);
    printf("language: %s\n", desired_language());
    return 0;
}
'''

MENU = r'''
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
namespace mkwvk {
std::string game_module_string() { return getenv("T_EXE"); }
bool organized_game() { return false; }
std::string options_path() { const char* p = getenv("T_OPTIONS"); return p ? p : ""; }
}
static int hos_atomic_write(const char* path, const void* data, size_t size) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    const bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
namespace mkwvk::i18n {
@CUT@
}  // namespace mkwvk::i18n
using namespace mkwvk::i18n;
@CHOICE@
// (vk_menu.cpp's game_lang_tick, with what it reads of the menu: the Game language row, the menu closed)
namespace mkwvk {
struct Row { int* value; int tab; };
struct { int game_lang = 0; } opts;
Row rows[] = {{nullptr, 0}, {&opts.game_lang, 0}};
std::atomic<bool> open_now{false};
int page = 0, cur_tab = 0, tab_selected[1] = {0};
int tab_row_to_global(int, int) { return -1; }
bool menu_refresh = false;
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
// (the settings' save as vk_menu.cpp's writes the line; T_SAVE_FAILS: one that cannot write the file, a read-only one)
void save() {
    if (getenv("T_SAVE_FAILS")) return;
    FILE* f = fopen(options_path().c_str(), "w");
    if (!f) return;
    if (strcmp(choice(), "(none)")) fprintf(f, "game_language=%s\n", choice());
    fclose(f);
}
@TICK@
}  // namespace mkwvk
int main(int argc, char** argv) {
    printf("started: %s\n", game_language().c_str());
    printf("index: %s\n", game_lang_code(game_lang_index()));
    if (argc > 1 && !strcmp(argv[1], "--reread")) {   // (language.txt changed after the start: the row's fallback is read once)
        if (FILE* f = fopen(language_txt().c_str(), "w")) fputs("fr\n", f), fclose(f);
        printf("reread: %s\n", game_lang_code(game_lang_index()));
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--tick")) {   // (the row set to that language, then left)
        for (int i = 0; i < game_lang_count(); i++)
            if (!strcmp(game_lang_code(i), argv[2])) mkwvk::opts.game_lang = i;
        mkwvk::game_lang_tick();
        printf("row: %s\n", game_lang_code(mkwvk::opts.game_lang));
        printf("save: %s\n", choice());
        return 0;
    }
    if (argc > 1) {
        int want = -1;
        for (int i = 0; i < game_lang_count(); i++)
            if (!strcmp(game_lang_code(i), argv[1])) want = i;
        printf("set: %d\n", set_game_language(want) ? 1 : 0);
        printf("index: %s\n", game_lang_code(game_lang_index()));
    }
    printf("save: %s\n", choice());
    return 0;
}
'''

CARRY = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hos_paths.h"
#include "options_path.h"
const char *hos_user_dir;
void hos_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
int main(void) {
    hos_options_choose();
    hos_options_carry();
    @MOVE@
    printf("file: %s\n", hos_options_file());
    return 0;
}
'''

# (options_path.c's copy_adding, its reads failing after the first few bytes when T_READ_FAILS is set: a disk error part way)
COPY = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int reads, read_failed;
static size_t cut_fread(void *p, size_t size, size_t n, FILE *f) {
    if (getenv("T_READ_FAILS") && reads++) { read_failed = 1; return 0; }
    return fread(p, size, n > 4 ? 4 : n, f);
}
static int cut_ferror(FILE *f) { return read_failed || ferror(f); }
static int hos_atomic_write(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    const int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
#define fread cut_fread
#define ferror cut_ferror
@COPY@
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    printf("copied: %d\n", copy_adding(argv[1], argv[2], "game_language=zh-Hans"));
    return 0;
}
'''


def host_program():
    src = (ROOT / "host" / "nn_applet.c").read_text(encoding="utf-8")
    desired = between(src, "static const struct { const char *code, *name; } languages[] = {", "HLE(_ZN2nn2oe18GetDesiredLanguageEv)")
    return HOST.replace("@INI_TEXT@", block(src, "static int ini_text(const char *key, char *out, size_t size) {")
                        ).replace("@DESIRED@", desired)


def menu_program():
    src = (ROOT / "gpu" / "vk" / "vk_menu_i18n.cpp").read_text(encoding="utf-8")
    cut = between(src, "namespace {\nstruct GameLang {", "\nint lang_now() {")
    # (the settings' save asks for the choice: game_language_choice on this branch; a tree from before has none, and the choice
    # is then what it wrote, language.txt's)
    choice = ('const char* choice() { const char* c = game_language_choice(); return c ? c : "(none)"; }'
              if "game_language_choice()" in cut else 'const char* choice() { return "(none)"; }')
    tick = block((ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8"), "void game_lang_tick() {")
    return MENU.replace("@CUT@", cut).replace("@CHOICE@", choice).replace("@TICK@", tick)


def copy_program():
    src = (ROOT / "host" / "options_path.c").read_text(encoding="utf-8")
    marker = "static int copy_adding(const char *from, const char *to, const char *line) {"
    return COPY.replace("@COPY@", block(src, marker)) if marker in src else None


def run(exe, *args, **env):
    e = {k: v for k, v in os.environ.items() if k not in ("HOS_LANGUAGE", "T_OPTIONS", "T_EXE", "LONGSHOT_PROFILE")}
    e.update(env)
    r = subprocess.run([str(exe), *args], env=e, capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout


def line(out, key):
    for text in out.splitlines():
        if text.startswith(key + ": "):
            return text[len(key) + 2:]
    raise AssertionError("no %s line in:\n%s" % (key, out))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "cc"))
    p.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    a = p.parse_args()
    cc, cxx = parse_compiler(a.cc), parse_compiler(a.cxx)
    if not cc or not shutil.which(cc[0]) or not cxx or not shutil.which(cxx[0]):
        print("test_game_language: skipped (no C or C++ compiler: --cc %r, --cxx %r)" % (a.cc, a.cxx))
        return 0
    bad = []

    def expect(got, want, what):
        if got != want:
            bad.append("%s: %r, not %r" % (what, got, want))

    with tempfile.TemporaryDirectory(prefix="longshot-game-language-") as tmp:
        tmp = Path(tmp)
        game = tmp / "game"
        game.mkdir()
        fake_exe = game / EXE   # (where language.txt is looked for: beside it)
        fake_exe.write_text("")
        options = tmp / "profile" / "settings.ini"
        options.parent.mkdir()
        txt = game / "language.txt"

        # ---- host/nn_applet.c: what the game shows
        (tmp / "host.c").write_text(host_program(), encoding="utf-8")
        host = tmp / ("host" + (".exe" if WINDOWS else ""))
        subprocess.run(cc + ["-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-format-truncation", str(tmp / "host.c"), "-o", str(host)],
                       check=True)

        def shown(options_text=None, language="en-US", **env):
            txt.write_text(TEMPLATE % language, encoding="utf-8")
            if options_text is None:
                options.unlink(missing_ok=True)
            else:
                options.write_bytes(options_text.encode())
            out = run(host, str(fake_exe), T_OPTIONS=str(options), **env)
            return line(out, "language"), out

        got, out = shown("fps=60\ngame_language=zh-Hans\nvsync=1\n")
        expect(got, "zh-Hans", "the settings' game_language over language.txt's en-US (what an update wrote)")
        expect("game_language" in out, True, "the log line says the language came from the settings' game_language")
        expect(shown("game_language=zh-hant\r\n")[0], "zh-Hant", "a code in any case, a CRLF line end")
        txt.unlink()
        options.unlink(missing_ok=True)
        expect(line(run(host, str(fake_exe), T_OPTIONS=str(options)), "language"), "en-US", "no settings, no language.txt: English (US)")
        expect(txt.exists(), False, "no language.txt is written at the start (no template: the language is the settings')")
        expect(shown("fps=60\n", language="fr")[0], "fr", "no game_language in the settings: language.txt's")
        expect(shown(None, language="fr")[0], "fr", "no settings file: language.txt's")
        expect(shown("game_language=xx\n", language="de")[0], "de", "a code the game does not have: passed over, language.txt's")
        expect(shown("game_language=zh-Hans\n", HOS_LANGUAGE="ja")[0], "ja", "HOS_LANGUAGE over the settings")

        # ---- gpu/vk/vk_menu_i18n.cpp: the Insert menu's Game language row
        (tmp / "menu.cpp").write_text(menu_program(), encoding="utf-8")
        menu = tmp / ("menu" + (".exe" if WINDOWS else ""))
        subprocess.run(cxx + ["-std=c++20", "-Wall", "-Wextra", "-Wno-unused-function", str(tmp / "menu.cpp"), "-o", str(menu)],
                       check=True)

        def menu_run(options_text, language="en-US", *args, **env):
            txt.write_text(TEMPLATE % language, encoding="utf-8")
            if options_text is None:
                options.unlink(missing_ok=True)
            else:
                options.write_text(options_text, encoding="utf-8")
            return run(menu, *args, T_EXE=str(fake_exe), T_OPTIONS=str(options), **env)

        out = menu_run("game_language=zh-Hans\n")
        expect(line(out, "started"), "zh-Hans", "the menu: the language the game started in, the settings' over language.txt's")
        expect(line(out, "index"), "zh-Hans", "the menu: the Game language row starts on the settings' language")
        expect(line(menu_run("fps=60\n", "fr"), "started"), "fr", "the menu: no game_language, language.txt's")
        expect(line(menu_run("game_language=zh-Hans\n", "en-US", HOS_LANGUAGE="ko"), "started"), "ko", "the menu: HOS_LANGUAGE first")
        out = menu_run("fps=60\n", "en-US", "zh-Hans")
        expect(line(out, "set"), "1", "the menu: the row's choice is taken")
        expect(out.splitlines()[-2], "index: zh-Hans", "the menu: the row shows the choice after it")
        expect(line(out, "save"), "zh-Hans", "the menu: the choice is the settings' game_language at their next save")
        expect(txt.read_text(encoding="utf-8"), TEMPLATE % "en-US", "the menu: language.txt stays as the build wrote it")
        expect(line(menu_run("fps=60\n", "fr"), "save"), "(none)", "the menu: no choice, no game_language written")
        expect(line(menu_run("game_language=ja\n", "fr"), "save"), "ja", "the menu: a choice from before is kept at the next save")

        # ---- gpu/vk/vk_menu.cpp game_lang_tick: the row left, the choice saved; a save that cannot write it puts both back
        out = menu_run("fps=60\n", "en-US", "--tick", "zh-Hans")
        expect((line(out, "row"), line(out, "save")), ("zh-Hans", "zh-Hans"), "the row left: the choice taken")
        expect(options.read_text(encoding="utf-8"), "game_language=zh-Hans\n", "the row left: the choice saved in the settings")
        out = menu_run("fps=60\n", "en-US", "--tick", "zh-Hans", T_SAVE_FAILS="1")
        expect(line(out, "row"), "en-US", "a save that could not write the settings: the row goes back to the next start's "
               "language, language.txt's (log: %r)" % [x for x in out.splitlines() if x.startswith("log: ")])
        expect(line(out, "save"), "(none)", "a save that could not write the settings: no choice kept for the next save")
        expect(options.read_text(encoding="utf-8"), "fps=60\n", "a save that could not write the settings: the file as it was")
        expect(line(menu_run("fps=60\n", "en-US", "--reread"), "reread"), "en-US", "the menu: with no choice, the row's "
               "language.txt fallback is read once, not at each frame's game_lang_tick")
        out = menu_run("game_language=ja\n", "en-US", "--tick", "zh-Hans", T_SAVE_FAILS="1")
        expect((line(out, "row"), line(out, "save")), ("ja", "ja"), "a save that could not write the settings: the choice "
               "from before is kept, the row on it")

        # ---- host/options_path.c: a profile file with only the launcher's game_language= is not yet the player's settings
        has_move = "hos_language_move" in (ROOT / "host" / "options_path.h").read_text(encoding="utf-8")
        (tmp / "carry.c").write_text(CARRY.replace("@MOVE@", "hos_language_move();" if has_move else ""))
        carry = tmp / ("carry" + (".exe" if WINDOWS else ""))
        if WINDOWS:
            subprocess.run(cc + ["-std=gnu11", "-I", str(ROOT / "host"), "-I", str(ROOT / "game"), str(ROOT / "host" / "options_path.c"),
                            str(tmp / "carry.c"), "-o", str(carry)], check=True)
        else:
            inc = ["-std=gnu11", "-I", str(ROOT / "host" / "posix"), "-I", str(ROOT / "host"), "-I", str(ROOT / "game")]
            subprocess.run(cc + [*inc, str(ROOT / "host" / "options_path.c"), str(ROOT / "host" / "posix" / "win32_posix.c"),
                            str(tmp / "carry.c"), "-o", str(carry), "-lpthread", "-ldl"], check=True)
        cgame = tmp / "carry-game"
        cgame.mkdir()
        shutil.copy2(carry, cgame / EXE)
        (cgame / "longshot_options.ini").write_text("fps=60\nvsync=1\n")   # (a build's file from before profiles)
        prof = tmp / "carry-profile"
        prof.mkdir()
        (prof / "settings.ini").write_text("game_language=zh-Hans\n")   # (the launcher's choice, the game not started yet)
        out = run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
        kept = (prof / "settings.ini").read_text().splitlines()
        expect("fps=60" in kept and "vsync=1" in kept, True, "the carry: the game folder's settings copied into a profile file "
               "that held only game_language= (got %r)" % kept)
        expect(kept.count("game_language=zh-Hans"), 1, "the carry: the launcher's game_language= kept, once (got %r)" % kept)
        (prof / "settings.ini").write_text("fps=30\n")
        run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
        expect((prof / "settings.ini").read_text(), "fps=30\n", "the carry: a profile with the player's settings is not copied over")
        # (a profile file that cannot be read, here a folder in its place: left as it is, never taken for one with no settings)
        (prof / "settings.ini").unlink()
        (prof / "settings.ini").mkdir()
        out = run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
        logs = [x for x in out.splitlines() if x.startswith("log: options:")]
        expect(any("could not be read" in x for x in logs) and not any("copied" in x for x in logs), True,
               "the carry: a profile settings file that cannot be read is left alone, no copy tried (log: %r)" % logs)
        expect((prof / "settings.ini").is_dir(), True, "the carry: the unreadable profile file is still there")
        (prof / "settings.ini").rmdir()

        # ---- host/options_path.c hos_language_move: a leftover language.txt (a folder built before) moved into the settings once
        leftover = cgame / "language.txt"
        if not has_move:
            bad.append("the move: host/options_path.c has no hos_language_move (a leftover language.txt moved into the settings)")
        else:
            (prof / "settings.ini").write_text("fps=30\n")
            leftover.write_text(TEMPLATE % "zh-Hans", encoding="utf-8")
            run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
            expect((prof / "settings.ini").read_text().splitlines(), ["fps=30", "game_language=zh-Hans"],
                   "the move: the leftover's language added to the settings")
            expect(leftover.exists(), False, "the move: the leftover language.txt removed")
            run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
            expect((prof / "settings.ini").read_text().splitlines(), ["fps=30", "game_language=zh-Hans"], "the move: once")
            (prof / "settings.ini").write_text("game_language=ja\nfps=30\n")
            leftover.write_text(TEMPLATE % "fr", encoding="utf-8")
            run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
            expect((prof / "settings.ini").read_text(), "game_language=ja\nfps=30\n",
                   "the move: the settings' own choice kept over a leftover")
            expect(leftover.exists(), False, "the move: a leftover under a choice removed too")
            # (no settings file yet in the profile, no game folder settings: one with the line alone)
            (prof / "settings.ini").unlink()
            (cgame / "longshot_options.ini").unlink()
            leftover.write_text(TEMPLATE % "de", encoding="utf-8")
            run(cgame / EXE, LONGSHOT_PROFILE=str(prof))
            expect((prof / "settings.ini").read_text(), "game_language=de\n", "the move: a settings file made with the line")
            expect(leftover.exists(), False, "the move: removed once its language is in the settings")

        # ---- host/options_path.c copy_adding: a read that fails part way leaves the profile's file as it was
        copy = copy_program()
        if copy is None:
            bad.append("the carry: host/options_path.c has no copy_adding (the game folder's settings copied with the line kept)")
        else:
            (tmp / "copy.c").write_text(copy, encoding="utf-8")
            copier = tmp / ("copy" + (".exe" if WINDOWS else ""))
            subprocess.run(cc + ["-std=gnu11", "-Wall", "-Wextra", str(tmp / "copy.c"), "-o", str(copier)], check=True)
            src, dst = tmp / "from.ini", tmp / "to.ini"
            src.write_bytes(b"fps=60\nvsync=1\nhud=0\n")
            dst.write_bytes(b"game_language=zh-Hans\n")
            expect(line(run(copier, str(src), str(dst)), "copied"), "1", "the copy: copied")
            expect(dst.read_bytes(), b"fps=60\nvsync=1\nhud=0\ngame_language=zh-Hans\n", "the copy: the settings, the line after")
            dst.write_bytes(b"game_language=zh-Hans\n")
            expect(line(run(copier, str(src), str(dst), T_READ_FAILS="1"), "copied"), "0", "a read failing part way: not copied")
            expect(dst.read_bytes(), b"game_language=zh-Hans\n", "a read failing part way: the profile's file as it was, "
                   "not a cut copy the next start would take for the player's settings")

    if bad:
        print("test_game_language: FAILED")
        for b in bad:
            print("  - " + b)
        return 1
    print("test_game_language: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
