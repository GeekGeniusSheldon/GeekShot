"""Invert aiming X and Y: the right stick of the pads while Link aims (host/nn_hid.c, read_input's pad block; #1084).

While ZR is held with an aiming item on it (the slingshot or bow, the hookshot or longshot: game_trigger_state's
RENHDRUM_ITEM_BOW and RENHDRUM_ITEM_AIM_TOOL), each Invert aiming row says how the right stick's axis goes: Same as
camera (0) leaves Invert camera's flip, which the pad threads already made; Off (1) and On (2) give that axis as they
say, whatever Invert camera is. Not aiming, or another item on ZR, the stick is as Invert camera made it. ZR is the
one the game is given: the Controls page's Toggle keeps it from a press to the next, and a press that ends the aim ends
it though the button stays held. Only the axes the pads give are turned: a scripted or control-bridge tilt is left as
it is. Production's pads_read, read_input's pad block, hold_toggle_apply and aim_invert are compiled with
tests/test_pads_after_menu.py's fakes; no device is read.

python -I -B tests/test_aim_invert.py [--cc gcc]   (CC, else gcc)
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
import test_pads_after_menu as pads   # noqa: E402
from area_settings import HOS_SETTING_C   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = pads.ROOT

# (the pads' fakes, with Invert camera and Invert aiming as each case sets them, and the game's item on ZR)
SETTINGS_FAKE = r"""int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "input_held") ? menu_open
         : !strcmp(field, "stick_dead_zone") ? 0
         : !strcmp(field, "invert_camera_x") ? cam_x : !strcmp(field, "invert_camera_y") ? cam_y
         : !strcmp(field, "invert_aim_x") ? aim_x : !strcmp(field, "invert_aim_y") ? aim_y
         : otherwise;
}"""
BASE = pads.PRELUDE.replace(pads.AIM_STUB, "")   # (the pads' item stub: this check has its own)
OLD_FAKE = pads.PRELUDE[pads.PRELUDE.index("int setting_value("):pads.PRELUDE.index("static uint64_t pads_down;")].rstrip()
PRELUDE = BASE.replace(OLD_FAKE, r"""static int cam_x, cam_y, aim_x, aim_y;   /* (Invert camera: 0/1; Invert aiming: 0 Same as camera, 1 Off, 2 On) */
""" + SETTINGS_FAKE) + r"""
#define RENHDRUM_ITEM_NONE 0
#define RENHDRUM_ITEM_BOW 1
#define RENHDRUM_ITEM_AIM_TOOL 2
#define RENHDRUM_ITEM_HEAVY 4
enum { B_ZR = 9 };   /* (nn_hid.c's B_ZR, the game's ZR) */
""" + (pads.ROOT / "host" / "hold_toggle.h").read_text(encoding="utf-8").replace("#pragma once", "") + r"""
static HoldToggle toggles;   /* (the Controls page's Toggle column: what it keeps held) */
static uint64_t toggle_on;   /* (the Toggle column's buttons: B_ZR's bit, or none) */
static int32_t scripted[4];   /* (a scripted or control-bridge tilt, in the stick before the pads: scripted_input) */
static int32_t later[4];   /* (the mouse's and the camera keys' tilt, put in after the pads: read_input's stick_max) */
static int zr_item = RENHDRUM_ITEM_NONE, link_in_play = 1;
int game_trigger_state(int *item, int *ammo, int *hits) {
    if (item) *item = zr_item;
    if (ammo) *ammo = -1;
    if (hits) *hits = 0;
    return link_in_play;
}
"""

MAIN = r"""
static uint64_t game(int32_t stick[4]) {
    now_ns += 16000000;   /* (past pads_read's 2 ms cache) */
    uint64_t buttons = 0;
    memcpy(stick, scripted, 4 * sizeof *stick);
    sprint_now = 0;
    pad_aim[0] = pad_aim[1] = 0;   /* (read_input's start) */
    game_pads(&buttons, stick);
    stick_max(stick, later);
    buttons = hold_toggle_apply(&toggles, buttons, toggle_on, 0);   /* (npad_states: the toggles, then Invert aiming) */
    aim_invert(buttons, stick);
    return buttons;
}
#define PAD(p) (1ULL << HOS_PAD_##p)

/* The right stick as the pad threads give it (Invert camera already applied there), and what the game gets. */
static void right(int32_t x, int32_t y, int32_t want_x, int32_t want_y, int line) {
    int32_t s[4];
    pads_stick[2] = x, pads_stick[3] = y;
    game(s);
    if (s[2] != want_x || s[3] != want_y) {
        fprintf(stderr, "FAIL:%d right stick %d,%d (camera %d,%d, aiming %d,%d, ZR item %d, ZR %s): got %d,%d, want %d,%d\n",
                line, x, y, cam_x, cam_y, aim_x, aim_y, zr_item, (pads_down & PAD(RTRIGGER)) ? "held" : "up", s[2], s[3],
                want_x, want_y);
        exit(1);
    }
}
#define RIGHT(x, y, wx, wy) right(x, y, wx, wy, __LINE__)

int main(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;
    enum { SAME = 0, OFF = 1, ON = 2 };

    /* Not aiming: the stick as Invert camera made it, whatever Invert aiming says */
    aim_x = ON, aim_y = ON;
    zr_item = RENHDRUM_ITEM_BOW;
    pads_down = 0;
    RIGHT(1000, 2000, 1000, 2000);                     /* ZR up */
    pads_down = PAD(RTRIGGER);
    zr_item = RENHDRUM_ITEM_HEAVY; RIGHT(1000, 2000, 1000, 2000);   /* ZR held, the hammer: no aim */
    zr_item = RENHDRUM_ITEM_NONE; RIGHT(1000, 2000, 1000, 2000);
    zr_item = RENHDRUM_ITEM_BOW; link_in_play = 0; RIGHT(1000, 2000, 1000, 2000);   /* a load, the pause menu */
    link_in_play = 1;

    /* Aiming the slingshot or bow, then the hookshot or longshot, ZR held */
    for (int tool = 0; tool < 2; tool++) {
        zr_item = tool ? RENHDRUM_ITEM_AIM_TOOL : RENHDRUM_ITEM_BOW;
        /* Same as camera: as the pad threads gave it (their Invert camera flip kept) */
        aim_x = SAME, aim_y = SAME;
        cam_x = 0, cam_y = 0; RIGHT(1000, 2000, 1000, 2000);
        cam_x = 1, cam_y = 1; RIGHT(-1000, -2000, -1000, -2000);
        /* On: inverted while aiming; the camera not inverted, so flipped here */
        aim_x = SAME, aim_y = ON;
        cam_x = 0, cam_y = 0; RIGHT(1000, 2000, 1000, -2000);
        cam_x = 0, cam_y = 1; RIGHT(1000, -2000, 1000, -2000);   /* (already inverted by the camera's) */
        /* Off: not inverted while aiming, though the camera is: its flip undone */
        aim_x = OFF, aim_y = OFF;
        cam_x = 1, cam_y = 1; RIGHT(-1000, -2000, 1000, 2000);
        cam_x = 0, cam_y = 0; RIGHT(1000, 2000, 1000, 2000);
        aim_x = ON, aim_y = OFF;
        cam_x = 0, cam_y = 1; RIGHT(1000, -2000, -1000, 2000);
    }
    /* ZR on the Controls page's Toggle: a press keeps it to the next press, which ends the aim though it stays held */
    zr_item = RENHDRUM_ITEM_BOW;
    aim_x = SAME, aim_y = ON; cam_x = 0, cam_y = 0;
    toggle_on = 1ULL << B_ZR;
    pads_down = 0;
    RIGHT(1000, 2000, 1000, 2000);    /* (not kept: no aim) */
    pads_down = PAD(RTRIGGER);
    RIGHT(1000, 2000, 1000, -2000);   /* pressed: kept, aiming */
    pads_down = 0;
    RIGHT(1000, 2000, 1000, -2000);   /* let go: still kept */
    pads_down = PAD(RTRIGGER);
    RIGHT(1000, 2000, 1000, 2000);    /* pressed again and held: the game lets go of ZR, the aim ends */
    RIGHT(1000, 2000, 1000, 2000);    /* (for the whole press) */
    pads_down = 0;
    RIGHT(1000, 2000, 1000, 2000);
    pads_down = PAD(RTRIGGER);
    RIGHT(1000, 2000, 1000, -2000);   /* kept again, while still held */
    RIGHT(1000, 2000, 1000, -2000);
    toggle_on = 0;
    pads_down = 0;
    RIGHT(1000, 2000, 1000, 2000);    /* (the Toggle off: nothing kept) */
    pads_down = PAD(RTRIGGER);

    /* A scripted or control-bridge tilt is never turned: only the axes the pads give the game */
    aim_x = ON, aim_y = ON; cam_x = 0, cam_y = 0;
    scripted[2] = 5000, scripted[3] = 6000;
    RIGHT(0, 0, 5000, 6000);           /* (the pads give none) */
    RIGHT(1000, 2000, 5000, 6000);     /* (the script's goes past theirs) */
    RIGHT(7000, 2000, -7000, 6000);    /* (theirs past the script's on X only) */
    scripted[2] = scripted[3] = 0;
    later[2] = 32767;                  /* (a camera key held: its tilt goes past the pads' on X) */
    RIGHT(1000, 2000, 32767, -2000);
    later[2] = 0;

    /* The left stick never: Link still walks as the player pushes */
    aim_x = ON, aim_y = ON; cam_x = 0, cam_y = 0;
    pads_stick[0] = 3000, pads_stick[1] = 4000;
    RIGHT(1000, 2000, -1000, -2000);
    {
        int32_t s[4];
        game(s);
        CHECK(s[0] == 3000 && s[1] == 4000);
    }
    puts("PASS: while Link aims (ZR held, a bow or an aiming tool on it), Invert aiming gives the right stick's axes; else Invert camera's");
    return 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or "gcc")
    a = p.parse_args()
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    block = pads.block
    read = block(hid, "static void read_input(")
    pad_block = block(read, "{   /* (longshot) while the Insert menu is open the pads are its own")
    # (where production calls them: after the toggles, before the free camera takes the stick; behind other windows the
    # pads merged as in front, so a scripted tilt already in the stick is never theirs)
    npad = block(hid, "static void npad_states(")
    toggled, turned = npad.index("hold_toggle_apply(&toggles,"), npad.index("aim_invert(buttons, stick);")
    if not toggled < turned < npad.index("free_camera_on()") or read.count("aim_invert(") or npad.count("aim_invert(") != 1:
        raise SystemExit("FAIL: aim_invert is called once, in npad_states, after hold_toggle_apply and before the free camera")
    behind = block(read, "if (!input_in_front) {")
    if "pads_stick_in(stick, ps);" not in behind or "pads_read(buttons, stick" in behind or "pads_stick_in(stick, ps);" not in pad_block:
        raise SystemExit("FAIL: the pads' stick goes in through pads_stick_in, in front and behind other windows")
    state = hid[hid.index("static volatile LONG pad_raw_now;"):hid.index("uint32_t hos_pad_raw(")]
    state = "static volatile LONG pad_count_now;\n" + state
    code = "\n".join((
        block(api, "enum { HOS_SW_A") + ";", block(api, "enum { HOS_PAD_SOUTH") + ";",
        block(api, "enum { HOS_KEY_MOVE_UP") + ";",
        re.search(r"^enum \{ HOS_PAD_TOUCHPAD = \d+ \};", api, re.M).group(0),
        PRELUDE, HOS_SETTING_C,
        "static const signed char pad_default[HOS_SW_N] = {1, 0, 3, 2, 7, 8, 9, 10, 15, 16, 6, 4, 13, 11, 14, 12};",
        block(hid, "static void stick_max("), block(hid, "static uint64_t hud_pad_mask("),
        block(hid, "static uint64_t bound_pad_buttons("), state,
        block(hid, "enum { SPRINT_KEY = 1") + ";", block(hid, "static int pad_sprint_down("),
        block(hid, "void hos_filter_stick("),
        "static volatile LONG pad_left_raw[2];", block(hid, "void hos_stick_range("),
        hid[hid.index("static volatile LONG xinput_pads_now;"):hid.index("static void pads_read(")],
        "static int32_t pad_aim[2];", block(hid, "static void pads_stick_in("),
        block(hid, "static void pads_read("), block(hid, "static void aim_invert("),
        "static void game_pads(uint64_t *buttons, int32_t stick[4]) {\n    uint64_t down = 0;\n    int deck_builtin_input = 0;\n"
        "    (void)deck_builtin_input;\n    " + pad_block + "\n    (void)down;\n}",
        MAIN))
    with tempfile.TemporaryDirectory(prefix="longshot-aim-invert-") as tmp:
        src = Path(tmp) / "t.c"
        src.write_text(code, encoding="utf-8")
        exe = Path(tmp) / "t.exe"
        subprocess.run([a.cc, "-std=c11", "-include", pads.ENV_ON_H, "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(src)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        if r.returncode:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
