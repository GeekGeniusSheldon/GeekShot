"""The Debug tab's inventory items: the cheats system mod's data (game/mods/cheats/debug.json), whose pouch names must be
game/crates/game-core's travel.rs INVENTORY_ITEMS in its order, as an edit's action names an item by its place. No two items
share a label or a pouch name, and travel.rs's INVENTORY_PROBES names no spelling twice. The Hookshot and the Longshot
are two items of the game, each with its own row: the project's rename to Longshot once made the Hookshot's row a second
Longshot (Item_Hookshot and Weapon_Range_Hookshot gone), so the Debug tab could not give the Hookshot.

No game, no GPU, no compiler.

    python -I -B tests/test_cheat_items.py
"""
import collections
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def rust_list(text, name):
    m = re.search(r"pub const %s: &\[&str\] = &\[(.*?)\];" % name, text, re.S)
    if not m:
        raise SystemExit("FAIL: travel.rs has no %s" % name)
    names = []
    # (an entry is a string, or a `pub const NAME: &str` of travel.rs by its name: RUPEE_ITEM, #2814)
    for literal, const in re.findall(r'"([^"]+)"|\b([A-Z][A-Z0-9_]*)\b', re.sub(r"//[^\n]*", "", m.group(1))):
        if const:
            c = re.search(r'pub const %s: &str = "([^"]+)";' % const, text)
            if not c:
                raise SystemExit("FAIL: %s names %s, no `pub const %s: &str` of travel.rs" % (name, const, const))
            literal = c.group(1)
        names.append(literal)
    return names


def main():
    data = json.loads((ROOT / "game/mods/cheats/debug.json").read_text(encoding="utf-8"))
    items = [i for s in data["items"] for i in s["items"]]
    travel = (ROOT / "game/crates/game-core/src/travel.rs").read_text(encoding="utf-8")
    failures = []
    if [i[1] for i in items] != rust_list(travel, "INVENTORY_ITEMS"):
        failures.append("debug.json's pouch names are not travel.rs INVENTORY_ITEMS in its order")
    for what, names in (("label", [i[0] for i in items]), ("pouch name", [i[1] for i in items]),
                        ("probe", rust_list(travel, "INVENTORY_PROBES"))):
        twice = [n for n, k in collections.Counter(names).items() if k > 1]
        if twice:
            failures.append("a %s twice: %s" % (what, ", ".join(twice)))
    pouches = {i[1] for i in items}
    for name in ("Item_Hookshot", "Item_Longshot"):
        if name not in pouches:
            failures.append("no row gives %s" % name)
    if any(i[2] not in ("have", "amount") for i in items):
        failures.append("an item's kind is neither have nor amount")
    if failures:
        raise SystemExit("FAIL: " + "; ".join(failures))
    print("PASS: %d inventory items, the game side's list in its order" % len(items))


if __name__ == "__main__":
    main()
