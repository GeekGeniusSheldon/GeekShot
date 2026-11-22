"""The Insert menu's Camera speed scales the right stick's camera turn speeds, and only when the player asks for it.

The returns of the turn-speed functions (f_80643f10, f_80643b60 and their level-2 pair f_82ea21f0, f_82ea2220) are hook
sites (host/game/sites/<build id>/sites.toml, at = "return"), whose callback, host/oot_sites.c's hos_site_camera_turn_speed, multiplies
s0 by hos_camera_scale, which host/nn_vi.c sets from the row (HOS_OPT_CAMERA_SPEED) at each present. At 100% the register
stays as the game left it. The callback and the text patch it replaced (kept below as main had it) leave the same
registers.

python -I -B tests/test_camera_speed.py [--cc gcc]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from menu_model_fixture import menu_text  # noqa: E402

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import hooks  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

BUILD = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"
SITES = (("camera.yawSpeed", "f_80643f10"), ("camera.pitchSpeed", "f_80643b60"),
         ("camera.yawSpeedLevel2", "f_82ea21f0"), ("camera.pitchSpeedLevel2", "f_82ea2220"))
# (the text patch's C on main before the sites replaced it: put in place of each "return;" of the four functions)
OLD_RETURN = ("{ if (hos_camera_scale != 1.0f) { float _t; uint32_t _u; memcpy(&_t,c->vreg[0],4); _t *= hos_camera_scale; "
              "memcpy(&_u,&_t,4); a64_vset64(c->vreg[0],_u); } return; }   /* (nx2/oot_patches.py: camera speed) */")


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def site_checks():
    """the four functions' returns are hook sites with the engine's callback; nx2/oot_patches.py no longer edits them"""
    sites = {x.name: x for x in hooks.load(BUILD)}
    for name, function in SITES:
        x = sites.get(name)
        check(x is not None and (x.at, x.function) == ("return", function), "%s is not the return of %s" % (name, function))
        check("s0:f32:speed" in x.args, "%s does not name the speed it scales" % name)
        check(hooks.host_sites().get(hooks.ident(name)) == name, "host/game/sites.def has no slot for " + name)
    sites_def = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
    check(sites_def.count(", hos_site_camera_turn_speed)") == 4, "the four sites do not all call hos_site_camera_turn_speed")
    old = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    check(not any(f[2:] in old for _, f in SITES) and "hos_camera_scale" not in old,
          "nx2/oot_patches.py still edits a turn-speed function")


def source_checks():
    vi = (ROOT / "host" / "nn_vi.c").read_text(encoding="utf-8")
    check("hos_camera_scale = camera_scale(rx_option(HOS_OPT_CAMERA_SPEED, 100));" in block(vi, "static void realtime_step("),
          "the scale is not set from the menu's row at each present (100% without the renderer's menu)")
    replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    value = {}   # (every HOS_OPT_* enum)
    for first, start, rest in re.findall(r"enum \{ (HOS_OPT_\w+) = (\d+)(?:, ([^}]*))? \}", api):
        names = [first] + [n.strip() for n in (rest or "").split(",") if n.strip()]
        value.update({n: int(start) + i for i, n in enumerate(names)})
    check("HOS_OPT_CAMERA_SPEED" in value, "vk_api.h has no HOS_OPT_CAMERA_SPEED")
    table = block(replay, "t.option = [](int id) -> int {")
    ids = [int(n) if n.isdigit() else value[n] for n in re.findall(r"\bid == (\w+)", table)]
    check(len(ids) == len(set(ids)), "vk_replay.cpp: an option id is read twice: %s" % sorted(ids))
    check("if (id == HOS_OPT_CAMERA_SPEED) return opts.camera_speed;" in table, "the host cannot see the menu's row")
    users = []
    for folder in ("host", "gpu"):
        for path in (ROOT / folder).rglob("*.c*"):
            text = path.read_text(encoding="utf-8", errors="replace")
            if re.search(r"\brx_option(_set)?\(\s*(HOS_OPT_CAMERA_SPEED|%d)\s*," % value["HOS_OPT_CAMERA_SPEED"], text):
                users.append(path.relative_to(ROOT).as_posix())
    check(users == ["host/nn_vi.c"], "the Camera speed option is read or set outside host/nn_vi.c: %s" % users)

    header = (ROOT / "gpu" / "vk" / "vk_menu.h").read_text(encoding="utf-8")
    menu = menu_text()   # (vk_menu.cpp and its modules' rows, #1633)
    check("int camera_speed = 100;" in header, "out of the box the camera does not turn at the game's own speed")
    row = re.search(r'\{TAB_CONTROLS, "Camera speed", &opts\.camera_speed, 50, 400, 25, tx_percent,', menu)
    check(row is not None, "the Controls tab has no Camera speed row (50 to 400%, steps of 25)")
    check(block(menu, '{TAB_CONTROLS, "Camera speed"').rstrip().endswith("nullptr, false, true}"),
          "the Camera speed row takes a restart, or changes the Quality preset")
    # (a scale: a module's slider (gpu/vk/menu/camera.cpp, #1633), which is_slider and stops_at_ends take by its kind)
    camera = (ROOT / "gpu" / "vk" / "menu" / "camera.cpp").read_text(encoding="utf-8")
    check(re.search(r'\.key = "camera_speed",\s*\.label = "Camera speed",[^}]*\.kind = menu::Kind::Slider,', camera),
          "the Camera speed row is not a slider: a scale")
    for fn in ("bool is_slider(", "bool stops_at_ends("):
        line = menu[menu.index(fn):menu.index("\n", menu.index(fn))]
        check("menu::Kind::Slider" in line, "%s does not take a module's slider: a scale" % fn.split("(")[0])
    # (its line in longshot_options.ini: the row's own key, camera_speed, and no other row that key)
    ini_key = block(menu, "const char* ini_key(const Row& r) {")
    check('"camera_speed"' not in ini_key and menu.count('.key = "camera_speed"') == 1, "the row is not saved as camera_speed")
    settings = (ROOT / "docs" / "user" / "graphics-and-controls.md").read_text(encoding="utf-8")
    check("| | Camera speed | 50% to 400%, in steps of 25 | 100% |" in settings,
          "docs/user/graphics-and-controls.md's settings table has no Camera speed row")


def fixture_checks(cc):
    vi = (ROOT / "host" / "nn_vi.c").read_text(encoding="utf-8")
    callback = block((ROOT / "host" / "oot_sites.c").read_text(encoding="utf-8"), "int hos_site_camera_turn_speed(")
    fixture = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
#define A64_NOESC
typedef struct { uint64_t x[32]; uint64_t vreg[32][2]; } Ctx;
static inline void a64_vset64(uint64_t *d, uint64_t v) { d[0] = v; d[1] = 0; }
volatile float hos_camera_scale = 1.0f;
''' + block(vi, "static float camera_scale(") + "\n" + callback + r'''
/* (a turn-speed function's return as the text patch made it, on main) */
static void old_return(Ctx *__restrict c) ''' + OLD_RETURN + r'''
/* (the site: the function returned, then its wrapper calls the hook, the engine's callback with its flag on) */
static void new_return(Ctx *__restrict c) { hos_site_camera_turn_speed(c); }
static float turn(Ctx *c, float speed) {
    uint32_t u;
    Ctx was;
    memcpy(&u, &speed, 4);
    c->vreg[0][0] = 0xabcd000000000000ull | u, c->vreg[0][1] = 7;
    was = *c;
    old_return(&was);
    new_return(c);
    CHECK(memcmp(&was, c, sizeof was) == 0);   /* (the text patch and the site leave the same registers) */
    float r;
    memcpy(&r, c->vreg[0], 4);
    return r;
}
int main(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    CHECK(camera_scale(100) == 1.0f && camera_scale(50) == 0.5f && camera_scale(250) == 2.5f && camera_scale(400) == 4.0f);
    CHECK(camera_scale(0) == 1.0f && camera_scale(49) == 1.0f && camera_scale(401) == 1.0f);   /* (not the row's: the game's) */
    hos_camera_scale = camera_scale(100);
    CHECK(turn(&c, 0.75f) == 0.75f && c.vreg[0][1] == 7 && c.vreg[0][0] >> 48 == 0xabcd);   /* 100%: the register untouched */
    hos_camera_scale = camera_scale(200);
    CHECK(turn(&c, 0.75f) == 1.5f && c.vreg[0][1] == 0 && c.vreg[0][0] >> 32 == 0);   /* (a write of s0 clears the rest of v0) */
    hos_camera_scale = camera_scale(50);
    CHECK(turn(&c, 0.75f) == 0.375f);
    printf("PASS: camera speed only scales the turn speeds when asked\n");
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="camera-speed-") as tmp:
        c = Path(tmp) / "fixture.c"
        exe = Path(tmp) / "fixture"
        c.write_text(fixture, encoding="utf-8")
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    site_checks()
    source_checks()
    fixture_checks(a.cc)


if __name__ == "__main__":
    main()
