"""The Debug tab's Movement speed (1x to 3x): four hook sites (host/game/sites/<build id>/sites.toml, host/oot_sites.c) hand the places a
character controller's forward speed is set to hos_oot_cct_speed with s0's unit, where the text patch they replaced
(nx2/oot_patches.py patch_cct_speed, deleted) put the same calls: Link's move f_809552f0 after it takes the controller for each
of its two setter calls (player.speedMove, player.speedMoveOther: a frame's speed), the setter f_80559df0's entry
(player.speedSet) and f_80964bf0 after its first load (player.speedSetComponent: a second's). Only the supported build has a
table. host/hos_main.c's hos_oot_cct_speed scales the speed for
Link's controller alone, only while the left stick is pushed and only up to 15 m/s (a ledge climb's 55 is left alone); the menu
sends the row's percent (menu_link_speed), 100 while the debug tools are off.

python -I -B tests/test_movement_speed.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import site, callback, gone, hooks  # noqa: E402

SITES = (("player.speedMove", "f_809552f0", "after", 0x134, 0), ("player.speedMoveOther", "f_809552f0", "after", 0x1ec, 0),
         ("player.speedSet", "f_80559df0", "entry", None, 1), ("player.speedSetComponent", "f_80964bf0", "after", 0x0, 1))


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def main():
    defs = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
    for name, function, at, offset, per_second in SITES:
        x = site(name, function, at, offset)
        check("x0:ptr:controller" in x.args and "s0:f32:speed" in x.args, "%s does not name the controller and the speed" % name)
        check("return;" not in hooks.line(x), "%s's hook leaves the function" % name)
        fn = "hos_site_speed_per_second" if per_second else "hos_site_speed_per_frame"
        check('"%s", %s)' % (name, fn) in defs, "%s does not call %s" % (name, fn))
    check("hos_oot_cct_speed(c, c->x[0], 0);" in callback("int hos_site_speed_per_frame("), "a frame's speed is not 0")
    check("hos_oot_cct_speed(c, c->x[0], 1);" in callback("int hos_site_speed_per_second("), "a second's speed is not 1")
    gone("809552f0", "80559df0", "80964bf0", "hos_oot_cct_speed")

    host = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    fn = host[host.index("void hos_oot_cct_speed("):]
    fn = fn[:fn.index("\n}\n")]
    check("oot_speed_controller" in fn and "hos_move_stick_held()" in fn, "the host scales only Link's speed while he is steered")
    check(re.search(r"<= 15\.0f", fn) is not None, "the host leaves speeds over 15 m/s alone")
    menu = (ROOT / "gpu" / "vk" / "vk_menu.cpp").read_text(encoding="utf-8")
    check("constexpr int link_speeds[] = {100, 125, 150, 200, 300};" in menu, "the row's choices are 1x, 1.25x, 1.5x, 2x, 3x")
    check(re.search(r"int menu_link_speed\(\) \{ return cheats_on\(\) \? .* : 100; \}", menu) is not None,
          "the row sends 100 while the debug tools are off")
    print("PASS: movement speed hooks, host gate and menu choices")


if __name__ == "__main__":
    main()
