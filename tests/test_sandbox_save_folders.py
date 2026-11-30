"""Game-free: the sandbox lets the confined game write every folder the host writes in the user folder. #607's staged saves
work in <user>/save-work/ (the work copy, <uid>.lock, <uid>.journal and its .tmp) beside the committed <user>/save/; with
save-work/ missing from the sandbox's user folders, a confined game (every game is, by default) could not take its save's
lock ("fs: save: work copy unavailable"), every save:/ file was an unknown mount and the game never reached play. The
input recordings (host/input_movie.c) are kept in <user>/recordings/ the same way.

The folders are read from host/nn_fs.c's and host/input_movie.c's sources, so a folder either starts writing later fails
here until the sandbox has it: each "%s\\<folder>..." or "%s/<folder>..." path made from hos_user_dir, and each folder
user_mount mounts by name. Then:

- Linux (the builder's rules, builder/crates/build-core/src/sandbox_linux.rs): USER_SUBDIRS, which rules() grants RW and
  gather() makes first, names each of them;
- Windows (the builder's plan, builder/crates/build-core/src/sandbox_windows/plan.rs): USER_SUBDIRS, which plan() grants
  Access::Write and makes first, names each of them;
- docs/dev/reference/sandbox.md's tables name each of them, for both systems.

    python -I -B tests/test_sandbox_save_folders.py
"""
import argparse
import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
USER = "/home/p/.local/share/longshot"
LINUX_RULES = "builder/crates/build-core/src/sandbox_linux.rs"   # (the builder's Linux rules; its Rust tests run them)
WIN_PLAN = "builder/crates/build-core/src/sandbox_windows/plan.rs"   # (the builder's Windows plan)

def check(cond, why):
    if not cond:
        raise SystemExit("FAIL: " + why)


SAVES = set()   # (the folders host/nn_fs.c writes in the saves' folder, hos_saves_root(): a launcher profile's saves/ when it has one)


def save_dir_rules():
    """A launcher profile's saves/ (host/save_dir.h): the sandbox grants it every folder host/nn_fs.c writes there, on both
    systems, and nothing else"""
    check(SAVES == {"save", "save-work"}, "host/nn_fs.c's folders in the saves' folder are not save/ and save-work/: %s" % sorted(SAVES))
    # (and modstore/: the mods' per-save data, which the game side keeps there with the saves, longshot-game's runtime.rs
    # save_storage_root)
    runtime = (ROOT / "game/crates/longshot-game/src/runtime.rs").read_text(encoding="utf-8")
    check('saves.join("modstore")' in runtime, "longshot-game's runtime no longer keeps the mods' per-save data in the profile's saves/modstore/")
    want = SAVES | {"modstore"}
    linux = (ROOT / LINUX_RULES).read_text(encoding="utf-8")
    granted = set(re.findall(r'r\.add_in\(Some\(s\), b"([^"]+)", RW,', linux))
    check(granted == want, "Linux: the profile saves' rules (%s) grant %s, the game writes %s" % (LINUX_RULES, sorted(granted), sorted(want)))
    win = (ROOT / WIN_PLAN).read_text(encoding="utf-8")
    # (a call rustfmt wraps over several lines counts too)
    granted = set(re.findall(r'p\.add_in\(\s*i,\s*saves\.as_deref\(\),\s*"([^"]+)",\s*Access::Write,\s*true,', win))
    check(granted == want, "Windows: the profile saves' grants (%s) are %s, the game writes %s" % (WIN_PLAN, sorted(granted), sorted(want)))


def nn_fs_folders():
    """The top folders host/nn_fs.c writes in the user folder (hos_user_dir), from its source"""
    src = (ROOT / "host/nn_fs.c").read_text(encoding="utf-8")
    found = set()
    for call in re.finditer(r'snprintf\(\s*\w+\s*,[^;]*?"%s\\\\([A-Za-z0-9_.-]+)[^"]*"\s*,\s*(hos_user_dir\b|hos_saves_root\(\))', src, re.S):
        found.add(call.group(1))
        if call.group(2) != "hos_user_dir":
            SAVES.add(call.group(1))
    for call in re.finditer(r'\buser_mount\(\s*[^,;]+,\s*"([A-Za-z0-9_.-]+)"\s*\)', src):
        found.add(call.group(1))
    check({"save", "save-work", "cache", "temp"} <= found,
          "host/nn_fs.c's user folders were not all found (the patterns no longer fit its source): %s" % sorted(found))
    movies = (ROOT / "host/input_movie.c").read_text(encoding="utf-8")
    recorded = set(re.findall(r'"%s/([A-Za-z0-9_.-]+)"\s*,\s*hos_user_dir\b', movies))
    check("recordings" in recorded,
          "host/input_movie.c's recordings folder was not found (the pattern no longer fits its source): %s" % sorted(recorded))
    return sorted(found | recorded)


def linux(folders):
    src = (ROOT / LINUX_RULES).read_text(encoding="utf-8")
    m = re.search(r'pub const USER_SUBDIRS: \[&str; \d+\] = \[([^\]]*)\]', src)
    check(m, "%s has no USER_SUBDIRS" % LINUX_RULES)
    listed = set(re.findall(r'"([^"]+)"', m.group(1)))
    check(re.search(r'for sub in USER_SUBDIRS \{\s*r\.add_in\(Some\(u\), sub\.as_bytes\(\), RW,', src),
          "%s: rules() no longer grants each of USER_SUBDIRS RW" % LINUX_RULES)
    missing = [f for f in folders if f not in listed]
    check(not missing, "Linux: USER_SUBDIRS (%s) lacks %s, which host/nn_fs.c writes in the user folder" %
          (LINUX_RULES, ", ".join(f + "/" for f in missing)))


def windows(folders):
    src = (ROOT / WIN_PLAN).read_text(encoding="utf-8")
    m = re.search(r'pub const USER_SUBDIRS: \[&str; \d+\] =\s*\[([^\]]*)\]', src)
    check(m, "%s has no USER_SUBDIRS" % WIN_PLAN)
    listed = set(re.findall(r'"([^"]+)"', m.group(1)))
    check(re.search(r'for sub in USER_SUBDIRS \{\s*p\.add_in\(i, user\.as_deref\(\), sub, Access::Write, true,', src),
          "%s: plan() no longer grants each of USER_SUBDIRS Access::Write, made first" % WIN_PLAN)
    missing = [f for f in folders if f not in listed]
    check(not missing, "Windows: USER_SUBDIRS (%s) lacks %s, which host/nn_fs.c writes in the user "
          "folder" % (WIN_PLAN, ", ".join(f + "\\" for f in missing)))


def docs(folders):
    text = (ROOT / "docs/dev/reference/sandbox.md").read_text(encoding="utf-8")
    for slash in ("/", "\\"):
        missing = [f for f in folders if "`%s%s`" % (f, slash) not in text]
        check(not missing, "docs/dev/reference/sandbox.md does not list the user folder's %s" % ", ".join(f + slash for f in missing))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    folders = nn_fs_folders()
    save_dir_rules()
    linux(folders)
    windows(folders)
    docs(folders)
    print("PASS: the sandbox grants the user folder's %s, every folder host/nn_fs.c and host/input_movie.c write there, on "
          "Linux and Windows, and the docs list them" % ", ".join(f + "/" for f in folders))


if __name__ == "__main__":
    sys.exit(main())
