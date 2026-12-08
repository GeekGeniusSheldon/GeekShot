"""Exercise the Windows foreground handoff in the game's window procedure.

Restart now waits for the confirming Enter to come up. After the builder takes the restart, the game can hand it
foreground permission before hiding. A focus loss during the wait finishes the restart without a handoff.

python -I -B tests/test_restart_foreground.py [--cc gcc]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from compiler_command import compiler_command, parse_compiler   # noqa: E402
from srccut import between   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void *HWND;
typedef unsigned int UINT;
typedef unsigned long DWORD;
typedef unsigned long long WPARAM;
typedef long long LRESULT;
typedef int BOOL;
#define WM_APP 0x8000
#define WM_CLOSE 0x0010
#define WM_ACTIVATEAPP 0x001c
#define WM_KEYUP 0x0101
#define WM_SYSKEYUP 0x0105
#define VK_RETURN 0x0d
#define SW_HIDE 0
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
enum { GAME_PID = 1, BUILDER_PID = 2, OTHER_PID = 3 };
static DWORD front = GAME_PID;
static int enter_down, builder_unavailable, switch_during_request;
static char calls[512];
static void call(const char *what) { strcat(calls, what); strcat(calls, " "); }
static DWORD GetCurrentProcessId(void) { return GAME_PID; }
static DWORD foreground_pid(void) { return front; }
static short GetKeyState(int key) { CHECK(key == VK_RETURN); return enter_down ? -1 : 0; }
static void hos_background_focus_changed(void) {}
static DWORD hos_restart_window(int foreground) {
    call(foreground ? "request_handoff" : "request_restart");
    if (switch_during_request) front = OTHER_PID;
    return foreground && !builder_unavailable ? BUILDER_PID : 0;
}
static void mouse_capture(HWND w, int on) { (void)w; call(on ? "capture" : "release"); }
static BOOL ShowWindow(HWND w, int how) { (void)w; call(how == SW_HIDE ? "hide" : "show"); return 1; }
static void rx_close_asked(void) { call("close_asked"); }
static void hos_window_closed_exit(void) { call("exit"); }
static BOOL AllowSetForegroundWindow(DWORD pid) { CHECK(pid == BUILDER_PID); call("allow_builder"); return 1; }
static LRESULT proc(HWND w, UINT msg, WPARAM wp) {
    static int restart_waiting_for_enter;
    switch (msg) {
    @CASES@
    }
    return -1;
}
int main(void) {
    HWND w = (HWND)1;
    const char *handoff = "request_handoff allow_builder release hide close_asked exit ";
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(strcmp(calls, handoff) == 0);

    calls[0] = 0;
    enter_down = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(proc(w, WM_KEYUP, 'X') == -1);
    CHECK(calls[0] == 0);
    enter_down = 0;
    CHECK(proc(w, WM_KEYUP, VK_RETURN) == 0);
    CHECK(strcmp(calls, handoff) == 0);

    calls[0] = 0;
    enter_down = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0 && calls[0] == 0);
    CHECK(proc(w, WM_ACTIVATEAPP, 0) == 0);
    CHECK(strcmp(calls, "request_restart release hide close_asked exit ") == 0);
    enter_down = 0;
    CHECK(proc(w, WM_KEYUP, VK_RETURN) == -1);

    calls[0] = 0;
    builder_unavailable = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(strcmp(calls, "request_handoff release hide close_asked exit ") == 0);

    calls[0] = 0;
    builder_unavailable = 0;
    switch_during_request = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(strcmp(calls, "request_handoff release hide close_asked exit ") == 0);

    calls[0] = 0;
    switch_during_request = 0;
    enter_down = 1;
    CHECK(proc(w, WM_APP + 9, 0) == 0);
    CHECK(strcmp(calls, "request_restart release hide close_asked exit ") == 0);

    calls[0] = 0;
    CHECK(proc(w, WM_CLOSE, 0) == 0);
    CHECK(strcmp(calls, "release hide close_asked exit ") == 0);
    puts("PASS: Restart now hands off only to an accepting builder while the game is in front");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc")
    a = p.parse_args()
    cc = parse_compiler(a.cc) if a.cc is not None else compiler_command("CC", "gcc", "clang", "cc")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    src = (ROOT / "host" / "display.c").read_text(encoding="utf-8")
    cases = between(src, "    case WM_APP + 9:", "\n    }\n    return DefWindowProcA(w, msg, wp, lp);")
    if "case WM_CLOSE:" not in cases:
        raise SystemExit("display.c: the restart case no longer falls through to WM_CLOSE: update this check")
    with tempfile.TemporaryDirectory(prefix="restart-foreground-") as tmp:
        c = Path(tmp) / "fixture.c"
        exe = Path(tmp) / "fixture.exe"
        c.write_text(FIXTURE.replace("@CASES@", cases), encoding="utf-8")
        subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)])
        if r.returncode:
            raise SystemExit("FAIL: see above")


if __name__ == "__main__":
    main()
