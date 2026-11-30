"""The Insert menu's confirm and back on a controller: the buttons the Switch's A and B are bound to (gpu/vk/vk_menu_keys.h),
so A opens a page and B goes back as in the game. A Pro Controller's A (the right face button, the Nintendo layout's default)
went back instead of opening the debug tools, Motion or Controls.

The mapping is compiled and run for each layout preset's A and B (host/nn_hid.c's defaults: Nintendo, Xbox / PC, Swap Face)
and for bindings the menu cannot use. Then gpu/vk/vk_menu.cpp is checked for how menu_tick uses it: the pad's confirm and back
are those positions (press[7], press[5]), and RX_VK_MENU_SCRIPT's PADS/PADE/PADW/PADN go through the same mapping (the
pages and their links are the menu system mod's now, game/mods/menu, whose tests check them).
The Menu shortcut row is system/interface's declaration (#2434 f): Insert or F1, F1 only, Insert, F1 or Esc, the last
by default, so Esc opens a closed menu as a PC game's pause menu, without that press also going back a page (menu_tick's
Esc block, read from the source); an options file from before options_version 5 wrote Insert or F1, the default then,
and loads as Insert, F1 or Esc (longshot-game options_store.rs migrate, whose test
an_older_files_values_move_as_the_renderer_moved_them runs it).

    python -I -B tests/test_menu_keys.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from menu_model_fixture import menu_sources  # noqa: E402
from area_settings import setting  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''#include "gpu/vk/vk_menu_keys.h"
#include "gpu/vk/vk_menu_hit.h"
#include "gpu/vk/monitor_choice.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <initializer_list>
#include <mutex>
#include <cstdarg>
#include <string>
#include <vector>
#include <cerrno>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif
// API_ENUMS
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace mkwvk::menu_keys;
namespace monitor_choice = mkwvk::monitor_choice;
static void expect(int a, int b, int confirm, int back, int line) {
    int c = -9, k = -9;
    confirm_back(a, b, &c, &k);
    if (c != confirm || k != back) {
        std::fprintf(stderr, "FAIL:%d A at %d, B at %d: confirm %d back %d, wanted %d and %d\n", line, a, b, c, k, confirm, back);
        std::exit(1);
    }
}
int main(int argc, char** argv) {
    (void)argc, (void)argv;
    expect(kEast, kSouth, kEast, kSouth, __LINE__);    // (Nintendo, the default: A right, B bottom)
    expect(kSouth, kEast, kSouth, kEast, __LINE__);    // (Xbox / PC)
    expect(kWest, kNorth, kWest, kNorth, __LINE__);    // (bound by hand elsewhere on the face)
    expect(-1, -1, kSouth, kEast, __LINE__);           // (none: the bottom confirms, the right goes back)
    expect(9, 10, kSouth, kEast, __LINE__);            // (shoulders: the menu's own tabs, not usable)
    expect(kEast, -1, kEast, kSouth, __LINE__);        // (A usable alone: B the other of the two)
    expect(-1, kSouth, kSouth, kEast, __LINE__);       // (B on the default confirm: moved off it)
    expect(kNorth, kNorth, kNorth, kEast, __LINE__);   // (both on one button: B moved off it)
    for (int a = -1; a < 12; a++)
        for (int b = -1; b < 12; b++) {
            int c, k;
            confirm_back(a, b, &c, &k);
            CHECK(c >= kSouth && c <= kNorth && k >= kSouth && k <= kNorth && c != k);
            const int clear = paste(c, k);
            CHECK(clear >= kSouth && clear <= kNorth && clear != c && clear != k);
        }
    CHECK(paste(kEast, kSouth) == kNorth);
    CHECK(paste(kNorth, kEast) == kWest);
    CHECK(paste(kNorth, kWest) == kEast);
    CHECK(dot(kSouth) == 3 && dot(kEast) == 1 && dot(kWest) == 2 && dot(kNorth) == 0);
    std::printf("PASS: confirm and back follow A and B\n");
}
'''


def need(text, pattern, what):
    if not re.search(pattern, text, re.S):
        raise SystemExit("FAIL: vk_menu.cpp: " + what)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    menu = menu_sources()   # (vk_menu.cpp and its modules' rows, #1633)
    api = (ROOT / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    # The public header pulls in C-only NVN assertions; use its real enums as test_pad_layout does.
    enums = [re.search(r"enum \{ " + first + r"\b.*?\};", api, re.S).group(0)
             for first in ("HOS_SW_A", "HOS_KEY_MOVE_UP", "HOS_OPT_HOLD_TOGGLE", "HOS_OPT_SPRINT_TOGGLE", "HOS_BIND_PAD",
                           "HOS_MOUSE_LEFT")]
    enums.append(re.search(r"typedef struct MkwVkPointer \{.*?\} MkwVkPointer;", api, re.S).group(0))
    # (what take_key_press gives, and whether a press counts: the control bridge's whatever has the focus)
    enums.append(re.search(r"enum \{ MKW_VK_KEY_PRESS_OWN\b.*?\};", api, re.S).group(0))
    tick = menu[menu.index("void menu_tick() {"):]
    row = setting("menu_shortcut")
    if not row or row.get("options") != ["Insert or F1", "F1 only", "Insert, F1 or Esc"] or row.get("default") != 2 or \
            row["place"]["tab"] != "controls" or not row.get("presetExempt"):
        raise SystemExit("FAIL: the Menu shortcut row is not Insert or F1, F1 only, Insert, F1 or Esc (the default), on the "
                         "Controls tab, outside the presets")
    store = (ROOT / "game/crates/longshot-game/src/options_store.rs").read_text(encoding="utf-8")
    if 'if version < 5 && matches!(values.get("menu_shortcut"), Some(Saved::Int(0))) {' not in store:
        raise SystemExit("FAIL: options_store.rs: the game does not move an older file's Insert or F1 to Insert, F1 or Esc")
    fixture = FIXTURE.replace("// API_ENUMS", "\n".join(enums))
    with tempfile.TemporaryDirectory(prefix="menu-keys-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture"
        cpp.write_text(fixture, encoding="utf-8")
        # (_CRT_SECURE_NO_WARNINGS: the MSVC CRT's fopen deprecation, as the game's own Windows build passes)
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-D_CRT_SECURE_NO_WARNINGS", "-I" + str(ROOT), str(cpp),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    # (Insert, F1 or Esc: Esc on a closed menu opens it, and that press does not also go back a page)
    need(tick, r"const bool esc_opens = opts\.menu_shortcut == 2 && press\[5\] && !open_now\.load\(\);\s*"
               r"if \(esc_opens\) press\[5\] = false;", "Esc does not open a closed menu with the Esc shortcut")
    need(tick, r"\} else if \(press\[0\] \|\| press\[6\] \|\| esc_opens\) \{\s*open_now = !open_now\.load\(\)",
         "the Esc shortcut's press does not open the menu")
    # (the pad: confirm and back from A's and B's bindings, every tick, not fixed positions)
    need(tick, r"menu_keys::confirm_back\(host->binding\(HOS_BIND_PAD, HOS_SW_A, 0\), host->binding\(HOS_BIND_PAD, HOS_SW_B, 0\)",
         "confirm and back are not taken from A's and B's bindings")
    need(tick, r"press\[5\] \|= pad\(pad_back\)", "the pad's back is not B's button")
    need(tick, r"press\[7\] \|= pad\(pad_confirm\)", "the pad's confirm is not A's button")
    if re.search(r"press\[[57]\] \|= pad\(HOS_PAD_(SOUTH|EAST)\)", tick):
        raise SystemExit("FAIL: vk_menu.cpp: a fixed face button still confirms or goes back")
    need(tick, r'"PADS", "PADE", "PADW", "PADN".*?press\[5\] \|= p == pad_back, press\[7\] \|= p == pad_confirm',
         "RX_VK_MENU_SCRIPT's pad presses do not go through the same mapping")
    print("PASS: A and B, Enter and Esc open, leave and close the menu")


if __name__ == "__main__":
    main()
