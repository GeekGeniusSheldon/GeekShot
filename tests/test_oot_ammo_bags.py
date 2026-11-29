"""The Debug tab's ammunition amounts (game/oot_tools.c: the Inventory page's oot_inventory_edit and the Change quantity
row's oot_edit_pouch) on a save without the bag that holds them.

The game keeps as much ammunition as the largest bag held holds and clamps an add past it, so with no bag an add does
nothing: on a save with no Bomb Bag, Bullet Bag, Quiver, Deku Stick Bag or Deku Nut Bag, Right on Bombs, Deku Seeds,
Arrows, Deku Sticks or Deku Nuts left them at 0 (#871, #2335). And the game refuses a removal of more than is held,
whole: Left on 2 Bombchus with -3 (the Debug tab's Change quantity row goes to -10) left 2. Seen in the game (debug
tools, a child save in the Market, no bags): an add of 63 bombs left 0; a Bomb Bag given came with 20, the Big one 30,
the Biggest 40; Bullet Bags and Quivers 30, 40, 50; Bombchus stayed 0 until a Bomb Bag was held; the smallest Deku
Stick or Nut Bag came empty, then held the sticks and nuts added (the pause screen: Deku Nut 1/20); the Big ones came
with 20 sticks and 30 nuts.

The real functions are cut out of game/oot_tools.c and compiled against a pouch that keeps those rules (the Biggest
stick and nut bags' sizes are the original game's, unmeasured here; the model fills no stick or nut bag). An add of ammunition with no bag must leave some: the
editor gives the smallest bag, then adds. A removal of more than is held must leave none; a removal gives no bag, an
add with a bag held adds just that, and every bag the rules name has its own row in game/oot_cheat_items.h, so the
bigger ones can be given and taken away. No game, no GPU.

    python -I -B tests/test_oot_ammo_bags.py [--cxx c++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block, between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "game/oot_cheat_items.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
struct Ctx { uint64_t x[32]{}; };
static void hos_log(const char *, ...) {}
/* (the game's pouch as seen in the game: an ammunition's room is its largest bag's, an add past it is clamped, a
   removal of more than is held is refused whole (status 3), and a bag given comes filled but a stick or nut bag) */
struct Ammo { const char *name; const char *bags[3]; int sizes[3]; bool fills; };
static const Ammo rules[] = {
    {"Item_Bomb", {"Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"}, {20, 30, 40}, true},
    {"Item_Bombchu", {"Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"}, {20, 30, 40}, false},
    {"Item_DekuSeed", {"Item_BulletBag_Small", "Item_BulletBag_Medium", "Item_BulletBag_Large"}, {30, 40, 50}, true},
    {"Item_Arrow_Normal", {"Item_Quiver_Small", "Item_Quiver_Medium", "Item_Quiver_Large"}, {30, 40, 50}, true},
    {"Item_DekuStick", {"Item_StickBag_Small", "Item_StickBag_Medium", "Item_StickBag_Large"}, {10, 20, 30}, false},
    {"Item_DekuNut", {"Item_NutBag_Small", "Item_NutBag_Medium", "Item_NutBag_Large"}, {20, 30, 40}, false},
};
static std::map<std::string, int> pouch;
static bool ready = true;
static std::vector<std::string> changes;
static int room(const Ammo& a) {
    int r = 0;
    for (int k = 0; k < 3; k++) if (pouch[a.bags[k]] > 0) r = std::max(r, a.sizes[k]);
    return r;
}
static int oot_pouch_count(Ctx *, const char *name) { return ready ? pouch[name] : -1; }
static int oot_pouch_change(Ctx *, const char *name, int delta) {
    if (!ready || !delta) return -1;
    if (delta < 0 && -delta > pouch[name]) return 3;   // (more than is held: refused, nothing taken)
    changes.push_back(name);
    for (const Ammo& a : rules)
        if (!std::strcmp(name, a.name)) {
            pouch[name] = std::clamp(pouch[name] + delta, 0, room(a));
            return 2;
        }
    pouch[name] = std::max(0, pouch[name] + delta);
    if (delta > 0)
        for (const Ammo& a : rules)
            for (int k = 0; k < 3; k++)
                if (!std::strcmp(name, a.bags[k]) && a.fills) pouch[a.name] = room(a);   // (it comes filled)
    return 2;
}
static uint64_t game_flags_mgr() { return 0; }
static int game_flag_bool(uint64_t, uint32_t, int *) { return 0; }
static const char *oot_gamedata_queue_bool(Ctx *, uint32_t, int) { return nullptr; }
/* (the bottles' slots, which tests/test_oot_bottles.py checks: none here) */
enum { GAME_FLAG_INT = 1, GAME_FLAG_ENUM = 3 };
static uint32_t game_flag_hash(const char *, size_t) { return 0; }
static int game_flag_number(uint64_t, int, uint32_t, int64_t *) { return 0; }
static const char *oot_gamedata_queue_enum(Ctx *, uint32_t, uint32_t) { return nullptr; }
static const char *oot_gamedata_add_int(Ctx *, uint32_t, int) { return nullptr; }
static const char *oot_gamedata_setters(void) { return nullptr; }
#define OOT_ITEM_NAME(label, name, kind) name,
#define OOT_NO_SECTION(name)
static const char *const oot_item_names[] = {OOT_CHEAT_ITEMS(OOT_NO_SECTION, OOT_ITEM_NAME)};
#define OOT_ITEM_COUNT (sizeof oot_item_names / sizeof oot_item_names[0])
// HOST_HELPERS
static int item(const char *name) {
    for (unsigned i = 0; i < OOT_ITEM_COUNT; i++) if (!std::strcmp(oot_item_names[i], name)) return int(i);
    return -1;
}
static int held_bags(const Ammo& a) { return (pouch[a.bags[0]] > 0) + (pouch[a.bags[1]] > 0) + (pouch[a.bags[2]] > 0); }
int main() {
    Ctx c;
    // every bag the rules name is a row of the Inventory page (given and taken there)
    for (const Ammo& a : rules)
        for (const char *bag : a.bags)
            if (item(bag) < 0) { std::fprintf(stderr, "FAIL: no Inventory row for %s (%s's bag)\n", bag, a.name); return 1; }
    for (const Ammo& a : rules) {
        const int i = item(a.name);
        CHECK(i >= 0);
        // Right on the amount, on a save with no bag: some, and a bag held (the smallest)
        pouch.clear(), changes.clear();
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 65);
        if (pouch[a.name] <= 0) { std::fprintf(stderr, "FAIL: %s +1 with no bag: still %d\n", a.name, pouch[a.name]); return 1; }
        CHECK(pouch[a.bags[0]] == 1 && held_bags(a) == 1 && pouch[a.name] <= a.sizes[0]);
        // with a bag held: Left takes one, Right gives one back, and no other bag is given
        const int had = pouch[a.name];
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 63);
        CHECK(pouch[a.name] == had - 1);
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 65);
        CHECK(pouch[a.name] == had && held_bags(a) == 1);
        // more taken than held (Left with -3 on 2): none left, not 2
        pouch[a.name] = 2;
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 61);
        if (pouch[a.name] != 0) { std::fprintf(stderr, "FAIL: %s -3 with 2 held: still %d\n", a.name, pouch[a.name]); return 1; }
        // a removal with no bag gives none; a pouch not ready yet is left alone
        pouch.clear(), changes.clear();
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 63);
        CHECK(held_bags(a) == 0 && pouch[a.name] == 0);
        changes.clear();
        ready = false;
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 65);
        ready = true;
        CHECK(held_bags(a) == 0 && changes.empty());
        // a bigger bag already held: no smaller one is added under it
        pouch.clear(), changes.clear();
        pouch[a.bags[2]] = 1;
        oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 65);
        CHECK(pouch[a.name] == 1 && held_bags(a) == 1);
    }
    // the Debug tab's Change quantity row (Inventory item, then Enter): its five, +1 on a save with no bag
    static const char *const row[] = {"Item_DekuSeed", "Item_DekuNut", "Item_DekuStick", "Item_Bomb", "Item_Arrow_Normal"};
    for (int k = 0; k < 5; k++) {
        pouch.clear();
        oot_edit_pouch(&c, 200 + k * 32 + 1 + 10);
        if (pouch[row[k]] <= 0) { std::fprintf(stderr, "FAIL: Change quantity %s +1 with no bag: still %d\n", row[k], pouch[row[k]]); return 1; }
        pouch[row[k]] = 3;
        oot_edit_pouch(&c, 200 + k * 32 - 10 + 10);   // (-10 on 3)
        if (pouch[row[k]] != 0) { std::fprintf(stderr, "FAIL: Change quantity %s -10: still %d\n", row[k], pouch[row[k]]); return 1; }
    }
    // a count with no bag (Magic Beans) is added as it was
    pouch.clear(), changes.clear();
    oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + item("Item_MagicBean") * 256 + 65);
    CHECK(pouch["Item_MagicBean"] == 1 && changes.size() == 1);
    std::puts("PASS: an ammunition add with no bag gives the smallest bag, then adds; Left takes what is held at most");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    source = (ROOT / "game/oot_tools.c").read_text(encoding="utf-8")
    helpers = [
        # (oot_edit_pouch, and what this fix puts before it: from the end of oot_pouch_count to the Inventory page's tables)
        between(source, "static void oot_edit_pouch(" if "/* Ammunition and the bags" not in source else
                "/* Ammunition and the bags", "/* The Inventory page (game/oot_cheat_items.h)"),
        block(source, "static uint32_t oot_song_flag("),
        block(source, "static int oot_mask_alias("),
    ]
    if "/* Bottles." in source:   # (the bottles' slots, before the count)
        helpers.append(between(source, "/* Bottles.", "static int oot_item_count(Ctx *c, const char *name) {"))
    helpers += [
        block(source, "static int oot_item_count(Ctx *c, const char *name) {"),
        block(source, "static void oot_inventory_edit("),
    ]
    with tempfile.TemporaryDirectory(prefix="oot-ammo-bags-") as tmp:
        src, exe = Path(tmp) / "ammo.cpp", Path(tmp) / "ammo.exe"
        src.write_text(FIXTURE.replace("// HOST_HELPERS", "\n".join(helpers)), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I" + str(ROOT), str(src), "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
