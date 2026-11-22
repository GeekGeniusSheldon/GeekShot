"""Link's update and the Debug tab's flight reach the host through three hook sites (host/game/sites/<build id>/sites.toml, with
host/oot_sites.c's callbacks over host/hos_main.c), where the text patches they replaced (nx2/oot_patches.py patch_movement and
patch_flight_rotation, deleted) put the same calls:

- player.update, before f_82c415e0's test of the actor's flag byte (tbnz w8, #1 at +0x14c): hos_oot_lift_player(c, x19);
- player.pose, before +0x198, where the update's two paths to the pose matrix meet (the patch's L_82c41778):
  hos_oot_flight_pose(c, x19, x25);
- player.flightRotation, before f_806d2530's call of the controller's virtual method (blr x8 at +0x94):
  hos_oot_flight_rotation(c, x0, x1).

A before site runs after the instruction's label, on every way into it, as the patch's text after the label did; the hook
goes on into the instruction. The calls' own behaviour is checked by the debug tools' and the state tap's checks.

python -I -B tests/test_player_update_sites.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import check, site, callback, gone, hooks  # noqa: E402

SITES = (
    ("player.update", "f_82c415e0", 0x14c, "hos_site_player_update", "hos_oot_lift_player(c, c->x[19]);", "x19:ptr:actor"),
    ("player.pose", "f_82c415e0", 0x198, "hos_site_player_pose", "hos_oot_flight_pose(c, c->x[19], c->x[25]);", "x25:ptr:matrix"),
    ("player.flightRotation", "f_806d2530", 0x94, "hos_site_flight_rotation", "hos_oot_flight_rotation(c, c->x[0], c->x[1]);",
     "x1:ptr:matrix"),
)


def main():
    for name, function, offset, fn, call, arg in SITES:
        x = site(name, function, "before", offset)
        check(arg in x.args, "%s does not name %s" % (name, arg))
        check("return;" not in hooks.line(x), "%s's hook leaves the function" % name)
        check(call + "\n    return 0;" in callback("int %s(" % fn), "%s does not call %s" % (name, call))
    gone("82c415e0", "806d2530", "hos_oot_lift_player", "hos_oot_flight_")
    print("PASS: Link's update, his pose and the flight's rotation reach the host through before sites, as the patches did")


if __name__ == "__main__":
    main()
