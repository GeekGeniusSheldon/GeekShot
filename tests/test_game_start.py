"""The game's side of play (docs/dev/reference/build.md, "Play: the version folder and the profile", "Only the builder
starts the game"): the game process refuses a start without the builder's channel (hos_main.c, by source), and the
profile's paths and start slot as the game
takes them from LONGSHOT_PROFILE (host/longshot_profile.h: by behaviour, the start slot by launcher_profile's rule;
their use in hos_main.c, nn_fs.c and options_path.c, by source). No game or GPU required.

python -I -B tests/test_game_start.py [--cc gcc]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

HANDOVER_TEST = r"""
#include "longshot_profile.h"
#include <assert.h>
#include <stdio.h>

static const struct { const char *text; int got, slot; } slots[] = {
    {"{\"v\": 1, \"start_slot\": \"slot_07\"}", 1, 7},
    {"{\"start_slot\": \"SLOT_99\"}", 1, 99},
    {"{\"v\": 1, \"start_slot\": \" slot_05 \"}", 1, 5},
    {"{\"v\": 1, \"start_slot\": \"3\"}", 1, 3},
    {"{\"v\": 1, \"start_slot\": 12}", 1, 12},
    {"\xef\xbb\xbf{\"start_slot\": 0}", 1, 0},
    {"{\"v\": 1, \"start_slot\": null}", 0, 0},
    {"{\"v\": 1, \"name\": \"Ann\"}", 0, 0},
    {"{}", 0, 0},
    {"{\"start_slot\": \"slot_100\"}", -1, 0},
    {"{\"start_slot\": \"slot_\"}", -1, 0},
    {"{\"start_slot\": -1}", -1, 0},
    {"{\"start_slot\": 2.0}", -1, 0},
    {"{\"start_slot\": true}", -1, 0},
    {"{\"start_slot\": [2]}", -1, 0},
    /* (the rest of the file read whole: nested values, escapes, the Mod API's mods, a key it does not know) */
    {"{\"v\":1,\"mods\":[{\"id\":\"a\\\"b\",\"on\":false,\"granted\":[\"network\"]}],\"x\":{\"start_slot\":9},\"start_slot\":\"slot_02\"}", 1, 2},
    {"{\"name\": \"\\u00e9\\n\", \"start_slot\": 4}", 1, 4},
    /* (not a profile it reads: no slot taken) */
    {"[1]", -2, 0},
    {"{\"start_slot\": 1, \"start_slot\": 2}", -2, 0},
    {"{\"v\": 2, \"start_slot\": 1}", -2, 0},
    {"{\"v\": \"1\", \"start_slot\": 1}", -2, 0},
    {"{\"start_slot\": 1", -2, 0},
    {"{\"start_slot\": 1} x", -2, 0},
    {"{\"a\": tru, \"start_slot\": 1}", -2, 0},
    {"", -2, 0},
    {NULL, 0, 0},
};

int main(void) {
    /* (the profile's saves, settings and file: from LONGSHOT_PROFILE, a separator at its end left out) */
    static char saves[64];
    assert(longshot_profile_saves("/p/ann", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/saves"));
    assert(longshot_profile_saves("C:\\P\\", '\\', saves, sizeof saves) && !strcmp(saves, "C:\\P\\saves"));
    assert(!longshot_profile_saves(NULL, '/', saves, sizeof saves) && !longshot_profile_saves("", '/', saves, sizeof saves));
    assert(!longshot_profile_saves("/a/long/profile", '/', saves, 12));
    assert(longshot_profile_saves("/a", '/', saves, 9) && !longshot_profile_saves("/a", '/', saves, 8));
    assert(longshot_profile_settings("/p/ann/", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/settings/settings.toml"));
    assert(longshot_profile_settings("C:\\P", '\\', saves, sizeof saves) && !strcmp(saves, "C:\\P\\settings\\settings.toml"));
    assert(longshot_profile_settings_dir("/p/ann", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/settings"));
    assert(longshot_profile_settings_old("/p/ann", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/settings.ini"));
    assert(longshot_profile_file("/p/ann", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/profile.json"));
    /* (profile.json's start_slot, as launcher_profile's Profile::start_slot reads it) */
    for (int i = 0; slots[i].text; i++) {
        int slot = -7;
        const char *why = NULL;
        const int got = longshot_profile_start_slot(slots[i].text, strlen(slots[i].text), &slot, &why);
        if (got != slots[i].got || (got == 1 && slot != slots[i].slot) || (got < 0 && !why)) {
            fprintf(stderr, "start_slot of %s: %d (slot %d), not %d (slot %d)\n", slots[i].text, got, slot, slots[i].got,
                    slots[i].slot);
            return 1;
        }
    }
    puts("profile: ok");
    return 0;
}
"""


def sources():
    """The code agrees with itself: the game refuses a start without its channel, in both starts, before anything of
    the game runs or is written; the hand-over to a builder is gone"""
    main = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    if (ROOT / "host" / "longshot_exit.h").exists() or "hand_over(" in main or "longshot_handover" in main:
        raise SystemExit("the hand-over to a version folder's builder is back: the game refuses instead")
    refuse = main[main.index("static int started_by_builder(void) {"):]
    refuse = refuse[:refuse.index("\n}\n")]
    if "bc_claim() == 1" not in refuse or "Longshot.exe" not in refuse or "Longshot" not in refuse:
        raise SystemExit("hos_main.c: started_by_builder does not take the channel, or does not name the builder")
    calls = [m.start() for m in re.finditer(r"\n    if \(!started_by_builder\(\)\) return 1;", main)]
    if len(calls) != 2:
        raise SystemExit(f"hos_main.c: started_by_builder is checked {len(calls)} times, not once in each start")
    win = main.index("if (!narrow_paths_ok(argc, argv)) return 1;")
    if not win < calls[0] < main.index("hos_game_layout();", win):
        raise SystemExit("hos_main.c: Windows' start checks for the builder after it lays the folder out")
    linux = main.rindex("int main(int argc, char **argv) {")
    if not linux < calls[1] < main.index("hos_game_layout();", linux):
        raise SystemExit("hos_main.c: Linux's start checks for the builder after it lays the folder out")
    # (the profile: its saves/ the save folder, never the user folder, whatever --user names; its settings.toml the
    # settings file, nothing else naming one; its start slot handed on in both starts, after longshot_env.txt, one the
    # environment brought taken away first)
    nn_fs = (ROOT / "host" / "nn_fs.c").read_text(encoding="utf-8")
    if not re.search(r"if \(longshot_profile_saves\(getenv\(LONGSHOT_PROFILE\)", nn_fs) or "hos_user_named" in nn_fs:
        raise SystemExit("nn_fs.c: the profile's saves/ is not the save folder, or --user still changes it")
    if "hos_user_named" in main or "longshot_profile_saves" in main:
        raise SystemExit("hos_main.c: --user still says it was named, or the profile is still the user folder")
    if main.count("    load_longshot_env();\n    profile_start_slot();") != 2:
        raise SystemExit("hos_main.c: the profile's start slot is not handed on right after longshot_env.txt in both starts")
    slot = main[main.index("static void profile_start_slot(void) {"):]
    slot = slot[:slot.index("\n}\n")]
    if not slot.index('unsetenv("HOS_START_SLOT")') < slot.index("longshot_profile_file(profile"):
        raise SystemExit("hos_main.c: a HOS_START_SLOT the environment brought is not taken away before the profile's")
    options = (ROOT / "host" / "options_path.c").read_text(encoding="utf-8")
    if not re.search(r"if \(longshot_profile_settings\(getenv\(LONGSHOT_PROFILE\)", options) or \
            "HOS_OPTIONS_FILE" in options or '"--user"' in options:
        raise SystemExit("options_path.c: the settings are not the profile's settings.toml alone")
    profile_h = (ROOT / "host" / "longshot_profile.h").read_text(encoding="utf-8")
    crate = (ROOT / "builder" / "crates" / "launcher-profile" / "src" / "lib.rs").read_text(encoding="utf-8")
    for c, rust in (("LONGSHOT_PROFILE", "SWITCH"), ("LONGSHOT_PROFILE_FILE", "FILE"),
                    ("LONGSHOT_PROFILE_SETTINGS", "SETTINGS"), ("LONGSHOT_PROFILE_SAVES", "SAVES")):
        value = re.search(r'#define %s "([^"]+)"' % c, profile_h).group(1)
        if f'pub const {rust}: &str = "{value}";' not in crate:
            raise SystemExit(f"host/longshot_profile.h's {c} is not launcher_profile::{rust}")
    play_rs = (ROOT / "builder" / "crates" / "build-driver" / "src" / "play.rs").read_text(encoding="utf-8")
    for line in ("pub const PROFILE_VAR: &str = launcher_profile::SWITCH;", "pub const SAVES: &str = launcher_profile::SAVES;",
                 "pub const SETTINGS: &str = launcher_profile::SETTINGS;", "pub const PROFILE_FILE: &str = launcher_profile::FILE;"):
        if line not in play_rs:
            raise SystemExit(f"play.rs: {line!r} is not there: the profile's names are launcher-profile's")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    sources()
    with tempfile.TemporaryDirectory(prefix="longshot-start-") as tmp:
        src, exe = Path(tmp) / "start_test.c", Path(tmp) / "start-test"
        src.write_text(HANDOVER_TEST, encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-write-strings", "-I", str(ROOT / "host"),
                        str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the start refused without the builder, and the profile's paths")


if __name__ == "__main__":
    main()
