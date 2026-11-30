"""The Aspect ratio's default for options saved before it (host/hos_wide_size.h hos_aspect_on), game-free.

An options file from before options_version 6 wrote ultrawide=0, the 16:9 that was the default then, whether chosen or not.
On a screen narrower than 16:9 (16:10, the Steam Deck's 1280x800, 4:3) that moves to the monitor's shape, where 16:9 only adds
bars; an ultrawide keeps its 16:9, and a file from version 6 on keeps whichever it says. No ultrawide= line is the monitor's
shape. host/hos_main.c starts the game with hos_aspect_on, and the game's options file moves the row by what the host
started with (longshot-game options_store.rs migrate, whose test an_older_files_16_9_moves_on_a_screen_narrower_than_16_9_alone
runs it), so the two agree on Linux too. With HOS_ASPECT set (a debugging switch host/hos_main.c takes instead of the file)
the row does not move: the shape the host started with is the switch's, not the move's.

    python -I -B tests/test_aspect_default.py [--cc gcc]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "host/hos_wide_size.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
int main(void) {
    /* no ultrawide= line: the monitor's shape, on any screen */
    CHECK(hos_aspect_on(-1, 0, 1920, 1080) == 1 && hos_aspect_on(-1, 5, 3440, 1440) == 1 && hos_aspect_on(-1, 4, 0, 0) == 1);
    /* the monitor's shape saved: kept */
    CHECK(hos_aspect_on(1, 4, 1280, 800) == 1 && hos_aspect_on(1, 5, 3440, 1440) == 1);
    /* an older file's 16:9 (no options_version, or 2 to 5) */
    for (int v = 0; v <= 5; v++) {
        CHECK(hos_aspect_on(0, v, 1280, 800) == 1);    /* the Steam Deck, 16:10 */
        CHECK(hos_aspect_on(0, v, 1920, 1200) == 1);   /* 16:10 */
        CHECK(hos_aspect_on(0, v, 2560, 1600) == 1);   /* 16:10 */
        CHECK(hos_aspect_on(0, v, 1024, 768) == 1);    /* 4:3 */
        CHECK(hos_aspect_on(0, v, 1280, 1024) == 1);   /* 5:4 */
        CHECK(hos_aspect_on(0, v, 1920, 1080) == 0);   /* 16:9: nothing to move */
        CHECK(hos_aspect_on(0, v, 1366, 768) == 0);    /* 16:9 within 1%, as host/hos_main.c takes it */
        CHECK(hos_aspect_on(0, v, 3440, 1440) == 0);   /* an ultrawide keeps its 16:9 */
        CHECK(hos_aspect_on(0, v, 5120, 1440) == 0);
        CHECK(hos_aspect_on(0, v, 1080, 1920) == 0);   /* taller than wide: the game's own picture either way */
        CHECK(hos_aspect_on(0, v, 0, 0) == 0);         /* no screen size */
    }
    /* a file saved from version 6 on: its 16:9 was chosen */
    CHECK(hos_aspect_on(0, 6, 1280, 800) == 0 && hos_aspect_on(0, 7, 1024, 768) == 0);
    puts("PASS: an older file's 16:9 moves to the monitor's shape on screens narrower than 16:9 only");
    return 0;
}
'''


def need(text, pattern, why):
    if not re.search(pattern, text, re.S):
        raise SystemExit("FAIL: " + why)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="aspect-default-") as tmp:
        src, exe = Path(tmp) / "aspect.c", Path(tmp) / "aspect"
        src.write_text(FIXTURE, encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT), str(src), "-o", str(exe), "-lm"],
                       check=True)
        subprocess.run([str(exe)], check=True)

    host = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    need(host, r'version = hos_options_int\("options_version", 0\);',
         "host/hos_main.c does not read options_version with ultrawide=")
    need(host, r"const int on = hos_aspect_on\(saved, version, sw, sh\);", "host/hos_main.c does not start with hos_aspect_on")
    # (#2434 d: the game owns the file and moves an older one at its start, before the renderer reads a line: longshot-game
    # options_store.rs migrate, with the shape the host started at, none under HOS_ASPECT (host-sys started_aspect); its
    # tests run the cases)
    store = (ROOT / "game" / "crates" / "longshot-game" / "src" / "options_store.rs").read_text(encoding="utf-8")
    need(store, r'if version < 6\s*&& matches!\(values\.get\("ultrawide"\), Some\(Saved::Int\(0\)\)\)\s*'
                r'&& aspect\.is_some_and\(\|a\| a > 1\.0 && a < 16\.0 / 9\.0 \* 0\.99\)\s*\{\s*set\(values, "ultrawide", 1\);',
         "options_store.rs migrate does not move an older file's 16:9 on a screen narrower than 16:9 alone")
    version = re.search(r"pub const OPTIONS_VERSION: i64 = (\d+);", store)
    if not version or int(version.group(1)) < 6:
        raise SystemExit("FAIL: the game writes an options_version below 6: a 16:9 chosen now would move at the next start")
    host_sys = (ROOT / "game" / "crates" / "host-sys" / "src" / "paths.rs").read_text(encoding="utf-8")
    need(host_sys, r'pub fn started_aspect\(\) -> Option<f32> \{\s*if switch\("HOS_ASPECT"\)\.is_some\(\) \{\s*return None;',
         "host-sys started_aspect gives the started shape under HOS_ASPECT: the game would move the row")
    settings_now = (ROOT / "game" / "crates" / "longshot-game" / "src" / "settings_now.rs").read_text(encoding="utf-8")
    need(settings_now, r"started_aspect\(\)", "settings_now.rs does not hand migrate the shape the host started at")
    print("aspect default: all checks passed")


if __name__ == "__main__":
    main()
