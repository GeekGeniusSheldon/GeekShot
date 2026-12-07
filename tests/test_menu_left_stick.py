"""The left stick moves the Insert menu as the D-pad does.

The Insert menu (gpu/vk/vk_ui.cpp) took its moves from the pads' inputs by position (hos_pad_raw), the D-pad's four bits
only, so a controller player had to reach for the D-pad there while the game's own menus follow the stick. host/nn_hid.c
pads_read now adds the left stick pushed one way as inputs of its own past HOS_PAD_N (HOS_PAD_LS_*), as the right stick's
for the ocarina: the way it leans most once past half its travel, held until that axis comes back under 30 percent, so
a stick resting near the line does not flicker. No control can be bound to them (the binds take 0 to HOS_PAD_N - 1), so
the game and the Controls page never see them. gpu/vk/vk_ui_keys.h pad_ways turns the D-pad and those bits into the
menu's four moves, the stick's only while the menu is open: in play the stick walks Link, and a mod's debug page shown
beside the game must not move with him. Its PadWays keeps every way held, the stick's too, across the menu's opening, so
a stick already pushed as the menu opens (Link walking) is no press until it is let go and pushed again.

pad_left_stick_way is cut out of nn_hid.c and driven (C), pad_ways and PadWays are compiled with vk_api.h's numbers and
driven (C++); where each is called is read. The compilers are run_all.py's, else CC and CXX, else gcc and g++.

    python -I -B tests/test_menu_left_stick.py [--cc CC] [--cxx CXX]
"""
import argparse
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


C_FIXTURE = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "gpu/vk/vk_api.h"
_Static_assert(HOS_PAD_LS_UP >= HOS_PAD_N && HOS_PAD_LS_RIGHT < HOS_PAD_RS_UP, "the left stick's ways past the binds, before the right stick's");
_Static_assert(HOS_PAD_LS_DOWN == HOS_PAD_LS_UP + 1 && HOS_PAD_LS_LEFT == HOS_PAD_LS_UP + 2 && HOS_PAD_LS_RIGHT == HOS_PAD_LS_UP + 3, "up, down, left, right");
_Static_assert((HOS_PAD_LS_MASK & HOS_PAD_RS_MASK) == 0 && !(HOS_PAD_LS_MASK >> HOS_PAD_TOUCHPAD & 1), "bits of their own");
@CUT@
static const char *name(uint64_t way) {
    return way == 0 ? "none" : way == 1ULL << HOS_PAD_LS_UP ? "up" : way == 1ULL << HOS_PAD_LS_DOWN ? "down"
         : way == 1ULL << HOS_PAD_LS_LEFT ? "left" : way == 1ULL << HOS_PAD_LS_RIGHT ? "right" : "several";
}
static int failed;
static uint64_t expect(int32_t x, int32_t y, uint64_t held, uint64_t want, const char *why) {
    const uint64_t got = pad_left_stick_way(x, y, held);
    if (got != want) {
        fprintf(stderr, "(%ld, %ld) with %s held gave %s, wanted %s: %s\n", (long)x, (long)y, name(held), name(got), name(want), why);
        failed = 1;
    }
    return got;
}
int main(void) {
    const uint64_t up = 1ULL << HOS_PAD_LS_UP, down = 1ULL << HOS_PAD_LS_DOWN, left = 1ULL << HOS_PAD_LS_LEFT,
                   right = 1ULL << HOS_PAD_LS_RIGHT;
    expect(0, 0, 0, 0, "at rest");
    expect(0, 32767, 0, up, "pushed up (y is up, as the game has it)");
    expect(0, -32767, 0, down, "pushed down");
    expect(-32767, 0, 0, left, "pushed left");
    expect(32767, 0, 0, right, "pushed right");
    expect(0, 16000, 0, 0, "short of half its travel");
    expect(0, 17000, 0, up, "past half its travel");
    expect(30000, 12000, 0, right, "the way it leans most");
    expect(-12000, -30000, 0, down, "the way it leans most");
    expect(0, 12000, up, up, "held: still past 30 percent");
    expect(0, 9000, up, 0, "held: back under 30 percent");
    expect(15000, 15000, up, up, "held: a stick drifting toward the diagonal keeps its way");
    expect(30000, 2000, up, right, "held: turned the other way");
    expect(0, -12000, up, 0, "held up, now a little down: neither");
    expect(0, -20000, up, down, "held up, now down past half");
    /* a stick swept up from rest and back, a read every few ms: one press, held, let go once */
    uint64_t held = 0;
    int presses = 0;
    for (int i = 0; i <= 40; i++) {
        const int32_t y = (int32_t)(i <= 20 ? i : 40 - i) * 1600;
        const uint64_t now = pad_left_stick_way(0, y, held);
        presses += (now & ~held) != 0;
        held = now;
    }
    if (presses != 1 || held) fprintf(stderr, "a sweep up and back pressed %d times, ended %s\n", presses, name(held)), failed = 1;
    return failed;
}
'''

CXX_FIXTURE = r'''#include "gpu/vk/vk_ui_keys.h"
#include "gpu/vk/vk_api.h"
#include <cstdio>
using namespace mkwvk::ui_keys;
static_assert(kUp == HOS_PAD_UP && kDown == HOS_PAD_DOWN && kLeft == HOS_PAD_LEFT && kRight == HOS_PAD_RIGHT, "the D-pad");
static_assert(kStickUp == HOS_PAD_LS_UP && kStickDown == HOS_PAD_LS_DOWN && kStickLeft == HOS_PAD_LS_LEFT &&
              kStickRight == HOS_PAD_LS_RIGHT, "the left stick's ways");
static int failed;
static void expect(uint32_t raw, bool menu, uint32_t want, const char* why) {
    const uint32_t got = pad_ways(raw, menu);
    if (got != want) std::fprintf(stderr, "pad_ways(0x%08x, %d) = 0x%x, wanted 0x%x: %s\n", raw, menu, got, want, why), failed = 1;
}
int main() {
    // (the moves: bit 0 up, 1 down, 2 left, 3 right)
    expect(0, true, 0, "nothing held");
    expect(1u << HOS_PAD_UP, true, 1, "the D-pad up");
    expect(1u << HOS_PAD_RIGHT, false, 8, "the D-pad right, a debug page in play");
    expect(1u << HOS_PAD_LS_UP, true, 1, "the left stick up, the menu open");
    expect(1u << HOS_PAD_LS_DOWN, true, 2, "the left stick down, the menu open");
    expect(1u << HOS_PAD_LS_LEFT, true, 4, "the left stick left, the menu open");
    expect(1u << HOS_PAD_LS_RIGHT, true, 8, "the left stick right, the menu open");
    expect(1u << HOS_PAD_LS_UP, false, 0, "the left stick in play is Link's, not a debug page's");
    expect(1u << HOS_PAD_LS_UP | 1u << HOS_PAD_UP, true, 1, "both up: one move");
    expect(HOS_PAD_RS_MASK | 1u << HOS_PAD_SOUTH | 1u << HOS_PAD_LSTICK, true, 0, "the right stick, A, the stick's click: no move");
    // (present by present: the moves pressed, and held for the repeats)
    struct Step { uint32_t raw; bool menu; uint32_t pressed, down; const char* why; };
    const uint32_t up = 1u << HOS_PAD_LS_UP, dpad_up = 1u << HOS_PAD_UP;
    const Step steps[] = {
        {up, false, 0, 0, "Link walks up, the menu closed: no move"},
        {up, true, 0, 1, "the menu opens with the stick still up: held, not pressed (no move, so no repeats)"},
        {up, true, 0, 1, "still held"},
        {0, true, 0, 0, "let go"},
        {up, true, 1, 1, "pushed again: one move"},
        {up, true, 0, 1, "held: no second press (the repeats are HeldRepeats')"},
        {0, true, 0, 0, "let go"},
        {dpad_up, false, 1, 1, "the D-pad, a debug page in play: a move"},
        {dpad_up | up, true, 0, 1, "the D-pad held through the opening, the stick pushed too: still the one hold"},
        {up, true, 0, 1, "the D-pad let go, the stick still up: the same hold"},
    };
    PadWays w;
    for (const Step& s : steps) {
        uint32_t down = 0;
        const uint32_t pressed = w.tick(s.raw, s.menu, &down);
        if (pressed != s.pressed || down != s.down)
            std::fprintf(stderr, "PadWays: pressed 0x%x held 0x%x, wanted 0x%x and 0x%x: %s\n", pressed, down, s.pressed, s.down, s.why), failed = 1;
    }
    return failed;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or "gcc")
    p.add_argument("--cxx", default=os.environ.get("CXX") or "g++")
    a = p.parse_args()
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    keys = (ROOT / "gpu" / "vk" / "vk_ui_keys.h").read_text(encoding="utf-8")
    ui = (ROOT / "gpu" / "vk" / "vk_ui.cpp").read_text(encoding="utf-8")

    check("HOS_PAD_LS_UP" in api and "static uint64_t pad_left_stick_way(" in hid and "pad_ways(" in keys,
          "the left stick is no input of the Insert menu's: host/nn_hid.c reads it into no direction "
          "(no HOS_PAD_LS_* in gpu/vk/vk_api.h), and gpu/vk/vk_ui.cpp moves on the D-pad's bits alone")

    # (the binds take 0 to HOS_PAD_N - 1, the Rust copies' PAD_N too: the stick's ways are no control's input)
    n = re.search(r"HOS_PAD_LPADDLE2, HOS_PAD_N", api)
    check(n is not None, "gpu/vk/vk_api.h: HOS_PAD_N no longer follows HOS_PAD_LPADDLE2")
    for rs in ("game/crates/binds/src/lib.rs", "game/crates/host-sys/src/bindings.rs"):
        check("pub const PAD_N: i32 = 21;" in (ROOT / rs).read_text(encoding="utf-8"),
              rs + ": PAD_N is not 21, the binds could take the stick's ways (check HOS_PAD_LS_* in vk_api.h)")

    # (pads_read adds the way to the pads' inputs it publishes for the menu, from the stick it read, the way held before
    # being the last published one's)
    pads = block(hid, "static void pads_read(")
    way = pads.find("raw |= pad_left_stick_way(s[0], s[1], (uint64_t)(uint32_t)pad_raw_now & HOS_PAD_LS_MASK);")
    check(way >= 0 and way < pads.index("InterlockedExchange(&pad_raw_now, (LONG)raw);"),
          "host/nn_hid.c pads_read does not add the left stick's way to pad_raw_now")
    # (the menu's moves are pad_ways', the stick's while the menu is open)
    check("const uint32_t way_press = menu_ways.tick(raw, modal, &ways);" in ui and
          "pad_repeats[i].tick(pressed, (ways >> i & 1) != 0, now)" in ui,
          "gpu/vk/vk_ui.cpp does not move the menu on PadWays (the D-pad, and the left stick while the menu is open)")

    with tempfile.TemporaryDirectory(prefix="menu-left-stick-") as tmp:
        c, cexe = Path(tmp) / "stick.c", Path(tmp) / "stick"
        c.write_text(C_FIXTURE.replace("@CUT@", block(hid, "static uint64_t pad_left_stick_way(")), encoding="utf-8")
        split = lambda cmd: shlex.split(cmd, posix=os.name != "nt")   # (a command with arguments, such as "ccache gcc")
        subprocess.run([*split(a.cc), "-std=c11", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT), str(c), "-o", str(cexe)],
                       check=True)
        check(subprocess.run([str(cexe)]).returncode == 0, "host/nn_hid.c pad_left_stick_way (above)")
        cpp, xexe = Path(tmp) / "ways.cpp", Path(tmp) / "ways"
        cpp.write_text(CXX_FIXTURE, encoding="utf-8")
        subprocess.run([*split(a.cxx), "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT), str(cpp), "-o", str(xexe)],
                       check=True)
        check(subprocess.run([str(xexe)]).returncode == 0, "gpu/vk/vk_ui_keys.h pad_ways (above)")
    print("ok: the left stick moves the Insert menu as the D-pad does, and only while it is open")


if __name__ == "__main__":
    main()
