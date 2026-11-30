"""The Insert menu's rows that take a restart (their declarations; what is pending and when closing the menu asks is the
game's, api settings_host.rs and menu_flow.rs, run by their own tests), the renderer holding the close while the game
asks, and the path from Restart now to a new instance: the
window closes as the player closes it (host/display.c, host/posix/display_sdl.c), then host/hos_relaunch.c starts the
game again. The command it starts (host/hos_relaunch.h) is checked against this test's own /proc/self files and made-up
ones. No game or GPU required.

python -I -B tests/test_menu_restart.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from menu_model_fixture import menu_sources  # noqa: E402
from area_settings import setting  # noqa: E402

RELAUNCH_TEST = r"""
#include "hos_relaunch.h"
#include <assert.h>

static void write_file(const char *path, const char *bytes, size_t n) {
    FILE *f = fopen(path, "wb");
    fwrite(bytes, 1, n, f);
    fclose(f);
}
int main(int argc, char **argv) {
    const char *dir = argv[1];
    char a[1024], e[1024];
    snprintf(a, sizeof a, "%s/cmdline", dir), snprintf(e, sizeof e, "%s/environ", dir);
    /* (an empty argument kept, the last string ended by its NUL or not) */
    static const char args[] = "./bin/longshot\0--user\0\0last";
    static const char env[] = "WAYLAND_DISPLAY=wayland-1\0XDG_DATA_HOME=/tmp/x\0";
    write_file(a, args, sizeof args - 1), write_file(e, env, sizeof env - 1);
    HosRelaunch r;
    assert(hos_relaunch_command(a, e, &r));
    assert(r.argc == 4 && !strcmp(r.argv[0], "./bin/longshot") && !strcmp(r.argv[1], "--user") && !strcmp(r.argv[2], "") &&
           !strcmp(r.argv[3], "last") && !r.argv[4]);
    assert(r.envc == 2 && !strcmp(r.envp[0], "WAYLAND_DISPLAY=wayland-1") && !strcmp(r.envp[1], "XDG_DATA_HOME=/tmp/x") &&
           !r.envp[2]);
    /* a long command line (more than one read) */
    static char big[20000];
    for (int i = 0; i < (int)sizeof big; i++) big[i] = i % 100 == 99 ? 0 : 'a';
    write_file(a, big, sizeof big);
    assert(hos_relaunch_command(a, e, &r) && r.argc == 200 && strlen(r.argv[199]) == 99);
    /* no arguments, or no file: nothing to start */
    write_file(a, "", 0);
    assert(!hos_relaunch_command(a, e, &r));
    snprintf(a, sizeof a, "%s/missing", dir);
    assert(!hos_relaunch_command(a, e, &r));
    /* an empty environment is still one */
    snprintf(a, sizeof a, "%s/cmdline", dir);
    write_file(a, "x", 1), write_file(e, "", 0);
    assert(hos_relaunch_command(a, e, &r) && r.argc == 1 && r.envc == 0 && !r.envp[0]);
    /* this process's own: its arguments and its environment as it started */
    assert(hos_relaunch_command("/proc/self/cmdline", "/proc/self/environ", &r));
    assert(r.argc == argc);
    for (int i = 0; i < argc; i++) assert(!strcmp(r.argv[i], argv[i]));
    int found = 0;
    for (int i = 0; i < r.envc; i++) found |= !strcmp(r.envp[i], "HOS_RELAUNCH_TEST=one two");
    assert(found);
    /* Windows' restart: the environment block the game started with, HOS_RESTART_OF put in its place by name (case left
       out), the old one dropped; =C: and the like stay first */
    {
        static const wchar_t saved[] = L"=C:=C:\\games\0ALLUSERSPROFILE=a\0hos_restart_of=1\0RX_VK_PACE=0\0Zed=z\0";
        static const wchar_t *const want[] = {L"=C:=C:\\games", L"ALLUSERSPROFILE=a", L"HOS_RESTART_OF=42", L"RX_VK_PACE=0", L"Zed=z"};
        wchar_t *b = hos_relaunch_env_block(saved, L"HOS_RESTART_OF", L"42");
        const wchar_t *e = b;
        for (size_t i = 0; i < sizeof want / sizeof *want; i++, e += wcslen(e) + 1) assert(!wcscmp(e, want[i]));
        assert(!*e);
        free(b);
        /* last in the order, and an empty block */
        static const wchar_t two[] = L"A=1\0B=2\0";
        b = hos_relaunch_env_block(two, L"HOS_RESTART_OF", L"7");
        assert(!wcscmp(b, L"A=1") && !wcscmp(b + 4, L"B=2") && !wcscmp(b + 8, L"HOS_RESTART_OF=7") && !b[25]);
        free(b);
        b = hos_relaunch_env_block(L"", L"HOS_RESTART_OF", L"7");
        assert(!wcscmp(b, L"HOS_RESTART_OF=7") && !b[17]);
        free(b);
    }
    puts("relaunch command: all checks passed");
    return 0;
}
"""


def function(source, start):
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % start)
    body = source[at:]
    return body[:body.index("\n}\n")]


def sources():
    menu = menu_sources(ROOT)
    # (#2434 f: the rows are their area mods' declarations: a restart row says "restart")
    for key in ("gpu_device", "output_res", "handheld_profile", "ultrawide", "robust_buffers"):
        decl = setting(key)
        if not decl or decl.get("restart") is not True:
            raise SystemExit("%s is not declared as taking a restart" % key)
    # (the Profile row was "Handheld profile": its key stays the one host/nn_applet.c reads, and its values say Docked and Handheld)
    if setting("handheld_profile").get("options") != ["Docked", "Handheld"]:
        raise SystemExit("the Profile row does not show Docked and Handheld")
    # (what is pending and when the close asks: the game's, api settings_host.rs restart_pending and menu_flow.rs, whose
    # test the_restart_is_asked_at_the_close_and_later_until_it_changes runs it; a changed value is tagged in its help)
    host = (ROOT / "game/crates/api/src/services/settings_host.rs").read_text(encoding="utf-8")
    if 'text_json("Takes effect after a restart")' not in host or "fn restart_pending(&self)" not in host:
        raise SystemExit("settings_host.rs: a changed value that takes a restart is not tagged in its help")
    # (#2434 f: the question is the game's, api::services::menu_flow; the renderer holds the close while the game asks,
    # and Restart now is its Restart row's press: menu_restart_game, WM_APP + 9)
    tick = function(menu, "void menu_tick() {")
    for need in ("close_held.load(", "close_asked.store(true", "close_wanted.exchange("):
        if need not in tick:
            raise SystemExit("menu_tick: the game's restart question lacks " + need)
    if "restart_ask()" in tick or "page = 5" in tick:
        raise SystemExit("menu_tick: the renderer still asks its own restart question")
    if "PostMessageA(app_window(), WM_APP + 9" not in function(menu, "void menu_restart_game() {"):
        raise SystemExit("menu_restart_game: Restart now does not close the window to start again")
    win = (ROOT / "host" / "display.c").read_text(encoding="utf-8")
    sdl = (ROOT / "host" / "posix" / "display_sdl.c").read_text(encoding="utf-8")
    close = win[win.index("case WM_APP + 9:"):]
    close = close[:close.index("return 0;")]
    if "hos_relaunch_ask();" not in close or "case WM_CLOSE:" not in close or "hos_window_closed_exit();" not in close:
        raise SystemExit("display.c: WM_APP + 9 does not close the window as WM_CLOSE does, with the restart asked")
    quit_ = sdl[sdl.index("case HOS_SDL_EV_QUIT:"):]
    if "hos_window_closed_exit();" not in quit_[:quit_.index("case HOS_SDL_EV_RESIZED:")]:
        raise SystemExit("display_sdl.c: closing the window does not go through hos_window_closed_exit")
    if "WM_APP + 9" not in sdl or "hos_relaunch_ask();" not in sdl:
        raise SystemExit("display_sdl.c: no WM_APP + 9")
    relaunch = (ROOT / "host" / "hos_relaunch.c").read_text(encoding="utf-8")
    end = function(relaunch, "void hos_window_closed_exit(void) {")
    finish = function(relaunch, "void hos_close_finish(void) {")
    if "hos_log_flush();" not in finish or end.index("hos_close_finish();") > end.index("relaunch();") or \
            end.index("relaunch();") > end.index("ExitProcess(0);"):
        raise SystemExit("hos_relaunch.c: the restart is not the last step before the exit (after the shared log flush)")
    for need in ("GetModuleFileNameW(", "GetCommandLineW()", "CreateProcessW(", '"/proc/self/cmdline"', '"/proc/self/environ"',
                 'execve("/proc/self/exe"'):
        if need not in relaunch:
            raise SystemExit("hos_relaunch.c: no " + need)
    # (Windows: the new process gets the environment the game started with, not this one's with longshot_env.txt's lines in
    # it, or a restart takes each of the file's lines for the environment's and leaves the file's edits out)
    windows = relaunch[relaunch.index("static void relaunch(void) {"):relaunch.index("#else")]
    if not re.search(r"CreateProcessW\([^;]*CREATE_UNICODE_ENVIRONMENT[^;]*, env,", windows) or \
            "hos_relaunch_env_block(start_env, L\"HOS_RESTART_OF\"" not in windows:
        raise SystemExit("hos_relaunch.c: Windows' restart does not start the game with the environment it started with")
    # (Windows: a game given its standard handles (a longshot_ctl.py run's log.txt) passes them on, and only them: else the
    # new game logs nowhere the run reads, and an open file of this one (its longshot_log.txt) stops the new run moving it)
    for need in ("STARTF_USESTDHANDLES", "PROC_THREAD_ATTRIBUTE_HANDLE_LIST", "EXTENDED_STARTUPINFO_PRESENT"):
        if need not in windows:
            raise SystemExit("hos_relaunch.c: Windows' restart does not pass on only its standard handles (no %s)" % need)
    if "GetStdHandle(STD_ERROR_HANDLE)" not in function(relaunch, "void hos_relaunch_keep_env(void) {"):
        raise SystemExit("hos_relaunch.c: hos_relaunch_keep_env does not keep the standard handles the game was given")
    if "GetEnvironmentStringsW()" not in function(relaunch, "void hos_relaunch_keep_env(void) {"):
        raise SystemExit("hos_relaunch.c: hos_relaunch_keep_env does not keep the environment block")
    # (Windows: the stderr the game was given (the builder's, which copies it into the game's log) is copied at the start:
    # that copy is what the game started again is given)
    keep_env = function(relaunch, "void hos_relaunch_keep_env(void) {")
    if "kind != FILE_TYPE_UNKNOWN" not in keep_env or "DuplicateHandle(" not in keep_env:
        raise SystemExit("hos_relaunch.c: Windows' hos_relaunch_keep_env does not copy the stderr the game was given")
    hos_main = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    keep, load = hos_main.find("hos_relaunch_keep_env();"), hos_main.find("load_longshot_env();")
    if keep < 0 or keep > load:
        raise SystemExit("hos_main.c: the environment is not kept before longshot_env.txt is read")
    if 'freopen(path, "w", stderr)' in hos_main:
        raise SystemExit("hos_main.c: the game opens a log of its own (the builder makes it: build_core::game_log)")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    sources()
    with tempfile.TemporaryDirectory(prefix="menu-restart-") as tmp:
        if sys.platform.startswith("linux"):
            src = Path(tmp) / "relaunch_test.c"
            src.write_text(RELAUNCH_TEST, encoding="utf-8")
            rexe = Path(tmp) / "relaunch-test"
            subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host"), str(src), "-o", str(rexe)],
                           check=True)
            subprocess.run([str(rexe), tmp, "with an argument", ""], check=True,
                           env=dict(os.environ, HOS_RELAUNCH_TEST="one two"))
    print("PASS: the restart rows and Restart now")


if __name__ == "__main__":
    main()
