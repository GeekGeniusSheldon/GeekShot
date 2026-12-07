"""The mouse as the right stick (host/nn_hid.c's mouse_stick) swaps left and right with the menu's Invert mouse horizontal
(option 61), as it swaps up and down with its Invert mouse vertical (option 8).

mouse_stick and what it calls (the panning's move and tick, the set-up) are cut out of the source and compiled with
stand-ins for the mouse, the clock and the menu's options. A movement to the right pushes the stick right (x > 0) and one
toward the player pushes it down (y < 0: the stick's y points up). Each row turns its own direction around and leaves the
other, while the mouse pans the camera and while it points (L held: the ability wheel), where the vertical row already
applied. It is the path the mouse takes with Mouse camera As the stick, and with Native whenever the game takes the right
stick for its own use (a lock-on, the bow's aim, a menu).
Over the item carousel the motion leaves the stick at rest, and it and the wheel press D-pad Left and Right through one
scheduler.

python -I -B tests/test_mouse_stick.py [--cc clang]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}"]

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between, block  # noqa: E402
from compiler_command import compiler_command, parse_compiler  # noqa: E402
from area_settings import HOS_SETTING_C  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
STEPS = "/* (the item carousel's steps)"
# (env_on, the switches' rule, before the code cut out of the source: gpu/vk/compat/longshot_env.h)
ENV_ON_H = str(ROOT / "gpu" / "vk" / "compat" / "longshot_env.h")

BEFORE = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
double hos_mouse_sens;
const char *hos_user_dir = "no-such-folder";   /* (no mouse_sens.txt there: the sensitivity stays 1) */
static int sens_from_file;
static int64_t clock_ns = 1000000000LL;
static int64_t hos_now_ns(void) { return clock_ns; }
static int32_t move_x, move_y;
static int captured = 1, menu_invert, menu_invert_x, menu_items = 1;   /* (the last: Controls' Mouse turns items) */
#include <pthread.h>
typedef pthread_mutex_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_MUTEX_INITIALIZER
static void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_mutex_lock(l); }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_mutex_unlock(l); }
enum { B_LEFT = 12, B_RIGHT = 14 };
static int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "invert_mouse_vertical") ? menu_invert : !strcmp(field, "invert_mouse_horizontal") ? menu_invert_x
         : !strcmp(field, "mouse_item_choice") ? menu_items : otherwise;
}
static int hos_mouse_take(int32_t *dx, int32_t *dy) { *dx = move_x, *dy = move_y; move_x = move_y = 0; return captured; }
static int pointer_held;   /* (host/pad_mods.c: a mod's pointer capture has the mouse) */
static int hos_pointer_held(void) { return pointer_held; }
static void mouse_sens_keys(void) {}
static int row_shown;   /* (the item carousel shown) */
int hos_mouse_item_choice(void) { return row_shown; }
"""

AFTER = r"""
static int fails;
static int32_t rx, ry;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (stick %d %d)\n", __LINE__, #c, (int)rx, (int)ry); fails++; } } while (0)
/* one movement of the captured mouse, read 10 ms after the last read; the deflection held from the read before is let go
   first (a read while the mouse is not captured centres the stick) */
static void moved(int32_t dx, int32_t dy, int pointing) {
    captured = 0;
    clock_ns += MOUSE_TICK_NS;
    mouse_stick(&rx, &ry, pointing);
    captured = 1;
    move_x = dx, move_y = dy;
    clock_ns += MOUSE_TICK_NS;
    rx = ry = 0;
    if (!mouse_stick(&rx, &ry, pointing)) printf("FAIL: the captured mouse gave no stick\n"), fails++;
}
#ifdef HAVE_ITEM_STEPS
#define LEFT (1ULL << B_LEFT)
#define RIGHT (1ULL << B_RIGHT)
static uint64_t row(void) { return item_choice_buttons(1, 1, clock_ns); }
static void later(void) { clock_ns += ITEM_STEP_NS; }
static void closed(void) { later(); item_choice_buttons(0, 0, clock_ns); later(); }
static int64_t race_ns;
static uint64_t race_bits[8];
static void *race(void *i) { race_bits[(intptr_t)i] = item_choice_buttons(1, 1, race_ns); return NULL; }
static void steps(void) {
    row_shown = 1;
    closed();
    /* a step of motion presses once, for ITEM_PRESS_NS, however far the flick */
    moved(5000, 0, 1);
    CHECK(row() == RIGHT);
    clock_ns += ITEM_PRESS_NS - 1; CHECK(row() == RIGHT);
    clock_ns += 1; CHECK(row() == 0);
    /* a flick while the step slides leaves nothing to come once the mouse has stopped */
    item_choice_motion(1500, clock_ns);
    later(); CHECK(row() == 0);
    later(); CHECK(row() == 0);
    /* less than a step waits for more */
    item_choice_motion(-ITEM_STEP_COUNTS / 2, clock_ns); CHECK(row() == 0);
    item_choice_motion(-ITEM_STEP_COUNTS / 2, clock_ns); CHECK(row() == LEFT);
    closed();
    menu_invert_x = 1; moved(ITEM_STEP_COUNTS, 0, 1); CHECK(row() == LEFT); menu_invert_x = 0;
    closed();
    menu_invert_x = 1; moved(INT32_MIN, 0, 1); CHECK(row() == RIGHT); menu_invert_x = 0;   /* (negated as a double) */
    closed();
    menu_items = 0; moved(5000, 0, 1); CHECK(row() == 0); menu_items = 1;
    closed();
    /* partial motion does not outlive the row or the mouse */
    item_choice_motion(100, clock_ns); item_choice_buttons(0, 0, clock_ns);
    item_choice_motion(20, clock_ns); CHECK(row() == 0);
    closed();
    item_choice_motion(100, clock_ns); item_choice_buttons(1, 0, clock_ns);
    item_choice_motion(20, clock_ns); CHECK(row() == 0);
    closed();
    /* a row closed ends its press at once */
    item_choice_motion(200, clock_ns); CHECK(row() == RIGHT);
    CHECK(item_choice_buttons(0, 0, clock_ns) == 0); CHECK(row() == 0);
    closed();
    /* nothing from no motion, or from a motion that is no number */
    item_choice_motion(0, clock_ns); item_choice_motion(0.0 / 0.0, clock_ns); item_choice_motion(1.0 / 0.0, clock_ns);
    CHECK(row() == 0);
    closed();
    /* the wheel and the motion share the scheduler: each notch its own press and release, before the motion */
    for (int way = -1; way <= 1; way += 2) {   /* (a notch toward the player, -1, is to the right) */
        const uint64_t wheel_way = way < 0 ? RIGHT : LEFT, other = way < 0 ? LEFT : RIGHT;
        hos_mouse_item_wheel(2 * way);
        CHECK(row() == wheel_way);
        item_choice_motion(way < 0 ? -500 : 500, clock_ns);   /* (the other way, during the press: dropped) */
        CHECK(row() == wheel_way);
        clock_ns += ITEM_PRESS_NS; CHECK(row() == 0);
        clock_ns += ITEM_STEP_NS - ITEM_PRESS_NS; CHECK(row() == wheel_way);
        later(); CHECK(row() == 0);
        item_choice_motion(way < 0 ? -500 : 500, clock_ns); hos_mouse_item_wheel(way);
        CHECK(row() == wheel_way);
        later(); CHECK(row() != other);
        closed();
    }
    /* opposite notches on separate menu ticks, within a press: both, in order */
    hos_mouse_item_wheel(-1); CHECK(row() == RIGHT);
    hos_mouse_item_wheel(-1); hos_mouse_item_wheel(1);
    later(); CHECK(row() == RIGHT);
    later(); CHECK(row() == LEFT);
    closed();
    /* the mouse lost ends a press of the motion's at once, not one of the wheel's */
    item_choice_motion(200, clock_ns); CHECK(row() == RIGHT);
    CHECK(item_choice_buttons(1, 0, clock_ns) == 0); CHECK(row() == 0);
    closed();
    hos_mouse_item_wheel(1); CHECK(item_choice_buttons(1, 0, clock_ns) == LEFT);
    closed();
    hos_mouse_item_wheel(-100);
    int presses = 0;
    for (int i = 0; i < 20; i++, later()) presses += row() == RIGHT;
    CHECK(presses == ITEM_WHEEL_MOST);
    closed();
    /* reads at once from several threads: one step is taken once */
    for (int round = 0; round < 200; round++) {
        item_choice_motion(ITEM_STEP_COUNTS, clock_ns);
        race_ns = clock_ns;
        pthread_t th[8];
        for (int i = 0; i < 8; i++) pthread_create(&th[i], NULL, race, (void *)(intptr_t)i);
        for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
        for (int i = 0; i < 8; i++) CHECK(race_bits[i] == RIGHT);
        later(); CHECK(row() == 0);
        later();
    }
}
#endif
int main(void) {
    for (int pointing = 0; pointing <= 1; pointing++) {
        menu_invert = menu_invert_x = 0;
        moved(100, 0, pointing);
        CHECK(rx > 0 && ry == 0);   /* right: the stick goes right */
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry < 0);   /* toward the player: the stick goes down */
        menu_invert = 1;   /* the menu's Invert mouse vertical: up and down only */
        moved(100, 0, pointing);
        CHECK(rx > 0 && ry == 0);
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry > 0);
        menu_invert = 0, menu_invert_x = 1;   /* the menu's Invert mouse horizontal: left and right only */
        moved(100, 0, pointing);
        CHECK(rx < 0 && ry == 0);
        moved(-100, 0, pointing);
        CHECK(rx > 0 && ry == 0);
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry < 0);
        menu_invert = 1;   /* both rows */
        moved(100, 100, pointing);
        CHECK(rx < 0 && ry > 0);
    }
    /* a mod's pointer capture holds the mouse: its movement is left for the mod, and the stick eases back to rest */
    menu_invert = menu_invert_x = 0;
    moved(100, 0, 0);
    pointer_held = 1;
    move_x = 100, move_y = 0;
    for (int i = 0; i < 100; i++) clock_ns += MOUSE_TICK_NS, mouse_stick(&rx, &ry, 0);
    CHECK(move_x == 100);
    CHECK(rx == 0 && ry == 0);
    pointer_held = 0;
    /* the motion over the item row leaves the pointing stick at rest: when its frames pause for a moment (the 100 ms of
       hos_mouse_item_choice ran out), no held push comes through to turn it */
    row_shown = 1;
    moved(5000, 0, 1);
    row_shown = 0, clock_ns += MOUSE_TICK_NS;
    mouse_stick(&rx, &ry, 1);
    CHECK(rx == 0 && ry == 0);
#ifdef HAVE_ITEM_STEPS
    steps();
#endif
    if (!fails) printf("PASS\n");
    return fails != 0;
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=None)
    args = parser.parse_args()
    cc = parse_compiler(args.cc) if args.cc else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    cut = "\n".join((
        between(hid, "enum { MOUSE_TICK_NS", "/* (game-core's menus.rs) A drag"),   # the panning: its move and its tick
        between(hid, "static int invert = -1;", "static void mouse_setup(void)"),
        block(hid, "static void mouse_setup(void)"),
        # (absent before the carousel's steps: the leak's case alone runs there)
        between(hid, STEPS, "/* (end of the item carousel's steps) */") if STEPS in hid else "",
        block(hid, "static int mouse_stick("),
    ))
    with tempfile.TemporaryDirectory(prefix="longshot-mouse-stick-") as tmp:
        tmp = Path(tmp)
        (tmp / "t.c").write_text(BEFORE + HOS_SETTING_C + cut + AFTER, encoding="utf-8")
        binary = tmp / "t.exe"
        build = subprocess.run(cc + (["-DHAVE_ITEM_STEPS"] if STEPS in hid else []) + ["-std=gnu11", "-pthread", "-include", ENV_ON_H, "-Wall", "-O1", "-g", str(tmp / "t.c"),
                                "-o", str(binary), "-lm"], text=True, capture_output=True)
        if build.returncode:
            raise SystemExit("the cut of host/nn_hid.c does not compile:\n" + build.stderr)
        env = {k: v for k, v in os.environ.items() if not k.startswith("HOS_MOUSE_")}
        for name, argv, run_env in (("the menu's rows", [], env),):
            run = subprocess.run([str(binary)] + argv, text=True, capture_output=True, timeout=30, env=run_env)
            if run.returncode:
                raise SystemExit("%s: %s" % (name, (run.stdout + run.stderr).strip()))
    print("PASS: each mouse inversion turns its own direction of the stick around")


if __name__ == "__main__":
    main()
