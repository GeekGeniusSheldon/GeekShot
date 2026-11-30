"""The mouse's sensitivity and inversions are the Insert menu's (options 7, 8 and 61), and - and = change the menu's value.

Reads the sources: system/controls' declarations of the three, the renderer's option_set back to the menu (- and =),
and the host reading the game's snapshot where the mouse is used (host/nn_hid.c's stick, host/mouse_native.c).
python -I -B tests/test_mouse_settings.py
"""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from menu_model_fixture import menu_sources  # noqa: E402
from area_settings import setting  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]


def read(*parts):
    return (ROOT.joinpath(*parts)).read_text(encoding="utf-8")


def main():
    # (the menu: vk_menu.cpp and its modules' rows, #1633)
    menu, replay, api = menu_sources(), read("gpu", "vk", "vk_replay.cpp"), read("gpu", "vk", "vk_api.h")
    hid, native, backend = read("host", "nn_hid.c"), read("host", "mouse_native.c"), read("host", "rx_backend.c")
    # (#2434 f: the renderer answers no setting by number; the host reads the game's snapshot. The - and = keys still
    # hand the renderer option 7, which takes it as the menu's sensitivity and saves: its save hands the line to the game)
    if "if (id != 7) return;" not in menu or "opts.mouse_sens = std::min(std::max(value, 10), 500);" not in menu:
        raise SystemExit("menu_option_set does not take option 7 as the sensitivity, 10 to 500")
    if "t.option_set = menu_option_set" not in replay or "void (*option_set)(int id, int value);" not in api:
        raise SystemExit("the host cannot change the menu's sensitivity")
    if "vk->option_set(id, value)" not in backend:
        raise SystemExit("rx_option_set does not reach the renderer")
    keys = hid[hid.index("static void mouse_sens_keys("):]
    keys = keys[:keys.index("\n}\n")]
    # (#2434: the host reads the game's settings snapshot by the row's field; a change still goes by its number to the
    # renderer's row, which hands it to the game until step f)
    if "HOS_SETTING(mouse_sensitivity, 7, 100)" not in keys or "rx_option_set(7," not in keys:
        raise SystemExit("- and = do not change the menu's sensitivity")
    if "HOS_MOUSE_SENS" not in keys:
        raise SystemExit("HOS_MOUSE_SENS no longer wins over the menu")
    if "HOS_SETTING(invert_mouse_vertical, 8, 0)" not in hid or "HOS_SETTING(invert_mouse_vertical, 8, 0)" not in native:
        raise SystemExit("the menu's inversion is not read by both mouse paths")
    if "HOS_SETTING(invert_mouse_horizontal, 61, 0)" not in hid or "HOS_SETTING(invert_mouse_horizontal, 61, 0)" not in native:
        raise SystemExit("the menu's horizontal inversion is not read by both mouse paths")
    # (the game owns the three: system/controls declares them, for the host, none of them the quality preset's)
    sens = setting("mouse_sensitivity")
    if not sens or (sens.get("type"), sens.get("min"), sens.get("max"), sens.get("default")) != ("slider", 10, 500, 100):
        raise SystemExit("system/controls: mouse_sensitivity is not a slider of 10 to 500, 100 by default")
    for key in ("mouse_sensitivity", "invert_mouse_vertical", "invert_mouse_horizontal"):
        decl = setting(key)
        if not decl or decl.get("presetExempt") is not True or "host" not in decl.get("abi", []):
            raise SystemExit("system/controls: %s is not the host's, outside the quality preset" % key)
        if key != "mouse_sensitivity" and (decl.get("type") != "toggle" or decl.get("default", False)):
            raise SystemExit("system/controls: %s is not a toggle, off by default" % key)
    print("PASS: the mouse's settings are the menu's")


if __name__ == "__main__":
    main()
