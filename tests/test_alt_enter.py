"""Alt+Enter toggles fullscreen and presses no button (Enter is Plus by default, and any button can be bound to it; issue #390).

The bound keys' helper (host/nn_hid.c's kmap_down) is compiled alone against fake key states; the window
procedures (host/display.c, host/posix/display_sdl.c) are checked to toggle on Alt+Enter, once per press, and to
leave other Alt keys (Alt+F4) to Windows. Their WM_SYSCHAR and WM_SYSCOMMAND handling is compiled alone too:
Alt+letter must not reach DefWindowProc (Windows beeps at an Alt character with no menu), while Alt+Space must
(its window menu); an Alt tap's SC_KEYMENU with lParam 0 must not start Windows' keyboard menu mode either (the
next key would beep inside Windows' menu loop), while Alt+Space's SC_KEYMENU and other commands must go on.

python -I -B tests/test_alt_enter.py [--cc gcc]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402
from compiler_command import compiler_command, parse_compiler   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]


def case(text, label):
    """The body of one `case label:` of a switch, up to the next case"""
    start = text.index("case %s:" % label)
    end = text.index("    case ", start + 1)
    return text[start:end]


def check_windows(cc):
    src = (ROOT / "host" / "display.c").read_text(encoding="utf-8")
    sys_down = case(src, "WM_SYSKEYDOWN")
    for need, why in (("VK_RETURN", "Enter"), ("VK_F10", "F10, which Windows would otherwise turn into a menu request"),
                      ("1 << 29", "the Alt bit"), ("1 << 30", "a held key repeating"),
                      ("set_fullscreen(w, !fullscreen)", "the toggle"), ("break;", "other Alt keys to DefWindowProc")):
        if need not in sys_down:
            raise SystemExit("display.c: WM_SYSKEYDOWN lacks %s (%s)" % (need, why))
    pop = block(src, "static LRESULT CALLBACK pop_wndproc(")
    with tempfile.TemporaryDirectory(prefix="alt-sys-") as tmp:
        # (the game's window: Alt+letter is taken, so Windows never sees the character and beeps; Alt+Space is left)
        run_syschar(cc, case(src, "WM_SYSCHAR"), "DefWindowProcA", "the game's window", tmp)
        # (a pop-out window: its WM_SYSKEYDOWN sends Alt+letter to Windows' DefWindowProc too, so it needs the same rule)
        try:
            pop_case = case(pop, "WM_SYSCHAR")
        except ValueError:
            raise SystemExit("display.c: pop_wndproc has no WM_SYSCHAR case, so Alt+letter beeps in a pop-out window too")
        run_syschar(cc, pop_case, "DefWindowProcW", "a pop-out window", tmp)
        # (an Alt tap: DefWindowProc's SC_KEYMENU with lParam 0 starts Windows' keyboard menu mode, which then beeps
        # at the next key. Alt+Space's lParam is the space; its system menu must still open)
        run_syscommand(cc, case(src, "WM_SYSCOMMAND"), "DefWindowProcA", "the game's window", tmp)
        try:
            pop_case = case(pop, "WM_SYSCOMMAND")
        except ValueError:
            raise SystemExit("display.c: pop_wndproc has no WM_SYSCOMMAND case, so an Alt tap beeps in a pop-out window too")
        run_syscommand(cc, pop_case, "DefWindowProcW", "a pop-out window", tmp)


def check_linux():
    src = (ROOT / "host" / "posix" / "display_sdl.c").read_text(encoding="utf-8")
    if "scancode == 40 && (mod & 0x300)" not in src:
        raise SystemExit("display_sdl.c: Alt+Enter no longer toggles fullscreen")


FIXTURE = r'''#include <stdio.h>
#include <stdlib.h>
#define VK_RETURN 0x0D
#define VK_MENU 0x12
#define VK_TAB 0x09
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int held[256];
static int down(int vk) { return held[vk & 255]; }
@KMAP_DOWN@
int main(void) {
    held[VK_RETURN] = 1;
    CHECK(kmap_down(VK_RETURN, down));            /* Enter alone is Plus */
    held[VK_MENU] = 1;
    CHECK(!kmap_down(VK_RETURN, down));           /* Alt+Enter is not */
    held[VK_TAB] = 1;
    CHECK(kmap_down(VK_TAB, down));               /* Alt does not hide the other keys */
    held[VK_RETURN] = 0;
    CHECK(!kmap_down(VK_RETURN, down));
    held[VK_MENU] = 0;
    CHECK(!kmap_down(VK_MENU, down) && kmap_down(VK_TAB, down));
    printf("PASS: Alt+Enter is fullscreen, not Plus\n");
    return 0;
}
'''


SYS_FIXTURE = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef void *HWND;
typedef unsigned UINT;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef int BOOL;
#define TRUE 1
#define WM_SYSCHAR 0x106
#define WM_SYSCOMMAND 0x112
#define SC_KEYMENU 0xF100
#define SC_CLOSE 0xF060
#define SC_SCREENSAVE 0xF140
#define SCF_ISSECURE 0x00000001
#define SPI_GETSCREENSAVESECURE 0x0076
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int forwarded;
static UINT forwarded_msg;
static WPARAM forwarded_wp;
static LPARAM forwarded_lp;
static const LRESULT default_result = 77;
static int fullscreen;
static int framed_fullscreen;
static int renderer;
static int hos_fullscreen_refuses_command(int a, int b, int iconic, unsigned long command) {
    (void)a; (void)b; (void)iconic; (void)command;
    return 0;
}
static BOOL IsIconic(HWND w) { (void)w; return 0; }
static HWND GetForegroundWindow(void) { return NULL; }
static BOOL SystemParametersInfoA(UINT action, UINT param, void *value, UINT flags) {
    (void)action; (void)param; (void)value; (void)flags;
    return 0;
}
static LRESULT DefWindowProcA(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    (void)w;
    forwarded++;
    forwarded_msg = msg;
    forwarded_wp = wp;
    forwarded_lp = lp;
    return default_result;
}
static LRESULT DefWindowProcW(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    (void)w;
    forwarded++;
    forwarded_msg = msg;
    forwarded_wp = wp;
    forwarded_lp = lp;
    return default_result;
}
static LRESULT call(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
@@CASE@@
    }
    return @@DEF@@(w, msg, wp, lp);
}
int main(void) {
    (void)DefWindowProcA;   /* (only one of the two is called; neither is an unused function then) */
    (void)DefWindowProcW;
    (void)fullscreen; (void)framed_fullscreen; (void)renderer;
    (void)hos_fullscreen_refuses_command; (void)IsIconic; (void)GetForegroundWindow; (void)SystemParametersInfoA;
@@CHECKS@@
    return 0;
}
'''


def run_syschar(cc, case_text, def_proc, label, tmp):
    """Compile one window procedure's WM_SYSCHAR case alone and check what reaches DefWindowProc"""
    checks = r'''
    const LPARAM alt_press = (1 << 29) | 1;   /* Alt context and a repeat count of one */
    const LPARAM space_lp = alt_press | (0x39 << 16);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, 'w', alt_press | (0x11 << 16)) == 0);   /* Alt+letter plays no sound */
    CHECK(forwarded == 0);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, '1', alt_press | (0x02 << 16)) == 0);   /* Alt+digit plays no sound either */
    CHECK(forwarded == 0);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, '.', alt_press | (0x34 << 16)) == 0);   /* nor Alt+punctuation */
    CHECK(forwarded == 0);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, ' ', space_lp) == default_result);
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCHAR && forwarded_wp == ' ' && forwarded_lp == space_lp);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCHAR, '\r', alt_press | (0x1C << 16)) == 0);
    CHECK(forwarded == 0);
    printf("PASS: %s: Alt+Space's character is forwarded and other Alt characters, including Enter, are consumed\n",
           "@@LABEL@@");
'''.replace("@@LABEL@@", label)
    source = SYS_FIXTURE.replace("@@CASE@@", case_text).replace("@@DEF@@", def_proc).replace("@@CHECKS@@", checks)
    c = Path(tmp) / ("syschar-%s.c" % def_proc)
    exe = Path(tmp) / ("syschar-%s.exe" % def_proc)
    c.write_text(source, encoding="utf-8")
    subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def run_syscommand(cc, case_text, def_proc, label, tmp):
    """Compile one window procedure's WM_SYSCOMMAND case alone and check what reaches DefWindowProc"""
    checks = r'''
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCOMMAND, SC_KEYMENU, 0) == 0);   /* an Alt tap starts no menu mode: the next key is the game's */
    CHECK(forwarded == 0);
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCOMMAND, SC_KEYMENU, ' ') == default_result);   /* Alt+Space still opens the system menu */
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCOMMAND && forwarded_wp == SC_KEYMENU && forwarded_lp == ' ');
    forwarded = 0;
    CHECK(call(NULL, WM_SYSCOMMAND, SC_CLOSE, 0) == default_result);   /* another command stays Windows' */
    CHECK(forwarded == 1 && forwarded_msg == WM_SYSCOMMAND && forwarded_wp == SC_CLOSE);
    printf("PASS: %s: an Alt tap starts no menu mode, Alt+Space and other commands still reach Windows\n", "@@LABEL@@");
'''.replace("@@LABEL@@", label)
    source = SYS_FIXTURE.replace("@@CASE@@", case_text).replace("@@DEF@@", def_proc).replace("@@CHECKS@@", checks)
    c = Path(tmp) / ("syscommand-%s.c" % def_proc)
    exe = Path(tmp) / ("syscommand-%s.exe" % def_proc)
    c.write_text(source, encoding="utf-8")
    subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc")
    a = p.parse_args()
    cc = parse_compiler(a.cc) if a.cc is not None else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    check_windows(cc)
    check_linux()
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    fn = block(hid, "static int kmap_down(")
    bound = block(hid, "static int bound_down(")
    if "const int vk = sampled_key(i, k);" not in bound or "kmap_down(vk, key)" not in bound:
        raise SystemExit("nn_hid.c: the bound keys no longer go through kmap_down")
    with tempfile.TemporaryDirectory(prefix="alt-enter-") as tmp:
        c = Path(tmp) / "fixture.c"
        exe = Path(tmp) / "fixture.exe"
        c.write_text(FIXTURE.replace("@KMAP_DOWN@", fn), encoding="utf-8")
        subprocess.run(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
