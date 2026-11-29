"""The Debug tab's Empty Bottle row (game/oot_tools.c: the Inventory page's oot_item_count and oot_inventory_edit) on a
save with bottles: its count and Left.

The game keeps bottles in five slots, not as a pouch content. Its count by name (QueryGetPouchContentNumByActorName) reads
0 for Item_Bottle, Weapon_Bottle and every Item_Bottle_* with four bottles held, and it refuses a removal of one (status
3). So the row showed 0 and Left did nothing: "I can't reduce my number of empty bottles" (#803, #2335). Seen in the game
(debug tools, the repository's market-entrance save): slot X (A to E) is the struct
PlayerStatus.AssignableItem.BottleInfo.BottleX, whose Bool .IsValid says a bottle is there and whose Enum .BottleItem
says what is in it (the hash of Empty, RedPotion, ... HalfMilk; Empty while no bottle is there too). An Item_Bottle +1
set BottleA's IsValid, then BottleB's, each with Empty, and added 1 to an Int (0x8a5eeacf, the bottles held: the HUD
shows the bottle button while it is 1 or more). PlayerStatus.AssignableItem.Child and .Adult (Enum) name the item on
the item button for each age, a bottle by its slot.

The real functions are cut out of game/oot_tools.c, with the real flag hash from game/flags.c, and run against a model
of those flags and the pouch as seen. The row must count the empty bottles held; Left must take one away, keep the
bottles held in the first slots (the next one given goes to the first slot not held), move or clear an item button that
named a bottle moved or taken, lower the bottles held, take no more than are empty, and write nothing with no save
loaded. No game, no GPU.

    python -I -B tests/test_oot_bottles.py [--cxx c++]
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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "game/flags.h"
#include "game/oot_cheat_items.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
struct Ctx { uint64_t x[32]{}; };
static void hos_log(const char *, ...) {}
// GAME_FLAG_HASH
static uint32_t H(const std::string& s) { return game_flag_hash(s.data(), s.size()); }
static const char *const SLOT[5] = {"BottleA", "BottleB", "BottleC", "BottleD", "BottleE"};
static uint32_t valid_flag(int i) { return H(std::string("PlayerStatus.AssignableItem.BottleInfo.") + SLOT[i] + ".IsValid"); }
static uint32_t item_flag(int i) { return H(std::string("PlayerStatus.AssignableItem.BottleInfo.") + SLOT[i] + ".BottleItem"); }
static const uint32_t HELD = 0x8a5eeacfu;
static const uint32_t CHILD = H("PlayerStatus.AssignableItem.Child"), ADULT = H("PlayerStatus.AssignableItem.Adult");
/* (the game's flags: a save loaded has every one, at its default until set) */
static std::map<uint32_t, int64_t> bools, enums, ints;
static int writes;
static void load_save() {
    bools.clear(), enums.clear(), ints.clear(), writes = 0;
    for (int i = 0; i < 5; i++) bools[valid_flag(i)] = 0, enums[item_flag(i)] = H("Empty");
    enums[CHILD] = enums[ADULT] = H("Empty"), ints[HELD] = 0;
}
uint64_t game_flags_mgr(void) { return 0x1000; }
int game_flag_bool(uint64_t, uint32_t hash, int *v) {
    auto f = bools.find(hash);
    if (f == bools.end()) return 0;
    return *v = int(f->second & 1), 1;
}
int game_flag_number(uint64_t, int kind, uint32_t hash, int64_t *v) {
    auto& m = kind == GAME_FLAG_ENUM ? enums : kind == GAME_FLAG_INT ? ints : bools;
    auto f = m.find(hash);
    if (f == m.end()) return 0;
    return *v = f->second, 1;
}
/* (the game's setters: Bool, Enum, Int add; each named flag must exist) */
static const char *oot_gamedata_queue_bool(Ctx *, uint32_t hash, int value) {
    CHECK(bools.count(hash)); bools[hash] = value != 0, writes++; return nullptr;
}
static const char *oot_gamedata_queue_enum(Ctx *, uint32_t hash, uint32_t value) {
    CHECK(enums.count(hash)); enums[hash] = value, writes++; return nullptr;
}
static const char *oot_gamedata_add_int(Ctx *, uint32_t hash, int delta) {
    CHECK(ints.count(hash)); ints[hash] += delta, writes++; return nullptr;
}
static const char *oot_gamedata_setters(void) { return nullptr; }
/* (the pouch as seen: its count by name sees no bottle, a removal of one is refused, an add fills the first slot not
   held with an empty bottle and adds 1 to the bottles held) */
static int oot_pouch_count(Ctx *, const char *) { return bools.empty() ? -1 : 0; }
static int oot_pouch_change(Ctx *, const char *name, int delta) {
    if (bools.empty() || !delta) return -1;
    if (delta < 0) return 3;
    if (!std::strcmp(name, "Item_Bottle"))
        for (int i = 0; i < 5; i++)
            if (!bools[valid_flag(i)]) { bools[valid_flag(i)] = 1, enums[item_flag(i)] = H("Empty"), ints[HELD]++; break; }
    return 2;
}
#define OOT_ITEM_NAME(label, name, kind) name,
#define OOT_NO_SECTION(name)
static const char *const oot_item_names[] = {OOT_CHEAT_ITEMS(OOT_NO_SECTION, OOT_ITEM_NAME)};
#define OOT_ITEM_COUNT (sizeof oot_item_names / sizeof oot_item_names[0])
// HOST_HELPERS
static int row() {
    for (unsigned i = 0; i < OOT_ITEM_COUNT; i++) if (!std::strcmp(oot_item_names[i], "Item_Bottle")) return int(i);
    return -1;
}
static std::string slots() {   // ("E": an empty bottle, "F": a fairy, ".": no bottle)
    std::string s;
    for (int i = 0; i < 5; i++)
        s += !bools[valid_flag(i)] ? '.' : enums[item_flag(i)] == int64_t(H("Empty")) ? 'E' : enums[item_flag(i)] == int64_t(H("Fairy")) ? 'F' : '?';
    return s;
}
static void set(const char *s) {   // (the slots as slots() writes them, and the bottles held to match)
    ints[HELD] = 0;
    for (int i = 0; i < 5; i++) {
        bools[valid_flag(i)] = s[i] != '.', enums[item_flag(i)] = H(s[i] == 'F' ? "Fairy" : "Empty");
        ints[HELD] += s[i] != '.';
    }
}
int main() {
    Ctx c;
    const int i = row();
    CHECK(i >= 0);
    const int right = OOT_CHEAT_ITEM_ACTION + i * 256 + 65, left = OOT_CHEAT_ITEM_ACTION + i * 256 + 63;
    // four bottles given with Right: the row counts them
    load_save();
    for (int k = 0; k < 4; k++) oot_inventory_edit(&c, right);
    CHECK(slots() == "EEEE." && ints[HELD] == 4);
    const int shown = oot_item_count(&c, "Item_Bottle");
    if (shown != 4) { std::fprintf(stderr, "FAIL: 4 empty bottles held, the Empty Bottle row shows %d\n", shown); return 1; }
    // a bottle with a fairy in it is not an empty one
    set("EFEE.");
    CHECK(oot_item_count(&c, "Item_Bottle") == 3);
    // Left takes one: the last one held, empty
    oot_inventory_edit(&c, left);
    if (slots() != "EFE..") { std::fprintf(stderr, "FAIL: Left on 3 empty bottles (EFEE.) left %s\n", slots().c_str()); return 1; }
    CHECK(oot_item_count(&c, "Item_Bottle") == 2 && ints[HELD] == 3);
    // the last one held is not empty: its fairy goes into the empty one taken, so the bottles held stay the first slots;
    // an item button on the bottle taken is cleared, one on the fairy follows it
    set("EF..."), enums[CHILD] = H("BottleA"), enums[ADULT] = H("BottleB");
    oot_inventory_edit(&c, left);
    if (slots() != "F....") { std::fprintf(stderr, "FAIL: Left on EF... left %s\n", slots().c_str()); return 1; }
    CHECK(ints[HELD] == 1 && enums[CHILD] == int64_t(H("Empty")) && enums[ADULT] == int64_t(H("BottleA")));
    // the next bottle given goes to the slot after them
    oot_inventory_edit(&c, right);
    CHECK(slots() == "FE..." && oot_item_count(&c, "Item_Bottle") == 1);
    // an item button on a bottle not touched stays
    set("FEE.."), enums[CHILD] = H("BottleB"), enums[ADULT] = H("Hookshot");
    oot_inventory_edit(&c, left);
    CHECK(slots() == "FE..." && enums[CHILD] == int64_t(H("BottleB")) && enums[ADULT] == int64_t(H("Hookshot")));
    // no empty bottle: Left takes nothing (a fairy is not taken) and writes nothing
    set("FF..."), writes = 0;
    oot_inventory_edit(&c, left);
    CHECK(slots() == "FF..." && writes == 0 && ints[HELD] == 2);
    // more taken than are empty (-3 on two): both go, and no more
    set("EFE..");
    oot_inventory_edit(&c, OOT_CHEAT_ITEM_ACTION + i * 256 + 61);
    CHECK(slots() == "F...." && ints[HELD] == 1 && oot_item_count(&c, "Item_Bottle") == 0);
    // the bottles held never go below 0 (a save where the game's count is behind)
    set("E...."), ints[HELD] = 0;
    oot_inventory_edit(&c, left);
    CHECK(slots() == "....." && ints[HELD] == 0);
    // no save loaded: no count and nothing written
    bools.clear(), enums.clear(), ints.clear(), writes = 0;
    oot_inventory_edit(&c, left);
    CHECK(writes == 0 && bools.empty() && oot_item_count(&c, "Item_Bottle") < 0);
    std::puts("PASS: the Empty Bottle row counts the empty bottles held, and Left takes one away");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    source = (ROOT / "game/oot_tools.c").read_text(encoding="utf-8")
    flags = (ROOT / "game/flags.c").read_text(encoding="utf-8")
    helpers = [
        # (the ammunition's bags and oot_pouch_add, which the row's add goes through)
        between(source, "/* Ammunition and the bags", "/* The Inventory page (game/oot_cheat_items.h)"),
        block(source, "static uint32_t oot_song_flag("),
        block(source, "static int oot_mask_alias("),
    ]
    if "/* Bottles." in source:   # (the fix's slots, before the count)
        helpers.append(between(source, "/* Bottles.", "static int oot_item_count(Ctx *c, const char *name) {"))
    helpers += [
        block(source, "static int oot_item_count(Ctx *c, const char *name) {"),
        block(source, "static void oot_inventory_edit("),
    ]
    with tempfile.TemporaryDirectory(prefix="oot-bottles-") as tmp:
        src, exe = Path(tmp) / "bottles.cpp", Path(tmp) / "bottles.exe"
        src.write_text(FIXTURE.replace("// GAME_FLAG_HASH", block(flags, "uint32_t game_flag_hash("))
                       .replace("// HOST_HELPERS", "\n".join(helpers)), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I" + str(ROOT), str(src), "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
