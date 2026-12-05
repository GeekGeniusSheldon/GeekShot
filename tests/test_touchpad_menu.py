"""Clicking a DualShock 4's or DualSense's touchpad opens the Insert menu, as F1 does.

SDL numbers the touchpad click button 20 (SDL_CONTROLLER_BUTTON_TOUCHPAD in SDL2, SDL_GAMEPAD_BUTTON_TOUCHPAD in SDL3),
past the buttons host/pad_sdl.c reads for the game. Its poll turns that button into HOS_PAD_TOUCHPAD, and
the menu (api services/menu_input.rs) toggles with it as with F1 when it is the Controller menu button: the menu opens,
and closes again, as the key does. The touchpad is not one of the inputs the Controls page binds, so its bit is past
HOS_PAD_N. Under the row's other choices the click does nothing (#2623): menu_input's own test
the_touchpad_opens_it_only_as_the_controller_s_button runs that (cargo test -p api menu_input); this checks
that game/mods/interface/mod.toml's row offers Touchpad as its fifth choice, value 4, the one menu_input.rs reads.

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

    # (#2623) the row offers it: its fifth and last choice, value 4, is Touchpad (menu_input.rs's
    # the_touchpad_opens_it_only_as_the_controller_s_button runs the menu under each value)
    toml = (ROOT / "game/mods/interface/mod.toml").read_text(encoding="utf-8")
    m = re.search(r'^\[\[settings\]\]\nid = "controller_menu_button"\n(.*?)(?=^\[\[settings\]\]|\Z)', toml, re.M | re.S)
    if not m:
        raise SystemExit("FAIL: mod.toml: no controller_menu_button row")
    o = re.search(r"^options = \[(.*?)\]$", m.group(1), re.M | re.S)
    if not o:
        raise SystemExit("FAIL: mod.toml: Controller menu button has no options line")
    choices = re.findall(r'"([^"]*)"', o.group(1))
    if choices != ["None", "Home", "Back left (GL)", "Back right (GR)", "Touchpad"]:
        raise SystemExit("FAIL: mod.toml: Controller menu button does not offer Touchpad as its fifth choice: %r" % choices)
    print("PASS: Controller menu button offers Touchpad, value 4")


if __name__ == "__main__":
    main()
