"""Every Insert menu row that takes a restart has a slot in menu_restart.h's State (kMax of them). Main grew to ten such rows
while kMax was 8: the last two (Audio output, Button prompts) had slot -1, and the menu read start[-1], out of bounds, so the
Button prompts row said "After restart" with nothing changed. Counts the rows that take one against kMax: vk_menu.cpp's own
(its rows[] table), the modules' (gpu/vk/menu/*.cpp, .restart = true), the game's (game/menu/*.c), the Mods tab's
(restart_init's mods_slot) and those made to take one while the game runs (menu_row_takes_restart's callers: Frame
generation's, vk_main.cpp). Checks too that the menu asks restart_changed (which skips a row with no slot) rather than
indexing start[] itself.

The rows are counted where they are now: vk_menu.cpp's own table, the modules' rows (gpu/vk/menu/*.cpp, `.restart = true`)
and the game's (game/menu/*.c, `.restart = 1`), and the Mods tab's slot, taken after them (vk_menu.cpp restart_init): with
only the table counted, sixteen rows and the Mods slot filled kMax 16 while the check said 0 rows, and a seventeenth row
would have left the Mods tab's changes without a slot (never asked to restart).

    python -I -B tests/test_menu_restart_slots.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def main():
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    kmax = int(re.search(r"constexpr int kMax = (\d+);", (VK / "menu_restart.h").read_text(encoding="utf-8")).group(1))
    table = menu[menu.index("Row rows[] = {"):]
    table = table[:table.index("\n};")]
    restart = []
    for entry in re.split(r"\n    \{TAB_", table)[1:]:
        name = re.match(r'\w+, "([^"]+)"', entry).group(1)
        flags = re.findall(r"\b(true|false)\b", entry)
        if flags and flags[0] == "true":
            restart.append(name)
    for path in sorted((ROOT / "gpu/vk/menu").glob("*.cpp")):
        restart += ["%s (%s)" % (key, path.name) for key in
                    re.findall(r'\.row\(\{\.key = "([^"]+)",(?:(?!\.row\(\{).)*?\.restart = true,', path.read_text(encoding="utf-8"), re.S)]
    for path in sorted((ROOT / "game/menu").glob("*.c")):
        restart += ["%s (%s)" % (path.name, n) for n in range(len(re.findall(r"\.restart = 1\b", path.read_text(encoding="utf-8"))))]
    if "mods_slot = restart_state.add(0);" not in menu:
        raise SystemExit("FAIL: vk_menu.cpp: restart_init no longer gives the Mods tab its slot as this check counts it")
    restart.append("the mods")
    for path in sorted(VK.rglob("*.cpp")):   # (a row made to take a restart while the game runs)
        text = path.read_text(encoding="utf-8")
        restart += ["%s's %s" % (path.name, m) for m in re.findall(r"menu_row_takes_restart\((&[\w.]+)\)", text)]
    if len(restart) > kmax:
        raise SystemExit("FAIL: %d slots are taken (%s), menu_restart.h kMax is %d" % (len(restart), ", ".join(restart), kmax))
    if kmax > 32:
        raise SystemExit("FAIL: menu_restart.h kMax is %d: State::pending's mask has 32 bits" % kmax)
    if re.search(r"restart_state\.start\[restart_slot_of\(", menu):
        raise SystemExit("FAIL: vk_menu.cpp indexes restart_state.start with a slot that can be -1: use restart_changed")
    if "slot >= 0 && row_restart_value(r) != restart_state.start[slot]" not in menu:
        raise SystemExit("FAIL: restart_changed does not skip a row with no slot")
    print("PASS: %d slots are taken (rows that take a restart and the mods), %d slots" % (len(restart), kmax))


if __name__ == "__main__":
    main()
