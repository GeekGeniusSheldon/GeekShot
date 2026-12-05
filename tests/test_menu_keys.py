"""UI's confirm and back on a controller are the buttons the Switch's A and B are bound to (gpu/vk/vk_ui_keys.h), and a
held key or D-pad direction repeats. The mapping and the repeats are compiled and run.

The Insert menu's own keys and buttons (opening and closing, Esc, the permission prompt, the compact key, the test
script) are the game's: api services/menu_input.rs, tested there. Checked here besides: the Menu shortcut row's
declaration, an older options file's value, and that the window records a key's press only when the Keyboard row allows
it then (a controller hot-plugged before the menu's frame loses no allowed press, nor replays a refused one).
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from area_settings import setting  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''#include "gpu/vk/vk_ui_keys.h"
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
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace mkwvk::ui_keys;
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
        }
    {   // (a held key repeats: after 0.35 s, 12 a second, 30 a second once held 1.5 s)
        HeldRepeats r;
        const int64_t ms = 1000000;
        CHECK(!r.tick(true, true, 1000 * ms) && !r.tick(false, true, 1349 * ms) && r.tick(false, true, 1350 * ms));
        CHECK(!r.tick(false, true, 1432 * ms) && r.tick(false, true, 1433 * ms));
        CHECK(r.tick(false, true, 2600 * ms) && !r.tick(false, true, 2632 * ms) && r.tick(false, true, 2633 * ms));
        CHECK(!r.tick(false, false, 2700 * ms) && !r.tick(false, true, 4000 * ms));   // (let go; held with no press taken)
        CHECK(!r.tick(true, false, 5000 * ms) && !r.tick(false, true, 6000 * ms));    // (tapped between two presents)
    }
    std::printf("PASS: confirm and back follow A and B\n");
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    row = setting("menu_shortcut")
    if not row or row.get("options") != ["Insert or F1", "F1 only", "Insert, F1 or Esc"] or row.get("default") != 2 or \
            row["place"]["tab"] != "controls" or not row.get("presetExempt"):
        raise SystemExit("FAIL: the Menu shortcut row is not Insert or F1, F1 only, Insert, F1 or Esc (the default), on the "
                         "Controls tab, outside the presets")
    store = (ROOT / "game/crates/longshot-game/src/options_store.rs").read_text(encoding="utf-8")
    if 'if version < 5 && matches!(values.get("menu_shortcut"), Some(Saved::Int(0))) {' not in store:
        raise SystemExit("FAIL: options_store.rs: the game does not move an older file's Insert or F1 to Insert, F1 or Esc")
    with tempfile.TemporaryDirectory(prefix="menu-keys-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture"
        cpp.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT), str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    ui = (ROOT / "gpu/vk/vk_ui.cpp").read_text(encoding="utf-8")
    if not re.search(r"take_keys\(in, keys\);\s*repeat_keys\(in, keys, front, now\);", ui):
        raise SystemExit("FAIL: vk_ui.cpp: the hosted page's held keys do not repeat")
    win = (ROOT / "host/display.c").read_text(encoding="utf-8")
    if "if (first && (counts || way_out)) hos_vk_note_key_press((unsigned)wp);" not in win:
        raise SystemExit("FAIL: display.c: the window does not record presses under the policy of their own moment")
    print("PASS: A and B confirm and go back, held keys repeat")


if __name__ == "__main__":
    main()
