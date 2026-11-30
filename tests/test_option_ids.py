"""All named and legacy numeric host/renderer option IDs (gpu/vk/vk_api.h) and the game's (game/options.h) must be distinct.

Compile cases from the actual API enums so implicit enum increments count too.
Keep pending Walk and Item wheel IDs reserved until they land (#2345, #2261).
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    api = (ROOT / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    api += (ROOT / "game/options.h").read_text(encoding="utf-8")   # (the game's ids, which vk_api.h includes: one space)
    api = re.sub(r"/\*.*?\*/|//[^\n]*", "", api, flags=re.S)
    enums = re.findall(r"enum\s*\{[^}]*\}\s*;", api)
    declarations = [enum for enum in enums if "HOS_OPT_" in enum]
    names = re.findall(r"\bHOS_OPT_\w+\b", "\n".join(declarations))
    assert names, "No option declarations found"
    assert len(names) == len(set(names)), "Repeated option declaration"
    # (the legacy numbers: the renderer answers none since #2434 f, the host reads each from the game's snapshot by its
    # field and still names it by its old number, HOS_SETTING(field, number, otherwise), which input recordings keep)
    host = "\n".join(p.read_text(encoding="utf-8", errors="replace") for p in sorted((ROOT / "host").rglob("*.c")))
    numeric = sorted(set(re.findall(r"\bHOS_SETTING\(\s*\w+\s*,\s*(\d+)\s*,", host)), key=int)
    assert numeric, "no HOS_SETTING with a number in host/"
    # (a number the host names by a HOS_OPT_ name too is that name's: its value worked out as the compiler does)
    named = set()
    for enum in declarations:
        at = -1
        for item in [x.strip() for x in enum[enum.index("{") + 1:enum.rindex("}")].split(",") if x.strip()]:
            _, _, given = item.partition("=")
            at = int(given) if given.strip() else at + 1
            named.add(at)
    numeric = [n for n in numeric if int(n) not in named]
    cases = names + numeric
    # Skip-title already owns 44; Walk's 49 and 50 and Sprint's 97 are the sprint-walk system mod's legacy ids (input
    # recordings name them); Item wheel is on a concurrent branch.
    for name, value in (("HOS_OPT_SKIP_TITLE", 44), ("HOS_OPT_WALK_MODE", 49), ("HOS_OPT_WALK_SPEED", 50),
                        ("HOS_OPT_SPRINT", 97), ("HOS_OPT_ITEM_WHEEL", 60)):
        if name not in names:
            cases.append(str(value))
    source = "\n".join(declarations) + "\nint option_id(int id) { switch (id) {\n"
    source += "\n".join(f"case {name}: return 0;" for name in cases)
    source += "\ndefault: return -1; } }\n"
    with tempfile.TemporaryDirectory(prefix="option-ids-") as temporary:
        path = Path(temporary) / "ids.c"
        obj = Path(temporary) / "ids.o"
        def compile(text):
            path.write_text(text, encoding="utf-8")
            return subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-c", str(path), "-o", str(obj)], capture_output=True, text=True)
        result = compile(source)
        assert result.returncode == 0, result.stderr
        # Prove the guard catches collisions with Walk's current IDs, an implicit enum value,
        # and a legacy numeric ID, not just collisions among explicit constants.
        for collision in (49, 50, 60, 33, 7):
            broken = source.replace("HOS_OPT_FOV = 51", f"HOS_OPT_FOV = {collision}")
            assert broken != source
            assert compile(broken).returncode != 0, f"Missed ID collision at {collision}"
    print(f"PASS: {len(cases)} option IDs are unique; explicit, implicit and legacy collisions rejected")


if __name__ == "__main__":
    main()
