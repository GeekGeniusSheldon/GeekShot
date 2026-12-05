"""Clicking a DualShock 4's or DualSense's touchpad opens the Insert menu, as F1 does.

SDL numbers the touchpad click button 20 (SDL_CONTROLLER_BUTTON_TOUCHPAD in SDL2, SDL_GAMEPAD_BUTTON_TOUCHPAD in SDL3),
past the buttons host/pad_sdl.c reads for the game. Its poll turns that button into HOS_PAD_TOUCHPAD, and
the menu (api services/menu_input.rs) toggles with it as with F1: the menu opens, and closes again, as the key does. The touchpad is not
one of the inputs the Controls page binds, so its bit is past HOS_PAD_N.

The poll's button block is compiled over a stand-in SDL, which reports one button at a time.
It also checks that all four paddle buttons have their own bindable bits.

    python -I -B tests/test_touchpad_menu.py [--cxx clang++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def need(text, pattern, what):
    if not re.search(pattern, text, re.S):
        raise SystemExit("FAIL: " + what)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    pad = (ROOT / "host/pad_sdl.c").read_text(encoding="utf-8")

    # (the buttons, exactly as pad_sdl.c numbers them: SDL2 and SDL3 agree up to the touchpad)
    m = re.search(r"^enum \{ BTN_A,.*?BTN_N = \d+ \};$", pad, re.M | re.S)
    if not m:
        raise SystemExit("host/pad_sdl.c: no BTN_A ... BTN_N enum")
    buttons = m.group(0)
    # (the block that builds the polled buttons from SDL's, triggers aside)
    start = pad.index("            uint64_t sig = 0;\n            for (int k = BTN_A; k <= BTN_RIGHT; k++)")
    end = pad.index("            /* (longshot) A trigger presses once it has", start)
    block = pad[start:end]
    fixture = r'''#include "gpu/vk/vk_api.h"
#include <stdint.h>
#include <stdio.h>
''' + buttons + r'''
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
static int pressed;
static int hos_sdl_pad_button(void *gc, int button) { (void)gc; return button == pressed; }
static uint64_t poll_button(int button) {
    pressed = button;
    void *gc = NULL;
    uint64_t b = 0;
''' + block + r'''
    return b;
}
int main(void) {
    /* (SDL2's SDL_CONTROLLER_BUTTON_TOUCHPAD and SDL3's SDL_GAMEPAD_BUTTON_TOUCHPAD are both 20) */
    CHECK(BTN_TOUCHPAD == 20);
    /* (its own bit, past the positions a Switch button can be bound to) */
    CHECK((int)HOS_PAD_TOUCHPAD >= (int)HOS_PAD_N && (int)HOS_PAD_TOUCHPAD < 32);
    CHECK(poll_button(-1) == 0);
    CHECK(poll_button(BTN_TOUCHPAD) == 1ULL << HOS_PAD_TOUCHPAD);
    CHECK(poll_button(BTN_A) == 1ULL << HOS_PAD_SOUTH);
    CHECK(poll_button(16) == 1ULL << HOS_PAD_RPADDLE1);
    CHECK(poll_button(17) == 1ULL << HOS_PAD_LPADDLE1);
    CHECK(poll_button(18) == 1ULL << HOS_PAD_RPADDLE2);
    CHECK(poll_button(19) == 1ULL << HOS_PAD_LPADDLE2);
    printf("PASS: SDL's touchpad click sets its own bit, past the bindable inputs\n");
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="touchpad-menu-") as tmp:
        cpp, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture.exe"
        cpp.write_text(fixture, encoding="utf-8")
        # (the runner finds a C++ compiler; the fixture is C, which its -x c and a C standard compile)
        subprocess.run([a.cxx, "-x", "c", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT), str(cpp),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    # (the menu's, api services/menu_input.rs: the touchpad toggles it as F1 does; its test
    # the_controller_s_button_the_chord_and_the_touchpad runs it)
    rust = (ROOT / "game/crates/api/src/services/menu_input.rs").read_text(encoding="utf-8")
    need(rust, r"let mut toggle = f1 \|\| insert \|\| hit\(pad::TOUCHPAD\)",
         "menu_input.rs: a touchpad click does not open the menu as F1")
    print("PASS: a DualShock 4 / DualSense touchpad click opens the menu as F1")


if __name__ == "__main__":
    main()
